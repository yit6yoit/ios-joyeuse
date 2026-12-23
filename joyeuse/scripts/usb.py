#!/usr/bin/env python3
"""Control the phone while it runs iOS, over the USB cable (start image built with --usb and --rig).

  usb.py up [SECONDS]                 wait for the phone's network and set up this PC's side of it
  usb.py screen OUT.png               screenshot of the panel
  usb.py tap X Y [MS]                 X 0-1079, Y 0-2399
  usb.py swipe X1 Y1 X2 Y2 MS
  usb.py key power|volup|voldown|home [MS]
  usb.py put LOCAL REMOTE [MODE]      also a whole folder; files belong to root:wheel
  usb.py get REMOTE LOCAL
  usb.py mkdir PATH | rm PATH | link TARGET PATH | chmod PATH MODE | sync
  usb.py log OUT.txt SECONDS          live kernel log
  usb.py fastboot                     save everything, then restart into fastboot
  usb.py shots DIR                    screenshots stored by a test (phone in recovery, read only)
"""
import os, socket, stat, struct, subprocess, sys, time, zlib
from pathlib import Path

HOST, PORT, W, H = '192.168.7.2', 2223, 1080, 2400
MAC = '02:00:5e:77:ee:01'              # the PC side of the phone's USB network (sweet_usb.c)
KEYS = {'power': 0, 'volup': 1, 'voldown': 2, 'home': 3}


def request(line, data=b'', timeout=60):
    """Sends one command; returns the reply's data."""
    with socket.create_connection((HOST, PORT), timeout=timeout) as s:
        s.sendall(line.encode() + b'\n' + data)
        f = s.makefile('rb')
        head = f.readline().decode().split()
        if not head or head[0] != 'OK':
            raise SystemExit(f'phone refused {line[:80]!r}: {" ".join(head) or "no reply"}')
        if line.split()[0] not in ('GET', 'SCREEN'):
            return b''
        size = int(head[1])
        body = f.read(size)
        if len(body) != size:
            raise SystemExit(f'{line[:80]!r}: only {len(body)} of {size} bytes arrived')
        return body


def png(path, raw, w=W, h=H, row=W * 4):
    rgb = bytearray(w * h * 3)
    for c in range(3):                  # XRGB little endian: B G R X
        plane = raw[2 - c::4] if row == w * 4 else b''.join(raw[y * row + 2 - c:y * row + w * 4:4] for y in range(h))
        rgb[c::3] = plane[:w * h]
    lines = b''.join(b'\0' + rgb[y * w * 3:(y + 1) * w * 3] for y in range(h))
    chunk = lambda t, d: struct.pack('>I', len(d)) + t + d + struct.pack('>I', zlib.crc32(t + d))
    Path(path).write_bytes(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 2, 0, 0, 0)) +
                           chunk(b'IDAT', zlib.compress(lines, 3)) + chunk(b'IEND', b''))


def interface():
    for p in Path('/sys/class/net').iterdir():
        if (p / 'address').read_text().strip() == MAC:
            return p.name


def up(seconds):
    end = time.time() + seconds
    while not (name := interface()):
        if time.time() > end:
            raise SystemExit('the phone\'s USB network did not appear')
        time.sleep(1)
    print(f'{time.strftime("%H:%M:%S")} USB network: {name}', flush=True)
    nm = lambda *a: subprocess.run(['nmcli', *a], capture_output=True, text=True)
    if nm('-g', 'connection.id', 'con', 'show', 'joyeuse-usb').returncode:
        r = nm('con', 'add', 'type', 'ethernet', 'con-name', 'joyeuse-usb', 'ifname', '*', 'mac', MAC,
               'ipv4.method', 'manual', 'ipv4.addresses', '192.168.7.1/24', 'ipv4.never-default', 'yes',
               'ipv6.method', 'disabled')
        if r.returncode:
            raise SystemExit(r.stderr.strip())
    nm('con', 'up', 'joyeuse-usb')
    while time.time() < end:
        try:
            socket.create_connection((HOST, PORT), timeout=2).close()
            print(f'{time.strftime("%H:%M:%S")} the phone answers', flush=True)
            return
        except OSError:
            time.sleep(1)
    raise SystemExit('the USB network is there, but the phone does not answer')


def put(local, remote, mode=None):
    local = Path(local)
    if local.is_dir():
        request(f'MKDIR {remote} 755')
        for p in sorted(local.iterdir()):
            put(p, f'{remote}/{p.name}')
        return
    data = local.read_bytes()
    mode = mode or f'{stat.S_IMODE(local.stat().st_mode):o}'
    # A new file next to the old one, checked, then swapped in: never half written, a program that is running or a
    # library in use keeps its old file, and a longer old file leaves no rest behind (PUT does not shorten it).
    new = f'{remote}.new-from-usb'
    request(f'PUT {new} {mode} {len(data)}', data)
    if request(f'GET {new}') != data:
        raise SystemExit(f'{new}: reads back differently, {remote} is unchanged')
    request(f'MOVE {new} {remote}')
    print(f'{remote}: {len(data)} bytes, mode {mode}, read back the same')


def log(path, seconds):
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    s.bind(('', 5140)); s.settimeout(1)
    end, n, hello = time.time() + seconds, 0, 0
    with open(path, 'ab') as f:
        while time.time() < end:
            if time.time() > hello:             # opens the flow from this side, so the PC's firewall stays as it is
                hello = time.time() + 10
                try:
                    s.sendto(b'\n', (HOST, 5140))
                except OSError:
                    pass
            try:
                data, peer = s.recvfrom(65536)
            except socket.timeout:
                continue
            if peer[0] == HOST:
                f.write(data); f.flush(); n += len(data)
    print(f'{path}: {n} bytes')


def shots(directory):
    serial = (Path(__file__).resolve().parent.parent / 'work/phone/serial').read_text().strip()
    read = lambda block, n: subprocess.run(['adb', '-s', serial, 'exec-out',
        f'dd if=/dev/block/by-name/userdata bs=4096 skip={block} count={n} 2>/dev/null'], capture_output=True).stdout
    Path(directory).mkdir(parents=True, exist_ok=True)
    size = int(subprocess.run(['adb', '-s', serial, 'shell', 'blockdev --getsize64 /dev/block/by-name/userdata'],
                              capture_output=True, text=True).stdout)
    area = size // 4096 - 1025 - 4096 - 64 * 2560       # log ring, gap, 64 slots (sweet_ufs_rig_write)
    found = []
    for slot in range(64):
        first = area + slot * 2560
        head = read(first, 1)
        if head[:8] == b'JRIGSHOT':
            _, run, seq, ms, w, h, row, size = struct.unpack_from('<8I', head, 8)
            found.append((run, seq, ms, w, h, row, size, first))
    newest = max((f[0] for f in found), default=None)
    for run, seq, ms, w, h, row, size, first in sorted(found):
        if run == newest:
            raw = read(first + 1, (size + 4095) // 4096)[:size]
            out = Path(directory) / f'run{run}-{seq:03}-{ms / 1000:06.1f}s.png'
            png(out, raw, w, h, row); print(out)
    print(f'{len(found)} stored, newest test run: {newest}')


def main(a):
    if not a:
        raise SystemExit(__doc__)
    cmd, a = a[0], a[1:]
    if cmd == 'up':
        up(float(a[0]) if a else 60)
    elif cmd == 'screen':
        png(a[0], request('SCREEN')); print(a[0])
    elif cmd == 'tap':
        request(f'TOUCH {a[0]} {a[1]}'); time.sleep((int(a[2]) if a[2:] else 80) / 1000); request(f'LIFT {a[0]} {a[1]}')
    elif cmd == 'swipe':
        request('SWIPE ' + ' '.join(a))
    elif cmd == 'key':
        request(f'KEYDOWN {KEYS[a[0]]}'); time.sleep((int(a[1]) if a[1:] else 100) / 1000); request(f'KEYUP {KEYS[a[0]]}')
    elif cmd == 'put':
        put(*a)
    elif cmd == 'get':
        Path(a[1]).write_bytes(request(f'GET {a[0]}')); print(a[1])
    elif cmd == 'mkdir':
        request(f'MKDIR {a[0]} 755')
    elif cmd in ('rm', 'link', 'chmod', 'move'):
        request(f'{cmd.upper()} {" ".join(a)}')
    elif cmd == 'sync':
        request('SYNC')
    elif cmd == 'log':
        log(a[0], float(a[1]))
    elif cmd == 'fastboot':
        request('SYNC'); request('FASTBOOT')
    elif cmd == 'shots':
        shots(a[0])
    else:
        raise SystemExit(__doc__)


if __name__ == '__main__':
    main(sys.argv[1:])
