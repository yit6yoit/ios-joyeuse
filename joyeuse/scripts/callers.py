#!/usr/bin/env python3
"""Who calls an address of iOS's shared library cache?   callers.py IMAGE 0xADDR   (address: dsc.py names IMAGE TEXT)"""
import sys, runpy
from pathlib import Path
image, want = sys.argv[1], int(sys.argv[2], 16)
sys.argv = ['dsc.py', 'at', hex(want)]
g = runpy.run_path(str(Path(__file__).with_name('dsc.py')))
import numpy as np
a = g['pick'](image)
for sg, sc, va, sz in g['sections'](a):
    if sc != '__text': continue
    w = np.frombuffer(g['rd'](va, sz), '<u4').astype(np.int64); pc = va + 4 * np.arange(len(w), dtype=np.int64)
    d = w & 0x3ffffff; d = np.where(d >> 25, d - (1 << 26), d)
    for bl, kind in ((0x94000000, 'bl'), (0x14000000, 'b')):
        for i in np.nonzero(((w & 0xfc000000) == bl) & (pc + 4 * d == want))[0]: print(hex(int(pc[i])), kind, g['name'](int(pc[i])))
