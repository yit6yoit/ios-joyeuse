#!/usr/bin/env python3
"""Change single instructions in iOS's shared library cache on the phone.   dsc-patch.py show|apply|undo

Works on a copy of the cache file (checksum corrected) and swaps it in, so the running iOS keeps the old one; takes effect from the next start.
The original stays next to it as NAME.original. If iOS does not start any more: start it anyway, the kernel's own USB file
server still works:   usb.py move DIR/NAME.original DIR/NAME  (both folders below)  and   usb.py fastboot"""
import hashlib, importlib.util, struct, subprocess, sys, tempfile
from pathlib import Path
ROOT = Path(__file__).resolve().parent.parent; DIR = '/System/Library/Caches/com.apple.dyld'
DIR2 = '/private/preboot/Cryptexes/OS' + DIR   # the same files again (hard links)
what = sys.argv[1] if len(sys.argv) == 2 else ''
if what not in ('show', 'apply', 'undo'): sys.exit(__doc__)
sys.argv = ['x', 'at']; sp = importlib.util.spec_from_file_location('dsc', ROOT / 'scripts/dsc.py'); dsc = importlib.util.module_from_spec(sp); sp.loader.exec_module(dsc)
# image, function, offset in it, old instruction, new instruction, why
PATCHES = [('ImageIO', '__ZN21CommonASTCWritePlugin16handlePropertiesEP13IIODictionary', 0x100, 0x3900d660, 0x3900d67f,
            'pictures are never stored "sorted for Apple\'s GPU": without a Metal device ImageIO only sets that label and cannot read the file again'),
           ('FileProviderDaemon', '-[FPDVolume isEligibleForFPFS:]', 0xd8, 0x34000480, 0x14000024,
            'Files accepts a writable local volume that is not APFS (this port uses HFS+); without a volume "On My iPhone" does not exist')]

def ssh(cmd, **k): return subprocess.run([ROOT / 'scripts/ios-ssh.sh', cmd], capture_output=True, timeout=120, check=True, **k).stdout
def place(va):
    for p in sorted((ROOT / 'work/dsc').glob('dyld_shared_cache_arm64*')):
        if p.suffix == '.symbols': continue
        with open(p, 'rb') as f:
            h = f.read(0x1000); mo, mc = struct.unpack_from('<II', h, 16)
            for i in range(mc if h[:4] == b'dyld' else 0):
                a, s, o = struct.unpack_from('<QQQ', h, mo + 32 * i)
                if a <= va < a + s: return p, o + va - a
files = {}
for im, fn, off, old, new, why in PATCHES:
    va = next(a for a, n in dsc.table(dsc.pick(im)) if n == fn) + off; p, o = place(va); files.setdefault(p, []).append((o, old, new)); print(f'{im} {fn}+{off:#x} = {va:#x}, {p.name} at {o:#x}\n  {why}')
for p, todo in files.items():
    f = open(p, 'rb'); h = f.read(0x1000); so, sz = struct.unpack_from('<QQ', h, 40); f.seek(so); sig = f.read(sz); size = p.stat().st_size
    assert struct.unpack_from('>I', sig)[0] == 0xfade0cc0
    cds = [struct.unpack_from('>II', sig, 12 + 8 * i) for i in range(struct.unpack_from('>I', sig, 8)[0])]; writes = []
    for o, old, new in todo: f.seek(o); assert struct.unpack('<I', f.read(4))[0] == old, 'not the expected instruction'
    for ty, c in cds:
        if struct.unpack_from('>I', sig, c)[0] != 0xfade0c02: continue
        ho = struct.unpack_from('>I', sig, c + 16)[0]; hs, ht, _, ps = sig[c + 36:c + 40]; P = 1 << ps; algo = {1: 'sha1', 2: 'sha256', 3: 'sha256', 4: 'sha384'}[ht]
        for pg in sorted({o // P for o, _, _ in todo}):
            f.seek(pg * P); b = bytearray(f.read(P)); s = c + ho + pg * hs
            assert hashlib.new(algo, b).digest()[:hs] == sig[s:s + hs], 'checksum of the page does not match before the change'
            for o, _, new in todo:
                if o // P == pg: struct.pack_into('<I', b, o % P, new)
            writes.append((so + s, sig[s:s + hs], hashlib.new(algo, b).digest()[:hs]))
        print(f'  signature: page size {P}, {algo}, slot type {ty}')
    writes += [(o, struct.pack('<I', old), struct.pack('<I', new)) for o, old, new in todo]
    f.seek(0); orig = f.read(); new = bytearray(orig)
    for o, a, b in writes: assert orig[o:o + len(a)] == a; new[o:o + len(a)] = b
    print('  bytes that differ:', sum(x != y for o, a, b in writes for x, y in zip(a, b)), 'of', len(orig)); H = lambda b: hashlib.sha256(b).hexdigest()
    N = f'{DIR}/{p.name}'; on = lambda n: ssh(f'/var/local/bin/toybox sha256sum {n}', text=True).split()[0]; now = on(N)
    print(' ', p.name, 'on the phone:', {H(orig): 'original', H(new): 'changed'}.get(now, 'UNKNOWN CONTENT'))
    if what == 'apply' and now == H(orig):
        with tempfile.NamedTemporaryFile() as t:
            t.write(new); t.flush(); subprocess.run([ROOT / 'scripts/usb.py', 'put', t.name, N + '.new', '755'], check=True, stdout=subprocess.DEVNULL, timeout=100)
        assert on(N + '.new') == H(new), 'the copy on the phone differs'
        M = f'{DIR2}/{p.name}'
        ssh(f'set -e; chown root:admin {N}.new; /var/local/bin/toybox ln {N}.new {M}.new; for x in {N} {M}; do mv $x $x.original; mv $x.new $x; done'); print('  swapped in; takes effect from the next start')
    if what == 'undo' and now == H(new): ssh(f'set -e; for x in {N} {DIR2}/{p.name}; do mv $x $x.changed; mv $x.original $x; rm $x.changed; done'); print('  original is back; takes effect from the next start')
