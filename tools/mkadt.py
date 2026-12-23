#!/usr/bin/env python3
"""Build the minimal Apple Device Tree that the SWEET xnu needs to boot.

Only what the early boot path actually reads (see NOTES.md); every MMIO
address comes from the sweet live FDT.

Usage:  mkadt.py OUT.adt [--device sweet|miatoll] [--dump] [--qemu] [--highmem]
                      [--phys 0xBASE] [--mem 0xSIZE] [--novatek-fw FILE]
                      [--adreno-fw DIR] [--rig-script FILE] [--wlan] [--haptics] [--tsens]
                      [--bt-fw DIR]

Device profiles: sweet = Redmi Note 10 Pro (SM7150), miatoll = Redmi Note 9
Pro (SM7125). Both are the same Atoll platform and the stock miatoll boot.img
DTB has GIC (0x17a00000), UFS (0x1d84000), QUP/GENI, SPMI (0xc440000), GCC,
PSHOLD and the ABL splash framebuffer (0x9c000000) at exactly the sweet
addresses, so only the identity strings, the synthetic ECID and the RAM
window are per-device. The shipped DTB's memory node is zeroed (ABL fills it
at load); --phys/--mem override the upper-bank window when the live FDT says
something else (the shim prints it as MEM0.. lines on a diagnostic boot).
"""
import hashlib, os, struct, sys, zlib

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import adt  # noqa: E402

# Kernel-managed RAM (non-highmem, qemu/testing): above every Qualcomm XPU
# carve-out (see NOTES.md). The phone boots with --highmem; the per-device
# upper-bank windows are in DEVICES below.
PHYS_BASE = 0xb0000000
MEM_SIZE = 0x4d000000
# /arm-io children are relative to this; it must not be 0 (serial_init bails)
SOC_BASE = 0x01000000

GICD, GICD_SIZE = 0x17a00000, 0x10000
GICR, GICR_SIZE = 0x17a60000, 0x100000
FB, FB_SIZE = 0x9c000000, 0x1700000
FB_W, FB_H, FB_STRIDE = 1080, 2400, 1080 * 4
# Internal UFS host (ufshc@1d84000 "ufs_mem"); QEMU virt has none
UFS, UFS_SIZE = 0x01d84000, 0x3000
TIMEBASE = 19200000
VTIMER_INTID = 19
# QEMU virt (-M virt,gic-version=3 -cpu cortex-a76): GICD/GICR and the generic timer's CNTFRQ
QEMU_GICD, QEMU_GICR, QEMU_TIMEBASE = 0x08000000, 0x080a0000, 62500000
QEMU_VTIMER_INTID = 27

# Per-device identity. 'xiaomi,sweet' must stay at its current compatible
# index for SweetPlatformExpert (0016 IONameMatch); miatoll keeps it after
# its own name and only overrides the SoC string.
DEVICES = {
    'sweet': dict(
        compat=('D22AP', 'iPhone10,3', 'xiaomi,sweet', 'qcom,sm7150', 'AppleARM'),
        ecid=0x5357454554000001,  # 'SWEET' + 1, synthetic
        # 6 GiB: low 2G @0x80000000 + upper bank (live FDT memory node)
        high_phys=0x100000000, high_mem=0xfcc00000,
    ),
    'miatoll': dict(
        compat=('D22AP', 'iPhone10,3', 'xiaomi,sweet', 'xiaomi,miatoll',
                'qcom,sm7125', 'AppleARM'),
        ecid=0x4d4941544f4c4c01,  # 'MIATOLL' + 1, synthetic
        # Live FDT (read at 00:40 via recovery adb) has 3 banks: 2G @0x80000000,
        # 4G @0x100000000, 1G @0x200000000. /chosen carries one dram window, so
        # point it at the dominant 4G bank. The shim prints all 3 as MEM0.. at
        # boot; --phys/--mem override if a board's layout differs.
        high_phys=0x100000000, high_mem=0x100000000,
    ),
}

BOOT_MANIFEST_HASH = hashlib.sha384(b'sweet boot manifest').digest()

# The iOS userland is the iPhone X (iPhone10,3 / D22AP) IPSW. MobileGestalt
# derives product type, device class, home-button-less UI, artwork etc. from
# the root identity and /product of the real D22AP device tree. That tree is
# an Apple artifact (kept out of git): extract it from the IPSW with
#   tools/remotezip.py URL DeviceTree.d22ap.im4p DIR
#   ipsw img4 im4p extract DIR/Firmware/all_flash/DeviceTree.d22ap.im4p -o d22ap.adt
D22AP_ADT = os.path.join(os.path.dirname(os.path.abspath(__file__)), '../research/ipsw-x/d22ap.adt')


def d22ap_product(path=D22AP_ADT):
    """/product properties of the real D22AP tree, without the syscfg
    placeholders iBoot would fill in (flag bit set) and the node bookkeeping."""
    if not os.path.exists(path):
        print(f'warning: {path} missing, no /product node', file=sys.stderr)
        return None
    root, _ = adt.parse(open(path, 'rb').read())
    for c in root.children:
        if dict((k, v) for k, f, v in c.props).get('name') == b'product\0':
            return [(k, v) for k, f, v in c.props if not f and k not in ('name', 'AAPL,phandle')]
    raise SystemExit(f'{path}: no /product node')

u32 = lambda *v: struct.pack('<%dI' % len(v), *v)
u64 = lambda *v: struct.pack('<%dQ' % len(v), *v)
cstr = lambda s: s.encode() + b'\0'


# Locally administered; the kernel gives it to the Bluetooth chip and iOS reads it here.
BT_ADDRESS = bytes([0x02, 0x50, 0x49, 0x58, 0x45, 0x4d])


def node(name, props=(), children=()):
    n = adt.Node()
    n.props = [('name', 0, cstr(name))] + [(k, 0, v) for k, v in props]
    n.children = list(children)
    return n


def adreno_node(directory):
    """Adreno 618 firmware for bsd/dev/sweet_gpu.c, from the phone's own vendor and modem partitions."""
    props = [('compatible', cstr('sweet,adreno618'))]
    for prop, name, size, crc in (
            ('gmu-firmware', 'a618_gmu.bin', 0x8000, 'gmu-crc32'),
            ('sqe-firmware', 'a630_sqe.fw', 32136, 'sqe-firmware-crc32'),
            ('zap-metadata', 'a615_zap.mdt', 0x1acc, 'zap-metadata-crc32'),
            ('zap-code', 'a615_zap.b02', 0x7c0, 'zap-code-crc32')):
        blob = open(os.path.join(directory, name), 'rb').read()
        if len(blob) != size:
            raise SystemExit(f'{name}: {len(blob)} bytes, the driver expects {size}')
        props += [(prop, blob), (crc, u32(zlib.crc32(blob)))]
        if prop == 'gmu-firmware':
            props.append(('gmu-sha256', hashlib.sha256(blob).digest()))
    # gpu_region@93b15000 of the SM7125 device tree (sweet's SM7150 has 0x97f15000)
    props += [('zap-reserved-base', u64(0x93b15000)), ('zap-reserved-size', u32(0x2000))]
    return node('sweet-adreno', props)


RIG_OPS = {'touch': 1, 'lift': 2, 'keydown': 3, 'keyup': 4, 'shot': 5, 'end': 6}


def rig_node(path):
    """Self-test script (bsd/dev/joyeuse_rig.c). Lines "SECONDS touch|lift X Y", "SECONDS keydown|keyup N",
    "SECONDS shot|end", and "SECONDS swipe X1 Y1 X2 Y2 MS"; # starts a comment."""
    steps = []
    for number, line in enumerate(open(path), 1):
        words = line.split('#')[0].split()
        if not words:
            continue
        try:
            at, op, values = round(float(words[0]) * 1000), words[1], [int(w) for w in words[2:]]
            if op == 'swipe':
                x1, y1, x2, y2, ms = values
                n = max(ms // 8, 1)
                steps += [(at + ms * i // n, 1, x1 + (x2 - x1) * i // n, y1 + (y2 - y1) * i // n)
                          for i in range(n + 1)] + [(at + ms + 8, 2, x2, y2)]
            else:
                a, b = (values + [0, 0])[:2]
                steps.append((at, RIG_OPS[op], a, b))
        except (ValueError, KeyError, IndexError):
            raise SystemExit(f'{path}:{number}: cannot read {line.strip()!r}')
    steps.sort(key=lambda s: s[0])
    return node('joyeuse-rig', [('script', b''.join(struct.pack('<4I', *s) for s in steps))])


def build(seed=None, qemu=False, highmem=False, device='sweet', phys=None, mem=None, novatek_fw=None,
          adreno_fw=None, rig_script=None, wlan=False, haptics=False, bt_fw=None, tsens=False):
    """qemu=True: same tree, but with QEMU virt's GIC addresses and CNTFRQ (tools/qemu-sweet.py).
    device: key of DEVICES (sweet or miatoll). phys/mem: override the single
    highmem window (hex); read the shim's MEM0.. lines at boot to see the live
    FDT banks, then point the window at the dominant bank if it differs."""
    dev = DEVICES[device]
    if highmem:
        phys_base, mem_size = dev['high_phys'], dev['high_mem']
    else:
        phys_base, mem_size = PHYS_BASE, MEM_SIZE
    if phys is not None:
        phys_base = phys
    if mem is not None:
        mem_size = mem
    gicd, gicr, timebase = (QEMU_GICD, QEMU_GICR, QEMU_TIMEBASE) if qemu else (GICD, GICR, TIMEBASE)
    seed = seed if seed is not None else os.urandom(64)
    phandle = iter(range(1, 1000))
    ph = lambda: ('AAPL,phandle', u32(next(phandle)))

    chosen = node('chosen', [
        ph(),
        ('dram-base', u64(phys_base)),
        ('dram-size', u64(mem_size)),
        ('random-seed', seed),
        ('debug-enabled', u32(1)),
        ('firmware-version', cstr('sweet-shim')),
        ('system-firmware-version', cstr('sweet-shim')),
        # iBoot's SHA-384 of the boot manifest; /sbin/mount -P 1 exits unless
        # it exists (bind mounts /private/preboot/<hex>/usr/standalone/firmware,
        # tolerating a missing directory). Fixed stand-in value.
        ('boot-manifest-hash', BOOT_MANIFEST_HASH),
        # libimg4 (cryptexd) aborts "failed to get crypto algorithm" without
        # it; real A11+ device trees say sha2-384.
        ('crypto-hash-method', cstr('sha2-384')),
        # MobileGestalt's screen class: display-scale (u32, default 0) comes
        # from /chosen, the pixel size from IOMobileFramebuffer. Scale 0 makes
        # SpringBoard's FBSDisplayMode "infxinf@0x" invalid. 1080x2400 @3x =
        # 360x800 points (like iPhone X class devices).
        ('display-scale', u32(3)),
        # XNU derives IOPlatformUUID (gethostuuid) from these on arm; without
        # them CFPreferences cannot use kCFPreferencesCurrentHost (no ByHost
        # files), so e.g. DataMigration never records LastSystemVersion and
        # migrates on every boot. Synthetic ECID (not the phone's); chip-id
        # of the A11 that the iPhone X userland expects.
        ('unique-chip-id', struct.pack('<Q', dev['ecid'])),
        ('chip-id', u32(0x8015)),
        # Security status as on a dev-fused, undemoted board (tuple 0,0,1,1):
        # MobileGestalt reads these from /chosen, and mobileactivationd's
        # DeviceType then takes its native "Hactivation" branch (state
        # Activated without an activation record; no SEP, no baseband here).
        ('certificate-production-status', u32(0)),
        ('effective-production-status-ap', u32(0)),
        ('certificate-security-mode', u32(1)),
        ('effective-security-mode-sep', u32(1)),
        # MobileGestalt's UniqueDeviceID needs the Wi-Fi address and waits 5 s for a Wi-Fi controller when it is
        # not here: lsd and installd then take 5 s per app and the extension registry (wallpaper, widgets) never
        # fills (found by ios-flame). Locally administered; Wi-Fi: the one wland gives the firmware.
        ('mac-address-wifi0', bytes([0x02, 0x50, 0x49, 0x58, 0x45, 0x4c])),
        ('mac-address-bluetooth0', BT_ADDRESS),
        ('mac-address-ethernet0', bytes([0x02, 0x50, 0x49, 0x58, 0x45, 0x4e])),
    ], [node('memory-map', [ph()]),
        # Local boot policy (kern_csr.c): SIP relaxed like `csrutil disable`
        # (lp-sip0: untrusted kexts, unrestricted FS, task_for_pid, kernel
        # debugger, dtrace, nvram), lp-sip1: unauthenticated (unsealed) root.
        # The iOS shared cache is in no trust cache, so dyld can only map it
        # with CSR_ALLOW_UNRESTRICTED_FS (vm_unix.c shared region checks).
        node('asmb', [ph(), ('lp-sip0', u64(0x6f)), ('lp-sip1', u32(1))])])

    # SWEET SMP: all eight cores in physical-core order (0-5 Cortex-A55,
    # 6-7 Cortex-A76), one homogeneous cluster. The kernel defaults to one
    # and uses cpus=N to select an initial prefix (N <= 8).
    # QEMU retains its original single-CPU tree: its MPIDRs differ from sweet.
    cpu_nodes = []
    for core in range(1 if qemu else 8):
        cpu_nodes.append(node(f'cpu{core}', [
            ph(),
            ('device_type', cstr('cpu')),
            ('compatible', cstr('qcom,kryo470') + cstr('ARM,v8')),
            ('reg', u32(core << 8)),  # actual MPIDR Aff1:Aff0, NOT logical ID
            ('cpu-id', u32(core)),   # descriptive: XNU assigns IDs by DT order
            ('cluster-id', u32(0)),  # descriptive; see ml_parse_cpu_topology
            ('cluster-type', u32(0)),  # homogeneous CLUSTER_TYPE_SMP, not AMP
            ('die-cluster-id', u32(0)),
            ('cluster-core-id', u32(core)),
            ('l2-cache-id', u32(core)),  # distinct per-core L2 nodes in live FDT
            ('l3-cache-id', u32(0)),     # shared L3
            ('state', cstr('running' if core == 0 else 'stopped')),
            ('timebase-frequency', u32(timebase)),
            ('clock-frequency', u32(2304000000 if core >= 6 else 1804800000)),
            ('bus-frequency', u32(100000000)),
            ('memory-frequency', u32(1866000000)),
            ('peripheral-frequency', u32(timebase)),
            ('fixed-frequency', u32(timebase)),
        ]))
    cpus = node('cpus', [ph(), ('#address-cells', u32(1)),
                         ('#size-cells', u32(0))], cpu_nodes)

    gic = node('gic', [
        ph(),
        ('compatible', cstr('arm,gic-v3')),
        ('interrupt-controller', b''),
        ('virtual-timer-intid', u32(QEMU_VTIMER_INTID if qemu else VTIMER_INTID)),
        ('reg', u64(gicd - SOC_BASE, GICD_SIZE, gicr - SOC_BASE, GICR_SIZE)),
    ])
    arm_io = node('arm-io', [
        ph(),
        ('device_type', cstr('sweet-io')),
        ('compatible', cstr('sweet-io') + cstr('arm-io')),
        ('#address-cells', u32(2)),
        ('#size-cells', u32(2)),
        ('ranges', u64(0, SOC_BASE, 0x100000000 - SOC_BASE)),
    ], [gic,
        # No hardware: watchdogd checks IODeviceTree:/arm-io/wdt for no-pmu and
        # otherwise crashes trying to set the PMU boot stage (customer builds
        # ignore the -wdt_no_pmu boot-arg).
        node('wdt', [ph(), ('no-pmu', u32(1))]),
        # Main display: IOMobileFramebuffer.framework counts /arm-io children
        # with this device_type and reads the canvas size from the node
        # (the presented iPhone X size, see SweetFramebuffer.cpp);
        # the kernel's AppleCLCD matches the compatible string.
        node('disp0', [
            ph(),
            ('device_type', cstr('display-subsystem')),
            ('compatible', cstr('sweet,display')),
            ('canvas-width', u32(1125)),
            ('canvas-height', u32(2436)),
        ])])

    fbcon = node('sweet-fbcon', [
        ph(),
        ('reg', u64(FB, FB_SIZE)),
        ('width', u32(FB_W)),
        ('height', u32(FB_H)),
        ('stride', u32(FB_STRIDE)),
    ])

    # bsd/dev/sweet_ufs.c: the UFS host ABL leaves running (absolute physical reg).
    ufs = node('sweet-ufs', [
        ph(),
        ('compatible', cstr('qcom,ufshc')),
        ('reg', u64(UFS, UFS_SIZE)),
    ])

    # pmap_compute_max_asids requires the node even when no overrides are set.
    # An absent pmap-max-asids property selects XNU's own MAX_ASIDS default.
    # No effaceable storage: keybagd then reads /private/var/keybags/systembag.kb
    # as a plain plist instead of decrypting it with the effaceable key.
    defaults = node('defaults', [ph(), ('no-effaceable-storage', u32(1))])

    # MobileGestalt HomeButtonType = IODeviceTree:/buttons home-button-type
    # (D22AP: 2, no Home button; absent = 0 = Home-button device).
    buttons = node('buttons', [
        ph(),
        ('button-names', cstr('volup') + cstr('voldown') + cstr('hold')),
        ('home-button-type', u32(2)),
        ('opposed-power-vol-buttons', u32(1)),
    ])

    product_props = d22ap_product()
    # The screen path is 8-bit BGRA. With the iPhone X's P3 gamut CoreAnimation draws into 10-bit 'b3a8' surfaces
    # as soon as the GPU is on, which the framebuffer cannot show: black screen (found by ios-sweet).
    product_props = [(k, cstr('sRGB') if k in ('artwork-display-gamut', 'display-gamut') else v)
                     for k, v in product_props or []]
    # /product/haptics as on the iPhone X: iOS then plays its feedback and vibrations as waveforms on the audio
    # device "Actuator" (DeviceSupportsClosedLoopHaptics); without it it looks for a motor in IOKit (ios-sweet).
    product_kids = [node('haptics', [
        ph(),
        ('closed-loop', u32(1)),
        ('supports-3rd-party-haptics', u32(1)),
    ])] if haptics else []
    product = [node('product', [ph()] + product_props, product_kids)] if product_props else []

    miatoll_touch = []
    if novatek_fw is not None:
        fw = open(novatek_fw, 'rb').read()
        miatoll_touch = [node('bergamota-miatoll-touch', [
            ph(),
            ('compatible', cstr('bergamota,miatoll-touch')),
            ('novatek-firmware', fw),
        ])]
        print(f'novatek-firmware: {len(fw)} bytes from {novatek_fw}', file=sys.stderr)

    if tsens:
        # The two temperature sensor blocks (stock device tree: tsens@c222000, tsens@c223000), for SweetTSENS: it only
        # reads, and only with sweettsens=N. reg: measured values (TM), then the control block (SROT).
        for n, tm, srot in ((0, 0xc263000, 0xc222000), (1, 0xc265000, 0xc223000)):
            arm_io.children.append(node(f'tsens{n}', [
                ph(), ('compatible', b'qcom,tsens24xx\0'), ('sweet,block', u32(n)),
                ('reg', u64(tm - SOC_BASE, 0x200, srot - SOC_BASE, 0x8)),
            ]))

    # launchd starts wifid only when there is a node with the device_type "wlan" (its _LimitLoadToDeviceTree);
    # the kernel's en0 (flame_wlan) answers it (found by ios-flame).
    if wlan:
        arm_io.children.append(node('wlan', [
            ph(),
            ('device_type', cstr('wlan')),
            ('compatible', cstr('flame,wcn3990')),
        ]))

    # bluetoothd starts only when this node has local-mac-address; 3 = H4BC, the value of a real iPhone X. The
    # kernel's driver (bsd/dev/sweet_bt.c, sweetbt=1) takes the chip's firmware from here; joyeuse's chip reports ROM version 0x32 (DC28088/ios-sweet).
    if bt_fw is not None:
        fw = [(f'fw-{f}', open(os.path.join(bt_fw, f), 'rb').read()) for f in ('crbtfw32.tlv', 'crnv32.bin')]
        arm_io.children.append(node('bluetooth', [
            ph(),
            ('device_type', cstr('bluetooth')),
            ('compatible', cstr('bluetooth,wcn3990')),
            ('local-mac-address', BT_ADDRESS),
            ('transport-encoding', u32(3)),
            ('transport-speed', u32(3000000)),
            ('vendor-id', u32(0x05ac)),
            ('product-id', u32(0x12a0)),
        ] + fw))
        print(f'bluetooth firmware: {[len(d) for _, d in fw]} bytes from {bt_fw}', file=sys.stderr)

    extra = []
    if adreno_fw is not None:
        extra.append(adreno_node(adreno_fw))
    if rig_script is not None:
        extra.append(rig_node(rig_script))

    # Identity of the iPhone X whose userland runs here: compatible[0] is
    # hw.model/hw.target (D22AP), model is hw.machine/hw.product
    # (iPhone10,3). 'xiaomi,sweet' stays for SweetPlatformExpert matching;
    # miatoll adds its own name after it (see DEVICES).
    return node('device-tree', [
        ph(),
        ('compatible', b''.join(cstr(s) for s in dev['compat'])),
        ('model', cstr('iPhone10,3')),
        ('target-type', cstr('D22')),
        ('target-sub-type', cstr('D22AP')),
        ('manufacturer', cstr('Apple Inc.')),
        ('#address-cells', u32(2)),
        ('#size-cells', u32(2)),
    ], [chosen, defaults, cpus, arm_io, fbcon, buttons] + product + ([] if qemu else [ufs]) + miatoll_touch + extra)


if __name__ == '__main__':
    argv = sys.argv[1:]
    out = argv.pop(0)

    def flag_value(name):
        if name not in argv:
            return None
        i = argv.index(name)
        argv.pop(i)
        return argv.pop(i)

    device = flag_value('--device') or 'sweet'
    if device not in DEVICES:
        raise SystemExit(f'unknown --device {device!r}, want one of {sorted(DEVICES)}')
    qemu = '--qemu' in argv
    highmem = '--highmem' in argv
    dump = '--dump' in argv
    wlan = '--wlan' in argv
    haptics = '--haptics' in argv
    tsens = '--tsens' in argv
    phys_s, mem_s = flag_value('--phys'), flag_value('--mem')
    phys = int(phys_s, 0) if phys_s else None
    mem = int(mem_s, 0) if mem_s else None
    novatek_fw = flag_value('--novatek-fw')
    bt_fw = flag_value('--bt-fw')
    adreno_fw, rig_script = flag_value('--adreno-fw'), flag_value('--rig-script')
    if (phys_s or mem_s) and not highmem:
        print('warning: --phys/--mem only apply with --highmem', file=sys.stderr)
    root = build(qemu=qemu, highmem=highmem, device=device, phys=phys, mem=mem, novatek_fw=novatek_fw,
                 adreno_fw=adreno_fw, rig_script=rig_script, wlan=wlan, haptics=haptics, bt_fw=bt_fw, tsens=tsens)
    blob = adt.serialize(root)
    open(out, 'wb').write(blob)
    if dump:
        adt.dump(adt.parse(blob)[0])
    win = (phys, mem) if phys is not None or mem is not None else None
    print(f'{out}: {len(blob)} bytes (device={device} highmem={highmem} override={win})',
          file=sys.stderr)
