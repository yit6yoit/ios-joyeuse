# iOS 16.7.16 on the Redmi Note 9 Pro

Runs Apple's real iPhone X system files (iOS 16.7.16, build 20H392, the newest iOS for the iPhone X)
directly on the phone. No Android underneath, no emulator: Apple's open-source XNU kernel is patched for
the Snapdragon 720G and boots from the normal Xiaomi bootloader.

It is built on the community ports [olaffx/ios-miatoll](https://github.com/olaffx/ios-miatoll) and
xolizervlad-ctrl/ios16-joyeuse; our own changes (kernel patches 0101 and up, services, tools) are in `port/`,
branch `gpu`, and are built on GitHub (yit6yoit/ios-joyeuse).

## What works (25 December 2026)

| Works | Not yet |
| --- | --- |
| Graphics on the phone's GPU, pictures a second: home pages 57, Notification Centre 48, Control Centre 46, Today view 48, Settings 54 | Calls, SMS, mobile data (the modem starts, iOS has no phone service) |
| Touch, gestures, buttons, screenshots, rotation, haptics, brightness, auto-lock | Camera, flashlight, Face ID, fingerprint, GPS, NFC |
| Wi-Fi with internet: joins by itself, about 90 Mbit/s down and 49 up (802.11n, 2.4 GHz); Bluetooth finds devices | Astronomy and Pride wallpapers stay black, small wallpaper previews grey |
| Speaker, sound engine, motion sensors | Headphones, microphone: untested |
| Battery level (from the measured cell voltage; 1.3 points off on average over recorded runs), screen really dark when off, clock, all 8 cores, 45 GB storage, slower clocks when the chip gets hot (90 °C) and while nothing happens (chip 45 °C on the idle home screen) | Starting without a PC (prepared: `scripts/boot-partition.sh`) |
| About 40 Apple apps, widgets, wallpapers, Files (also creating, moving and deleting); unencrypted apps from outside the App Store, through TrollStore | App Store: opens, but shows "Cannot Connect" (needs an iPhone's FairPlay and activation, see `docs/PLAN.md`); Apple ID: the sign-in page opens, signing in is untested |
| Video, H.264 and HEVC at full speed; Safari with fast JavaScript, video and WebGL 1 and 2, scrolling at 48-59 fps | Siri: blank |
| 3D: shaders compiled while a program runs, SceneKit, SpriteKit, Core Image; Maps (about 23 pictures a second while dragged) | Programs that need more than some 200 MB of graphics memory |

Apple's security is mostly off, so keep nothing personal on it, and it is not a phone to rely on for emergency calls.
Apple's own update services are switched off on purpose: an update would destroy the installation.

## Phone requirements

`joyeuse` (global Redmi Note 9 Pro), 6 GB RAM, **unlocked bootloader**, Tianma panel with Novatek touch (this phone).

## Steps

```sh
# PC only, no phone needed
scripts/host-setup.sh                                  # build tools (sudo)
python3 scripts/fetch-ipsw.py                          # Apple's firmware
work/venv/bin/python scripts/prepare-ipsw.py           # verify + unpack it
scripts/build-root.sh                                  # iOS system image (sudo)
scripts/build-boot.sh                                  # iOS boot image

# Phone in fastboot (Power + Volume Down)
fastboot devices                                       # find its serial
scripts/phone.sh enroll SERIAL
scripts/phone.sh restore-dtbo                          # postmarketOS erases this partition

# Phone in OrangeFox (Power + Volume Up)
scripts/phone.sh enroll SERIAL                         # again: now checks RAM and touch panel
scripts/phone.sh backup                                # then copy work/phone/backup somewhere safe

# Back in fastboot. This erases postmarketOS and everything else in userdata
scripts/phone.sh flash-root work/out/ios16-root.simg
scripts/phone.sh boot work/out/ios-boot-8core.img      # run this for every iOS start

# GPU, Wi-Fi, sound and so on: kernel from port/ branch "gpu", then the files iOS needs, with iOS running on USB
scripts/build-boot.sh 8 KERNEL --gpu --wifi --sound --bt --usb --name ios
scripts/phone.sh boot work/out/ios.img
scripts/ios-install.sh                                 # lists its parts: base, metal, wifi, sound, bluetooth ...
scripts/wifi-service.py                                # once, after "wifi" and a restart: iOS gets its Wi-Fi network service
python3 -I scripts/dsc-patch.py apply                  # two one-instruction fixes in Apple's library cache

# Every start after that (phone in fastboot: Power + Volume Down)
scripts/phone.sh boot work/out/ios.img

# Full copy of iOS on this PC (phone in OrangeFox); how to put it back is in the script's first lines
python3 scripts/backup-ios.py

# Useful while it runs
scripts/usb.py screen a.png                            # picture of the screen; also tap, swipe, key, put, get
scripts/ios-ssh.sh                                     # shell on the phone
scripts/ipa.sh APP.ipa                                 # install an unencrypted app through TrollStore; also list, remove
```

**"The system has been destroyed" on a black screen:** the bootloader says that after some restarts. Nothing is lost: Power + Volume Down, then
`fastboot reboot bootloader` once (`scripts/phone.sh boot` does it by itself).

**Black screen or hang:** hold Power + Volume Down, boot recovery, run `scripts/phone.sh log boot.txt`.
Then try `scripts/build-boot.sh 1` for a single-core image.

**Leaving iOS:** install any ROM for `miatoll` from OrangeFox. For postmarketOS, reflash its images and
follow its guide again (it erases `dtbo` and puts U-Boot in `boot`).

Never share `work/phone/` (it holds your phone's IMEI calibration) or the built images (Apple's files).
