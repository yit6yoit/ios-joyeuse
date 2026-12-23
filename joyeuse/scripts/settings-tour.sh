#!/bin/bash
# settings-tour.sh OUTDIR [PAGE...] : open Settings pages by address and photograph them; sheet.png = all together
cd "$(dirname "$0")/.." || exit 1; O=$1; shift; mkdir -p "$O"
P=("$@"); [ $# -gt 0 ] || P=(AIRPLANE_MODE WIFI Bluetooth MOBILE_DATA_SETTINGS_ID INTERNET_TETHERING NOTIFICATIONS_ID Sounds DO_NOT_DISTURB SCREEN_TIME General General\&path=About
	General\&path=STORAGE_MGMT General\&path=Keyboard General\&path=DATE_AND_TIME General\&path=INTERNATIONAL General\&path=SOFTWARE_UPDATE_LINK General\&path=Reset ControlCenter DISPLAY HOMESCREEN ACCESSIBILITY Wallpaper
	SIRI PASSCODE EMERGENCY_SOS BATTERY_USAGE Privacy Privacy\&path=LOCATION STORE PASSWORDS SAFARI)
t=()
for p in "${P[@]}"; do
	f=$O/$(tr -c 'A-Za-z_\n' - <<<"$p").png
	scripts/ios-ssh.sh "openapp com.apple.Preferences 'prefs:root=$p'" >/dev/null 2>&1; sleep 2.2
	scripts/usb.py screen "$f" >/dev/null; t+=("$f")
done
magick montage -label '%t' "${t[@]}" -resize 25% -geometry +6+6 -tile 8x "$O/sheet.png"
