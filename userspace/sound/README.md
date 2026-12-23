# Sound, vibration and motion sensors (Redmi Note 9 Pro, joyeuse)

- `patches/` — the audio DSP loader and speaker service, on top of ios-flame's `wland` (MIT).
  0001-0024 come from DC28088/ios-sweet; 0100 holds this phone's addresses, port and amplifier.
- `dsp/` — PCM session with the DSP and the kernel interface of the amplifier (DC28088/ios-sweet).
- `sensors/` — client for the DSP's sensor service (ios-redfin, MIT: `LICENSE.redfin`).
- `plugin/` — CoreAudio HAL plug-in from HackiOS (MIT, OOSEX GANG).

Kernel side: `xnu/patches/0114` to `0116`; boot arguments `sweethaptic=3 sweetamp=2 sweetmotion=MASK`.
The DSP firmware (`adsp.*`) comes from the phone's own modem partition and is never stored here.
