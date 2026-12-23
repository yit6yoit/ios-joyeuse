#!/usr/bin/env python3
"""Open every iOS app over USB and note what happens.   audit.py OUTDIR [BUNDLE_ID...]

For each app: start it, wait, screenshot, is its process still alive, CPU use while idle, new crash reports.
Writes OUTDIR/<bundle>.png, OUTDIR/audit.tsv, OUTDIR/sheet.png and the new crash reports. Needs ios-install.sh tools.
"""
import csv, re, subprocess, sys, time
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
CRASH = '/private/var/mobile/Library/Logs/CrashReporter /private/var/root/Library/Logs/CrashReporter /Library/Logs/CrashReporter'
SKIP = {'com.apple.dt.XcodePreviews', 'com.apple.webapp', 'com.apple.sidecar', 'com.apple.siri', 'com.apple.appleseed.FeedbackAssistant',
        # only extensions for Messages, nothing to open
        'com.apple.ActivityMessagesApp', 'com.apple.Animoji.StickersApp', 'com.apple.icloud.apps.messages.business',
        'com.apple.siri.parsec.HashtagImagesApp', 'com.apple.Jellyfish', 'com.apple.smsFilter'}


def ssh(cmd, timeout=40):
    r = subprocess.run([ROOT / 'scripts/ios-ssh.sh', cmd], capture_output=True, text=True, timeout=timeout, errors='replace')
    return r.stdout + r.stderr


def usb(*a):
    return subprocess.run([ROOT / 'scripts/usb.py', *map(str, a)], capture_output=True, text=True, timeout=40)


def cpu():
    return {(int(p), n): float(c) for p, c, n in re.findall(r'^\s*(\d+)\s+\d+\s+\d+\s+(-?[\d.]+)\s+(.*)$', ssh('psx'), re.M)}


def crashes():
    return set(ssh(f'find {CRASH} -name "*.ips" 2>/dev/null').split())


def look(png):
    """(share of the most common colour, distinct colours) of the picture below the status bar"""
    from PIL import Image
    im = Image.open(png).convert('RGB'); w, h = im.size
    im = im.crop((0, h // 14, w, h - h // 30)).resize((108, 220))
    c = im.getcolors(1 << 20); top = max(c)
    return top[0] / (108 * 220), top[1], len(c)


def main():
    out = Path(sys.argv[1]); out.mkdir(parents=True, exist_ok=True)
    apps = {b: n for _, n, b in csv.reader(open(ROOT / 'work/apps.tsv'), delimiter='\t')}
    want = sys.argv[2:] or [b for b in apps if b not in SKIP and 'emoji' not in b.lower() and 'FunCamera' not in b]
    rows = []; seen = crashes(); t00 = time.time()
    for b in want:
        t0 = time.time(); said = ssh(f'openapp {b}').strip().replace('\n', ' '); opened = time.time() - t0
        m = re.search(r'pid[:= ]+(\d+)|:(\d+)[>;\]]', said); pid = int(m[1] or m[2]) if m else None
        time.sleep(5); a = cpu(); ta = time.time(); shot = out / f'{b}.png'; usb('screen', shot); time.sleep(1.5)
        z = cpu(); dt = time.time() - ta
        busy = sorted(((c - a.get(k, c)) / dt * 100, k[1]) for k, c in z.items())[::-1][:3]
        alive = pid is not None and any(k[0] == pid for k in z)
        new = crashes() - seen; seen |= new
        try:
            share, colour, n = look(shot)
        except Exception as e:
            share, colour, n = -1, str(e)[:30], 0
        blank = share > .97
        rows.append([b, apps.get(b, ''), 'alive' if alive else 'GONE', f'{opened:.1f}', 'BLANK' if blank else 'drawn', f'{share:.2f}', colour, n,
                     ' '.join(f'{n_}:{p:.0f}%' for p, n_ in busy if p > 5), ' '.join(Path(c).name for c in new), said[:160]])
        print('\t'.join(map(str, rows[-1][:10])), flush=True)
        for c in new:
            usb('get', c, out / Path(c).name)
        usb('key', 'home'); time.sleep(1)
    with open(out / 'audit.tsv', 'w') as f:
        csv.writer(f, delimiter='\t').writerows([['bundle', 'name', 'process', 'open_s', 'picture', 'share', 'colour', 'colours', 'cpu', 'crashes', 'answer'], *rows])
    pics = [out / f'{r[0]}.png' for r in rows if (out / f'{r[0]}.png').exists()]
    if pics:
        subprocess.run(['magick', 'montage', *sum((['-label', p.stem.replace('com.apple.', ''), str(p)] for p in pics), []),
                        '-resize', '216x480', '-geometry', '+6+6', '-tile', '9x', str(out / 'sheet.png')])
    bad = [r for r in rows if r[2] != 'alive' or r[4] != 'drawn' or r[9]]
    print(f'{len(rows)} apps in {time.time() - t00:.0f} s, {len(rows) - len(bad)} without a finding')


if __name__ == '__main__':
    main()
