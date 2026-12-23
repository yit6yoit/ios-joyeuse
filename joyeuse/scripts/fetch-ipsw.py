#!/usr/bin/env python3
"""Finish downloading Apple's iPhone X 16.7.16 IPSW over several connections.

  scripts/fetch-ipsw.py [CONNECTIONS]      default 4

Safe to stop and rerun: finished 32 MiB pieces are kept in work/ipsw/pieces and
only deleted once the whole file matches its checksum.
"""
import hashlib, shutil, subprocess, sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

DIR = Path(__file__).resolve().parent.parent / "work/ipsw"
FILE, PIECES = DIR / "iPhoneX_16.7.16_20H392.ipsw", DIR / "pieces"
URL = ("https://updates.cdn-apple.com/2025FallFCS/fullrestores/122-77006/1158E502-D76D-4226-AA06-ED5E30CD1111/"
       "iPhone10,3,iPhone10,6_16.7.16_20H392_Restore.ipsw")
SIZE = 6171035648
SHA256 = "ece1194f7e233e9109c5790a8d23a4564a10a254e15ec5b09978a343265568fb"
STEP = 32 << 20


def fetch(start):
    want = min(STEP, SIZE - start)
    done, tmp = PIECES / str(start), PIECES / f"{start}.tmp"
    if done.exists() and done.stat().st_size == want:
        return
    for _ in range(8):
        r = subprocess.run(["curl", "-sSf", "--connect-timeout", "20", "--speed-limit", "20000", "--speed-time", "30",
                            "--max-filesize", str(want), "-r", f"{start}-{start + want - 1}", "-w", "%{http_code}",
                            "-o", str(tmp), URL], capture_output=True, text=True)
        if r.returncode == 0 and r.stdout == "206" and tmp.stat().st_size == want:
            tmp.rename(done)
            return
    raise RuntimeError(f"piece at {start} failed: {r.stderr.strip()}")


def main():
    PIECES.mkdir(parents=True, exist_ok=True)
    base = PIECES / "base"      # bytes the first, single-connection download saved
    if not base.exists():
        base.write_text(str(FILE.stat().st_size if FILE.exists() else 0))
    starts = range(int(base.read_text()), SIZE, STEP)
    with ThreadPoolExecutor(int(sys.argv[1]) if len(sys.argv) > 1 else 4) as pool:
        list(pool.map(fetch, starts))
    FILE.touch()
    with open(FILE, "r+b") as out:
        for s in starts:
            out.seek(s)
            with open(PIECES / str(s), "rb") as f:
                shutil.copyfileobj(f, out, 1 << 22)
    with open(FILE, "rb") as f:
        if FILE.stat().st_size != SIZE or hashlib.file_digest(f, "sha256").hexdigest() != SHA256:
            sys.exit("checksum mismatch: pieces kept, nothing deleted")
    shutil.rmtree(PIECES)
    print("download complete, checksum OK")


if __name__ == "__main__":
    main()
