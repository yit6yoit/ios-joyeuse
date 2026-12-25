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
| 0130, 0136, 0140 | A GPU that hangs is restarted (proven with a real hang: 0.6 ms, everything carried on), page flips come back after it, and only 100 restarts in a row end the session |
| 0131 | Shuts down when the battery is empty |
| 0132, 0135, 0137 | Reports of bad GPU accesses with the owner of the address; clock limit; settings readable over USB (`usb.py sysctl`) |
| 0133 | The backlight driver goes off with the screen |
| 0134, 0139 | Battery level, see below |
| 0138 | Graphics memory stays write-combined |
| 0142 | No dark-tone pass (made for the iPhone's OLED screen). `sweetluma=1` leaves it on |
| 0143 | Goes on after half of an Objective-C method cache entry was read (see "Programs that end at random") |
| 0144 | The GPU is restarted only when it needs it, and up to 4 times if a restart fails (see "Restarts of the GPU") |
| 0145 | A touch shorter than 60 ms at the very edge (2 px) that does not move is ignored; `sweettouchedge=0` switches this off |
| 0146 | HFS+ answers what Files asks when it takes over a new file; other APFS commands without an answer are logged (`SWEET HFS`) |
| 0147 | Processor, graphics, their supply voltages and the memory rest while nothing happens (see "Heat while nothing happens"); `kern.sweet_rest` / `sweetrest=N` chooses what rests, 0 = nothing |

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
says it is GPU family Apple 3, which WebKit asks for. Our test page: WebGL 15 of 15, WebGL 2 21 of 21, in
8 of 8 loads with r7m on 25 December and without a crash in WebKit (copying a 2D canvas into WebGL used to come out empty in 2 of 3 loads); its scene of 301 draws at
1125 x 1125 runs at 33 to 34 pictures a second (21 to 33 on 23 December). What was in the way,
for the next time a picture stays empty:

- *Shader outputs:* one that is switched off by a function constant must not be written at all, and the position has to be the
  first output of a vertex shader, or the GPU loses the triangles when it sorts them into tiles.
- *Maps was a black area:* an iPhone X's display chip shows several pictures over each other, the display driver here one.
  The plug-in sets Core Animation's switch `CA_DISABLE_DETACHED` in `backboardd`; `SWEET_SCREEN_LAYERS=1` leaves it alone.
- *Maps was slow (6 pictures a second):* Mesa counted the samples of smoothed depth buffers twice, which made the tiles four times
  too small, and clears were jobs of their own. Now about 23; the test scene with 400 cubes runs at 60.
- *Measuring:* `MESA_GPU_TRACES=print` and `MESA_GPU_TRACEFILE=FILE` in `/var/local/sweet-native-env` time every GPU step.
  With the screen off the phone is much slower: wake it first.

**Battery level, 2026-12-25.** The level counted current and drifted by up to 24 points. Now it comes from the cell's voltage and a model of the cell
(100 mOhm, a second part of 40 mOhm that follows in 120 s), and is corrected all the time. Replayed over recorded runs: 1.3 points off on average, 8.4 at worst (before: 6.4 and 23.8).
Not tested on the phone: below 20 %.

**Black squares, black corners and flicker, 2026-12-25.** Five causes found and fixed:
- *New buffers were replaced (the main one):* Core Animation lets the GPU use memory of its own and frees that memory when the picture is gone. The driver
  then "gave it back", that is, it put ordinary memory at the address (up to r7f at once, while another thread was freeing it; r7g to r7k a tenth of a
  second later, which made this more frequent). It recognised its own pages by the memory object only, but all graphics memory the kernel has set aside is
  one object. If a new buffer had got the address meanwhile, that one was replaced: the driver wrote its commands, programs and descriptions into ordinary
  memory, and the GPU went on reading what the buffer had held in an earlier life, for as long as it lived. Now the exact bytes are compared
  (`patches/give-back.patch`). Test `reuse`: with r7k the GPU did not see what was written to 8 of 10 buffers.
- *Cacheable graphics memory:* a buffer outside the kernel's own pool became cacheable when a program mapped it (driver, 0138).
- *Lost jobs:* drawing jobs the kernel had no room for were given up after 100 ms (driver: tried again until there is room).
- *Inherited texture addresses:* a job started with the registers of the job before it, often another program's. In 37 % of the jobs they said where that one's
  texture descriptions lay; the GPU fetched them again from there, and by then something else was in that memory: bad accesses, hangs (driver r7f).
- *Reads of a picture under construction* did not wait for the drawing before them (driver).

How the main cause was found, for the next time the GPU "reads old data": `SWEET_DESC=64` in `sweet-native-env` makes the GPU copy the description of each pass's canvas
as it finds it, and the driver compares (`SEEN` in the log; 192 = with planted errors, to see that the check works). It always found the *same* old
value while the driver wrote new ones, so this was no cache: the driver was writing somewhere else. Before (r7k): in 3 of 4
starts of the display server up to 5 % of the descriptions were wrong, and in 2 of them black corners appeared in 2 of 10 pictures. After (r7l): 10 starts,
455,760 descriptions compared, none wrong, no hole in 100 pictures.
Load (`both.sh`: the display server without program cache, a second drawing program beside it, a minute a run): with the drivers of that
morning (r7b to r7f, partly with other switches) the GPU hung in 6 of 12 runs; repeated with r7f there were faults in 2 of 5, with r7m in 0 of 10 (6,201 pictures compared, none wrong). r7k, which still had the main fault, came through 4 runs as well, so
this load alone does not show which of the changes ended the hangs. Ordinary use with r7m and kernel r36: 72 apps opened, scrolled and closed in 10 minutes
without a restart of the display server: no crash, no GPU error, 1,300 to 1,450 graphics objects throughout, no hole in 10 pictures afterwards. All 68 graphics tests pass.
Ruled out as the cause of the black corners, no need to try again: more waits and flushes before canvas reads, the program cache and the compiler, the order in which
description caches are emptied, memory used again while a job still runs, the amount of graphics memory.
Known weaknesses: between the last look at an address and giving the memory back lie some microseconds in which another thread could take the address. And a
program may have 4,096 graphics objects (the display server uses about 1,500 under load): if the kernel refuses one, Mesa does not check for it and the program
ends (`fd6_build_bindless_state`; seen with r7j only, an experiment that never gave objects back).

**Restarts of the GPU, 2026-12-25.** After a bad access the memory unit keeps one more bit, "several of them" (`CB0_FSR=0x80000400`). The kernel took it
for a new error and restarted a GPU that was fine, 10 or 11 times in the logs. Two of about 494 restarts failed, both right after this, and a failed restart
ends in a kernel panic and fastboot. Kernel patch 0144 clears the bit like the others, tries a restart up to 4 times and logs the last error it saw.

**Programs that end at random, 2026-12-25.** 8 of 291 crash reports (SpringBoard, Files, Fitness, `mediaserverd`...) are a jump to an
Objective-C class: `objc_msgSend` reads {function, name} with one `LDP` and counts on both halves being of the same write. Cortex-A55 and A76
have no FEAT_LSE2 and may read them apart: name there, function still 0. Kernel patch 0143 reads the pair again and goes on. Test `half-read`: about
2 % of the pairs are read in halves when another core writes them all the time, and the test program survives it.
Another 9 or 10 were Safari's graphics process: the driver gave borrowed memory back in pieces while Core Animation was freeing it in another thread
(`patches/give-back.patch`: later, whole, and only where our pages still lie). Test `freed`: the old driver is killed, the new one passes.
The display server's own four crashes were an unhandled lost GPU connection; none since driver r5l. The rest of the reports is not examined.

**Speed of the display server, 2026-12-25.** What a picture costs is mostly layers over the whole screen, 0.5 to 1 ms each.
- *Hidden layers:* under the wallpaper iOS paints 4 to 7 plain layers nobody sees. A draw that a later opaque rectangle covers is now left out
  (`driver/sweet_hidden.h`, `SWEET_HIDDEN=0` turns it off). Test `hidden`: 550 random scenes drawn both ways, no byte differs.
- *Measured and dropped:* 64 KB page groups (no difference), a compressed screen buffer (10 to 25 % of a layer at best), tiles instead of direct drawing (Settings list 50 to 38),
  waiting for a picture inside the kernel instead of asking every 2 ms (no difference in pictures a second, no processor time saved: off, `SWEET_POLL=0` turns it on).
- *Left:* one wallpaper picture lies in plain rows and costs 2 ms. The default wallpaper costs about 8 ms a picture, a plain photo would cost about 1.
- *Measuring:* the kernel's 10 s windows must lie inside the movement, and fast swipes get lost: the test then ends in the Today view, which is much more
  expensive than a home page. Check the page at the end. `echo hidden=0 > /var/local/sweet-native-live` switches a running program.

All programs share the GPU's address space: a hostile native app could in theory read other programs' pictures. WebGL pages cannot
form such addresses.

**App Store and Apple ID, checked 2026-12-25 (without signing in).** The App Store opens and loads its settings, then says "Cannot Connect to App Store". Apple's token
service (`sf-api-token-service.itunes.apple.com`) answers 401, `verificationFailure`: the request lacks the signature FairPlay makes on an iPhone (`AMSMescalFairPlay: Init
failed`, -42184). `fairplayd` ends at once: it uses `FairPlayIOKit`, a driver that is in Apple's iPhone X kernel but not in the published XNU source, as are the drivers of
the Secure Enclave. Store apps are encrypted by the same system, so they could not run here even if they were downloaded. Activation is only a local state on this port, with a
made-up device number and no certificate from Apple: `apsd` has no identity, so push notifications, iMessage and FaceTime cannot be expected to work either. Getting past this would mean
passing for another iPhone or breaking the copy protection: not planned. The sign-in page in Settings opens and `akd` reaches Apple; whether a sign-in succeeds is not known.

**Apps from outside the App Store, tried 2026-12-25: they work.** Three were installed: `Hello` (ours, `port/userspace/hello-app`), TrollStore 2.1.1 (from its
GitHub page; checksum as published there) and Clip 1.2 (a clipboard manager, from AltStore's list). iOS's own installer wants Apple's signature
and is not used: `appinst` (ours) and TrollStore copy the app into its folder and enter it in iOS's list of apps. No trick is needed for the signature, because this kernel does not ask for
Apple's (`sweetamfi=1`). TrollStore does not officially support 16.7.x; on this port its installer, its Files picker, "open in TrollStore" from Safari, updating and removing work.

- From the phone: download the `.ipa` in Safari, open it from the downloads list, share button, TrollStore, Install. From the PC: `scripts/ipa.sh FILE.ipa`, `ipa.sh list`, `ipa.sh remove ID`.
- Only unencrypted files. Ones taken out of the App Store are encrypted for an Apple ID and are refused (error 180).
- **Do not install TrollStore's "Persistence Helper"**: it replaces one of the system's apps. "Enable Developer Mode" does nothing here: `amfid` has no
  answer from this kernel, crashes on the question (harmless, iOS starts it again) and TrollStore says so with error 183; the app is installed all the same.
- Clip's Map page ends the app: it uses `MapCameraBounds` and other parts of MapKit that came with iOS 17. Its list, its settings and collecting copied text work.
- **Shared folders.** At every start `containermanagerd` deletes shared app folders ("app groups") that no app in its register claims. Apple's installer enters its
  apps there, TrollStore does not: Clip had forgotten everything after a restart. `appinst groups` makes the same entry; the job `org.joyeuse.appgroups` runs it at the start and
  whenever an app comes or goes (`ios-install.sh appgroups`).
- To undo: remove apps in TrollStore, then TrollStore itself with "Uninstall TrollStore" in its settings. The state of iOS's app list before is in `work/phone/ios-backup/apps-2026-12-25/`.

**Touches nobody makes, 2026-12-25.** From 13:19 to 15:13 the panel reported 1,281 touches in three bursts, about two a second, all at x = 0 and
y = 891 to 907, about 30 ms long, none moving. They turned home screen pages, closed menus and reset the idle timer. The eight kernel logs before had none, and none came
after the restart, so the cause is open: something that touched the edge (a cable, a clip), the charger's supply, or the panel. Patch 0145 ignores such touches; checked on the PC with
the driver's own code (10 cases), not yet against a real burst.

**Safari's downloads** stayed in Safari's own folder; Files showed an empty `NAME.download`. To take over a file, Files asks for folder statistics
only APFS has; it accepts "invalid argument" for a plain file, but HFS+ said "unknown command". Fixed in 0146: a download of 765,019 bytes arrives whole.

**Heat while nothing happens, 2026-12-25.** The user: the phone heats up with the screen on or off and never cools down. Everything ran at its highest clock and
voltage for good: the cores at 1.8 and 2.3 GHz whenever the screen was on, the GPU at 750 MHz always, with floors for that speed under its rail and the memory's, and the
highest vote for memory bandwidth. Patch 0147 lets them rest: cores 768 and 826 MHz at the lowest voltage, GPU 267 MHz with the bootloader's floors, memory 768 MHz.
A touch, a key, four pictures within 200 ms, a GPU that stays busy, a busy core or many network packets bring full speed back.

| | Before (r39) | After (r42) |
| --- | --- | --- |
| Screen on, nothing touched: chip | 50 °C (picture still) | 44-46 °C (clock hand moving) |
| Home screen, battery (r41, same minutes, `kern.sweet_rest` 0 / 7) | -331 mA | -153 to -163 mA |
| Screen off for a while: chip | 44.6 °C, no longer falling | 39 °C (r40, after 15 minutes) |
| the same, battery | +110 to +125 mA | +190 to +230 mA |
| Pictures during the same 8 page swipes | 782 | 784 |
| Download, average of 5 to 6 rounds | 56 Mbit/s | 64 Mbit/s |

An animated page in Safari (35 pictures a second) took the chip to 62-64 °C on r39; that is work, not rest, and 0147 does not change it. One of our 3D test pages was
probably left open there that afternoon; all of them are closed now.
(Currents depend on the brightness and on how full the battery is; compare only values of the same minutes.) WebGL page 36 of 36, 32 pictures a second, no restart of the GPU.
Memory at 300 MHz instead of 768 saves nothing that can be measured.

Other things that never let the phone rest:
- The second hand of the Clock icon draws 10 pictures a second for as long as the home screen is shown. Single pictures therefore do not end the rest.
- `lskdd` (keys for copy-protected video) and `wifip2pd` (AirDrop's direct Wi-Fi) cannot work here and quit at once; launchd started `lskdd` every second, 5,060 times in 100 minutes.
  Both are now in `/private/var/db/com.apple.xpc.launchd/disabled.plist` (the list before: `work/backup-files/disabled-2026-12-25.plist`).
- `wland` made a round every millisecond, because each beacon of the router (10 a second) counted as traffic (`userspace/wifi` 0014, 0015). 0016 asks for full speed while packets flow:
  without it downloads fell to 15-35 Mbit/s.
- `coreduetd` read the log of widgets seen on the home screen about 150 times every half hour, 2.5 to 3.6 s each. Our swipe tests had filled that log with about 14,000 entries.
  The old pieces are in `/private/var/local/backup-widgetview-2026-12-25`; the same work takes 16 s now.

Still on with the screen off: the display controller and the panel (only the backlight goes dark); the cores wait but never switch off.

## Next steps

| Step | Needs |
| --- | --- |
| Apple ID: try to sign in | You: an Apple account (better a spare one), Apple's terms. Would not make the App Store work, see above |
| Headphones, turning the phone, proximity | You: hands |
| Start without a PC: `scripts/boot-partition.sh install IMAGE` | Your decision: it writes the `boot` partition |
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
