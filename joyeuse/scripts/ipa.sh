#!/bin/bash
# Apps from .ipa files on the running phone, through the TrollStore that is installed there.
#
#   ipa.sh FILE.ipa...       install or update (data stays)
#   ipa.sh list              what TrollStore and appinst have put on the phone
#   ipa.sh remove BUNDLE_ID  take one off again, with its data
#
# Only unencrypted files work: ones from the makers themselves (GitHub, AltStore's list). Files taken from Apple's App Store are
# encrypted for one Apple ID and are refused.
set -euo pipefail
cd "$(dirname "$0")/.."
A=/private/var/containers/Bundle/Application; TB=/var/local/bin/toybox
die() { echo "STOP: $*" >&2; exit 1; }
phone() { timeout 100 scripts/ios-ssh.sh "$1"; }
helper='H=$(ls -d '$A'/*/TrollStore.app/trollstorehelper 2>/dev/null); [ -x "$H" ] || { echo "TrollStore is not on the phone"; exit 9; }'
why() { case $1 in
	0) echo "done" ;; 9) echo "no TrollStore on the phone" ;; 124) echo "no answer in time" ;;
	166 | 167 | 168) echo "not a usable .ipa file" ;; 170) echo "iOS gave no place for the app" ;;
	171) echo "an app with this ID that TrollStore did not install is already there" ;; 172) echo "no Info.plist" ;;
	173 | 175) echo "TrollStore could not sign it" ;; 174 | 176) echo "its program is missing" ;;
	180) echo "encrypted (taken from the App Store): cannot run here" ;; 181) echo "iOS did not take it into its list of apps" ;;
	182) echo "done, but the app wants Developer Mode" ;; 183) echo "done (TrollStore could not switch on Developer Mode; not needed on this phone)" ;; 184) echo "done, but a part of it is encrypted and will not run" ;; *) echo "TrollStore's error $1" ;; esac; }
(($#)) || { sed -n '2,10s/^# \{0,1\}//p' "$0"; exit 2; }
case $1 in
list)
	phone "for d in $A/*; do for m in _TrollStore _joyeuse_appinst; do [ -e \$d/\$m ] && ls -d \$d/*.app | $TB sed \"s|.*/|\$m  |\"; done; done; true" | sed 's/^_TrollStore /TrollStore/; s/^_joyeuse_appinst /appinst   /' | sort ;;
remove)
	(($# == 2)) && [[ $2 =~ ^[A-Za-z0-9.-]+$ ]] || die "remove needs one bundle ID"
	r=0; phone "$helper; \"\$H\" uninstall $2 >/dev/null 2>&1; exit \$?" || r=$?
	echo "$2: $(why $r)"; exit $r ;;
*)
	bad=0
	for f; do
		[[ -f $f ]] || die "no file $f"
		unzip -l "$f" 2>/dev/null | grep -qE ' Payload/[^/]+\.app/Info\.plist$' || die "$f is not an .ipa file"
		t=/private/var/tmp/ipa-$$.ipa; r=0
		scripts/usb.py put "$f" $t 644 >/dev/null || die "could not copy $f to the phone"
		phone "$helper; \"\$H\" install $t >/private/var/tmp/ipa-$$.log 2>&1; r=\$?; [ ! -x /var/local/bin/appinst ] || /var/local/bin/appinst groups >/dev/null; $TB rm -f $t /private/var/tmp/ipa-$$.log; exit \$r" || r=$?
		echo "$(basename "$f"): $(why $r)"; [[ $r == 0 || $r == 18[234] ]] || bad=1
	done
	exit $bad ;;
esac
