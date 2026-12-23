#!/usr/bin/env python3
"""Where a process of the running iOS spends its time: samples its stacks and names the functions.
   where.py NAME [SAMPLES]"""
import importlib.util, re, subprocess, sys, collections, bisect
from pathlib import Path
R = Path(__file__).resolve().parent.parent
spec = importlib.util.spec_from_file_location('d', R / 'refs/DC28088_ios-sweet/tools/dsc-symbolicate.py'); d = importlib.util.module_from_spec(spec); spec.loader.exec_module(d)
name = sys.argv[1]; n = int(sys.argv[2]) if sys.argv[2:] else 12
out = subprocess.run([R / 'scripts/ios-ssh.sh', f'P=$(psx {name} | head -1 | {{ read a b; echo $a; }}); i=0; while [ $i -lt {n} ]; do i=$((i+1)); pstack $P; done'], capture_output=True, text=True, timeout=100).stdout
slide = int(re.search(r'slide (0x[0-9a-f]+)', out)[1], 16)
import struct, mmap
main = open(R / 'work/dsc/dyld_shared_cache_arm64', 'rb').read(); base = struct.unpack_from('<Q', main, 224)[0]
f = open(R / 'work/dsc/dyld_shared_cache_arm64.symbols', 'rb'); s = mmap.mmap(f.fileno(), 0, prot=mmap.PROT_READ)
lo = struct.unpack_from('<Q', s, 72)[0]
nl, nc, st, ss, en, ec = struct.unpack_from('<6I', s, lo)
off, cnt = struct.unpack_from('<II', main, 0x1c0); images = []
for i in range(cnt):
    a, _, _, p, _ = struct.unpack_from('<QQQII', main, off + 32 * i); images.append((a, main[p:main.index(b'\0', p)].decode().split('/')[-1]))
images.sort()
ents = {struct.unpack_from('<QII', s, lo + en + 16 * i)[0]: struct.unpack_from('<QII', s, lo + en + 16 * i)[1:] for i in range(ec)}
cache = {}
def sym(a):
    a -= slide; i = bisect.bisect_right(images, (a, '~')) - 1
    if i < 0 or a < base or a > base + (1 << 33): return hex(a + slide)
    ia, im = images[i]
    if ia not in cache:
        t = []; e = ents.get(ia - base)
        if e:
            for k in range(e[0], e[0] + e[1]):
                x, ty, _, _, v = struct.unpack_from('<IBBHQ', s, lo + nl + 16 * k)
                if v and not ty & 0xe0:
                    q = lo + st + x; t.append((v, s[q:s.find(b'\0', q)].decode(errors='replace')))
        cache[ia] = sorted(t)
    t = cache[ia]; j = bisect.bisect_right(t, (a, '~')) - 1
    return f'{im}`{t[j][1]}' if j >= 0 and a - t[j][0] < 0x20000 else f'{im}+{a - ia:#x}'
c = collections.Counter()
for th in re.findall(r'thread \d+: pc (0x\w+) lr (0x\w+)\n\s+bt ?(.*)', out):
    if int(th[0], 16): c[tuple(sym(int(x, 16)) for x in [th[0], th[1], *th[2].split()])] += 1
idle = ('mach_msg2_trap', '__workq_kernreturn', 'kevent', 'semaphore_wait_trap', '__psynch_cvwait', '__semwait', '__select', 'start_wqthread')
for st_, k in c.most_common(60):
    if '-x' in sys.argv and not any('xpc_pipe_routine' in x or 'xpc_interface' in x for x in st_): continue
    if '-x' not in sys.argv and any(i in st_[0] for i in idle) and '-a' not in sys.argv: continue
    print(f'{k}x'); print('\n'.join('    ' + x[:150] for x in st_[:40]))
