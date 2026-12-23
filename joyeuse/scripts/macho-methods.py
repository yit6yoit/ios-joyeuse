#!/usr/bin/env python3
"""Objective-C methods and selector stubs of one Mach-O file: address and name, sorted.   macho-methods.py FILE"""
import struct, sys
d = open(sys.argv[1], 'rb').read(); base = 0
if d[:4] == b'\xca\xfe\xba\xbe': base = struct.unpack_from('>I', d, 16)[0]; d = d[base:]
u32 = lambda o: struct.unpack_from('<I', d, o)[0]; i32 = lambda o: struct.unpack_from('<i', d, o)[0]; u64 = lambda o: struct.unpack_from('<Q', d, o)[0]
n = u32(16); o = 32; sec = {}; segs = []
for _ in range(n):
    c, s = u32(o), u32(o + 4)
    if c == 0x19:
        va, vs, fo, fs = struct.unpack_from('<4Q', d, o + 24); segs.append((va, vs, fo))
        for k in range(u32(o + 64)):
            q = o + 72 + 80 * k; sec[d[q:q + 16].rstrip(b'\0').decode()] = (u64(q + 32), u64(q + 40), u32(q + 48))
    o += s
off = lambda a: next(f + a - v for v, z, f in segs if v <= a < v + z)
text = next(v for v, z, f in segs if f == 0 and z)
cstr = lambda a: d[off(a):d.index(b'\0', off(a))].decode('utf-8', 'replace')
def ptr(a):     # chained fixup: the target is an offset from the image's start (low 32/36 bits)
    v = u64(off(a)); return text + (v & 0xffffffff)
out = []
if '__objc_methlist' in sec:
    a, z, f = sec['__objc_methlist']; p = f
    while p < f + z:
        fl, cnt = u32(p), u32(p + 4)
        if fl & 0xffff != 12 or cnt > 5000: p += 4; continue
        for k in range(cnt):
            q = p + 8 + 12 * k; va = a + q - f
            try: out.append((va + 8 + i32(q + 8), cstr(ptr(va + i32(q)))))
            except (StopIteration, ValueError): pass
        p = (p + 8 + 12 * cnt + 7) & ~7
if '__objc_stubs' in sec:       # adrp x1; ldr x1,[x1,#]; ...
    a, z, f = sec['__objc_stubs']
    for k in range(0, z, 32):
        w0, w1 = u32(f + k), u32(f + k + 4); pc = a + k
        im = ((w0 >> 5 & 0x7ffff) << 2 | (w0 >> 29 & 3)); im -= (im >> 20) << 21
        try: out.append((pc, 'stub ' + cstr(ptr((pc & ~0xfff) + (im << 12) + ((w1 >> 10 & 0xfff) << 3)))))
        except (StopIteration, ValueError): pass
for a, s in sorted(out): print(hex(a), s)
