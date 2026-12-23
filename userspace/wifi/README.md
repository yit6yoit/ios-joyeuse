# Wi-Fi daemon (wland) for joyeuse

`wland auto` starts the modem and the WCN3990 Wi-Fi firmware at boot and serves iOS's wifid through the
kernel's `/dev/wlan` (`xnu/patches/0100`, boot options `sweetpmem=1 sweetsmmuwlan=1`).

- Source: [Yofuness/ios-flame](https://github.com/Yofuness/ios-flame) (MIT) at `f09fdb58`.
- 0001-0008: the Redmi Note 10 Pro (sweet) port's tested stack, unchanged.
- 0009: addresses and supplies of the Redmi Note 9 Pro (joyeuse), read from its own live device tree.

Build: workflow `wifi` (manual). Firmware and calibration are not in this repository: they come from the
phone's own partitions and stay there (`/var/local/fw`). Off switch on the phone: `/var/local/wland.off`.
