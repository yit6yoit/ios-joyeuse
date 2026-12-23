#!/usr/bin/env python3
"""Disassemble a function of the iOS shared cache.   dis.py IMAGE FUNCTION [INSTRUCTIONS]   (dis.py IMAGE '?TEXT' lists names)"""
import struct, sys, mmap, glob, bisect
from pathlib import Path
D = Path(__file__).resolve().parent.parent / 'work/dsc'
maps = []
for p in sorted(D.glob('dyld_shared_cache_arm64*')):
    if p.suffix == '.symbols': continue
    f = open(p, 'rb'); b = mmap.mmap(f.fileno(), 0, prot=mmap.PROT_READ)
    if b[:4] != b'dyld': continue
    mo, mc = struct.unpack_from('<II', b, 16)
    for i in range(mc):
        a, s, o = struct.unpack_from('<QQQ', b, mo + 32 * i); maps.append((a, s, o, b))
def rd(a, n):
    for m, s, o, b in maps:
        if m <= a < m + s: return b[o + a - m:o + a - m + n]
    raise KeyError(hex(a))
main = open(D / 'dyld_shared_cache_arm64', 'rb').read()
off, cnt = struct.unpack_from('<II', main, 0x1c0); img = {}
for i in range(cnt):
    a, _, _, p, _ = struct.unpack_from('<QQQII', main, off + 32 * i); img[main[p:main.index(b'\0', p)].decode()] = a
def exports(a):
    n = struct.unpack('<I', rd(a + 16, 4))[0]; q = a + 32; seg = {}; t = None
    for _ in range(n):
        c, z = struct.unpack('<II', rd(q, 8))
        if c == 0x19:
            nm = rd(q + 8, 16).rstrip(b'\0'); va, vs, fo = struct.unpack('<QQQ', rd(q + 24, 24)); seg[nm] = (va, fo)
        if c in (0x80000033,): t = struct.unpack('<II', rd(q + 8, 8))
        if c in (0x22, 0x80000022) and t is None: t = struct.unpack('<II', rd(q + 40, 8))
        q += z
    va, fo = seg[b'__LINKEDIT']; tr = rd(va + t[0] - fo, t[1]); out = {}
    def leb(i):
        r = s = 0
        while 1:
            x = tr[i]; i += 1; r |= (x & 127) << s; s += 7
            if x < 128: return r, i
    st = [(0, b'')]
    while st:
        i, pre = st.pop(); z, i = leb(i); e = i + z
        if z:
            fl, i = leb(i)
            if not fl & 8: v, i = leb(i); out[pre.decode()] = a + v
        k = tr[e]; e += 1
        for _ in range(k):
            j = tr.index(b'\0', e); lab = tr[e:j]; x, e = leb(j + 1); st.append((x, pre + lab))
    return out
if __name__ == '__main__':
    import capstone
    a = next(v for k, v in img.items() if k.split('/')[-1] == sys.argv[1]); ex = exports(a)
    if sys.argv[2][0] == '?': print('\n'.join(sorted(f'{v:#x} {k}' for k, v in ex.items() if sys.argv[2][1:] in k))); sys.exit()
    s = int(sys.argv[2], 16) if sys.argv[2].startswith('0x') else ex[sys.argv[2]]; rev = {v: k for k, v in ex.items()}
    md = capstone.Cs(capstone.CS_ARCH_ARM64, capstone.CS_MODE_ARM)
    for i in md.disasm(rd(s, 4 * (int(sys.argv[3]) if sys.argv[3:] else 60)), s):
        t = ''
        if i.op_str.startswith('#0x') and int(i.op_str[1:], 16) in rev: t = '  ; ' + rev[int(i.op_str[1:], 16)]
        print(f'{i.address:#x}  {i.mnemonic} {i.op_str}{t}')
