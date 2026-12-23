#!/usr/bin/env python3
"""Where a process of the running iOS spends its CPU time (needs /var/local/bin/prof).   prof.py NAME|PID [SECS] [-o RAW]
   run as: python3 -I scripts/prof.py ...   prints CPU per thread, the hottest functions (self and including callees) and stacks"""
import bisect, collections, re, struct, subprocess, sys
from pathlib import Path; ROOT = Path(__file__).resolve().parent.parent
src = open(ROOT / 'scripts/dsc.py').read().split("if __name__ == '__main__'")[0]
ns = {'__file__': str(ROOT / 'scripts/dsc.py'), '__name__': 'x'}; exec(compile(src, 'dsc', 'exec'), ns)
who, secs = sys.argv[1], sys.argv[2] if len(sys.argv) > 2 and sys.argv[2][0].isdigit() else '6'
raw = sys.argv[sys.argv.index('-o') + 1] if '-o' in sys.argv else None
if who.startswith('@'):
    out = open(who[1:]).read()
else:
    get = who if who.isdigit() else f"$(psx | /var/local/bin/toybox grep ' {who}$' | /var/local/bin/toybox head -1 | {{ read a b; echo $a; }})"
    out = subprocess.run([str(ROOT / 'scripts/ios-ssh.sh'), f'prof {get} {secs}'], capture_output=True, text=True, timeout=float(secs) + 60).stdout
if raw: open(raw, 'w').write(out)
slide = 0; images = []; threads = {}; stacks = []
for l in out.splitlines():
    w = l.split(None, 3)
    if l.startswith('slide'): slide = int(w[1], 16)
    elif l.startswith('image'): images.append((int(w[1], 16), l.split(None, 2)[2]))
    elif l.startswith('thread'): threads[w[1]] = l.split(None, 2)[2]
    elif l.startswith('stack'): p = l.split(); stacks.append((p[1], int(p[2]), [int(x, 16) for x in p[3:]]))
    elif l.startswith('prof'): print(l)
import glob
syms = {}
for lib, f in (('SweetNativeMetal', 'frontend'), ('libSweetNativeBackend.dylib', 'backend')):    # tables the build of the plug-in keeps
    files = sorted(glob.glob(f'{ROOT}/work/metal/*/native-metal-symbols/{f}.symbols.txt'))
    if files:
        rows = sorted((int(m[1], 16), m[2]) for l in open(files[-1]) if (m := re.match(r'([0-9a-f]{8,16}) [tT] (.+)', l)))
        syms[lib] = ([r[0] for r in rows], [r[1] for r in rows])
images.sort(); keys = [i[0] for i in images]; memo = {}
def name(a):
    if a in memo: return memo[a]
    i = bisect.bisect_right(keys, a) - 1
    if i >= 0 and a - keys[i] < 0x4000000:
        lib, off = images[i][1].split('/')[-1], a - keys[i]; r = f'{lib}+{off:#x}'
        if lib in syms and (k := bisect.bisect_right(syms[lib][0], off) - 1) >= 0: r = '* ' + syms[lib][1][k]
    else: r = re.sub(r'\+0x[0-9a-f]+$', '', str(ns['name'](a - slide)))
    memo[a] = r; return r
for t, d in sorted(threads.items(), key=lambda x: -float(x[1].split('%')[0])): print(f'  {t:>10} {d}')
total = sum(c for _, c, _ in stacks) or 1
self_, incl = collections.Counter(), collections.Counter()
for t, c, pcs in stacks:
    n = [name(p) for p in pcs]; self_[n[0]] += c
    for x in set(n): incl[x] += c
for title, k in (('self', self_), ('with callees', incl)):
    print(f'--- {title}')
    for x, c in k.most_common(45): print(f'{100 * c / total:6.1f}%  {x[:150]}')
if '-t' in sys.argv:    # -t THREAD: hottest functions and call tree of one thread, branches above 1.5 %
    tid = sys.argv[sys.argv.index('-t') + 1]
    s1, s2 = collections.Counter(), collections.Counter(); m = sum(c for t, c, _ in stacks if t == tid)
    for t, c, pcs in stacks:
        if t == tid:
            n = [name(p) for p in pcs]; s1[n[0]] += c
            for x in set(n): s2[x] += c
    for title, k in (('self', s1), ('with callees', s2)):
        print(f'=== {tid} {title}')
        for x, c in k.most_common(70): print(f'{100 * c / m:6.1f}%  {x[:140]}')
    root = {}; tot = 0
    for t, c, pcs in stacks:
        if t != tid: continue
        tot += c; node = root
        for p in reversed(pcs):
            node = node.setdefault(name(p), [0, {}]); node[0] += c; node = node[1]
    print(f'--- tree of {tid} ({tot} samples)')
    def show(node, depth):
        for x, (c, sub) in sorted(node.items(), key=lambda k: -k[1][0]):
            if c * 100 / tot < 1.5: continue
            print(f'{100 * c / tot:5.1f}% ' + '  ' * depth + x[:130]); show(sub, depth + 1)
    show(root, 0)
