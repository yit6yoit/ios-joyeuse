#!/usr/bin/env python3
"""Copy files or folders out of the iOS image without mounting it.   hfs-get.py IMAGE OUTDIR /path/in/iOS...
Follows hard links, keeps modes and symlinks."""
import mmap, os, struct, sys
f = open(sys.argv[1], 'rb'); out = sys.argv[2]; m = mmap.mmap(f.fileno(), 0, prot=mmap.PROT_READ)
vh = m[1024:1536]; bs = struct.unpack('>I', vh[40:44])[0]
runs = lambda raw: [e for e in struct.iter_unpack('>II', raw) if e[1]]
def tree(i):
    b = b''.join(m[s * bs:(s + n) * bs] for s, n in runs(vh[112 + 80 * i + 16:192 + 80 * i])); node = struct.unpack('>H', b[32:34])[0]
    for at in range(0, len(b), node):
        n = b[at:at + node]
        if n[8] == 0xff:
            for r in range(struct.unpack('>H', n[10:12])[0]):
                yield n[struct.unpack('>H', n[node - 2 * r - 2:node - 2 * r])[0]:]
more = {}
for r in tree(1):
    fork, _, fid, first = struct.unpack('>BBII', r[2:12])
    if fork == 0: more.setdefault(fid, {})[first] = runs(r[12:76])
kids = {}; inode = {}
for r in tree(2):
    kl, pid, nl = struct.unpack('>HIH', r[:8]); d = r[2 + kl:]; t = struct.unpack('>h', d[:2])[0]
    if t in (1, 2):
        name = r[8:8 + 2 * nl].decode('utf-16-be', 'surrogatepass'); fid = struct.unpack('>I', d[8:12])[0]
        kids.setdefault(pid, {})[name] = (t, fid, d[:248])
        if name.startswith('iNode'): inode[int(name[5:])] = (t, fid, d[:248])
def data(e):
    size = struct.unpack('>Q', e[2][88:96])[0]; rr = runs(e[2][104:168]) + sum((more[e[1]][k] for k in sorted(more.get(e[1], {}))), [])
    left = size
    for s, n in rr:
        take = min(left, n * bs)
        for o in range(0, take, 1 << 24): yield m[s * bs + o:s * bs + min(take, o + (1 << 24))]
        left -= take
    assert left == 0, (e[1], left)
count = [0, 0]
def save(e, to):
    t, fid, d = e; mode = struct.unpack('>H', d[42:44])[0]
    if t == 1:
        os.makedirs(to, exist_ok=True)
        for n, k in kids.get(fid, {}).items(): save(k, os.path.join(to, n.replace(':', '/') if '/' not in n and ':' not in n else n.replace('/', ':')))
        os.chmod(to, mode & 0o777 | 0o700); return
    if d[48:56] == b'hlnkhfs+': e = inode[struct.unpack('>I', d[44:48])[0]]; mode = struct.unpack('>H', e[2][42:44])[0]
    if mode & 0o170000 == 0o120000:
        if not os.path.lexists(to): os.symlink(b''.join(data(e)), to)
        return
    with open(to, 'wb') as o:
        for b in data(e): o.write(b); count[1] += len(b)
    os.chmod(to, mode & 0o777); count[0] += 1
for p in sys.argv[3:]:
    e = (1, 2, b'\0' * 248)
    for part in p.strip('/').split('/'): e = kids[e[1]][part]
    os.makedirs(out, exist_ok=True); save(e, os.path.join(out, p.rstrip('/').split('/')[-1]))
print(f'{count[0]} files, {count[1] / 2**20:.0f} MiB')
