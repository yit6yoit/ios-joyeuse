# Plan

## Why this route

| Option | Verdict |
| --- | --- |
| Apple's own iPhone X kernel | No. It is tied to the A11 chip's hardware and boot chain |
| Emulated iPhone (QEMU / Inferno) on the phone | Very slow, and its confirmed target is iOS 14 |
| Android with an iOS theme | Usable daily, but not iOS |
| **Open-source XNU + iPhone X system files** | **Chosen. Already booted on this model** |

The iPhone X matters: its A11 predates pointer authentication, which the Snapdragon 720G also lacks.

## Current base (since 2026-12-23): branch `gpu` of `port/`

`xolizervlad-ctrl/ios16-joyeuse` (63c4732): same phone, same iOS, with graphics on the Adreno 618, backlight,
battery level, standby, Wi-Fi and Bluetooth. Its author's phone has the FocalTech panel. On top of it:

| Patch | What |
| --- | --- |
| 0101 | NT36675 touch, the driver that works on this phone; idle while the display is off |
| 0102 | Self-test rig (`rigsecs=N`): screenshots, scripted touches, restart into fastboot, also after a hang |
| 0103, 0117 | File server and remote control over the USB cable; faster USB network |
| 0104, 0109, 0112, 0120, 0122, 0123 | Graphics: chip power, clock scaling, page flips, third buffer, waiting for the power controller, ready before iOS asks |
| 0105, 0106, 0107, 0110, 0118 | Things iOS expects from APFS, its sandbox and its loader |
| 0108, 0111 | Clock |
| 0113, 0119, 0121 | Pictures, brightness, this panel's calibration |
| 0114, 0115, 0116 | Vibration, sound, motion sensors |
| 0124 | APFS-only commands of the Files extension, answered on HFS+ |
| 0125 | Slower CPU clocks from 90 °C, lowest from 97 °C: iOS finds no temperature sensors here. Measured: 51 °C in normal use, 79 °C after 95 s with all cores busy. Tested with the limit at 60 °C (first step and return); the lowest step was not reached |
| 0126 | The signal limits wifid asks the driver for (`RSSI_BOUNDS`). Refused, its threshold stayed 0 and iOS joined no known network by itself |
| 0127 | Room for 512 frames on the way to `wland` (was 64): an upload's bursts were lost at 802.11n/ac speed |
| 0128 | USB comes back after the cable was out. Not proven yet |
| 0129 | The GPU for programs of their own (up to then only the display service used it), some 200 MB of memory each |
| 0130 | A GPU that hangs is restarted (proven with a real hang: 0.6 ms, everything carried on) |

Our own `shim/`, `tools/mkadt.py` and `tools/mkpayload.py` stay, because they are proven on this phone.

- `scripts/build-boot.sh 8 KERNEL --gpu --usb --rig SECONDS` builds a test image, `scripts/test-boot.sh IMAGE OUTDIR`
  runs it with nobody at the phone, `scripts/usb.py` controls iOS while it runs.
- `work/update/` holds files for the running system; `scripts/ios-install.sh` puts them there. `work/update/wifi` holds
  this phone's firmware and **copies** of its calibration partitions (the real ones are never opened) and is private.
- The gfx firmware is this phone's own (`work/phone/firmware/gpu`), loaded at 0x93b15000 as in its stock DTB.
- `scripts/backup-ios.py` makes a full copy of iOS from this phone in `work/phone/ios-backup/`. Private.

**Rule for "iOS has nothing to show" problems:** Apple's programs assume APFS, this port runs on HFS+. Files (volume
check, "sync root" question), copying and data containers all failed for that reason. Look there first.

**Wi-Fi, 2026-12-23.** Joined but no internet had three causes: no network service for en0 in `preferences.plist` (iOS wrote it
before `wland` had brought up en0; `scripts/wifi-service.py`), the router's key renewal every 5 minutes went unanswered
(`userspace/wifi` 0012), and auto-join refused every network (kernel patch 0126).

**Faster Wi-Fi, 2026-12-23.** `wland` r6 joins as 802.11n/ac with two streams and frame aggregation; its packet
buffers moved out of the slow device mapping (`userspace/wifi` 0013, kernel patch 0127). Measured on 2.4 GHz, 20 MHz: 91 Mbit/s down (was 20), 49 up (was 16);
80 Mbit/s held for 45 s without a failed packet; `wland` uses a third of one core at that speed. 5 GHz (802.11ac) is in the
code and was seen in scans, but the router was too far away for it to be chosen, so it has not been measured. If a start with
the fast rates goes wrong, the next one falls back to 802.11g by itself (`/var/local/wlan-ht.trying`).

**3D graphics, 2026-12-23.** The graphics plug-in (`userspace/native-metal`) takes shaders as text, through iOS's own compiler, and
says it is GPU family Apple 3, which WebKit asks for. Our test page: WebGL 14 of 15 in the last run (copying a 2D
canvas into WebGL came out empty once, 15 of 15 before; still to be looked into), WebGL 2 21 of 21. What was in the way,
for the next time a picture stays empty:

- *Shader outputs:* one that is switched off by a function constant must not be written at all, and the position has to be the
  first output of a vertex shader, or the GPU loses the triangles when it sorts them into tiles.
- *Maps was a black area:* an iPhone X's display chip shows several pictures over each other, the display driver here one.
  The plug-in sets Core Animation's switch `CA_DISABLE_DETACHED` in `backboardd`; `SWEET_SCREEN_LAYERS=1` leaves it alone.
- *Maps was slow (6 pictures a second):* Mesa counted the samples of smoothed depth buffers twice, which made the tiles four times
  too small, and clears were jobs of their own. Now about 23; the test scene with 400 cubes runs at 60.
- *Measuring:* `MESA_GPU_TRACES=print` and `MESA_GPU_TRACEFILE=FILE` in `/var/local/sweet-native-env` time every GPU step.
  With the screen off the phone is much slower: wake it first.

All programs share the GPU's address space: a hostile native app could in theory read other programs' pictures. WebGL pages cannot
form such addresses.

## Next steps

| Step | Needs |
| --- | --- |
| Install an app from the App Store, Apple ID | You: your Apple account, Apple's terms |
| Headphones, turning the phone, proximity | You: hands |
| Start without a PC: `scripts/boot-partition.sh install IMAGE` | Your decision: it writes the `boot` partition |
| More speed: compressed (UBWC) screen buffers | Work in the kernel's display driver and the graphics plug-in |
| Big games: more graphics memory for one program, smoothing resolved inside the tiles | Kernel patch 0129 (address window) and the graphics plug-in |
| Camera, calls, Face ID | Not planned: no driver or no matching hardware |

## Which port (as first chosen)

| Port | State | Use |
| --- | --- | --- |
| `olaffx/ios-miatoll`, patch 0098 | Home screen, touch and 8 cores logged on `joyeuse`, 2026-10-20 | **Baseline** |
| `olaffx`, patches 0099-0103 | Modem firmware starts, scans find networks, no usable Wi-Fi | Phase 3 |
| `samrat1games/ios-miatoll` | `curtana`. GPU drawing and a boot menu reported; Wi-Fi unfinished | Phases 2-4 |
| `maxexcloo/ios-miatoll` | `joyeuse`. Best tests and tidying, but its README reports dead touch | Fixes only |
| `DoritoYT9/ios-miatoll-curtana` | Adds Novatek NT36675 touch, 2026-12-22, no boot result | If your panel is Novatek |

`maxexcloo`'s README says it installs to `userdata`, but its script writes to an `iosroot` partition that a
stock phone doesn't have. Don't follow that guide as written.

## Phases

1. **First boot.** Baseline unchanged. Done when: home screen, touch, and a saved kernel log.
2. **GPU.** Bring over `samrat1games`' Adreno 618 work. First carry the kernel fix for memory above 4 GiB
   (`maxexcloo` 0105 / `samrat1games` 0172): without it, the first graphics buffer panics the kernel.
   Done when: smooth scrolling for 30 minutes with no panic.
3. **Internet.** USB networking first (already in the baseline), then Wi-Fi. Wi-Fi is unsolved in all of
   these ports, so treat it as research.
4. **Boots by itself.** Write the boot image to the `boot` partition so no PC is needed. Only after phase 1
   is stable; the backup's `boot.img` reverses it.
5. **Not expected:** calls, camera, Face ID, App Store. No miatoll port here has them.

## Boot files

- `work/stock/` holds `boot.img` and `dtbo.img` from the official LineageOS 22.2 build of 2026-12-21 (checksums
  verified). Only the device tree inside `boot.img` is used. It has the same size and header layout as the one
  the port's author used, but his exact ROM isn't recorded, so an exact match is not confirmed.
- postmarketOS's guide erases `dtbo` and puts U-Boot in `boot`. `dtbo` must be restored before booting iOS;
  `boot` doesn't matter because iOS is loaded with `fastboot boot`.

## This phone (checked 2026-12-23)

`joyeuse`, 6 GB RAM, unlocked, OrangeFox works. **Touch is Novatek NT36675 (Tianma)**, so the 0098 kernel shows
iOS but ignores touch. Backup verified in `work/phone/backup`; `dtbo` restored from LineageOS.

`port/` branch `novatek` = 0098 + `xnu/patches/0099-novatek-nt36675-touch.patch`. The driver is `qdizax-w`'s
(via `DoritoYT9`, whose patch file was malformed) and works here since 2026-12-23. Checked before
that: the patch applies to the 0098 source, its firmware parsing matches this phone's own log, and its pins match
Linux's. Built 2026-12-23 at https://github.com/yit6yoit/ios-joyeuse (branch `fast-tools`, run 51201161614, all 98
patches applied), saved as `work/kernel-novatek/kernel.development.sweet`, SHA-256
`c7dab4d06fcc16cd35a5a02fe319f3b2083d018e7f7f4f43246bf2f21e230a5e`. Works (see the test log). Boot it with `sweettouch=0` (`build-boot.sh` does this), or the FocalTech driver
fights it for the same pins.

## Test log

- **2026-12-23, QEMU on the PC, proven 0098 kernel, 1 core, 40 s:** boots through CPU, memory, display, AMFI,
  sandbox, HFS+ and network setup, then panics with `root memory device, md0, has not been configured`.
  Expected: the test passed `rd=md0` with no RAM disk attached. It shows the kernel and packing tools work.
  It does not test the Snapdragon hardware, storage, touch or any iOS system files.

- **2026-12-23, first boot on the phone, 0098 kernel, 8 cores, touch driver off:** left fastboot at 01:02:25, kernel
  text, then the Apple logo with no progress bar, then the **iOS lock screen** some time after 01:16 (author's first
  boots: 4-5 min). The logo vanished and came back once before that. No wallpaper; `maxexcloo` reports the same on
  his `joyeuse`. No touch, as expected. The clock advances, the power button works and
  animations look smooth. Screen off only draws black: the backlight stays lit. As seen by the user; log
  in `work/boot1.txt`: 8/8 cores, no kernel panic. `PosterBoard` (draws the wallpaper) crashed once, `driverkitd`
  once. `bluetoothd` and `fairplayd` were relaunched about 150 times each. `com.apple.datamigrator` was launched 4
  times. The log has no usable clock after launchd starts, so it doesn't show where the 15 minutes went.

- **2026-12-23, touch kernel (0098 + our 0099), 8 cores:** **touch works** (user). Settings and Messages open. About
  20 fps, black background, some items black at random (user). Log `work/boot2.txt`: no panic; `bluetoothd` and
  `fairplayd` relaunched 88 times each; `PosterBoard` (sig 5), `assetsd`, `mediaserverd` (sig 6) and `driverkitd`
  crashed once each.

## Rebuilding the kernel (needed from phase 2)

XNU needs Apple's Xcode, so it builds on GitHub's macOS runners: fork the port, run the `xnu` workflow,
download the `xnu-kernel` artifact. Check the log for "Skipping patch": failed patches are skipped
silently. The proven 0098 kernel is saved in `work/kernel-0098/` because GitHub deletes it on 2027-01-18.
SHA-256 `078c2198788793ed34a776e5a3e699e0e141b2b1486edd0c4039728e042bbbcb`, matching the author's log.

## Risks

| Risk | Handling |
| --- | --- |
| Wrong phone flashed | `phone.sh` only uses the enrolled serial and only enrolls a `joyeuse` |
| Losing IMEI / calibration | Verified backup required before flashing; those partitions are never written |
| Phone data erased | Unavoidable: iOS lives in `userdata`. Typed confirmation required |
| Novatek touch panel | Checked in recovery before flashing. `DoritoYT9`'s driver is the fallback |
| Untrusted code | The ports are largely AI-written hobby code; two scripts run as root on the PC. Read them first |
| Legal | Apple licenses iOS for Apple devices only. Personal research; don't distribute images |
