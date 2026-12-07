# 5420Xnu: iOS 9.3.5 on the Samsung Galaxy Tab S 10.5 (Exynos 5420)

Apple's XNU kernel and the unmodified iPad 2 (`iPad2,2`, `13G36`) iOS 9.3.5 userspace, running natively from eMMC on
the **Samsung Galaxy Tab S 10.5 LTE (SM-T805, `chagallte`, Exynos 5420)**, booted by
[lk2nd for Exynos 5420](https://github.com/exynos5420-legacy/lk2nd).

This is a port of **[m0xnu](https://github.com/square3ang/m0xnu) by square3ang**, which first booted iOS 9.3.5 on
the Exynos 4412 Galaxy S3. Everything here grew out of m0xnu: the kernelcache patcher, the shim design, the
IOMobileFramebuffer / IOAudio2 / Apple80211 integration, the GL bundle glue, and the ad-hoc code signer. m0xnu's
complete history is this repository's history. Its original Exynos 4412 tree is kept unchanged in
[`legacy/m0xnu-exynos4412/`](legacy/m0xnu-exynos4412/). Please credit and star the original.

No Apple, Samsung or Broadcom binaries are in this repository. You need your own copies of the iPad2,2 9.3.5 IPSW
and the tab's stock Android `system.img`. Firmware keys are the public ones from The Apple Wiki.

## Status

| Hardware | State | How |
|---|---|---|
| Boot | Works | lk2nd `fastboot boot` of a relocator + XNU image (`tools/mkxnu5420.py`) |
| CPU | Works, 1 core (`cpus=1`) | A15 DVFS 800/1600 MHz (touch-driven governor, thermal guard); SMP still corrupts userspace |
| Display | Works | FIMD1 command-mode panel, IOMobileFramebuffer hooks, 2560x1600 landscape (`disp.c`) |
| GPU | Works | Mali-T628 via Mesa Panfrost (Gallium) as an iOS GLEngine bundle; zero-copy IOSurfaces |
| Storage | Works | SYSTEM = read-only rootfs (`md0`), USERDATA = journaled `/var` (`md1`) |
| Touch | Single touch works | Synaptics RMI4 over I2C0 -> `exytouchd` HID bridge. Multitouch: not yet |
| Buttons | Work | Home, Power (sleep/wake), Volume +/- with HUD; book cover = sleep/wake |
| Audio | Works | WM5102 over SPI + I2S0/IDMA, native IOAudio2Device (speaker/headphones) |
| Wi-Fi | Works | BCM4354 over SDIO, en0 + Apple80211 for Settings, host WPA2-PSK, DHCP; Safari loads HTTPS pages |
| Battery | Works | MAX17050 gauge + MAX77888 charger as IOPMPowerSource (percentage, charging) |
| RTC | Works | S2MPS11 RTC (set it once with `mon.py settime`) |
| Sensors | Read, not passed to iOS | BMA255, BMG160, AK09911C, CM3323, hall switch (`sensors.c`) |
| Jailbreak | Partial | Cydia bootstrap pre-installed and trusted; root is still read-only |
| Bluetooth, cameras, cellular | Not done | |

The development log with every finding, address and dead end is [`docs/DEVLOG.md`](docs/DEVLOG.md).

## How it works

- **`tools/mkxnu5420.py`** takes the decrypted iPad 2 kernelcache and device tree and produces a boot image:
  - patches the kernel and device tree, and links the shim into free kernel text and data;
  - builds a trust cache from the ad-hoc signed binaries;
  - adds a trampoline that sets up the Exynos 5420 (GIC, MCT, watchdog);
  - starts the `cpu1mon` debug monitor on core 1;
  - copies the Wi-Fi firmware to reserved RAM.

  The relocator stub makes the result bootable by lk2nd's `fastboot boot`.
- **`xnushim5420/`** holds the hardware drivers, linked into the kernel. Several of them build the tab's
  BSD-2-Clause-Patent UEFI/Windows driver cores (in `uefi/Drivers/`) unchanged. The rest:

  | File | Role |
  |---|---|
  | `shim.c` | interrupts, timers, eMMC `md` devices, AMFI and trust cache |
  | `disp.c` | display |
  | `gpu.c` + `mali/` | Mali GPU and its IOKit user client |
  | `touch.c` | touch, buttons, PMIC access, RTC |
  | `battery.c` | battery and charger |
  | `cpufreq.c` | CPU DVFS |
  | `audio.c` + `audiohw.c` | audio |
  | `wifi.c` + `wlan.c` | Wi-Fi |
  | `sensors.c` | sensors |
- **`gpu/ios-gl/`** is `Mali400GLDriverEX.bundle`: m0xnu's GLEngine glue with Mesa Panfrost behind it.
  - `gpu/mesa-26.2.4-exynos5420-ios9.patch` holds the T628 fixes and the iOS 9 build changes.
  - `gpu/toolchain/` holds the clang + ld64 wrappers.
- **`iosbin/exytouchd.c`** runs on the iPad side as launchd's keybag boot task. It reads `kern.exytouch` and feeds
  touches and buttons to backboardd through an IOHIDUserDevice. It also logs process and interface lists.
- **`cpu1mon/`** is a bare-metal USB debug monitor on CPU core 1, next to iOS. It speaks fastboot with serial
  `cpu1mon` and survives kernel panics. `cpu1mon/host/mon.py` reads the kernel log, framebuffer and memory, pokes
  registers, fakes touches and keys, switches the screen off and reboots.
- **`scripts/mkrootfs.py`** turns the IPSW into `rootfs-exy.raw` (SYSTEM) and `var-exy.raw` (USERDATA).
  - Every change against the stock rootfs is listed in its `apply_rootfs()`.

## Host requirements (Linux)

- `arm-none-eabi-gcc` / `binutils` (shim, cpu1mon), `clang`, `lld`, `llvm-ar`, `llvm-objdump`
- `meson`, `ninja`, `python3-mako` (Mesa); Mesa's host tools `mesa_clc` and `vtn_bindgen2` from the same
  patched tree built natively (`-Dmesa-clc=enabled -Dinstall-mesa-clc=true -Dprecomp-compiler=enabled
  -Dinstall-precomp-compiler=true`), on `PATH`
- **ld64** from [cctools-port](https://github.com/tpoechtrager/cctools-port) at `build/bin/ld64` (or `LD64=`)
- **Zig 0.17.x** (only its bundled Darwin libc headers): `ln -s <zig dir> build/zig` (or `ZIG_LIB=`)
- **xpwn** (`dmg` and `hfsplus` tools) for the encrypted rootfs DMG and HFS-compressed files: `XPWN=<xpwn build dir>`
- `hfsprogs` (`mkfs.hfsplus`) and a kernel with `hfsplus` (loop mounts, needs root)
- `android-tools` (`simg2img`, `fastboot`), `e2fsprogs` (`debugfs`), `heimdall`
- Python 3 with `cryptography`, `numpy`, `Pillow` (and `capstone` for the analysis scripts)

## Build

```sh
git clone https://github.com/exynos5420-legacy/5420Xnu && cd 5420Xnu

# 1. Mesa (Panfrost for the Mali-T628), static libs for the GL bundle
gpu/build-mesa.sh                 # clones mesa-26.2.4, applies the patch, builds build/mesa-ios9

# 2. iOS-side binaries (ad-hoc signed; their cdhashes go into the kernel trust cache)
gpu/ios-gl/build.sh               # build/ios-gl/Mali400GLDriverEX.bundle + mali_gld.cdhash
iosbin/build.sh                   # build/iosbin/exytouchd + exytouchd.cdhash
make -C cpu1mon                   # cpu1mon/cpu1mon.bin

# 3. Firmware, rootfs and /var from the IPSW (root: loop mounts)
sudo -E XPWN=/path/to/xpwn/build python3 scripts/mkrootfs.py \
     --ipsw iPad2,2_9.3.5_13G36_Restore.ipsw \
     --stock-system /path/to/stock/system.img \
     --jailbreak                  # optional: Cydia bootstrap (downloads Legacy-iOS-Kit's freeze.tar.gz, 8 MB)

# 4. Boot image
scripts/build-image.sh            # build/xnu-dev-boot.img
```

`mkrootfs.py` writes:
- `build/fw/kernelcache.k94.935.macho` and `build/fw/DeviceTree.k94ap.bin`
- `build/fw/wifi.pack`, the BCM4354 firmware and NVRAM from the stock image
- `build/rootfs-exy.raw` and `build/var-exy.raw`
- `build/cdhash/*.cdhash` for the re-signed launchd, wifid and the bootstrap

## Install

You need a tab on stock firmware that you can flash in download mode. Keep a backup of EFS.

1. **lk2nd.** Build [exynos5420-legacy/lk2nd](https://github.com/exynos5420-legacy/lk2nd) (target
   `lk2nd-chagalllte`). Then in download mode (Vol- + Home + Power, confirm with Vol+):
   ```sh
   heimdall flash --BOOT build-lk2nd-chagalllte/lk2nd-chagalllte-boot.img
   ```
   The tab reboots into lk2nd's fastboot (`fastboot devices`).
2. **SYSTEM and /var** (from lk2nd; lk2nd writes big raw images directly):
   ```sh
   fastboot flash system   build/rootfs-exy.raw   # ~140 s
   fastboot flash userdata build/var-exy.raw      # ~290 s; this replaces Android's userdata
   ```
3. **Boot iOS.** The image is never flashed; lk2nd stays in BOOT:
   ```sh
   scripts/boot.sh build/xnu-dev-boot.img
   ```
   The script waits for `cpu1mon` and switches the boot watchdog off. The home screen appears after about 2 minutes.
   Set the clock once with `python3 cpu1mon/host/mon.py settime`.

**Wi-Fi MAC.** Export `WIFI_MAC=xx:xx:xx:xx:xx:xx` with your tab's own address (`efs/wifi/.mac.info` from an EFS backup)
for both `scripts/mkrootfs.py` and `scripts/build-image.sh`. Without it, a locally administered placeholder is used.

To get back to lk2nd from a running iOS, run `python3 cpu1mon/host/mon.py reboot bootloader`.

**Back to stock for charging.** iOS draws more than a PC USB port supplies:
```sh
STOCK_FW=/path/to/stock scripts/charge.sh
```
It flashes the stock system from lk2nd, then the stock BOOT through download mode, and never touches userdata.

## Debugging with cpu1mon

```sh
M="python3 cpu1mon/host/mon.py"
$M log                      # follow the kernel / shim / exytouchd log live
$M fb shot.png              # screenshot of the scanout buffer
$M status; $M peek 13400c00 16; $M poke <pa> <value>
$M tap 2318 880; $M swipe 2000 800 400 800; $M key home; $M pinch 1280 800 100 600
$M screen off|on; $M wdt off; $M settime; $M reboot [bootloader|edl]
$M sym exy_batt 64          # any shim symbol (build/syms.txt from scripts/syms.sh)
```
`scripts/dump.py` prints the shim counters and the tail of the kernel log.

## Layout

```
tools/        mkxnu5420.py (image builder), codesign.py (m0xnu), extract_kc.py
xnushim5420/  kernel-side drivers linked into the kernelcache
uefi/Drivers/ the tab's UEFI driver cores the shim builds unchanged (BSD-2-Clause-Patent)
gpu/          GL bundle sources, Mesa patch, cross toolchain wrappers, build-mesa.sh
iosbin/       exytouchd (touch/buttons bridge, runs on iOS)
cpu1mon/      core-1 USB debug monitor + host tool
scripts/      mkrootfs.py, build-image.sh, boot.sh, charge.sh, analysis helpers (dscref, kmeta, machodis, ...)
docs/         DEVLOG.md (full development log)
legacy/       m0xnu's original Exynos 4412 tree
```

## Known issues

- **One CPU.** With `cpus>1`, early userspace dies (TLB/ASID problem on the A15); see DEVLOG "SMP".
- **No multitouch.** The keybagX boot task has no bootstrap port and can't reach backboardd's HID event system,
  so touches go through raw HID reports, which iOS turns into a single finger. `--touch-daemon` runs an
  experimental second instance in the system domain.
- **Flat gray dock.** SpringBoard's blurred-wallpaper backdrop isn't rendered by the GL path yet.
- **Root is read-only.** iOS refuses `mount -uw /` (the classic remount patch is still missing), so Cydia can't
  install packages yet.
- **Wi-Fi workaround.** wifid is still patched to skip configd's en0 check. It was needed while configd stalled (no
  `IOPlatformUUID`, now published by the shim, as in m0xnu) and may no longer be required.
- **No sensor data in iOS.** The sensors aren't wired to Apple's embedded sensor drivers.
- **Cydia icon missing on an existing /var.** installd validates /Applications apps with libmis and logs
  "No code signature found" for Cydia, so LaunchServices never lists it. `mkrootfs.py --jailbreak` now passes
  AllowAdHocSigning (patched installd) and thins Cydia to its signed 32-bit slice; that is not enough yet.

## Credits

- **[m0xnu](https://github.com/square3ang/m0xnu)** by square3ang: the iOS-on-Exynos foundation this port is built on.
- [lk2nd](https://github.com/msm8916-mainline/lk2nd) and its Exynos 5420 port,
  [exynos5420-legacy/lk2nd](https://github.com/exynos5420-legacy/lk2nd).
- [Mesa](https://mesa3d.org) Panfrost; [cctools-port](https://github.com/tpoechtrager/cctools-port);
  [xpwn](https://github.com/planetbeing/xpwn); The Apple Wiki for the firmware keys;
  [Legacy-iOS-Kit](https://github.com/LukeZGD/Legacy-iOS-Kit) for the Cydia bootstrap.
- Samsung's open-source kernel for the board data.

## License

GPL-3.0, as m0xnu ([LICENSE](LICENSE)). `uefi/Drivers/`, `xnushim5420/mali/` and `cpu1mon/udc-dwc3.c` keep their
own licenses (BSD-2-Clause-Patent / lk's MIT-style), noted in their headers.
