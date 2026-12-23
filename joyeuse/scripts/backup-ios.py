#!/usr/bin/env python3
"""Full copy of iOS from the phone (in recovery) to this PC: only used parts are read, nothing is written to the phone's storage.

  backup-ios.py                  -> work/phone/ios-backup/ios-DATE.img.zst (private: never share it)
Put back (erases the iOS that is on the phone, phone in recovery):
  zstd -dc FILE | adb -s SERIAL exec-in 'dd of=/dev/block/by-name/userdata bs=1048576'
"""
import hashlib, importlib.util, os, struct, subprocess, sys, tempfile, time
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
spec = importlib.util.spec_from_file_location('fs', ROOT / 'scripts/fs-check.py'); fs = importlib.util.module_from_spec(spec); spec.loader.exec_module(fs)
MB = 1 << 20
os.umask(0o077)
tmp = tempfile.mkstemp(suffix='.img', dir=ROOT / 'work')[1]
try:
    sys.argv = ['fs-check.py', tmp]
    if fs.main() != 0:
        raise SystemExit('the iOS volume is not healthy: no backup')
    fd = os.open(tmp, os.O_RDONLY); vh = os.pread(fd, 512, 1024)
    bs, total, free = struct.unpack('>3I', vh[40:52]); runs = fs.extents(vh[112 + 16:192])
    img = fs.Copy.__new__(fs.Copy); img.fd = fd
    more = fs.overflow(img, fs.extents(vh[192 + 16:272]), bs).get((6, 0), {})
    for first in sorted(more):
        runs += more[first]
    bitmap = b''.join(os.pread(fd, n * bs, s * bs).ljust(n * bs, b'\0') for s, n in runs)[:(total + 7) // 8]; os.close(fd)
    used = sum(b.bit_count() for b in bitmap)
    if abs(used - (total - free)) > 8:
        raise SystemExit(f'the block list does not fit the header: {used} used, header says {total - free}')
finally:
    os.unlink(tmp)
step = MB // bs // 8; chunks = -(-total * bs // MB); todo = []
for c in range(chunks):
    if c in (0, chunks - 1) or any(bitmap[c * step:(c + 1) * step]):
        if todo and sum(todo[-1]) == c: todo[-1][1] += 1
        else: todo.append([c, 1])
size = sum(n for _, n in todo) * MB
print(f'{size / 2**30:.1f} GiB of {total * bs / 2**30:.1f} GiB in {len(todo)} pieces', flush=True)
adb = ['adb', '-s', fs.SERIAL]
with tempfile.NamedTemporaryFile('w') as f:             # the list goes to the recovery's memory disk
    f.write(''.join(f'{s} {n}\n' for s, n in todo)); f.flush()
    subprocess.run(adb + ['push', f.name, '/tmp/runs'], check=True, stdout=subprocess.DEVNULL)
READ = f'while read s n; do dd if={fs.DEV} bs={MB} skip=$s count=$n 2>/dev/null; done < /tmp/runs'
out = ROOT / 'work/phone/ios-backup' / time.strftime('ios-%Y-%m-%d-%H%M.img.zst')
out.parent.mkdir(exist_ok=True); h = hashlib.sha256(); t = time.time(); at = 0; zeros = bytes(MB)
src = subprocess.Popen(adb + ['exec-out', READ], stdout=subprocess.PIPE, bufsize=0)
dst = subprocess.Popen(['zstd', '-q', '-T4', '-1', '-o', str(out)], stdin=subprocess.PIPE)
pipe = os.fdopen(src.stdout.fileno(), 'rb', 4 * MB, closefd=False)
for s, n in todo:
    for _ in range(s - at): dst.stdin.write(zeros)
    for _ in range(n):
        d = pipe.read(MB)
        if len(d) != MB: raise SystemExit('the phone stopped sending: backup incomplete')
        h.update(d); dst.stdin.write(d)
    at = s + n
dst.stdin.close()
if dst.wait() or src.wait(): raise SystemExit('backup failed')
print(f'copied in {time.time() - t:.0f} s: {out} ({out.stat().st_size / 2**30:.1f} GiB)', flush=True)
there = subprocess.run(adb + ['shell', f'({READ}) | sha256sum'], capture_output=True, text=True).stdout.split()[:1]
if there != [h.hexdigest()]: raise SystemExit(f'DIFFERENT from the phone: {there} {h.hexdigest()}')
print('checked: identical with the phone')
