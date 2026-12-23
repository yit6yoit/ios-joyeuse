#!/usr/bin/env python3
"""Sums up a Mesa GPU trace (MESA_GPU_TRACES=print).   gputrace.py FILE [GAP_MS]
   groups passes by size/format/kind: how many, GPU time each and share; and one whole frame in order"""
import re, sys, collections
passes = []; cur = None
for l in open(sys.argv[1], errors='replace'):
    if l.startswith('+----- NS'): cur = {'draws': 0, 'fmt': '', 'size': '?', 'n': 0, 'kind': ''}; passes.append(cur)
    elif cur is None: continue
    elif m := re.match(r'(\d{12,}) .*?: (.*)', l):
        t, msg = int(m[1]), m[2]; cur.setdefault('t0', t); cur['t1'] = t
        if m2 := re.search(r'cleared=(\S+), gmem_reason=(\S+), num_draws=(\d+)', msg): cur['draws'] = int(m2[3]); cur['clr'] = m2[1]
        elif m2 := re.search(r'framebuffer: (\d+x\d+)', msg): cur['size'] = m2[1]
        elif m2 := re.search(r'surface: .*fmt=(\S+)', msg): cur['fmt'] = m2[1]; cur['n'] += 1
        elif 'render_sysmem' in msg: cur['kind'] = 'sysmem'
        elif 'render_gmem' in msg: cur['kind'] = 'gmem'
        elif m2 := re.search(r'start_(blit|compute)', msg): cur['kind'] = m2[1]
        elif m2 := re.search(r'nbins=(\d+), binw=(\d+), binh=(\d+)', msg): cur['bins'] = m2[1]
passes = [p for p in passes if 't0' in p]
for p in passes: p['us'] = (p['t1'] - p['t0']) / 1000
total = sum(p['us'] for p in passes); span = (passes[-1]['t1'] - passes[0]['t0']) / 1e6
print(f'{len(passes)} passes, GPU busy {total/1000:.0f} ms of {span:.0f} ms = {total/10/span:.0f} %')
g = collections.defaultdict(list)
for p in passes: g[(p['size'], p['fmt'], p['n'], p['kind'])].append(p)
for k, v in sorted(g.items(), key=lambda x: -sum(p['us'] for p in x[1]))[:22]:
    s = sum(p['us'] for p in v)
    print(f"{100*s/total:5.1f}%  {len(v):5} x {s/len(v)/1000:6.2f} ms  {k[0]:>10} {k[1]} x{k[2]} {k[3]}  draws {sum(p['draws'] for p in v)/len(v):.0f}")
# frames: a gap in time, or after the pass that is longest-running of full size; cut at gaps
gap = float(sys.argv[2]) * 1e6 if sys.argv[2:] else 1.5e6
frames = [[]]
for a, b in zip(passes, passes[1:] + [None]):
    frames[-1].append(a)
    if b and b['t0'] - a['t1'] > gap: frames.append([])
frames = [f for f in frames if len(f) > 1]; frames.sort(key=lambda f: sum(p['us'] for p in f))
if frames:
    f = frames[len(frames) // 2]; print(f'--- a middle frame: {len(f)} passes, {sum(p["us"] for p in f)/1000:.1f} ms busy, {(f[-1]["t1"]-f[0]["t0"])/1e6:.1f} ms long; {len(frames)} frames')
    for p in f: print(f"   +{(p['t0']-f[0]['t0'])/1e6:6.2f}  {p['us']/1000:6.2f} ms  {p['size']:>10} {p['fmt']} x{p['n']} {p['kind']} draws {p['draws']}")
