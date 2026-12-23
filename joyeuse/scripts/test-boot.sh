#!/bin/bash
# Start a test image with nobody at the phone and collect the result (phone in recovery or fastboot).
#   test-boot.sh IMAGE OUTDIR [SECONDS]     SECONDS: how long to wait for the phone to return to fastboot
# OUTDIR gets live.txt (log over USB), log.txt (log from storage) and the test's screenshots.
set -euo pipefail
{ # bash reads the whole block first: editing this file does not disturb a running test
ROOT=$(cd "$(dirname "$0")/.." && pwd); img=$(realpath "$1"); out=$2; wait=${3:-900}
S=$(<"$ROOT/work/phone/serial"); mkdir -p "$out"
fb() { fastboot devices | awk -v s="$S" '$1==s && $2=="fastboot"' | grep -q .; }
until_() { local t=$((SECONDS + $1)); shift; until "$@"; do ((SECONDS < t)) || return 1; sleep 1; done; }
rec() { [[ $(adb -s "$S" get-state 2>/dev/null) == recovery ]]; }
say() { echo "$(date +%H:%M:%S) $*"; }
clock() { # difference between the phone's clock chip and the real time, for build-boot.sh
	local r; r=$(adb -s "$S" shell cat /sys/class/rtc/rtc0/since_epoch 2>/dev/null | tr -dc 0-9)
	[[ -z $r ]] || { echo $(($(date +%s) - r)) >"$ROOT/work/phone/rtc-offset"; echo "clock offset $(<"$ROOT/work/phone/rtc-offset") s"; }
}
if rec; then
	"$ROOT/scripts/fs-check.py" | tail -4; [[ ${PIPESTATUS[0]} == 0 ]] || { say "storage check failed, not starting iOS"; exit 4; }
	adb -s "$S" reboot bootloader
fi
until_ 60 fb || { say "the phone is not in fastboot"; exit 1; }
"$ROOT/scripts/phone.sh" boot "$img" 2>&1 | tail -3
t0=$SECONDS; say "started $(basename "$img")"
until_ 30 eval '! fb' || { say "the phone did not leave fastboot"; exit 1; }
if until_ "$wait" fb; then say "back in fastboot after $((SECONDS - t0)) s"; else say "NOT back after $wait s"; exit 2; fi
fastboot -s "$S" reboot recovery >/dev/null 2>&1
until_ 90 rec || { say "recovery did not start"; exit 3; }
sleep 4; clock
"$ROOT/scripts/phone.sh" log "$out/log.txt" | tail -1
"$ROOT/scripts/usb.py" shots "$out"
"$ROOT/scripts/fs-check.py" | tail -4 || true
exit 0
}
