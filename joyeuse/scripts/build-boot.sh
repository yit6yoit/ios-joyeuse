#!/bin/bash
# Build an iOS start image: kernel + LineageOS 22.2's hardware description + boot settings.
#
#   build-boot.sh [CORES] [KERNEL] [OPTIONS]        CORES: 8 = normal, 1 = safe fallback
#
#   --gpu           graphics on the Adreno 618, with the phone's own GPU firmware (kernel with patch 0100;
#                   iOS also needs SweetNativeMetal.bundle in /System/Library/Extensions)
#   --wifi          Wi-Fi (iOS also needs "ios-install.sh wifi")
#   --sound         speaker, vibration and motion sensors (kernel with patches 0114-0116; iOS also needs
#                   "ios-install.sh sound")
#   --bt            Bluetooth, with the chip firmware from the phone (iOS also needs "ios-install.sh bluetooth")
#   --rig SECONDS   unattended test: restart into fastboot after SECONDS (kernel with patch 0102)
#   --script FILE   touches, keys and screenshots for --rig (format: port/tools/mkadt.py, rig_node)
#   --id N          number written into the test's screenshots
#   --heat          log the temperatures inside the chip every 30 s
#   --usb           network, file server and remote control over the USB cable (scripts/usb.py)
#   --args "A=1"    more boot settings, last
#   --name NAME     result: work/out/NAME.img
#
# Without KERNEL: the proven 0098 kernel, with its FocalTech touch driver off (it would drive the
# Novatek chip's pins). KERNEL = one with the Novatek driver: also embeds that chip's firmware.
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/.." && pwd); PORT=$ROOT/port; FW=$ROOT/work/phone/firmware
die() { echo "STOP: $*" >&2; exit 1; }
pos=(); gpu=0; heat=0; rig=; script=; id=0; usb=0; wifi=0; sound=0; bt=0; extra=; name=
while (($#)); do
	case $1 in
	--gpu) gpu=1 ;; --usb) usb=1 ;; --heat) heat=1 ;; --wifi) wifi=1 ;; --sound) sound=1 ;; --bt) bt=1 ;;
	--rig | --script | --id | --args | --name) (($# > 1)) || die "$1 needs a value"
		case $1 in --rig) rig=$2 ;; --script) script=$(realpath "$2") ;; --id) id=$2 ;; --args) extra=$2 ;; --name) name=$2 ;; esac; shift ;;
	-*) die "unknown option $1" ;;
	*) pos+=("$1") ;;
	esac
	shift
done
cores=${pos[0]:-8}; K=${pos[1]:+$(realpath "${pos[1]}")}; T=(); auto=ios-boot-${cores}core
has() { grep -aq -- "$1" "$K" || die "this kernel lacks: $2"; }
if [[ -n $K ]]; then
	F=$FW/novatek_ts_tianma_fw.bin
	echo "5a4bd894b83a18a56351bf9f44e059f1a70ba59109854ac1c09240a5dfb6dd14  $F" | sha256sum --quiet -c
	has 'MIATOLL TOUCH: NT36675 ready' "the Novatek touch driver (patch skipped?)"
	T=(--novatek-fw "$F"); auto+=-touch
else
	K=$PORT/xnu/out/kernel.development.sweet
	echo "078c2198788793ed34a776e5a3e699e0e141b2b1486edd0c4039728e042bbbcb  $K" | sha256sum --quiet -c
fi
args="debug=0xc serial=3 cpus=$cores keepsyms=1"
rest="-noprogress rd=ufsroot0 unentitled_ios_sim_launch=1 ignition_level=1 wdt_test=no_user_checkin ufsrw=1 rootrw=1 launchd_unsecure_cache=1 wdt=-1 sweettouch=0 ufslogsecs=2 sweetfb_noconsole=1"
if grep -aq 'SWEET ADRENO: CP firmware properties' "$K"; then
	# the 0100 series: restart into fastboot after a panic, real backlight and battery level, 60 Hz
	# serial=1: serial=3 starts a keyboard poller on the missing serial port that can fill a whole core
	args="${args/debug=0xc serial=3/debug=0x10000c serial=1} $rest sweetpanicboot=1 sweetfb_hz=60 sweetbl=1 sweetbattery=1"
	T+=(--mem 0xfcc00000)
else
	args+=" -enable_kprintf_spam $rest sweetfb_hz=30 panichalt=1"
fi
# sweetpresentwait=1: a frame goes to the panel only when the GPU has finished it (black specks and triangles without)
if ((gpu)); then
	has 'SWEET ADRENO: CP firmware properties' "the graphics driver (patch 0100)"
	T+=(--adreno-fw "$FW/gpu"); args+=" sweetgpu=9 sweetmtl=2 sweetnative=1 sweetpresentwait=1"; auto+=-gpu
fi
if ((wifi)); then
	has 'SWEET SMMU: WLAN' "the Wi-Fi parts (patch 0100)"
	T+=(--wlan); args+=" sweetpmem=1 sweetsmmuwlan=1"; auto+=-wifi
fi
if ((sound)); then
	has 'JOY I2C: %s gcc vote' "the vibration and speaker drivers (patch 0114)"
	T+=(--haptics); args+=" sweethaptic=3 sweetamp=2 sweetmotion=0xff"; ((wifi)) || args+=" sweetpmem=1"; auto+=-sound
fi
if ((bt)); then
	has 'SWEET BT: transport up' "the Bluetooth driver (patch 0100)"
	T+=(--bt-fw "$FW/bt"); args+=" sweetbt=1 sweetwlandelay=5"; auto+=-bt
fi
# temperatures of the chip in the kernel log, every 30 s (the driver only reads)
if ((heat)); then args+=" sweettsens=30"; fi
# slower clocks while the chip is hot (patch 0125): iOS itself finds no temperature sensors
if ((heat)) || grep -aq 'SWEET HEAT: level' "$K"; then T+=(--tsens); fi
# whole pictures go to the panel without a copy (patch 0112)
! grep -aq 'sweetfb_flip' "$K" || ((!gpu)) || args+=" sweetfb_flip=1"
# the signature service that installd asks before it installs an app
! grep -aq 'SWEET AMFI: AppleMobileFileIntegrity published' "$K" || args+=" sweetamfi=1"
# real time at the start: the clock chip counts from an arbitrary point, test-boot.sh measures the offset in recovery
! { grep -aq 'SWEET RTC: calendar set' "$K" && [[ -s $ROOT/work/phone/rtc-offset ]]; } || args+=" sweetrtc=$(<"$ROOT/work/phone/rtc-offset")"
if ((usb)); then args+=" sweetusb=2"; ! grep -aq 'SWEET FILES: listening' "$K" || args+=" sweetfiles=1"; fi
if [[ -n $rig ]]; then
	has 'JOYEUSE RIG: run' "the self-test rig (patch 0102)"
	args+=" rigsecs=$rig rigid=$id"; auto+=-test
	[[ -z $script ]] || T+=(--rig-script "$script")
fi
args+="${extra:+ $extra}"
((${#args} < 608)) || die "the boot settings are ${#args} characters; the kernel reads 607"
name=${name:-$auto}
B=$ROOT/work/stock/boot.img
echo "ddd4260b4b61766f8fd4654c3f2efaf9a405652bf50d9c9dd5ed2029acd5a63d  $B" | sha256sum --quiet -c
mkdir -p "$PORT/shim/out" "$PORT/research/ipsw-x" "$ROOT/work/out"
cp "$ROOT/work/ipsw/parts/d22ap.adt" "$PORT/research/ipsw-x/d22ap.adt"
cd "$PORT"
python3 tools/unpack_bootv2.py "$B" dtb/miatoll_unpacked >/dev/null
python3 tools/mkadt.py shim/out/miatoll.adt --device miatoll --highmem "${T[@]}"
python3 tools/mkpayload.py "$K" shim/out/miatoll.adt shim/out/payload.bin --cmdline "$args"
DEVICE=miatoll shim/build.sh ../shim/out/payload.bin
cp shim/out/shim-boot.img "$ROOT/work/out/$name.img"
echo "settings: $args"
echo "ready: $ROOT/work/out/$name.img"
