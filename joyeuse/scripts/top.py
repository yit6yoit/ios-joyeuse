#!/usr/bin/env python3
"""CPU use per process in the running iOS over some seconds (100 = one core).   top.py [SECONDS] [LINES]"""
import re, subprocess, sys
from pathlib import Path
secs = int(sys.argv[1]) if sys.argv[1:] else 6; n = int(sys.argv[2]) if sys.argv[2:] else 12
out = subprocess.run([Path(__file__).parent / 'ios-ssh.sh', f'date +%s.%N; psx; echo =====; sleep {secs}; date +%s.%N; psx'],
                     capture_output=True, text=True, timeout=secs + 40).stdout.split('=====')
def parse(t):
    lines = t.strip().splitlines()
    return float(lines[0]), {(m[1], m[3]): float(m[2]) for l in lines[1:] if (m := re.match(r'\s*(\d+)\s+\d+\s+\d+\s+(-?[\d.]+)\s+(.*)', l))}
(t0, a), (t1, b) = map(parse, out)
use = sorted(((c - a.get(k, 0 if k not in a else c)) / (t1 - t0) * 100, k) for k, c in b.items())[::-1]
print(f'{len(b)} processes, {len(set(b) - set(a))} new, all together {sum(u for u, _ in use):.0f}% of 800%')
for u, (pid, name) in use[:n]:
    if u >= 1: print(f'{u:6.0f}%  {name} [{pid}]')
