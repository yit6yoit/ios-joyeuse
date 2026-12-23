#!/usr/bin/env python3
"""gpuparts.py FILE : where a Mesa GPU trace's time goes (tile setup, loads, drawing, stores, binning), per pass size."""
import re, sys, collections
tot = collections.defaultdict(lambda: collections.Counter()); n = collections.Counter()
key = None; t0 = None; last = None; st = 'setup'; loads = collections.Counter(); stores = collections.Counter()
for l in open(sys.argv[1], errors='replace'):
    m = re.match(r'(\d{10,})\s+\S+\s+(\w+)(.*)', l)
    if not m: continue
    t, ev, rest = int(m[1]), m[2], m[3]
    if ev == 'start_render_pass':
        w = re.search(r'width=(\d+), height=(\d+)', rest); d = re.search(r'num_draws=(\d+)', rest)
        dr = int(d[1]) if d else 0
        key = ('%sx%s' % (w[1], w[2]) if w else '?', '1-5' if dr < 6 else '6-50' if dr < 51 else '>50'); n[key] += 1; last = t; st = 'setup'; continue
    if key is None: continue
    if last is not None and t >= last: tot[key][st] += t - last
    last = t
    if ev == 'start_tile_loads': loads[(key, rest.strip(': '))] += 1
    if ev == 'start_tile_stores': stores[(key, rest.strip(': '))] += 1
    st = {'start_tile': 'tile setup', 'start_tile_loads': 'loads', 'end_tile_loads': 'draw', 'start_draw_ib': 'draw', 'end_draw_ib': 'stores',
          'start_tile_stores': 'stores', 'end_tile_stores': 'tile setup', 'start_binning_ib': 'binning', 'end_binning_ib': 'setup'}.get(ev, st)
    if ev == 'end_render_pass': key = None
for k in sorted(tot, key=lambda k: -sum(tot[k].values()))[:8]:
    s = sum(tot[k].values()); print('%-12s draws %-5s %5d x %6.2f ms: ' % (k[0], k[1], n[k], s / n[k] / 1e6) + ', '.join('%s %.2f' % (a, b / n[k] / 1e6) for a, b in tot[k].most_common()))
    print('     loads', dict((a[1], b) for a, b in loads.items() if a[0] == k), ' stores', dict((a[1], b) for a, b in stores.items() if a[0] == k))
