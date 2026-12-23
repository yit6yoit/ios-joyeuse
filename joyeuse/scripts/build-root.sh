#!/bin/bash
# Build the flashable iOS system image. Uses sudo for mounting; needs ~30 GB free.
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/.." && pwd); P=$ROOT/work/ipsw/parts; OUT=$ROOT/work/out; mkdir -p "$OUT"
img=$OUT/ios16-root.img
for t in apfs-fuse mkfs.hfsplus rsync img2simg; do command -v $t >/dev/null || { echo "missing $t: run scripts/host-setup.sh" >&2; exit 1; }; done
(($(df --output=avail -B1G "$OUT" | tail -1) >= 30)) || { echo "need 30 GB free" >&2; exit 1; }
"$ROOT/port/tools/mkiosroot.sh" "$P/OS.dmg" "$P/SystemOS.dmg" "$P/AppOS.dmg" "$img" 16G
m=$(mktemp -d); trap 'mountpoint -q "$m" && sudo umount "$m"; rmdir "$m"' EXIT
sudo mount -t hfsplus -o loop,force "$img" "$m"
sudo python3 "$ROOT/port/tools/sweet-root-tweaks.py" "$m"
sudo umount "$m"
fsck.hfsplus -f -n "$img"
img2simg "$img" "$OUT/ios16-root.simg"
echo "ready: $OUT/ios16-root.simg"
