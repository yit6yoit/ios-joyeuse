#!/usr/bin/env python3
"""Short form of iOS crash reports.   ips.py FILE.ips..."""
import json, sys
for p in sys.argv[1:]:
    head, _, body = open(p, errors='replace').read().partition('\n')
    try:
        h = json.loads(head); d = json.loads(body)
    except ValueError as e:
        print(f'== {p}: {e}: {body[:200]!r}'); continue
    print(f"== {h.get('name') or h.get('app_name')}  {h.get('timestamp', '')[:19]}  {d.get('procLaunch', '')[11:19]} -> {d.get('captureTime', '')[11:19]}")
    x = d.get('exception') or {}
    print('  ', x.get('type'), x.get('signal'), x.get('subtype', ''), (d.get('termination') or {}).get('indicator', ''), (d.get('termination') or {}).get('reasons', ''))
    for k, v in (d.get('asi') or {}).items():
        print('   asi', k, ' | '.join(v)[:500])
    im = d.get('usedImages', [])
    show = lambda fr, n: '\n'.join(f"      {(im[f['imageIndex']].get('name') or '?') if f['imageIndex'] < len(im) else '?'}  {f.get('symbol', hex(f.get('imageOffset', 0)))}" for f in fr[:n])
    if d.get('lastExceptionBacktrace'):
        print('   exception raised at:'); print(show(d['lastExceptionBacktrace'], 9))
    for t in d.get('threads', []):
        if t.get('triggered'):
            print(f"   thread {t.get('name') or t.get('queue') or ''}"); print(show(t['frames'], 12))
