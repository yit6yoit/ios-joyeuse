#!/usr/bin/env python3
"""Make .atx pictures readable that ImageIO wrote without a Metal device: it marks them as sorted for Apple's GPU, but the
blocks are in plain order.   atx-fix.py FILE...   (changes the files; prints what it did)"""
import struct, sys
for p in sys.argv[1:]:
    b = bytearray(open(p, 'rb').read()); o = 8
    if b[:8] != b'AAPL\r\n\x1a\n': print(p, 'not an .atx file'); continue
    head = None; done = False
    while o + 8 <= len(b):
        n, t = struct.unpack_from('<I4s', b, o)
        if t == b'HEAD': head = o + 8
        # header word 12 = sorted, words 15 to 18 = marker of the GPU that sorted it (empty: nothing did)
        if t == b'astc' and head and struct.unpack_from('<I', b, head + 48)[0] == 1 and b[head + 60:head + 76] == bytes(16):
            b[o + 4:o + 8] = b'ASTC'; struct.pack_into('<I', b, head + 48, 0); b[head + 60:head + 76] = b'\x55' * 16; done = True
        o += 8 + n
    if done: open(p, 'wb').write(b)
    print(p, 'fixed' if done else 'nothing to do')
