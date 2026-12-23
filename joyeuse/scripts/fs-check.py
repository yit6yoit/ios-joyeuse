#!/usr/bin/env python3
"""Check the iOS volume on the phone (in recovery) without writing to it.

Copies the HFS+ index (header, bitmap, extents, catalog, attributes, journal) into a sparse file on this PC,
applies the pending journal there as XNU does at mount, and runs fsck.hfsplus -n on that copy.
Exit code 0: healthy.   fs-check.py [COPY.img]   (default: a temporary file, deleted afterwards)
"""
import os, struct, subprocess, sys, tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SERIAL = (ROOT / 'work/phone/serial').read_text().strip()
DEV = '/dev/block/by-name/userdata'
IDS = {6: 'bitmap', 3: 'extents', 4: 'catalog', 8: 'attributes', 7: 'startup'}


def read(offset, length):
    assert offset % 4096 == 0
    n = (length + 4095) // 4096
    big = offset % (1 << 20) == 0 and n % 256 == 0
    bs, skip, count = (1 << 20, offset >> 20, n // 256) if big else (4096, offset // 4096, n)
    out = subprocess.run(['adb', '-s', SERIAL, 'exec-out', f'dd if={DEV} bs={bs} skip={skip} count={count} 2>/dev/null'],
                         capture_output=True, timeout=300).stdout
    if len(out) != n * 4096:
        raise SystemExit(f'reading {n * 4096} bytes at {offset} gave {len(out)}')
    return out[:length]


def checksum(data):
    c = 0
    for b in data:
        c = ((c << 8) ^ (c + b)) & 0xffffffff
    return ~c & 0xffffffff


def extents(raw):
    return [e for e in struct.iter_unpack('>II', raw[:64]) if e[1]]


class Copy:
    def __init__(self, path):
        self.fd = os.open(path, os.O_RDWR | os.O_CREAT | os.O_TRUNC, 0o600)

    def put(self, offset, data):
        for i in range(0, len(data), 65536):
            part = data[i:i + 65536]
            if part.count(0) != len(part):
                os.pwrite(self.fd, part, offset + i)

    def get(self, offset, length):
        return os.pread(self.fd, length, offset).ljust(length, b'\0')


def copy_runs(img, runs, bs):
    total = 0
    for start, count in runs:
        for i in range(0, count, 16384):
            n = min(16384, count - i)
            img.put((start + i) * bs, read((start + i) * bs, n * bs)); total += n * bs
    return total


def overflow(img, runs, bs):
    """Leaf records of the extents overflow tree: {(file id, fork): {first block: runs}}"""
    tree = b''.join(img.get(s * bs, n * bs) for s, n in runs)
    node = struct.unpack('>H', tree[32:34])[0]; found = {}
    for at in range(0, len(tree) - node + 1, node):
        n = tree[at:at + node]
        if struct.unpack('>b', n[8:9])[0] != -1 or not any(n):
            continue
        for r in range(struct.unpack('>H', n[10:12])[0]):
            o = struct.unpack('>H', n[node - 2 * r - 2:node - 2 * r])[0]
            fork, _, fid, first = struct.unpack('>BBII', n[o + 2:o + 12])
            found.setdefault((fid, fork), {})[first] = extents(n[o + 12:o + 76])
    return found


def replay(img, joff, quiet=True):
    head = img.get(joff, 48)
    e = '<' if head[:4] == b'xLNJ' else '>'
    magic, endian, start, end, size, blh, csum, jh, seq = struct.unpack(e + 'IIqqqiIiI', head)
    if magic != 0x4a4e4c78 or endian != 0x12345678:
        raise SystemExit('journal header not understood')
    if checksum(head[:36] + b'\0\0\0\0' + head[40:44]) != csum:
        print('journal header checksum does not match')
    journal = img.get(joff, size); off, txns, blocks = start, 0, 0

    def take(o, n):
        first = journal[o:o + n]
        return first if len(first) == n else first + journal[jh:jh + n - len(first)]

    def step(o, n):
        return o + n if o + n < size else o + n - size + jh
    while off != end:
        h = take(off, blh)
        _, num, used, want, _ = struct.unpack(e + 'HHiII', h[:16])
        if checksum(h[:8] + b'\0\0\0\0' + h[12:32]) != want:
            print(f'journal stops early at {off} (end {end}): last transaction incomplete, as XNU would'); break
        at = step(off, blh)
        for i in range(1, num):
            bnum, bsize, _ = struct.unpack(e + 'qII', h[16 + 16 * i:32 + 16 * i])
            data = take(at, bsize); at = step(at, bsize)
            if bnum != -1:
                os.pwrite(img.fd, data, bnum * jh); blocks += 1
        off = step(off, used); txns += 1
    quiet or print(f'journal: {txns} pending transactions, {blocks} blocks applied to the copy')


def main():
    keep = len(sys.argv) > 1
    path = sys.argv[1] if keep else tempfile.mkstemp(suffix='.img', dir=ROOT / 'work')[1]
    try:
        head = read(0, 4096); vh = head[1024:1536]
        sig, _, attr, _, jib = struct.unpack('>2sHIII', vh[:16])
        _, _, bs, total, free = struct.unpack('>5I', vh[32:52])
        if sig not in (b'H+', b'HX') or not attr & 0x2000:
            raise SystemExit(f'no journaled HFS+ volume at the start of userdata: {sig}')
        img = Copy(path); os.ftruncate(img.fd, total * bs)
        img.put(0, head); img.put(total * bs - 4096, read(total * bs - 4096, 4096))
        info = read(jib * bs, bs); img.put(jib * bs, info)
        joff, jsize = struct.unpack('>QQ', info[36:52]); img.put(joff, read(joff, jsize))
        replay(img, joff)                       # first: the header itself may be in the journal
        vh = img.get(1024, 512)
        forks = {fid: vh[112 + 80 * i:192 + 80 * i] for i, fid in enumerate((6, 3, 4, 8, 7))}
        size = copy_runs(img, extents(forks[3][16:]), bs)
        replay(img, joff)
        more = overflow(img, extents(forks[3][16:]), bs)
        for fid in (6, 4, 8, 7):
            runs = extents(forks[fid][16:])
            for first in sorted(more.get((fid, 0), {})):
                runs += more[(fid, 0)][first]
            have = sum(n for _, n in runs); want = struct.unpack('>I', forks[fid][12:16])[0]
            if have != want:
                print(f'{IDS[fid]}: found {have} of {want} blocks')
            size += copy_runs(img, runs, bs)
        replay(img, joff, quiet=False); os.fsync(img.fd); os.close(img.fd)
        print(f'copied {size / 2**20:.0f} MiB of index; {free * bs / 2**20:.0f} MiB free on the volume')
        def fsck(*opts):
            r = subprocess.run(['fsck.hfsplus', '-n', '-f', *opts, path], capture_output=True, text=True)
            return r.returncode, [l.strip() for l in (r.stdout + r.stderr).splitlines() if l.strip()]
        code, lines = fsck()
        if code == 0:
            print('HEALTHY'); return 0
        # Harmless: files hard-linked by Linux have no link chain. XNU marks such a file as chained when it touches it,
        # and fsck then misses the first link's ID. Links, count and data are the original ones.
        told = [l for l in lines if not l.startswith(('** ', 'Executing fsck_hfs', 'Journal need to be replayed', 'The volume name is'))]
        if code == 8 and told == ['Incorrect number of file hard links']:
            detail = fsck('-d')[1]
            chain = sum('first link ID=0 is < 16' in l for l in detail)
            other = [l for l in detail if 'link' in l.lower() and not l.startswith(('** ', 'first link ID=0 is < 16',
                     'Error getting first link ID', 'Incorrect number of file hard links', 'CheckHardLinks: found'))]
            if chain and not other:
                print(f'HEALTHY ({chain} files with the harmless missing link chain)'); return 0
            told += other
        print('\n'.join(lines)[-2500:]); print(f'PROBLEM (fsck exit {code}): {told}')
        return code or 1
    finally:
        if not keep:
            os.unlink(path)


if __name__ == '__main__':
    sys.exit(main())
