#!/bin/bash
# Every phone operation goes through here. It only ever talks to the one phone
# you enrolled, by serial number, so another phone on USB is never touched.
#
#   phone.sh enroll SERIAL       check a phone (Android, recovery or fastboot) and remember it
#   phone.sh recovery IMG        boot a recovery from RAM (phone in fastboot)
#   phone.sh backup              save calibration + boot partitions (phone in recovery)
#   phone.sh restore-dtbo        put back the dtbo that postmarketOS erases (fastboot)
#   phone.sh flash-root SIMG     ERASES USERDATA: write iOS to userdata (fastboot)
#   phone.sh boot IMG            boot iOS from RAM, nothing written (fastboot)
#   phone.sh log OUT.txt         read the last kernel log (phone in recovery)
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/.." && pwd)
STATE=${IOS_STATE:-$ROOT/work/phone}
PARTS="persist modemst1 modemst2 fsg fsc modem boot dtbo vbmeta recovery"
die() { echo "STOP: $*" >&2; exit 1; }

load() {
	[[ -s $STATE/serial ]] || die "no phone enrolled yet: run  phone.sh enroll SERIAL"
	S=$(<"$STATE/serial"); export ANDROID_SERIAL=$S
}
in_fastboot() {
	local m; m=$(fastboot devices | awk -v s="$S" '$1==s{print $2}')
	[[ $m != fastbootd ]] || die "the phone is in recovery's fastbootd, which cannot start iOS: run  fastboot -s $S reboot bootloader"
	[[ -n $m ]] || die "the enrolled phone is not in fastboot mode (hold Power + Volume Down)"
}
in_recovery() {
	[[ $(adb -s "$S" get-state 2>/dev/null || true) == recovery ]] ||
		die "the enrolled phone is not in recovery"
	[[ $(adb -s "$S" shell id -u | tr -d '\r') == 0 ]] || die "recovery has no root adb"
}
prop() { adb -s "$1" shell getprop "$2" | tr -d '\r'; }

case ${1:-} in
enroll)
	s=${2:?usage: phone.sh enroll SERIAL   (see: adb devices -l, fastboot devices)}
	remember() { mkdir -p "$STATE"; chmod 700 "$STATE"; printf '%s\n' "$s" >"$STATE/serial"; echo "enrolled: $1"; }
	if fastboot devices | awk '{print $1}' | grep -Fxq -- "$s"; then
		# This bootloader sometimes never answers, hence the timeout.
		name=$(timeout 10 fastboot -s "$s" getvar product 2>&1 | awk '$1=="product:"{print $2; exit}') || true
		[[ $name == joyeuse ]] || die "fastboot says product '${name:-no answer}', need 'joyeuse'. If there was no answer, re-enter fastboot (Power + Volume Down) or enroll from recovery."
		remember "$name (fastboot; run enroll again in recovery to check the touch panel)"
		exit
	fi
	mode=$(adb -s "$s" get-state 2>/dev/null || true)
	[[ $mode == device || $mode == recovery ]] || die "$s is not connected"
	name=$(prop "$s" ro.product.device); model=$(prop "$s" ro.product.model)
	# Unified builds and recoveries just say 'miatoll': the bootloader's own properties name the variant.
	if [[ $name == miatoll ]]; then
		for k in ro.boot.hwname ro.boot.hwdevice ro.boot.product.hardware.sku ro.boot.hardware.sku; do
			v=$(prop "$s" $k) || v=; case $v in joyeuse | curtana | excalibur | gram) name=$v; break ;; esac
		done
	fi
	case $name in
	joyeuse) ;;
	miatoll) die "this only says 'miatoll', which covers five models. Enroll from fastboot instead, which gives the exact one." ;;
	curtana | excalibur | gram)
		[[ ${ALLOW_VARIANT:-0} == 1 ]] ||
			die "$model is '$name': same family, but the baseline is only proven on 'joyeuse'. ALLOW_VARIANT=1 overrides." ;;
	*) die "$model is '$name', not a Redmi Note 9 Pro (joyeuse)." ;;
	esac
	# The kernel lives in the RAM bank above 4 GiB, which 4 GB phones lack.
	kb=$(adb -s "$s" shell cat /proc/meminfo | awk '/MemTotal/{print $2}')
	((${kb:-0} > 4800000)) || die "needs the 6 GB RAM model (found ${kb:-?} kB)"
	# A custom recovery only starts on an unlocked phone, and may fake this property.
	[[ $mode == recovery || $(prop "$s" ro.boot.flash.locked) == 0 ]] || die "bootloader is locked: unlock it with Xiaomi's tool first"
	touch=$(adb -s "$s" shell getevent -lp 2>/dev/null | grep -iE 'name:.*(fts|focal|nvt|novatek)' || true)
	case ${touch,,} in
	*fts* | *focal*) echo "touch: FocalTech (supported by the baseline)" ;;
	*nvt* | *novatek*) echo "touch: Novatek. Needs the kernel built from port/ branch 'novatek'; with the 0098 kernel iOS shows but ignores touch." ;;
	*) echo "WARNING: could not identify the touch controller." ;;
	esac
	remember "$model ($name)"
	;;
recovery | boot)
	img=${2:?usage: phone.sh $1 IMG}; load
	[[ $(head -c 8 "$img") == 'ANDROID!' ]] || die "$img is not an Android boot image"
	in_fastboot
	fastboot -s "$S" boot "$img" && exit
	# After a cold start this bootloader sometimes refuses the image and shows "The system has been destroyed". Nothing
	# is broken: restarted from here, it takes the same image.
	echo "Refused. Restarting the bootloader and trying once more."
	for ((i = 0; i < 60; i++)); do timeout 3 fastboot devices | grep -Fq -- "$S" && break; sleep 1; done
	timeout 10 fastboot -s "$S" reboot bootloader || die "no answer: hold Power + Volume Down until the fastboot screen appears, then run this again"
	sleep 4
	for ((i = 0; i < 60; i++)); do timeout 3 fastboot devices | grep -Fq -- "$S" && break; sleep 1; done
	fastboot -s "$S" boot "$img"
	;;
backup)
	load; in_recovery
	d=$STATE/backup; [[ ! -e $d ]] || die "$d already exists; not overwriting it"
	t=$d.partial; rm -rf -- "$t"; mkdir -p "$t"
	for p in $PARTS; do
		n=/dev/block/by-name/$p
		want=$(adb -s "$S" shell "blockdev --getsize64 $n" </dev/null | tr -d '\r')
		[[ $want =~ ^[0-9]+$ ]] || die "partition $p not found"
		adb -s "$S" exec-out "dd if=$n bs=1M 2>/dev/null" </dev/null >"$t/$p.img"
		[[ $(stat -c %s "$t/$p.img") == "$want" ]] || die "$p: incomplete read"
		a=$(adb -s "$S" shell "sha256sum $n" </dev/null | awk '{print $1}')
		[[ $a == "$(sha256sum "$t/$p.img" | awk '{print $1}')" ]] || die "$p: checksum differs from the phone"
		echo "saved $p ($want bytes)"
	done
	(cd "$t" && sha256sum -- *.img >SHA256SUMS); chmod -R go-rwx "$t"; mv "$t" "$d"
	[[ $(od -An -tx1 -N4 "$d/dtbo.img" | tr -d ' ') == d7b7ab1e ]] || echo "dtbo is blank (postmarketOS erases it): run  phone.sh restore-dtbo"
	echo "backup complete: $d  -- copy it somewhere else too; it cannot be recreated"
	;;
restore-dtbo)
	load; f=$ROOT/work/stock/dtbo.img
	echo "274078a3878b3def1d20b3ad8c350e6182f5478ae25e7885f554b571b29ca04e  $f" | sha256sum --quiet -c || die "bad $f"
	in_fastboot
	fastboot -s "$S" flash dtbo "$f"
	;;
flash-root)
	img=${2:?usage: phone.sh flash-root SIMG}; load
	[[ $(od -An -tx4 -N4 "$img" | tr -d ' ') == ed26ff3a ]] || die "$img is not a sparse image"
	(cd "$STATE/backup" 2>/dev/null && sha256sum --quiet -c SHA256SUMS) || die "no valid backup: run  phone.sh backup  first"
	in_fastboot
	echo "This ERASES everything in userdata (apps, photos, files, postmarketOS) on the enrolled Redmi Note 9 Pro."
	read -r -p "Type ERASE PHONE to continue: " a
	[[ $a == "ERASE PHONE" ]] || die "cancelled, nothing written"
	fastboot -s "$S" -S 512M flash userdata "$img"
	echo "Done. If fastboot stops responding, hold Power + Volume Down to re-enter it."
	;;
log)
	out=${2:?usage: phone.sh log OUT.txt}; load; in_recovery
	"$ROOT/port/tools/sweet-log-pull.sh" "$out"
	;;
*) sed -n '2,12p' "$0"; exit 2 ;;
esac
