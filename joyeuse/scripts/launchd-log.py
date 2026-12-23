#!/usr/bin/env python3
"""What keeps failing according to launchd.   launchd-log.py launchd.log..."""
import collections, re, sys
c = collections.Counter(); ex = collections.Counter(); first = last = None
for p in sys.argv[1:]:
    prev = None
    for l in open(p, errors='replace'):
        t = l[:19]; first = min(first or t, t) if t[:2] in ('19', '20') else first; last = max(last or t, t) if t[:2] in ('19', '20') else last
        if m := re.search(r'failed lookup: name = (\S+),.*requestor = (\S+?)\[', l): prev = m.groups(); c[prev] += 1
        elif (m := re.search(r'Last log repeated (\d+) times', l)) and prev: c[prev] += int(m[1])
        elif m := re.search(r'\(([^()]*?)(?: \[\d+\])?\) <(?:Notice|Warning|Error)>: (exited due to .*|exited with .*|Service could not .*|crashed.*)', l): ex[(re.sub(r'.*/', '', m[1]), re.sub(r'\d{3,}|\[\d+\]', 'N', m[2])[:90])] += 1
        else: prev = None if 'repeated' not in l else prev
print(first, '...', last)
for (n, r), k in c.most_common(14): print(f'{k:8} lookups  {n}  by {r}')
for (n, r), k in ex.most_common(16): print(f'{k:8} exits    {n}: {r}')
