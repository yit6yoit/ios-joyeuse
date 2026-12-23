#!/usr/bin/env python3
"""Change single instructions in a signed arm64 program and correct the checksums of its pages.   macho-patch.py IN OUT OFFSET:OLD:NEW...  (hex, file offsets)"""
import hashlib, struct, sys
src, dst, *ch = sys.argv[1:]; b = bytearray(open(src, 'rb').read()); assert struct.unpack_from('<I', b)[0] == 0xfeedfacf
off = 32; sig = None
for _ in range(struct.unpack_from('<I', b, 16)[0]):
    c, n = struct.unpack_from('<II', b, off)
    if c == 0x1d: sig = struct.unpack_from('<I', b, off + 8)[0]
    off += n
assert struct.unpack_from('>I', b, sig)[0] == 0xfade0cc0; ch = [tuple(int(x, 16) for x in c.split(':')) for c in ch]
def hashes(check):
    for i in range(struct.unpack_from('>I', b, sig + 8)[0]):
        c = sig + struct.unpack_from('>I', b, sig + 16 + 8 * i)[0]
        if struct.unpack_from('>I', b, c)[0] != 0xfade0c02: continue
        ho, limit = struct.unpack_from('>I', b, c + 16)[0], struct.unpack_from('>I', b, c + 32)[0]; hs, ht, _, ps = b[c + 36:c + 40]; P = 1 << ps
        for pg in sorted({o // P for o, _, _ in ch}):
            h = hashlib.new({1: 'sha1', 2: 'sha256', 3: 'sha256', 4: 'sha384'}[ht], b[pg * P:min((pg + 1) * P, limit)]).digest()[:hs]; s = c + ho + pg * hs
            if check: assert b[s:s + hs] == h, 'checksum does not match before the change'
            else: b[s:s + hs] = h
hashes(True)
for o, old, new in ch: assert struct.unpack_from('<I', b, o)[0] == old, f'{o:#x} holds {struct.unpack_from("<I", b, o)[0]:#x}'; struct.pack_into('<I', b, o, new)
hashes(False); open(dst, 'wb').write(b); print(f'{dst}: {len(ch)} instruction(s) changed')
