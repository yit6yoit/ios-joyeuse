#!/usr/bin/env python3
"""Verify Apple's iPhone X 16.7.16 IPSW and unpack the four parts the port needs.

  work/venv/bin/python scripts/prepare-ipsw.py [IPSW] [OUTDIR]

Writes OS.dmg, SystemOS.dmg, AppOS.dmg and d22ap.adt (the device tree).
"""
import hashlib, plistlib, shutil, sys, zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SHA256 = "ece1194f7e233e9109c5790a8d23a4564a10a254e15ec5b09978a343265568fb"
DMGS = {"OS": "OS.dmg", "Cryptex1,SystemOS": "SystemOS.dmg", "Cryptex1,AppOS": "AppOS.dmg"}


def der(b, o):
    tag, n, o = b[o], b[o + 1], o + 2
    if n & 0x80:
        k = n & 0x7F
        n, o = int.from_bytes(b[o:o + k], "big"), o + k
    return tag, o, n


def im4p_payload(b):
    _, o, n = der(b, 0)
    end, items = o + n, []
    while o < end:
        tag, s, l = der(b, o)
        items.append((tag, b[s:s + l]))
        o = s + l
    if items[0][1] != b"IM4P":
        sys.exit("device tree is not an IM4P file")
    data = next(v for t, v in items[3:] if t == 0x04)
    if data[:3] == b"bvx":
        import liblzfse
        data = liblzfse.decompress(data)
    return data


def main(ipsw, out):
    with open(ipsw, "rb") as f:
        if hashlib.file_digest(f, "sha256").hexdigest() != SHA256:
            sys.exit(f"{ipsw}: checksum mismatch (incomplete download?)")
    print("IPSW checksum OK")
    out.mkdir(parents=True, exist_ok=True)
    with zipfile.ZipFile(ipsw) as z:
        ids = plistlib.loads(z.read("BuildManifest.plist"))["BuildIdentities"]
        man = next(i["Manifest"] for i in ids if i["Info"]["DeviceClass"].lower() == "d22ap"
                   and "Erase" in i["Info"].get("Variant", "Erase"))
        (out / "d22ap.adt").write_bytes(im4p_payload(z.read(man["DeviceTree"]["Info"]["Path"])))
        print("d22ap.adt")
        for key, name in DMGS.items():
            src, dst = man[key]["Info"]["Path"], out / name
            if dst.exists() and dst.stat().st_size == z.getinfo(src).file_size:
                continue
            with z.open(src) as i, open(dst, "wb") as o:   # zipfile checks the CRC
                shutil.copyfileobj(i, o, 1 << 22)
            print(name, "<-", src)


if __name__ == "__main__":
    a = sys.argv[1:]
    main(Path(a[0]) if a else ROOT / "work/ipsw/iPhoneX_16.7.16_20H392.ipsw",
         Path(a[1]) if len(a) > 1 else ROOT / "work/ipsw/parts")
