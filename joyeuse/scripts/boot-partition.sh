#!/bin/bash
# Let the phone start iOS by itself, without a PC - or put back what was there before.
#
#   boot-partition.sh install IMAGE   writes IMAGE to the phone's "boot" partition (needs a typed confirmation)
#   boot-partition.sh restore         writes the saved original back (work/phone/backup/boot.img)
#
# Only "boot" is written: recovery (OrangeFox), the bootloader and all calibration data stay as they are. If a start ever
# hangs: hold Power + Volume down = fastboot, Power + Volume up = recovery; both work without iOS.
# IMAGE must be built WITHOUT --rig (test images return to fastboot by themselves) and proven with "phone.sh boot" first.
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/.." && pwd); S=$(<"$ROOT/work/phone/serial"); BAK=$ROOT/work/phone/backup
die() { echo "STOP: $*" >&2; exit 1; }
case ${1:-} in
install)
	img=$(realpath "${2:?IMAGE is missing}"); head -c 8 "$img" | grep -q 'ANDROID!' || die "$img is not a start image"
	! grep -aq 'rigsecs=' "$img" || die "this is a test image (--rig): it would restart into fastboot again and again"
	grep -aq 'rd=ufsroot0' "$img" || die "this is not an iOS start image" ;;
restore) img=$BAK/boot.img ;;
*) sed -n '2,9p' "$0" | cut -c3-; exit 2 ;;
esac
(cd "$BAK" && grep -E ' \*?boot\.img$' SHA256SUMS | sha256sum --quiet -c) || die "the saved original boot.img is damaged or missing"
fastboot devices | awk -v s="$S" '$1==s && $2=="fastboot"' | grep -q . || die "the phone is not in fastboot (hold Power + Volume down)"
[[ $(fastboot -s "$S" getvar product 2>&1 | sed -n 's/^product: *//p') == joyeuse ]] || die "this is not the Redmi Note 9 Pro (joyeuse)"
echo "This writes $img"; echo "to the \"boot\" partition of the phone $S."
read -rp "Type  write boot  to go on: " a; [[ $a == "write boot" ]] || die "nothing written"
fastboot -s "$S" flash boot "$img"
echo "Done. Start the phone with:  fastboot -s $S reboot"
