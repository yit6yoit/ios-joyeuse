#!/usr/bin/env python3
"""Decode the modem's debug messages recorded by wland (/var/local/diag.bin).

  modem-diag.py DIAG.bin QDB [REGEX]      QDB: qdsp6m.qdb of the same modem firmware
  modem-diag.py DIAG.bin QDB --packets    every QRTR packet (time, direction, addresses, start of the content)

The recording can hold identifiers: keep it, and what this prints, on this computer.
"""
import re, struct, sys, zlib


def records(b):
    o = 0
    while o + 32 <= len(b):
        magic, ms, f, full, sn, sp, dn, dp = struct.unpack_from('<8I', b, o)
        if magic != 0x47414944:
            o += 1; continue
        keep = f >> 16
        yield ms, f & 1, f >> 8 & 0xff, full, (sn, sp), (dn, dp), b[o + 32:o + 32 + keep]
        o += 32 + keep


def texts(qdb):
    b = open(qdb, 'rb').read()
    t = {}
    for l in zlib.decompress(b[64:]).decode('latin1').splitlines():
        p = l.split(':', 5)
        if len(p) == 6 and all(x.isdigit() for x in p[:4]):
            t[int(p[0])] = (int(p[1]), int(p[2]), int(p[3]), p[4], p[5])
    return t


def frames(data, state):
    """data channel: HDLC (0x7e ends a frame, 0x7d escapes, 2 bytes CRC), or 7e 01 len16 payload 7e"""
    buf = state + data
    out = []
    while buf:
        if buf[0] == 0x7e and len(buf) >= 4 and buf[1] == 1:
            n = struct.unpack_from('<H', buf, 2)[0]
            if len(buf) < n + 5: break
            out.append(buf[4:4 + n]); buf = buf[n + 5:]; continue
        e = buf.find(b'\x7e')
        if e < 0: break
        f = re.sub(rb'\x7d(.)', lambda m: bytes([m[1][0] ^ 0x20]), buf[:e], flags=re.S)
        if len(f) > 2: out.append(f[:-2])
        buf = buf[e + 1:]
    return out, buf


def fmt(s, a):
    a = list(a)
    def one(m):
        if m[0] == '%%': return '%'
        if not a: return m[0]
        v = a.pop(0); k = m[0][-1]
        if k in 'di': return str(v - (1 << 32) if v >> 31 else v)
        if k == 'u': return str(v)
        if k in 'xXp': return '%x' % v
        if k == 'c': return chr(v & 0x7f)
        return f'<{v:#x}>'
    s = re.sub(r'%[-+ #0-9.]*(?:ll|l|h|z)?[a-zA-Z%]', one, s)
    return s + (' | ' + ' '.join(f'{v:#x}' for v in a) if a else '')


def message(p, db):
    """0x79 text inside; 0x99 QShrink 4 with a hash; 0x98 = a processor id header before the packet"""
    while p and p[0] == 0x98 and len(p) > 8: p = p[8:]
    if not p: return None
    n = p[2] if len(p) > 2 else 0
    if p[0] == 0x79 and len(p) >= 20:
        ts, line, ssid, mask = struct.unpack_from('<QHHI', p, 4)
        a = struct.unpack_from(f'<{n}I', p, 20) if len(p) >= 20 + 4 * n else ()
        s = p[20 + 4 * n:].split(b'\0')
        return ts, ssid, line, (s[1] if len(s) > 1 else b'').decode('latin1'), fmt(s[0].decode('latin1'), a)
    if p[0] == 0x99 and len(p) >= 18:       # QShrink 4 terse: u8 bytes per arg << 4 | args, u8 lost messages, time at 4, hash at 12, args at 18
        ts, h = struct.unpack_from('<QI', p, 4)
        n, z = p[2] & 15, p[2] >> 4
        a = [int.from_bytes(p[18 + z * i:18 + z * i + z], 'little', signed=True) & 0xffffffff for i in range(n)] if z else []
        t = db.get(h)
        return (ts, t[1], t[2], t[3], fmt(t[4], a)) if t else (ts, 0, 0, '?', f'hash {h} ' + ' '.join(map(hex, a)))
    return None


def main(f, qdb, *a):
    b = open(f, 'rb').read()
    if a and a[0] == '--packets':
        names = {1: 'DATA', 2: 'HELLO', 4: 'NEW_SERVER', 5: 'DEL_SERVER', 6: 'DEL_CLIENT', 7: 'RESUME_TX', 10: 'LOOKUP'}
        for ms, d, t, full, s, dst, c in records(b):
            if 0x60 <= (dst if not d else s)[1] < 0x68 and t == 1: continue
            print(f'{ms:7} {"->" if d else "<-"} {names.get(t, t):10} {s[0]}:{s[1]:x} -> {dst[0]}:{dst[1]:x} {full:5}  {c[:40].hex()}  '
                  + ''.join(chr(x) if 32 <= x < 127 else '.' for x in c[:90]))
        return
    db = texts(qdb); want = re.compile(a[0], re.I) if a else None
    state = b''; kinds = {}; t0 = None
    for ms, d, t, full, s, dst, c in records(b):
        if d or t != 1 or dst[1] != 0x62: continue
        out, state = frames(c, state)
        for p in out:
            kinds[p[0]] = kinds.get(p[0], 0) + 1
            q = p[8:] if p[0] == 0x98 else p
            if len(q) > 3 and q[0] in (0x79, 0x99) and q[3] and (not want): print(f'{ms:7} ---------- {q[3]} messages lost here')
            m = message(p, db)
            if not m: continue
            ts, ssid, line, file, text = m
            ts = (ts >> 16) * 1.25 + (ts & 0xffff) / 40960 * 1.25 if ts else 0
            t0 = t0 or ts
            l = f'{ms:7} {ts - t0:10.1f} [{ssid}] {file}:{line}: {text}'
            if not want or want.search(l): print(l)
    print('packets by kind:', {hex(k): v for k, v in sorted(kinds.items(), key=lambda x: -x[1])}, file=sys.stderr)


if __name__ == '__main__':
    if len(sys.argv) < 3: raise SystemExit(__doc__)
    main(*sys.argv[1:])
