#!/usr/bin/env python3
"""Look into iOS's shared library cache on this PC, with private names.
   dsc.py names IMAGE TEXT            functions whose name contains TEXT (IMAGE '*' = everywhere, slower)
   dsc.py dis IMAGE NAME|0xADDR [N]   disassemble, with called functions, selectors, strings and classes named
   dsc.py at 0xADDR...                which function an address belongs to
   dsc.py xref IMAGE TEXT|0xADDR      code that uses a string (found by its text) or an address"""
import bisect, glob, mmap, re, struct, sys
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
maps.sort(key=lambda m: m[0]); starts = [m[0] for m in maps]
def rd(a, n):
    i = bisect.bisect_right(starts, a) - 1
    if i >= 0:
        m, s, o, b = maps[i]
        if a + n <= m + s: return b[o + a - m:o + a - m + n]
def cstr(a, n=160):
    b = rd(a, n) or rd(a, 8) or b''
    i = b.find(b'\0'); b = b[:i] if i >= 0 else b
    return b.decode(errors='replace') if b and all(9 <= c < 127 for c in b) else None
main = open(D / 'dyld_shared_cache_arm64', 'rb').read(); base = struct.unpack_from('<Q', main, 224)[0]
f = open(D / 'dyld_shared_cache_arm64.symbols', 'rb'); S = mmap.mmap(f.fileno(), 0, prot=mmap.PROT_READ)
lo = struct.unpack_from('<Q', S, 72)[0]; nl, nc, st, ss, en, ec = struct.unpack_from('<6I', S, lo)
off, cnt = struct.unpack_from('<II', main, 0x1c0); images = []
for i in range(cnt):
    a, _, _, p, _ = struct.unpack_from('<QQQII', main, off + 32 * i); images.append((a, main[p:main.index(b'\0', p)].decode()))
images.sort(); ents = {}
for i in range(ec):
    a, x, n = struct.unpack_from('<QII', S, lo + en + 16 * i); ents[a] = (x, n)
cache = {}
def exports(a):
    n = struct.unpack('<I', rd(a + 16, 4))[0]; q = a + 32; seg = {}; t = None
    for _ in range(n):
        c, z = struct.unpack('<II', rd(q, 8))
        if c == 0x19: seg[rd(q + 8, 16).rstrip(b'\0')] = struct.unpack('<QQQ', rd(q + 24, 24))
        if c == 0x80000033: t = struct.unpack('<II', rd(q + 8, 8))
        if c in (0x22, 0x80000022) and t is None: t = struct.unpack('<II', rd(q + 40, 8))
        q += z
    if not t or not t[1]: return []
    va, _, fo = seg[b'__LINKEDIT']; tr = rd(va + t[0] - fo, t[1]); out = []
    def leb(i):
        r = s = 0
        while 1:
            x = tr[i]; i += 1; r |= (x & 127) << s; s += 7
            if x < 128: return r, i
    stk = [(0, b'')]
    while stk:
        i, pre = stk.pop(); z, i = leb(i); e = i + z
        if z:
            fl, i = leb(i)
            if not fl & 8: v, i = leb(i); out.append((a + v, pre.decode()))
        k = tr[e]; e += 1
        for _ in range(k):
            j = tr.index(b'\0', e); lab = tr[e:j]; x, e = leb(j + 1); stk.append((x, pre + lab))
    return out
def table(ia):
    if ia not in cache:
        t = []; e = ents.get(ia - base)
        for k in range(e[0], e[0] + e[1]) if e else ():
            x, ty, _, _, v = struct.unpack_from('<IBBHQ', S, lo + nl + 16 * k)
            if v and not ty & 0xe0: q = lo + st + x; t.append((v, S[q:S.find(b'\0', q)].decode(errors='replace')))
        try: t += exports(ia)
        except Exception: pass
        cache[ia] = sorted(set(t))
    return cache[ia]
def image_of(a):
    i = bisect.bisect_right(images, (a, '~')) - 1
    return images[i] if i >= 0 else (0, '?')
def name(a, exact=False):
    ia, im = image_of(a)
    if not ia: return hex(a)
    t = table(ia); j = bisect.bisect_right(t, (a, '~~~~')) - 1
    if j >= 0 and (t[j][0] == a or (not exact and a - t[j][0] < 0x20000)):
        return t[j][1] + (f'+{a - t[j][0]:#x}' if a != t[j][0] else '')
    return None if exact else f'{im.split("/")[-1]}+{a - ia:#x}'
def ptr(a):
    b = rd(a, 8)
    if not b: return None
    v = struct.unpack('<Q', b)[0]
    return (v & 0x7ffffffff) + (base if v & 0x7ffffffff < base else 0) if v else None
def stub(a, depth=0):
    """a small jump stub: the selector or function it leads to"""
    b = rd(a, 24)
    if not b: return None
    w = struct.unpack('<6I', b)
    if w[0] & 0x9f000000 == 0x90000000:
        pg = ((w[0] >> 29 & 3) | (w[0] >> 5 & 0x7ffff) << 2); pg = pg - (1 << 21) if pg >> 20 else pg; t = (a & ~0xfff) + (pg << 12)
        if w[1] & 0xffc00000 == 0xf9400000: v = ptr(t + (w[1] >> 10 & 0xfff) * 8); s = cstr(v) if v else None; return s and 'sel ' + s
        if w[1] & 0xffc00000 == 0x91000000:
            t += w[1] >> 10 & 0xfff
            if w[2] == 0xd61f0200: return name(t)
            if w[0] & 31 == 1: s = cstr(t); return s and 'sel ' + s
    if w[0] & 0xfc000000 == 0x14000000 and depth < 3:
        d = w[0] & 0x3ffffff; d = d - (1 << 26) if d >> 25 else d; return name(a + 4 * d, True) or stub(a + 4 * d, depth + 1)
def what(t):
    n = name(t, True)
    if n: return n
    s = cstr(t)
    if s and len(s) > 2: return repr(s)
    v = ptr(t)
    if v:
        n = name(v, True)
        if n: return '*' + n
        s = cstr(v)
        if s and len(s) > 2: return '*' + repr(s)
        b = rd(t, 32)
        if b:
            v3 = ptr(t + 16); s = cstr(v3) if v3 else None       # constant CFString: isa, flags, chars, length
            if s and len(s) > 1: return '@' + repr(s)
def sections(a):
    n = struct.unpack('<I', rd(a + 16, 4))[0]; q = a + 32
    for _ in range(n):
        c, z = struct.unpack('<II', rd(q, 8))
        if c == 0x19:
            for k in range(struct.unpack('<I', rd(q + 64, 4))[0]):
                h = rd(q + 72 + 80 * k, 80); yield h[16:32].rstrip(b'\0').decode(), h[:16].rstrip(b'\0').decode(), *struct.unpack_from('<QQ', h, 32)
        q += z
def xref(im, text):
    import numpy as np
    a = pick(im); want = [int(text, 16)] if text.startswith('0x') else []
    if not want:
        for sg, sc, va, sz in sections(a):
            if sg.startswith('__TEXT') and 'text' not in sc and 'stub' not in sc and sz:
                b = rd(va, sz) or b''; i = b.find(text.encode())
                while i >= 0: j = b.rfind(b'\0', 0, i) + 1; want.append(va + j); print(f'{va + j:#x} {sc} {cstr(va + j, 300)!r}'); i = b.find(text.encode(), i + 1)
    for sg, sc, va, sz in sections(a):
        if sc != '__text': continue
        w = np.frombuffer(rd(va, sz), '<u4').astype(np.int64); n = len(w); pc = va + 4 * np.arange(n, dtype=np.int64)
        ad = (w & 0x9f000000) == 0x90000000; imm = ((w >> 29) & 3) | ((w >> 5) & 0x7ffff) << 2; imm = np.where(imm >> 20, imm - (1 << 21), imm); page = (pc & ~0xfff) + (imm << 12); rd_ = w & 31
        for d in range(1, 9):
            v = w[d:]; ok = ad[:-d] & (((v >> 5) & 31) == rd_[:-d]); add = (v & 0xffc00000) == 0x91000000; ldr = (v & 0xffc00000) == 0xf9400000
            for op, scale in ((add, 1), (ldr, 8)):
                t = page[:-d] + ((v >> 10) & 0xfff) * scale
                for k in np.nonzero(ok & op & np.isin(t, want))[0]: print(f'{pc[k + d]:#x} uses {t[k]:#x} in {name(int(pc[k + d]))}')
        adr = (w & 0x9f000000) == 0x10000000; t = pc + imm
        for k in np.nonzero(adr & np.isin(t, want))[0]: print(f'{pc[k]:#x} uses {t[k]:#x} in {name(int(pc[k]))}')
        im26 = w & 0x3ffffff; t = pc + 4 * np.where(im26 >> 25, im26 - (1 << 26), im26)
        for k in np.nonzero(((w & 0x7c000000) == 0x14000000) & np.isin(t, want))[0]: print(f'{pc[k]:#x} calls {t[k]:#x} in {name(int(pc[k]))}')
def pick(im):
    m = [a for a, p in images if p.split('/')[-1] == im] or [a for a, p in images if im in p]
    if not m: sys.exit('no image ' + im)
    return m[0]
def dis(a, n):
    import capstone
    md = capstone.Cs(capstone.CS_ARCH_ARM64, capstone.CS_MODE_ARM); reg = {}; ia = image_of(a)[0]; t = [x for x, _ in table(ia)]
    end = t[bisect.bisect_right(t, a)] if not n and bisect.bisect_right(t, a) < len(t) else a + 4 * (n or 200)
    print(name(a), f'{(end - a) // 4} instructions'); code = rd(a, end - a)
    for k in range(0, len(code), 4):
        i = next(md.disasm(code[k:k + 4], a + k), None)
        if i is None: print(f'{a + k:#x}  .word'); continue
        x = ''; o = i.op_str; m = re.fullmatch(r'(x\d+), #(0x[0-9a-f]+)', o)
        if i.mnemonic in ('bl', 'b') and o.startswith('#'):
            v = int(o[1:], 16)
            if not a <= v < end or i.mnemonic == 'bl': x = name(v, True) or stub(v) or name(v)
        elif i.mnemonic in ('adrp', 'adr') and m: reg[m[1]] = int(m[2], 16); x = what(reg[m[1]]) if i.mnemonic == 'adr' else ''
        elif i.mnemonic == 'add' and (m := re.fullmatch(r'(x\d+), (x\d+), #(0x[0-9a-f]+|\d+)', o)) and m[2] in reg: reg[m[1]] = reg[m[2]] + int(m[3], 0); x = what(reg[m[1]]) or hex(reg[m[1]])
        elif i.mnemonic == 'ldr' and (m := re.fullmatch(r'([xwdqs]\d+), \[(x\d+)(?:, #(0x[0-9a-f]+|\d+))?\]', o)) and m[2] in reg:
            v = reg[m[2]] + int(m[3] or '0', 0); q = ptr(v); reg.pop(m[1], None)
            x = (name(v, True) or '') + ' -> ' + str(q and (name(q, True) or cstr(q) or hex(q)))
            if m[1][0] in 'dqs': x = hex(v) + ' = ' + (rd(v, 8) or b'').hex() + (f' ({struct.unpack("<d", rd(v, 8))[0]:g})' if m[1][0] == 'd' else '')
        elif (m := re.match(r'(x\d+), ', o)): reg.pop(m[1], None)
        print(f'{a + k:#x}  {i.mnemonic} {o}' + (f'   ; {x}' if x else ''))
if __name__ == '__main__':
    v = sys.argv[1:]
    if v[:1] == ['names'] and len(v) > 2:
        for a, p in (images if v[1] == '*' else [(pick(v[1]), v[1])]):
            for x, n in table(a):
                if v[2].lower() in n.lower(): print(f'{x:#x} {n}' + (f'   [{p.split("/")[-1]}]' if v[1] == '*' else ''))
    elif v[:1] == ['xref'] and len(v) > 2: xref(v[1], v[2])
    elif v[:1] == ['at']: [print(x, image_of(int(x, 16))[1].split('/')[-1], name(int(x, 16))) for x in v[1:]]
    elif v[:1] == ['dis'] and len(v) > 2:
        a = int(v[2], 16) if v[2].startswith('0x') else next((x for x, n in table(pick(v[1])) if n == v[2]), None)
        if a is None: sys.exit('no such function')
        dis(a, int(v[3]) if v[3:] else 0)
    else: sys.exit(__doc__)
