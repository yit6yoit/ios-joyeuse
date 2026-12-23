#!/bin/bash
# Kernel log of the running iOS, read over USB from its ring at the end of the partition.   klog.sh OUT.txt
ROOT=$(cd "$(dirname "$0")/.." && pwd); out=${1:?usage: klog.sh OUT.txt}
skip=$((0xdd43fa - 0x28ca28))		# "SWEET LOG: console log to ... (block X)" minus "first block" of userdata
"$ROOT/scripts/ios-ssh.sh" "sleep 3; dd if=/dev/rufsroot0 bs=4096 skip=$skip count=1025 2>/dev/null" >"$out.bin"
python3 -I "$ROOT/port/tools/sweet-log.py" "$out.bin" "$out"; rm -f "$out.bin"
