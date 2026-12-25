#!/bin/bash
# Install something into the running iOS over the USB cable (test image started with --usb --rig).
#   ios-install.sh base        stop services that cannot work here, let app extensions run
#   ios-install.sh tools       SSH login (USB cable only, key only) and a command line; from the next start
#   ios-install.sh metal DIR   graphics plug-in: SweetNativeMetal.bundle from a native-metal build
#   ios-install.sh apps        Apple's own installer sets up the 32 apps that come with iOS (needs tools; home screen restarts)
#   ios-install.sh wallpaper   the wallpaper layers as PNG
#   ios-install.sh camera-off  no camera driver: apps are told so at once instead of waiting forever ("camera-on" undoes it)
#   ios-install.sh sound [DIR] speaker, vibration and motion sensors: service, plug-in, this phone's firmware (DIR: new build)
#   ios-install.sh compat DIR  helper library for apps without a graphics device (loaded by the kernel, patch 0118); system folders iOS forgot
#   ios-install.sh bluetooth DIR  Bluetooth ("bluetooth-off" undoes it); from the next start, with an image built with --bt
#   ios-install.sh appgroups FILE  apps from TrollStore keep their shared folders over a restart (FILE: appinst of a hello-app build)
#   ios-install.sh wifi        Wi-Fi program, this phone's firmware, copies of its calibration; from the next start
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/.." && pwd); W=$ROOT/work; U="$ROOT/scripts/usb.py"
PL=/System/Library/xpc/launchd.plist; BT=/System/Library/Audio/Plug-Ins/HAL/BTAudioHALPlugin.driver; umask 077; mkdir -p "$W/phone/ssh" "$W/phone/launchd"

job() {	# job NAME PLIST-JSON : add or replace one launchd job; the original is kept on both sides
	local cur=$W/phone/launchd/current.plist new=$W/phone/launchd/new.plist
	"$U" get $PL "$cur" >/dev/null
	[[ -f $W/phone/launchd/original.plist ]] || { cp "$cur" "$W/phone/launchd/original.plist"; "$U" put "$cur" $PL.original 644; }
	python3 -I - "$cur" "$new" "$1" "$2" <<'PY'
import json, plistlib, sys
cur, new, name, job = sys.argv[1:]
p = plistlib.load(open(cur, 'rb')); n = len(p['LaunchDaemons'])
assert n > 300, n
p['LaunchDaemons'][f'/System/Library/LaunchDaemons/{name}.plist'] = {'Label': name, **json.loads(job)}
plistlib.dump(p, open(new, 'wb'), fmt=plistlib.FMT_BINARY); print('launchd jobs:', n, '->', len(p['LaunchDaemons']))
PY
	"$U" put "$new" $PL 644
}
camera() {	# camera off|on : take the camera services from mediaserverd's launchd job, or give them back
	local cur=$W/phone/launchd/current.plist new=$W/phone/launchd/new.plist
	"$U" get $PL "$cur" >/dev/null
	python3 -I - "$cur" "$new" "$W/phone/launchd/original.plist" "$1" <<'PY'
import plistlib, sys
cur, new, orig, how = sys.argv[1:]
S = ['com.apple.coremedia.' + x for x in ('cameraviewfinder', 'capturesession', 'capturesource', 'flashlight', 'capture.deferred.containermanager.xpc')]
find = lambda p: next(j for j in p['LaunchDaemons'].values() if j.get('Label') == 'com.apple.mediaserverd')['MachServices']
p = plistlib.load(open(cur, 'rb')); o = find(plistlib.load(open(orig, 'rb'))); m = find(p); n = len(m)
assert all(x in o for x in S), 'the original plist lacks a service'
for x in S:
    if how == 'off': m.pop(x, None)
    else: m[x] = o[x]
plistlib.dump(p, open(new, 'wb'), fmt=plistlib.FMT_BINARY); print('mediaserverd services:', n, '->', len(m))
PY
	"$U" put "$new" $PL 644
}
tree() {	# tree LOCAL : every folder and file below LOCAL goes to the same place on the phone
	(cd "$1" && find . -mindepth 1 -type d | sort) | while read -r d; do "$U" mkdir "/${d#./}" </dev/null; done
	(cd "$1" && find . -type f | sort) | while read -r f; do "$U" put "$1/$f" "/${f#./}" </dev/null; done
}

case ${1:-} in
base)
	tree "$W/update/base"
	# With bluetoothd off, its sound plug-in asks launchd for it 3000 times a second (2 cores busy). "bluetooth" undoes it.
	"$U" move $BT $BT.sweet-disabled 2>/dev/null || echo "the Bluetooth sound plug-in is already parked" ;;
bluetooth)
	# the kernel runs the chip (image built with --bt); bluetoothd reaches it through a kernel control
	f=${2:?usage: ios-install.sh bluetooth DIR-with-BlueTool}/BlueTool; [[ -f $f ]] || { echo "no $f" >&2; exit 1; }
	"$U" move /usr/sbin/BlueTool /usr/sbin/BlueTool.orig 2>/dev/null || echo "Apple's BlueTool is already kept as BlueTool.orig"
	"$U" rm /usr/sbin/BlueTool 2>/dev/null || true; "$U" put "$f" /usr/sbin/BlueTool 755
	"$U" move $BT.sweet-disabled $BT 2>/dev/null || echo "the Bluetooth sound plug-in is already in place"
	D=private/var/db/com.apple.xpc.launchd/disabled.plist; cur=$W/phone/launchd/current.plist; new=$W/phone/launchd/new.plist
	"$U" get $PL "$cur" >/dev/null
	python3 -I - "$cur" "$new" "$W/update/base/$D" "$W/phone/launchd/disabled.plist" <<'PY'
import plistlib, sys
cur, new, off, off2 = sys.argv[1:]
p = plistlib.load(open(cur, 'rb')); j = [x for x in p['LaunchDaemons'].values() if x.get('Label') == 'com.apple.bluetoothd']
assert len(j) == 1
e = j[0].setdefault('EnvironmentVariables', {}); e['BT_HCI_TRANSPORT'] = 'H4BC:POSIX:com.apple.uart.bluetooth,3000000'
plistlib.dump(p, open(new, 'wb'), fmt=plistlib.FMT_BINARY)
d = plistlib.load(open(off, 'rb')); d.pop('com.apple.bluetoothd', None); plistlib.dump(d, open(off2, 'wb'), fmt=plistlib.FMT_BINARY)
PY
	"$U" put "$new" $PL 644; "$U" put "$W/phone/launchd/disabled.plist" /$D 644
	# iOS remembers which hardware there is: let it look again
	"$ROOT/scripts/ios-ssh.sh" "find /private/var/containers/Shared/SystemGroup -name com.apple.MobileGestalt.plist -exec rm {} +" ;;
bluetooth-off) "$U" move $BT $BT.sweet-disabled; "$U" put "$W/update/base/private/var/db/com.apple.xpc.launchd/disabled.plist" /private/var/db/com.apple.xpc.launchd/disabled.plist 644 ;;
wallpaper) tree "$W/update/wallpaper" ;;
metal)
	b=${2:?usage: ios-install.sh metal DIR-with-SweetNativeMetal.bundle}/SweetNativeMetal.bundle
	[[ -f $b/SweetNativeMetal && -f $b/libSweetNativeBackend.dylib ]] || { echo "no plug-in in $2" >&2; exit 1; }
	d=/System/Library/Extensions/SweetNativeMetal.bundle
	# running programs keep the old file: remove first, never write into a loaded library
	for f in SweetNativeMetal libSweetNativeBackend.dylib; do "$U" rm $d/$f 2>/dev/null || true; done
	"$U" put "$b" $d
	# FD_MESA_DEBUG empty = Mesa chooses tiles or direct drawing per pass (without the line the kernel sets sysmem). Since the
	# plug-in skips loads and stores nobody needs: Control Centre 37 -> 45 fps, lists the same. Compiled shaders are kept.
	"$U" mkdir /private/var/local; "$U" mkdir /private/var/local/mesa-cache; "$U" chmod /private/var/local/mesa-cache 1777
	printf 'FD_MESA_DEBUG=\nMESA_SHADER_CACHE_DIR=/var/local/mesa-cache\n' >"$W/phone/native-env"
	"$U" put "$W/phone/native-env" /private/var/local/sweet-native-env 644 ;;
apps)
	# datamigrator runs SystemAppMigrator when the sentinel exists. CoreLocationMigrator waits forever for a
	# locationd that hangs without GPS hardware (seen on the sister port), so it is parked under another name.
	S="$ROOT/scripts/ios-ssh.sh"; D=/System/Library/DataClassMigrators
	"$S" "set -e; [ -d /private/var/apps-copy ] # from apps-to-phone.sh
		rm -rf /private/var/staged_system_apps; cp -a /private/var/apps-copy /private/var/staged_system_apps
		ls /private/var/staged_system_apps | wc -l; df -k / | tail -1
		[ ! -d $D/CoreLocationMigrator.migrator ] || mv $D/CoreLocationMigrator.migrator $D/CoreLocationMigrator.migrator.sweet-disabled
		mkdir -p /private/var/datamigrator; chown 501:501 /private/var/datamigrator
		: >/private/var/datamigrator/migrate; chown 501:501 /private/var/datamigrator/migrate
		/var/local/bin/psx -k SpringBoard 15" # SpringBoard starts the migration when it comes up (Apple logo, 2-3 minutes)
	echo "started; done when /private/var/datamigrator/migrate is gone" ;;
tools)
	t=${2:-$W/phone-tools}; K=$W/phone/ssh; B=/private/var/local/bin
	(cd "$t" && sha256sum --quiet --ignore-missing -c SHA256SUMS)
	[[ -f $K/id_ed25519 ]] || ssh-keygen -q -t ed25519 -N '' -C ios-joyeuse -f "$K/id_ed25519"
	for d in /private/var/local $B /private/etc/dropbear /private/var/root/.ssh; do "$U" mkdir $d; done
	"$U" chmod /private/etc/dropbear 700; "$U" chmod /private/var/root/.ssh 700
	for f in "$t"/*; do case ${f##*/} in SHA256SUMS | SOURCES*) ;; *) "$U" rm $B/"${f##*/}" 2>/dev/null || true; "$U" put "$f" $B/"${f##*/}" 755 ;; esac; done
	link() { "$U" rm "$2" 2>/dev/null || true; "$U" link "$1" "$2"; }
	for l in dropbear dropbearkey scp; do link $B/dropbearmulti $B/$l; done
	link $B/dash $B/sh; "$U" link $B/dash /bin/sh 2>/dev/null || true
	# every command this toybox has, as printed by itself (it has no dd, ps, mount or tr)
	[[ ! -f $t/toybox ]] || for a in ascii base64 basename bzcat cat chgrp chmod chown cksum cmp comm count cp cpio crc32 cut date df dirname du \
		echo egrep env expand false fgrep file find fold getconf grep groups head hexedit hostname id install kill killall link ln logger \
		ls md5sum mkdir mkfifo mktemp mv nc nice nl nohup od paste patch printenv printf pwd readelf readlink realpath renice rev rm rmdir \
		sed seq setsid sha1sum sha256sum sha512sum sleep sort split stat strings tac tail tar tee test time timeout touch true truncate \
		uname uniq unlink usleep uuidgen wc which whoami xargs xxd yes zcat; do
		link $B/toybox $B/$a
	done
	"$U" put "$K/id_ed25519.pub" /private/var/root/.ssh/authorized_keys 600
	printf 'export PATH=/var/local/bin:/usr/bin:/bin:/usr/sbin:/sbin\n' >"$K/profile"; "$U" put "$K/profile" /private/var/root/.profile 644
	job org.joyeuse.dropbear '{"ProgramArguments": ["/var/local/bin/dropbear", "-F", "-R", "-p", "192.168.7.2:22"], "RunAtLoad": true,
		"KeepAlive": true, "UserName": "root", "EnvironmentVariables": {"PATH": "/var/local/bin:/usr/bin:/bin:/usr/sbin:/sbin"}}' ;;
camera-off | camera-on) camera "${1#camera-}" ;;
compat)
	f=${2:?usage: ios-install.sh compat DIR-with-joycompat.dylib}/joycompat.dylib; [[ -f $f ]] || { echo "no $f" >&2; exit 1; }
	"$U" rm /usr/lib/joycompat.dylib 2>/dev/null || true; "$U" put "$f" /usr/lib/joycompat.dylib 755
	# without this folder Settings > Screen Time crashes
	d="/private/var/mobile/Library/Application Support/com.apple.remotemanagementd"
	"$ROOT/scripts/ios-ssh.sh" "mkdir -p '$d' && chown 501:501 '$d' && chmod 755 '$d'" ;;
sound)
	# DIR = result of the "sound" build; work/update/sound also holds the phone's own DSP firmware and sensor files
	P=$W/update/sound; B=private/var/local/bin/soundd; D=System/Library/Audio/Plug-Ins/HAL
	if [[ -n ${2:-} ]]; then
		install -m 755 "$2/soundd" "$P/$B"; rm -r "${P:?}/$D/SweetAudio.driver"; cp -r "$2/SweetAudio.driver" "$P/$D/"
		find "$P/$D" -type d -exec chmod 755 {} +; find "$P/$D" -type f -exec chmod 644 {} +; chmod 755 "$P/$D/SweetAudio.driver/SweetAudio"
	fi
	# one archive over SSH keeps the file dates: the sensor service compares them with its registry.
	# The calibration goes over only once; after that the phone's own copy is the newer one.
	"$ROOT/scripts/ios-ssh.sh" "rm -f /$B; ls /private/var/local/sensors-persist/registry >/dev/null 2>&1 && echo have-persist || true" >"$W/phone/launchd/sound.txt"
	x=(); ! grep -q have-persist "$W/phone/launchd/sound.txt" || x=(--exclude=private/var/local/sensors-persist)
	tar -C "$P" --owner=0 --group=0 --format=ustar "${x[@]}" -cf - private/var/local System | "$ROOT/scripts/ios-ssh.sh" "cd / && tar -xf - && \
		if [ -d /Library/Audio/Plug-Ins/HAL.disabled/VirtualAudio.plugin ]; then mv /Library/Audio/Plug-Ins/HAL.disabled/VirtualAudio.plugin /Library/Audio/Plug-Ins/HAL/; fi"
	# the DSP can be started once per start of the phone, so: no KeepAlive
	job org.joyeuse.soundd '{"ProgramArguments": ["/var/local/bin/dash", "-c", "[ -e /dev/sweet-amp ] || [ -e /dev/redwood-motion ] || exit 0; sleep 8; exec /var/local/bin/soundd adsp 0 >/var/local/soundd.log 2>&1"],
		"RunAtLoad": true, "UserName": "root", "ProcessType": "Interactive", "LegacyTimers": true,
		"EnvironmentVariables": {"PATH": "/var/local/bin:/usr/bin:/bin:/usr/sbin:/sbin", "WLAND_SPEAKER_SERVICE": "1", "WLAND_PCM_DELAY_MS": "3000"}}' ;;
appgroups)
	# iOS deletes shared folders no app in its register claims, at every start; TrollStore makes no entry. appinst does: at the start and when
	# an app folder comes or goes (several passes: a big app takes a while to copy)
	f=${2:?usage: ios-install.sh appgroups FILE}; [[ -f $f ]] || { echo "no $f" >&2; exit 1; }
	"$U" rm /var/local/bin/appinst 2>/dev/null || true; "$U" put "$f" /var/local/bin/appinst 755
	job org.joyeuse.appgroups '{"ProgramArguments": ["/var/local/bin/appinst", "groups", "10", "30", "120"], "RunAtLoad": true, "UserName": "root",
		"WatchPaths": ["/private/var/containers/Bundle/Application"], "StandardOutPath": "/private/var/local/appinst.log"}' ;;
wifi)
	tree "$W/update/wifi"; "$U" chmod /private/var/local/fw/rmtfs 700
	job org.joyeuse.wland '{"ProgramArguments": ["/var/local/bin/wland", "auto"], "RunAtLoad": true, "UserName": "root",
		"EnvironmentVariables": {"PATH": "/var/local/bin:/usr/bin:/bin:/usr/sbin:/sbin"}}'
	echo "after the next start, once: scripts/wifi-service.py (without it iOS never asks for an address)" ;;
*) sed -n '2,14s/^# \{0,1\}//p' "$0"; exit 1 ;;
esac
"$U" sync; echo "$1: installed"
