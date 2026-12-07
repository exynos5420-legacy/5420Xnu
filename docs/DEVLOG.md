> Development log of the Exynos 5420 port, kept as written during bring-up (newest sections last).
> Paths like `work/...`, `ipsw/extracted/...` or `~/exynos5/...` refer to the original development tree; in this
> repository the equivalents are `scripts/`, `build/fw/` and `uefi/Drivers/` (see README).

# iOS on chagallte — Handoff Document

## Project Goal
Port iOS 9.3.5 (iPad 2) to Samsung Galaxy Tab S 10.5 (chagallte, Exynos 5420) using m0xnu's binary shim approach. Phase 2: compile own XNU kernel from ~/qsd8k HD2 sources for iOS 10.

## Critical Discovery This Session

**iPad 2 (k94) vs iPhone 4S (n94) iOS 9.3.5 kernelcache comparison:**

| Segment | Result |
|---------|--------|
| __TEXT | **12 bytes differ** — ONLY Mach-O header metadata (PRELINK_TEXT/INFO size fields) |
| __DATA | **BYTE-FOR-BYTE IDENTICAL** |
| __KLD, __LAST, __LINKEDIT, __PRELINK_STATE | **IDENTICAL** |
| __PRELINK_TEXT | Different size (n94=0xcf5000, k94=0xd35000). Kexts at different offsets |
| __PRELINK_INFO | Different size/offset (follows PRELINK_TEXT) |

**What this means:**
- ALL core kernel addresses from m0xnu work as-is for iPad 2 (every HOOK, AMFI patch, TBD_OPS, TIMER_INIT_SITE, USER_FAULT_SITE, etc.)
- ALL __DATA addresses are correct (CPU_DATA_ENTRIES_PTR, MDEV, mdevbdevsw, AMFI sites)
- ONLY kext-specific things in __PRELINK_TEXT need re-derivation

## What Needs Re-Derivation for iPad 2

### 1. DRV_AREA (AppleVXE380 __text section)
- **iPhone 4S (n94):** `0x81100a48..0x81124ef8` (148 KB)
- **iPad 2 (k94):** `0x810e6a48..0x8110aef8` (148 KB, same size, shifted -0x1A000)

### 2. VTABLE_HOOKS in PRELINK_TEXT
These are the vtable slot addresses + their original values. The SLOT ADDRESSES differ because kexts load at different VAs in k94:

**Must find iPad 2 equivalents for:**
```
AIC::readReg    slot  — n94: 0x80f0c420 val=0x80f0b5a9  — k94: DIFFERENT (0x00000000 at that addr)
AIC::writeReg   slot  — n94: 0x80f0c424 val=0x80f0b5c1  — k94: DIFFERENT
Audio::getWorkLoop    — n94: 0x80b122cc val=0x80333951  — k94: DIFFERENT
Audio::startIO        — n94: 0x80b12440 val=0x80b0ef21  — k94: DIFFERENT
Audio::stopIO         — n94: 0x80b12444 val=0x80b0ef6d  — k94: DIFFERENT
Audio::setControlValue— n94: 0x80b1246c val=0x80b0f381  — k94: DIFFERENT
(+ all other Audio vtable entries at 0x80b124xx)
```

**These are SAME between n94 and k94 (same bytes at same offset):**
```
ARMCPU::quiesceCPU    — 0x80579038 val=0x8054cb9d  ✓ SAME
ARMCPU::startCPU      — 0x8057903c val=0x8054cbcd  ✓ SAME
mdevbdevsw.d_strategy — 0x80404908 val=0x800d4461  ✓ SAME (in __DATA)
```

### 3. PRELINK_INFO metadata
- **n94:** VA=0x811ac000, size=0xac000
- **k94:** VA=0x811ec000, size=0xa8000
- DRV_KEXT_MATCH strings ("vxe,s5l8940x", "vxe,s5l8945x") need to be found at k94's PRELINK_INFO offset

### 4. disp.c IOKit symbol FIXMEs
These addresses (iomfb_swap_complete, iomfb_vbl_notify, etc.) point to IOMobileFramebuffer kext code — will be at different addresses in k94.

## What's Confirmed Working As-Is

From mkxnu.py, these all work unchanged for iPad 2:
```python
STUB_AREA = (0x800c5110, 0x800c6000)  # verified zeros in k94
HDR_AREA = (0x80001a20, 0x80002000)   # verified zeros in k94
TIMER_INIT_SITE = 0x80388958          # in __TEXT, identical
TIMER_INIT_ORIG = bytes.fromhex("42f214016ff0004242...")  # same bytes
AMFI_BOOTARG_GATE = 0x80764fec        # in __TEXT
AMFI_TC_INIT_SITE = 0x807650da        # in __TEXT
TBD_OPS = 0x803f5790                  # in __DATA, identical
TBD_OPS_ORIG = pack("<4I", 0x800c8bcc, 0x800c8be0, 0x800c8c0c, 0x800c8c20)  # same
USER_FAULT_SITE = 0x800ccbc2          # in __TEXT
VM_FAULT_INTERNAL = 0x800792c5        # in __TEXT

# ALL HOOKS dict entries (serial_putc, PE_cpu_signal, conslog_putc, 
# PEGetGMTTimeOfDay, PESetGMTTimeOfDay, getUTCTimeOfDay, setUTCTimeOfDay,
# AppleARMPE::get/setUTCTimeOfDay, pe_serial putc, PEHaltRestart)
# — all in __TEXT, all identical
```

## Completed

1. **AIC vtable in iPad 2** — DONE: slot=0x80eff420/0x80eff424, kext shifted -0xD000 from n94
2. **IOAudio2Device vtable in iPad 2** — DONE: IOAudio2Family shifted -0x1cd000, all 13 slots verified
3. **DRV_AREA** — DONE: `(0x810e6a48, 0x8110aef8)`
4. **PRELINK_INFO** — DONE: VA=0x811ec000, size=0xa8000, DRV_KEXT_MATCH strings found
5. **mkxnu5420.py** — DONE: `tools/mkxnu5420.py` with all iPad 2 + Exynos 5420 addresses
6. **iPhone 4S IPSW** added to `ipsw/iphone4s_gsm/` for cross-reference
7. **xnushim5420 compilation** — DONE: all stub files created, compiles clean
8. **iPad 2 DeviceTree** — DONE: `ipsw/extracted/ipad2_935/DeviceTree.k94ap.bin` (K94AP/iPad2,2)
9. **--disp mode kext addresses** — DONE: all verified against k94 binary
   - AppleKeyStore: shift -0x6000 (all AKS patches + function hooks verified)
   - IOSurface: NO shift (unchanged between n94/k94)
   - IOMobileGraphicsFamily: shift -0x1c3000 (CLCD vtables, IOMFB funcs verified)
   - AppleH4PCLCD: shift -0x1c3000
   - IMGSGX543: shift -0x1c3000 (SGX/Mali vtables verified)
   - cprotect patches: in __TEXT (identical, no shift)
   - AKS Speck-CBC crypto, key wrap/unwrap ported to disp.c with shifted aks_iomalloc
10. **--gpu mode** — DONE: SGX->Mali vtable patches with shifted addresses
11. **Full build passes** — `mkxnu5420.py`, `mkxnu5420.py --disp --gpu --fb` both produce 19MB xnu.bin

## Session 2026-12-06: first XNU boot on chagallte

**Boot flow:** tab in DL mode -> `heimdall flash --BOOT ~/n1memeline/lk2nd-v1awifi/build-lk2nd-chagalllte/lk2nd-chagalllte-boot.img`
(lk2nd stays in BOOT across WDT resets) -> `python3 tools/mkxnu5420.py --fb --bootimg` -> `fastboot boot out/xnu-boot.img`.
Post-mortem: DRAM survives the WDT reset; read shim RAM from lk2nd with `fastboot oem debug dump <pa> <size>` + `fastboot get_staged`.
Shim symbol PAs = VA - 0x60000000 (data layout moves between builds; regenerate the symbol list from build_shim()).

**Fixes made (all needed on 5420, not on 4412):**
1. sboot hands over NON-SECURE: GIC IGROUPR is RAZ/WI, no FIQ. Timer can't be FIQ. Now the MCT local timer
   (SPI 120..123 = GIC ID 152..155, NOT PPI 28) arrives as IRQ: `exy_irq_entry` (fiq.S) replaces ExceptionVectorsTable
   irq slot 0x803e605c, peeks GICC_HPPIR and routes the timer to fleh_decirq (0x800c6ae0); fleh_decirq's
   `blx rtclock_intr` (0x800c6c08) -> `exy_decirq` (clears MCT L_INT_CSTAT, then rtclock_intr 0x800cb74c).
2. AIC ext int 120..123 alias GIC 152..155: AppleInterruptController::start masks/retargets all ext ints. aic_bits() and
   the AIC_TARGET write path now refuse to touch the MCT IDs (retargeting to 0 silently killed the timer).
3. exy_putc cleans each log byte to DRAM (dirty L2 lines are lost on WDT reset).

**Result:** iPad2,2 9.3.5 kernel boots through corecrypto FIPS POST, IOKit (S5L8940XIO, AIC, AppleKeyStore,
IOSurface, backlight), BSD network init, then idles "Waiting on IOMedia Apple_HFS" (no root given). Timer ticks keep
running; WDT resets ~59s after boot by the shim's 35s-alive policy.

**Diagnostics currently compiled in (remove/trim later; .text gap is nearly full, .drv is NOT safe for early/IRQ code):**
undef/pabt/dabt vector taps + dabt ring (exy_exc_log), cpu_idle bail probes (0x800bd326/0x800bd32c -> exy_idle_bail_*),
exy_gic_watch, exy_idle_dbg. Note cpu_idle always bails (busy idle, cpu_data+0x30 = 0x80000000) - works but burns power.

### Later the same session: iPad 2 rootfs boots from eMMC

- iPad2,2 9.3.5 restore ramdisk decrypted to `ipsw/extracted/ipad2_935/restore_ramdisk.k94.935.hfs` (launchd +
  restored_external ran; restored waits forever for IONVRAM, which m0xnu deliberately never publishes).
- iPad2,2 9.3.5 rootfs (058-49210-036.dmg) decrypted with xpwn `~/qsd8k/xpwn/build/dmg/dmg extract ... -k <key>` to
  `ipsw/extracted/ipad2_935/rootfs.k94.935.raw` (1.93 GB HFSX) and written to the tab's SYSTEM partition
  (mmcblk0p18). heimdall fails on the raw image at 1%; working path: flash lk2nd, `fastboot boot`
  ~/n1memeline/out-chagalllte/recovery.img (LOS recovery), mount USERDATA, adb push, dd to p18, rm.
- `EMMC_SYSTEM_LBA = 327680` (sysfs start of p18). PIT "block offset" 5222400 is in different units: don't use it.
- Fixed uart0 DT reg: 0x02C20000 (= Exynos 5420 UART2 0x12C20000). The old 0x02810000 hung the panic printer on the
  TX-ready poll (log only showed "pD").
- Fixed emmc_idmac_xfer: split into 4 KiB transfers (one IDMAC descriptor holds <= 8191 bytes, the bounce buffer is
  64 KiB; large HFS reads overran it -> "zone_virtual_addr(): *pv_h=0" panic).
- Result: `mkxnu5420.py --fb --bootimg --emmc-root` -> launchd loads the system LaunchDaemons from the real rootfs;
  daemons run until the 35s WDT policy resets (~59s). Root is read-only: needs /private/var (m0xnu: blank HFS+ on
  USERDATA via --emmc-var; EMMC_USERDATA_LBA / EMMC_VAR_SECTORS still TODO). No display yet (--disp/--gpu untested).

### Night of 2026-12-06: normal boot with /var, kernel console on the panel

Current working command (lk2nd fastboot):
`python3 tools/mkxnu5420.py --fb --disp --bootimg --emmc-root --emmc-var --normal-boot --trust-cache <scratch>/launchd.cdhash --args "-v cpus=1 debug=0x8 serial=3 cs_enforcement_disable=1 amfi_get_out_of_my_way=1"`

On-device layout:
- SYSTEM (mmcblk0p18, LBA 327680): `ipsw/extracted/ipad2_935/rootfs-exy.raw` = iPad2,2 9.3.5 rootfs with
  `/private/etc/fstab` = `/dev/md0 / hfs ro 0 0` + `/dev/md1 /private/var hfs rw,nosuid,nodev 0 0` (fsck passes 0:
  fsck_hfs on rmd0 stalled), and `/sbin/launchd` with the embedded `keybag` boot task path changed to
  `/usr/libexec/keybagX` (skips keybagd --init, which reboots to recovery without systembag.kb), re-signed ad hoc
  with m0xnu/tools/codesign.py (ident com.apple.xpc.launchd, original entitlements); its cdhash goes to --trust-cache.
- USERDATA (mmcblk0p21, LBA 6103040): first 1 GiB = `ipsw/extracted/ipad2_935/var.raw`, journaled HFSX seeded
  from rootfs /private/var (two HFS-compressed plists recreated uncompressed). Must be journaled: crashes leave it
  dirty and a non-journaled /var then fails to mount (EINVAL).
- Writing images: lk2nd -> `fastboot boot ~/n1memeline/out-chagalllte/recovery.img` -> `gzip -1 -c img | adb shell
  'gzip -dc | dd of=/dev/block/mmcblk0pNN bs=4M'` (heimdall fails on the raw rootfs; userdata can't stage once it is HFS).

Gotchas found:
- Files on the iPad rootfs are HFS-compressed (decmpfs); Linux sees them as 0 bytes and editing in place keeps the
  compressed copy. Always delete + recreate. xpwn `hfsplus extract` decompresses (its `extractall` segfaults).
- Driver .c files use `section(".drv.text")` AND get `objcopy --prefix-alloc-sections=.drv`, producing
  `.drv.drv.text`, which shim.ld silently orphaned over live kernel code at 0x800c6000+ (AKS/CLCD hooks jumped into
  fleh_* -> wifid "undefined kernel instruction"). shim.ld now collects .drv.drv.*; build_shim fails on orphans.
- md raw device (/dev/rmdN) used mdevrw's RAM copy; now cdevsw read/write (0x80410030) -> physio(exy_md_strategy).
- Modifying a signed binary without re-signing panics in vm_fault (NULL+8) even with the AMFI boot-args.
- Command-mode panel: XNU's video console (FB 0x67000000) only shows after TRIGCON (0x144201A4) |= 3. exy_decirq
  now triggers every ~50 ms and the CPU0 decrementer is capped at 50 ms. Verified on camera: verbose console visible.
- Text gap (0x800c5110..0x800c6000) is full; idle/GIC diagnostics removed. New code -> .drv unless it must be a BL
  target from kernel text (±16 MB) or run in early/IRQ context.

Display status: exy_clcd_start in touch.c is a stub returning 0, so IOMobileFramebuffer never starts. m0xnu's
disp.c (reference) has the full FIMD/VSYNC/blit backend; porting it to FIMD1 command mode is the next display step,
but backboardd/CoreAnimation additionally needs a GLES driver: m0xnu's is Mali-400, the 5420 has Mali-T628.

### Morning 2026-12-06: iOS draws on the panel; touch + SMP in progress  (READ THIS FIRST)

**Current boot command** (tab in lk2nd fastboot):
```
python3 tools/mkxnu5420.py --fb --disp --bootimg --emmc-root --emmc-var --normal-boot \
  --trust-cache work/launchd.cdhash --wdt-sec 600 \
  --args "-v cpus=1 debug=0x8 serial=3 cs_enforcement_disable=1 amfi_get_out_of_my_way=1"
work/run.sh <tag> <frame_interval_s> <max_s>   # boots out/xnu-boot.img, webcam frames, waits, dumps
```
- `--wdt-sec N`: shim stops kicking the WDT after N s, so every run returns to lk2nd by itself
  (0 = never; then the user must hold Power+VolDown ~10 s).
- Durable tooling lives in `work/` (NOT /tmp - a power loss wiped the scratchpad once):
  `work/syms.sh` (shim symbol table -> work/syms.txt), `work/dump.py` (post-mortem: timer, disp log,
  eMMC, exception counts, kernel RAM log -> work/last.log), `work/run.sh`, `work/launchd.cdhash`,
  `work/launchd.signed`, `work/bin/ld64`, `work/iosbin/`. Webcam: /dev/video0 sees the tab (upside down).
- Writing images: lk2nd -> `fastboot boot ~/n1memeline/out-chagalllte/recovery.img`, then
  `gzip -1 -c img | adb shell 'gzip -dc | dd of=/dev/block/mmcblk0pNN bs=4M'` and verify by md5 readback.
  If adb says "insufficient permissions": `adb kill-server`. Use `sudo /bin/sh -c` style or plain
  `sudo cmd` with literal paths (the rm safety check blocks rm inside sh -c scripts with variables).

**Display - WORKS (IOMobileFramebuffer port, xnushim5420/disp.c):**
- exy_clcd_start runs real iomfb_start + 60 Hz VSYNC thread_call; exy_clcd_s278 skips Apple VRAM lookup;
  start_hardware reports 2560x1600 BGRA; swap_begin blits the IOSurface into sboot's FB 0x67000000
  (WC mapping) and pokes TRIGCON; vbl_gated_action completes swaps / VBL notifies.
- Command-mode panel: exy_decirq also triggers the panel every ~50 ms; CPU0 decrementer capped at 50 ms.
- Result: iOS boot UI (Apple logo + progress bar) renders. User confirmed.
- OPEN BUG "squished": the FIRST boot after a fresh /var rendered correctly (landscape, user photo); every
  later boot renders a portrait-ish layout stretched into 2560x1600. Hypothesis: something cached in /var on
  first boot (MobileGestalt main-screen geometry from the iPad 2 DT: product artwork-device-subtype 0,
  artwork-scale-factor 1 = 768x1024@1x) overrides the 2560x1600 IOMFB mode. User wants LANDSCAPE kept
  (do NOT rotate - a rotate+2x attempt was rejected and reverted). Next: find the cache (journaled /var -
  Linux can't see unreplayed journal; pull /var via recovery and grep raw), and either make the DT
  describe the panel (artwork-scale-factor 2 / matching subtype) or delete/override the cache.
  display-scale is 2 (as on the good boot).

**Userspace state:**
- rootfs-exy.raw (SYSTEM) now also has: /etc/syslog.conf, asl.conf rule (`> /dev/console format=bsd` +
  `? [<= Level notice] file /dev/console`) - neither produced console output yet; and the LaunchDaemons
  com.apple.security.{idskeychainsyncingproxy,cloudkeychainproxy,CircleJoinRequested} REMOVED (the IDS proxy
  crash-looped ~33k times, starving the single CPU).
- var.raw (USERDATA) seeded with HorizonSetup's markers (work/... population script was in /tmp - lost; it wrote
  launchd disabled.plist, migration plists incl. ByHost for UUIDs 54425349-4F53-4558-5935-343230303031 and
  00000000-..., data_ark.plist FactoryActivated, locale/SpringBoard prefs, containers/ dirs, root/Library/Logs 0777).
  NOTE: /var on the device now has live journal state - don't edit it from Linux; rewrite from var.raw if needed.
- Logs: userspace logs land in the ASL store on /var. Read them by pulling USERDATA raw and running
  `strings` on it (see this session: com.apple.datamigrator runs despite disabled.plist; hang reports show
  installd busy RebuildMapsForLaunchServices at background QoS -> progress bar = DataMigrator).
  The progress bar advances slowly (user saw ~1/4); 4000+ swaps over 15 min = UI alive.

**Touch - IN PROGRESS:**
- HW (vendor kernel board-chagall-input.c): Synaptics DSX RMI4, legacy I2C0 @0x12C60000 (GPB3[0]=SDA,
  GPB3[1]=SCL, func 2; GPIO bank 0x14010000+0xC0), addr 0x20, ATTN GPX1(6) (0x13400C20), supplies S2MPS11
  LDO24 (3.3V) + LDO32 (1.9V), both default OFF. PMIC is on HSI2C7 0x12CD0000 addr 0x66 (per mainline
  ~/n1memeline/chagallte/kernel-edit dts, where touch works) - NOT HSI2C4 as drivers.c says. L24CTRL=0x54,
  L32CTRL=0x5C, value = 0xC0 | (mV-800)/50 -> 0xF2 / 0xD6.
- xnushim5420/touch.c: polled s3c I2C0 master + RMI4 PDT probe (called once from exy_clcd_start, logs
  "EXYTOUCH:" lines). Result so far: START times out (r=-1). gate=ffffffff, gpb3con ok.
  tp1 (SYS_I2C_CFG bit0 cleared, i2ccfg=0): START still times out, IICSTAT stays 0xF0 after STOP
  -> bus lines held low, chip unpowered. tp2: touch.c now has polled HSI2C7 + pmic_ldo() enabling LDO24/32
  before the probe (logs hs7 regs, pmic id, ldo before->after, gpb3dat).
  tp3 WORKS: HSI2C7 needed pinmux gpb2-2/3 func 3 (sboot left gpb2con=0x1100); sboot's timing is fine.
  PMIC id 0x83; LDO24 0x32->0xF2, LDO32 0x14->0xD6; chip ACKs at 0x20. Page-0 PDT:
    0xE9 F34 q=1d c=00 ctl=09 d=00 | 0xE3 F01 q=21 c=1c ctl=0d d=04 irq=1 | 0xDD F12 q=3e c=00 ctl=12 d=06 irq=1
  NEXT: F12 register-presence parse (query 4..8) -> data1 finger objects (8 B each: type,xl,xh,yl,yh,z,wx,wy),
  poll ATTN GPX1(6), publish kern.exytouch. Touch runs: --wdt-sec 120.
  OLD NOTE: clear SYS_I2C_CFG bit0 (sysreg 0x10050000+0x234;
  bit n=1 routes channel n to HSI2C) so I2C0 uses the legacy controller; log IICCON/IICSTAT. Then if the
  chip doesn't ACK: implement HSI2C4 + S2MPS11 LDO24/LDO32 enable.
- Then: RMI4 F11/F12 finger reading in the shim, publish `kern.exytouch` sysctl (struct exy_touch_state
  {seq, chip, buttons, count, 5x{id,down,x,y,pad}} in iOS screen coords) via sysctl_register_oid
  0x802b3fa5 / sysctl_handle_opaque 0x802b460d / sysctl__kern_children 0x80412174 (IODelay 0x80329111).
- Userspace: work/iosbin/exytouchd.c (built + signed, cdhash 922f9a0d...; rebuild with work/iosbin/build.sh;
  NOTE it currently normalizes by 768x1024 - change IOS_W/IOS_H to the landscape mode), LaunchDaemon
  work/iosbin/com.exy.exytouchd.plist. Install to /usr/libexec/exytouchd + /System/Library/LaunchDaemons on
  rootfs-exy.raw and add `--trust-cache work/iosbin/exytouchd.cdhash`.
- iOS toolchain: clang --target=armv7-apple-ios9.0 + work/bin/ld64 (Apple ld64-274.2 from the HD2 trusty LXC
  rootfs, run with host libLTO) + m0xnu/tools/codesign.py. ld64.lld does NOT support armv7.

**SMP - NEXT after touch (user request):** ~/exynos5/uefi/Exynos5420Pkg/Drivers/MpParkDxe (MpParkDxe.c, Park.S)
boots cores 1-3: entry -> SYSRAM_NS+0x1C (0x0207301C), PMU ARM_CORE_CONFIGURATION(n)=0x10042000+n*0x80 = 3,
wait STATUS, sev; PMU index +4 if booted on cluster 1. shim exy_cpu_start already does this; fix
exy_smp_entry in fiq.S (still 4412 GIC/PPI28 FIQ setup), enable+target MCT L1..L3 (GIC 153..155) in
exy_timer_init, then boot with cpus=4 (dt_add_cpus).

**Progress bar stuck at ~1/4 - ROOT CAUSE FOUND (night 2026-12-06, run long1, cpus=1, 15 min):**
- Bar stays at ~1/4 from ~280 s to 845 s (frames work/long1_*.jpg). UI alive (3313 swaps).
- /var pulled with work/pullvar.sh -> work/var-long1.raw; CrashReporter logs extracted to work/long1-logs/.
  Stackshots symbolicated with work/symips.py (dyld cache, UUID->image), lockdownd call sites with work/callsite.py.
- Chain: DataMigrator (bug_type 288 "Migration time exceeded") thread blocked in lockdown_remove_value -> recv
  on the lockdownd socket; lockdownd's main thread blocked in mach_msg to MIG subsystem 1200 (id 1203) =
  FairPlay (com.apple.fairplayd); fairplayd.A1 crash-loops/exits (pids 88, 93, 108, 110, 200 ...), so the
  message never gets served. lockdownd also took ~3.5 min to generate its pairing keypair (RSA, 1 CPU).
- Why: launchd disabled.plist (seeded from m0xnu horizon.c) disables com.apple.fairplayd.H1 (iPhone 4S
  label); the iPad 2 rootfs ships com.apple.fairplayd.A1. m0xnu also NOPs waitForMatchingService("IOAESAccelerator").
- FIX APPLIED: rootfs-exy.raw: /System/Library/LaunchDaemons/com.apple.fairplayd.A1.plist moved to
  /System/Library/LaunchDaemons.disabled/ (loop mount; sudo allows mount/umount/cp/rm/mkdir, not mv),
  flashed to SYSTEM with work/flashpart.sh (md5 readback). Also seen: IDSKeychainSyncingProxy still jetsammed
  (per-process-limit) every ~10-30 s - something still launches it.
- RESULT long2 (after fairplayd fix, 15 min): bar moved past 1/4 to ~40% at 813 s (frames work/long2_*.jpg),
  26991 swaps. lockdownd no longer blocking. /var raw strings: 64k of 64k ASL lines are IDSKeychainSyncingProxy
  ("Failed IDSDaemonRequestConnection", log quota exceeded) - no launch plist references it (extracted all 254
  plists to ipsw/extracted/ipad2_935/LaunchDaemons-exy/); launched via XPC. rootfs-exy.raw: removed its
  executable (backup work/rootfs-removed/IDSKeychainSyncingProxy) - NOT yet flashed at time of writing.
- RESULT long3 (50 min, cpus=1): bar stuck at ~40% from ~800 s to 2980 s. DataMigrator still blocked in
  lockdown_remove_value; lockdownd main thread still in the same MIG send (msgh_id 1203 via stub at lockdownd
  0x25a00, obfuscated FairPlay-style client code). Subsystem 1200 servers on the rootfs (scan for MIG subsystem
  struct): fairplayd.A1, adid, absd, locationd, BTServer, CommCenter, voiced, itunesstored. absd
  (com.apple.absd, on-demand, not disabled) is the likely target, and it NEVER STARTS:
- ROOT CAUSE = single-CPU STARVATION. Stackshot work/long3-logs/stacks+com.apple.datamigrator-...160825.808.ips:
  ~24 xpcproxy (daemon launch trampolines, incl. on-demand services) + syslogd/misd/powerd/... all TH_RUN at
  base/sched priority 4 (QOS BACKGROUND/MAINTENANCE, darwinbg) with ~0 CPU time, while timed (20 s), wifid
  (19 s), accountsd (18 s), launchd (12.6 s), backboardd render (72 s @54) burn the core. timed/wifid/accountsd
  loop in xpc_pipe_routine (stackshot reasons: "timed out connecting to identityservicesd" - disabled by m0xnu's
  disabled.plist). m0xnu runs cpus=4 in production, so they never saw this.
  Kernel QoS table thread_qos_policy_params.qos_pri {0,4,4,20,31,37,46} is at VA 0x80393724 (file 0x392724),
  but no direct code refs found (movw/movt, literal, pc-rel scans) - not patched.
- EXPERIMENT long4: /var = journal-replayed var-long3 (work/hfsjreplay.py) with disabled.plist
  com.apple.identityservicesd=false (edited via Linux hfsplus after setting the clean-unmount bit; xpwn's rm
  corrupts the HFSX btree - don't use xpwn to write). Flashed as work/var-edit.raw. Real fix = working SMP.
- RESULT long4 (identityservicesd enabled, 30 min): bar ~38% -> ~80% by 284 s (camera x 299..410 of
  track 270..410, fills from the right), then static. timed/wifid/accountsd spin GONE. New reports:
  stacks+Setup (com.apple.purplebuddy failed to scene-create after 19.4 s, 8badf00d; main thread waits on
  accountsd via Accounts/AppleAccount semaphore) and stacks+MobileMail (same watchdog) -> SpringBoard is up and
  launching Setup.app. CPU hog now: backboardd thread com.apple.CoreAnimation.IOMFB.primary 170 s of ~280 s =
  our disp.c blit: full 2560x1600x4 = 16 MB word copy per swap into WC scanout + get_phys per page.
- FIX (long5): disp.c frame pacing - a swap within 250 ms (BLIT_MIN_TICKS) of the last blit stays pending and is
  blitted+completed from a later VSYNC tick (throttles CoreAnimation too); copy loop now 32-byte ldmia/stmia
  bursts. Old version: work/disp.c.before-pacing. work/run.sh takes IMG=... to boot another image.
- RESULT long5 (pacing, cpus=1, wdt 1500): PAST THE PROGRESS BAR. Frames 185 s..1506 s show the whole panel
  bright WHITE (camera overexposed, work/long5_0350.jpg) - most likely Setup.app's white welcome screen.
  At ~1671 s the panel went dark and the tab did NOT return to lk2nd (no fastboot/adb/USB at all, checked
  for >1 h after) - watchdog return failed or battery drained (night of runs + full-white screen).
  NEEDS a manual power-cycle (Vol-down+Home+Power -> lk2nd). Not yet known: what was on screen (camera exposure),
  why it went dark (iOS auto-lock/dim? SBAutoLockTime -1 was seeded) and why the wdt didn't fire.
  Next: lower camera exposure (v4l2-ctl exposure_auto=1, exposure_absolute) to read the screen; pull /var.
- SMP candidate fix staged (not yet tested): mkxnu5420.py patches PRRR movt at 0x800c73e0 (0x1f08022a ->
  0x1f0c022a, NS0=1) so Normal S=0 (user?) pages are shareable/coherent across cores. Test image
  work/xnu-smp-prrr-boot.img (cpus=4, wdt 300) is from BEFORE the disp.c pacing change.
- Note: RTC is a stub -> every boot starts 1969-12-31 16:00, crash log names collide across boots; xpwn
  hfsplus reads without journal replay (newest files can be missing/0 bytes).

**SMP status (session 2026-12-06 noon, runs smp1..smp9, all 2-min `--wdt-sec 120`):**
- FIXED: SYSRAM_PA was the 4412 value 0x02020000 (secure on 5420 -> external abort -> platform_error_handler
  panic). Now 0x02073000 (SYSRAM_NS, vector +0x1C, cpu state +0x28). exy_smp_entry: dropped 4412 PPI28/IGROUPR
  setup (NS: RAZ/WI); MCT L0..L3 (GIC 152..155) all enabled; exy_cpu_start re-SEVs until the core checks in.
  Result: cores 1-3 power up (PMU status 0x40303), enter exy_smp_entry, run XNU start_cpu (0x200c7010).
- Diagnostics in tree: exy_smp_entered/status/regs (entry + first-decrementer CP15 snapshot per core),
  exy_emmc_err (first failing/refused md request), undef tap saves user insn bytes; all printed by work/dump.py.
- Per-core CP15 identical to CPU0 once running (SCTLR 30c53c7d, ACTLR 40, NSACR 60c00, CPACR f00000,
  TTBR 2130404a, TTBCR 2, PRRR 1f08022a, NMRR 00210121). Kernel PTEs: Normal WBWA, S=1 (inner shareable), G.
- mkxnu5420.py patches (A9 ACTLR.FW broadcast does not exist on A15): InvalidatePoU_Icache 0x800bd0fc
  ICIALLU->ICIALLUIS; flush_core_tlb 0x800c8444 TLBIALL->TLBIALLIS; flush_core_tlb_asid 0x800c84a0
  TLBIASID->TLBIASIDIS. Harmless for cpus=1. Did NOT fix SMP.
- STILL BROKEN (cpus=2 and cpus=4): early userspace dies (mount / launchd: SIGSEGV, SIGILL, SIGBUS,
  varies per run) -> launchd "Boot task failed: fstab". eMMC reads verified correct vs image (checksums).
  Each run mount also issues a refused write to md0 sector 0x150 (= rootfs journal header, offset 172032):
  i.e. mount tries to remount / rw (corrupted args?). One user fault had pc=0x800c8840 = inside copyout
  (user TTBR0/ASID swapped in) faulting on its own kernel text page -> TLB/ASID state on that core wrong.
  Kernel has CLREX on exception return; IRQ entry does not depend on sp_irq.
  Next ideas: check user pmap PTEs for nG (global user entries would leak between processes on other cores),
  the TTBR0/CONTEXTIDR swap order in copyin/copyout/switch (A15 speculative walks; ARM recommends reserved-ASID
  sequence), A9-geometry set/way loops (0x800bd130.., 0x800c7344: 32B lines, 4 ways) used for coherency,
  IPI (SGI0) delivery/handling on secondaries.
- dyld shared cache extracted: ipsw/extracted/ipad2_935/dyld_shared_cache_armv7 (for user pc lookup).

**Other fixes made this session (all in tree):** .drv.drv.* orphan sections (shim.ld + build check);
md raw device via physio; journaled /var; launchd keybag task path -> keybagX, re-signed + trust cache;
idle/GIC diagnostics removed (text gap full: new code -> .drv unless BL target / IRQ / early context);
eMMC IDMAC 4 KiB chunks; uart0 -> 0x02C20000.

## Next Steps (In Order)

0. Boot with a ramdisk (`--ramdisk`, rd=md0) to get past root mount; extend/disable the 35s WDT policy for long runs.

1. **Adapt lk2nd** to load patched kernelcache (replaces U-Boot FIT boot)
2. **Test basic boot** — mkxnu5420.py --stop first, then full boot with ramdisk
3. **Fix taps.S FIXME addresses** — console log tap stubs still have placeholder addresses

## File Locations

```
~/exynos5/chagallte/ios/xnushim5420/     — 5420 shim code (shim.c, fiq.S, taps.S, disp.c, drivers.c, shim.ld)
~/exynos5/chagallte/ios/m0xnu/           — original m0xnu project (reference)
~/exynos5/chagallte/ios/m0xnu/fw/        — downloaded iPhone 4S firmware (kernelcache.n94.macho)
~/exynos5/chagallte/ios/m0xnu/tools/     — mkxnu.py, fw.py, xnushim/ (original iPhone 4S shim)
~/exynos5/chagallte/ios/ipsw/extracted/  — extracted iPad kernelcaches:
  ipad2_935/kernelcache.k94.935.macho    — TARGET KERNEL (19,177,472 bytes)
  ipad2_613/kernelcache.k94.613.macho
  ipad4_1034/kernelcache.ipad3b.1034.macho
  ipad4_613/kernelcache.p102.613.macho
~/exynos5/chagallte/ios/ipsw/keys/       — saved Apple Wiki firmware key pages (HTML)
~/exynos5/chagallte/ios/tools/           — platform_5420.py, platform_4412.py
~/qsd8k/                                 — HD2 iOS tools (xpwn, iBoot, XNU source for Phase 2)
```

## Firmware Keys
```
iPad2,2 9.3.5:  IV=56d2464baa039e7255f59883a4976333 Key=1f320c913017fa329c9766c72e059b856f3f2cb61a57375e9435b0fdf4d385c7
iPad2,2 6.1.3:  IV=c3e3ba1bb5627935d508c9fdf2490eba Key=c835455a98365c5c0dda77348109a0e88faea4e4d879a0f07a4bece7b4cc64ac
iPad3,5 6.1.3:  IV=13c170f0d635d95f44604f4113d861bd Key=a7855beac303c7b2ad5da302495e509e1c3ea94f254b185905559e51663a3f71
iPad3,5 10.3.4: UNENCRYPTED
```

## Exynos 5420 Key Addresses (for shim.c)
```
MCT       = 0x101C0000
GICD      = 0x10481000
GICC      = 0x10482000
PMU       = 0x10040000
WDT       = 0x101D0000
MSHC ch0  = 0x12200000
FIMD1     = 0x14400000
SYSRAM_NS = 0x02073000 (boot vector at +0x1C)
DRAM      = 0x20000000 (not 0x40000000 like 4412)
```

## Strategy
Phase 1: iPad 2 iOS 9.3.5 via binary shim (m0xnu approach) → boot on Tab S
Phase 2: Port XNU source from ~/qsd8k HD2 to Exynos 5420 → compile own kernel for iOS 10

**long6 / USB-after-WDT (2026-12-06 09:10):** long6 (pacing, cpus=1): white from 119 s, black from 219 s, lk2nd menu
on screen from ~1313 s but NO USB enumeration at all (host kernel log shows no connect since 07:35; re-authorizing
host bus usb1 did not help). Same as long5. Shim never touches USB/MUIC, so suspect battery drain from long
full-white runs (USB bus power < panel draw) -> needs manual power-cycle/charge. Prefer short runs (wdt <= 300).
Pipeline waiting: work/onreturn.sh (dump long6 -> work/var-long6.raw -> SMP run smp10 with
work/xnu-smp-prrr-boot.img = cpus=4, wdt 300, current disp.c). work/xnu-long6-boot.img = cpus=1 long6 build.
rootfs-exy.raw with the IDSKeychainSyncingProxy removal is still NOT flashed to p18.

## Session 2026-12-06 afternoon: Hello screen, Setup.app removed, touch plumbing, lockscreen freeze

- Reflashed rootfs-exy.raw (p18) + work/var-edit.raw (p21). cpus=1 300 s run reached the iOS 9 "Hello / slide to set
  up" screen (landscape, correct). Setup.app then REMOVED from rootfs -> boots to the lockscreen.
- Touch (xnushim5420/touch.c, full version; work/touch.c.bak-probe = old probe-only): RMI4 register-descriptor
  parse works on HW: F12 ctrl8 max 2559x1599, data1 @ data_base+0 (0x50 B = 10 fingers), F01 ctrl0 |= nosleep|
  configured, ATTN GPX1(6) input, I2C0 fast clock (~258 kHz) works. Fingers -> panel px (both axes inverted per
  vendor/mainline dts). sysctls registered: kern.exytouch (opaque state, poll on read) and kern.exylog (userspace
  writes 128 B string -> "U: ..." in the kernel RAM log). exytouchd: 2560x1600 landscape, no /dev/console
  (console writes block), logs via kern.exylog; first action = kern.exytouch read (shim logs "first ... read").
- exytouchd NEVER RAN: no "U:"/"first" lines in any run. Findings: launchd (iOS 9) has no xpcd cache here and reads
  /System/Library/LaunchDaemons (embedded __bs_plist), but only runs platform binaries; after exec it csops()-checks
  CS_PLATFORM_BINARY and os_crash()es if missing (jobs 0x1be84, boot tasks 0x23fe2). work/launchd.patched (from
  work/launchd.signed): 0xf5bc bne->b (not-allowed -> run anyway), 0x1be84 + 0x23fe2 nop.w; re-signed, cdhash in
  work/launchd.cdhash (old one: work/launchd.cdhash.old). LaunchDaemon plist removed again; exytouchd is now ALSO
  /usr/libexec/keybagX (keybag Boot task, forks on --init). Still unverified whether it runs (logs were corrupted).
- BLOCKER: freeze. The user says the Hello/Setup screen UI also froze (kernel kept running there: 316 s of vsync).
  On the lockscreen the WHOLE KERNEL stops 80-160 s after boot (vsync thread_call stops; last timer armed normally,
  never fires; IRQs stop). Same with the probe-only touch.c (bisect) -> not caused by the touch code. After these
  hangs DRAM content shows bit decay (mostly 1->0) on readback = refresh lost? -> dumps unreliable.
  Ruled out: FIMD trigger access (exy_bc[0]==2), IOMFB power state change (stays 1/1), ml_arm_sleep (checkpoint
  never hit), eMMC driver (mutex, bounded loops), PMIC LDO reg numbers (correct), DT reg overlap with RAM (arm-io
  ranges already -> 0x10000000). Diagnostics added: exy_irq_pc (last IRQ lr/spsr/count/thread, written through),
  exy_bc breadcrumbs (shim.c/disp.c).
- Images: work/xnu-touch6-boot.img (current full build), work/xnu-bisect-probeonly-boot.img, work/xnu-sleepcp-boot.img.

### Session 2026-12-06 evening: freeze solved, touch works, GPU step 1 done

- "Lockscreen freeze" was SpringBoard auto-lock/idle, not a kernel hang: /var springboard prefs now have
  SBAutoLockTime=-1, SBAutoDimTime=-1 (work/var-sb.raw, flashed to p21). The real WDT never fired on these
  "freezes" because the kernel was alive; shim.c now stops kicking the WDT 5 s after the vsync thread_call
  (exy_bc[4]) stalls, so true scheduler stalls reset with DRAM intact. Holding power loses DRAM (bit decay).
- Touch WORKS (touch8): exytouchd ran as the keybagX boot task before backboardd existed, so its
  IOHIDEventSystemClient had no server port. Fix (from m0xnu touchd): CreateWithType(Admin), check
  client+8 (server port), re-create every ~1 s until connected, raw IOHIDUserDeviceHandleReport fallback.
- Loader colors removed: relocator/trampoline paint black (backup work/mkxnu5420.py.bak-colors).
- GPU step 1 WORKS (--gpu-demo, work/xnu-gpudemo-boot.img, log work/gpudemo.log): xnushim5420/gpu.c
  compiles ~/exynos5/uefi/.../Drivers/Gpu/MaliCore.c unchanged (copy in xnushim5420/mali/, compat
  ExynosEnv.h; gpu.c built with -mno-unaligned-access). T628 r0p1 (0x06200010), shaders 0x3f, L2 0x11,
  266 MHz, BUCK4 already 1.0 V from sboot. AS0 + NULL/WRITE_VALUE/clear jobs OK, green strip on panel.
  Work area PA 0x40000000 (outside XNU RAM). Timestamp WRITE_VALUE returns 0 (cycle counter not started).
- GPU step 3 de-risked: Mesa 26.2.4 (local clone of ~/exynos5/ext/mesa-rt with the T628 Panfrost fixes,
  gpu/mesa, branch ios9) cross-builds for armv7-apple-ios9 with Panfrost: gpu/build-ios9 (rc 0).
  Toolchain gpu/toolchain (m0xnu ios9-cc adapted: Zig 0.17.1 darwin libc headers in tools/zig, work/bin/ld64,
  libdrm shim headers + 2 syncobj decls). Host tools from ~/exynos5/ext/mesa-host-tools/bin on PATH.
  Configure: see `meson setup build-ios9 ...` with -Dgallium-drivers=panfrost -Dmesa-clc=system
  -Dprecomp-compiler=system -Dllvm=disabled -Dgles1/2=enabled -Dplatforms= .
- Next: step 2 kernel user client (port m0xnu gpu.c IOKit glue: exy_sgx_start / uc / external_method /
  client_memory, pool mapped via IOConnectMapMemory; Panfrost-style SUBMIT/WAIT on MaliCore), then
  userspace bundle: drm_panfrost.c (replace m0xnu drm_mali.c), gles_mesa.c/mali_gld.c from m0xnu with
  panfrost libs instead of lima.
- GPU step 2 WORKS (work/xnu-gpuuc-boot.img, --gpu, log work/gpuuc.log): gpu.c user client ABI v1
  (exy_sgx_start / exy_mali_uc_* / external_method / client_memory; kernel addrs from m0xnu verified in k94).
  Pool PA 0x40000000, 8 clients x 32 MiB slices, identity-mapped in GPU AS0 (pt 0x50000000, 1 MiB).
  Selectors: 0 INFO (scalar gpu_id/slice_pa/slice_size/abi + struct exy_gpu_params raw feature regs),
  1 SUBMIT {u64 jc, u32 req bit0=FS} synchronous, 2 KLOG. clientMemoryForType(0) = slice (WC).
  exytouchd's one-shot gpu_selftest (work/iosbin/gputest.h) ran NULL / WRITE_VALUE / 256x64 clear from
  userspace: all OK. With --gpu, backboardd sees an accelerator but no GL bundle yet (touch client srv=0).
- Step 3 next: GL bundle. m0xnu gles_mesa.c is Lima-coupled mainly in IOSurface zero-copy / readback paths
  (~85 refs); plan: drm_panfrost.c (DRM_IOCTL_PANFROST_* over ABI v1, BO suballocator in the slice), first a
  copy-based present path, zero-copy (map IOSurface pages into GPU VA) later.

## Session 2026-12-06 late: GPU step 3 — Mesa Panfrost renders the home screen (work/xnu-gl4-boot.img)
- Bundle: gpu/ios-gl (build.sh -> out/ios-gl/Mali400GLDriverEX.bundle + mali_gld.cdhash; installed in
  rootfs-exy.raw /System/Library/Extensions; H4SURamDisk.dmg + ICE3.Release.bin deleted there for space).
  drm_panfrost.c = libdrm/panfrost uAPI over IOAcceleratorES ABI v1 (BO sub-allocator, zeroed, sync submits);
  exy_screen.c = driconf + panfrost_create_screen; exy_lima_compat.h makes m0xnu's Lima fast paths inert;
  exy_arch_stubs.c = non-v4 arch symbols; build.sh fails on imports missing from the iOS 9.3.5 dyld cache
  (work/dsc/exports-935.txt from work/dscexports.py).
- Fixes needed: unresolved symbols (dlopen failed silently -> SW rendering), Mesa 26 fscreen->get_param NULL,
  clientClose (uc vt slot 212) now frees GPU slots, stale cross-thread current gl_context (SpringBoard crash in
  _mesa_make_current), m0xnu ExyTouchd spawn/touch hooks removed.
- Kernel pool: 4 x 96 MiB slices at 0x40000000, GPU PT 0x58000000 (2 MiB).
- Result gl4: backboardd + SpringBoard on GPU, no user faults, no job errors. Visual bugs: rectangular regions
  with R/B swapped (orange vs blue wallpaper), tan label backgrounds. gputest clear job now faults 0x58.
- Logging: userspace "[gl]/[pan]" via kern.exylog; use `dump.py 200000` (20000 wraps).

## Handoff 2026-12-06 night (for the next agent / opencode session)
State: GPU rendering via Mesa Panfrost WORKS (home screen with wallpaper + icons rendered on the Mali-T628).
Last confirmed visual: work/xnu-gl4-boot.img (colour artifacts). work/xnu-gl6-boot.img was built, flashed (p18) and
booted at handoff time: RESULT NOT YET CHECKED. Dump its log first (`python3 work/dump.py 200000 > work/gl6.log`).

### gl5 -> gl6 changes (to verify)
1. R/B swap fix: SpringBoard renders its 1262x1262 wallpaper into an IOSurface with pixel format RGBA
   (`[GL] tis ... fmt=1908 pf=RGBA`); gles_mesa.c generic copy-back always did rgba_to_bgra_row. Now it memcpy's
   when s->fmt == GL_RGBA. Expected: orange/tan rectangles gone (wallpaper blue, label backdrops correct).
2. Stale-context hardening: mali_ensure_current_by_gli only takes the TLS shortcut if
   _mesa_glapi_get_context() == tls_cur_ctx->st->ctx (gli addresses are reused after EAGLContext destroy).
   gl5 still had 1 SpringBoard fault reading a freed gl_context (r0 = ctx base, offset 0x175b0).
   Plus exy_drop_stale_current() (dead gl_context list) before every st_api_make_current.

### Iteration loop (do it without asking; never wipe/erase or flash bootloader/stock partitions)
```
cd ~/exynos5/chagallte/ios
gpu/ios-gl/build.sh                       # bundle + out/ios-gl/mali_gld.cdhash; fails on unresolved imports
M=work/mnt; B=out/ios-gl/Mali400GLDriverEX.bundle; D=$M/System/Library/Extensions/Mali400GLDriverEX.bundle
sudo -n mount -o loop,force,rw -t hfsplus ipsw/extracted/ipad2_935/rootfs-exy.raw $M && sudo -n rm -f $D/Mali400GLDriverEX \
  && sudo -n cp $B/Mali400GLDriverEX $D/; sync; sudo -n umount $M
python3 tools/mkxnu5420.py --fb --disp --gpu --bootimg --emmc-root --emmc-var --normal-boot \
  --trust-cache work/launchd.cdhash --trust-cache work/iosbin/exytouchd.cdhash --trust-cache out/ios-gl/mali_gld.cdhash \
  --wdt-sec 120 --args "-v cpus=1 debug=0x8 serial=3 cs_enforcement_disable=1 amfi_get_out_of_my_way=1"
bash work/syms.sh; bash work/flashpart.sh ipsw/extracted/ipad2_935/rootfs-exy.raw mmcblk0p18; fastboot boot out/xnu-boot.img
# then poll `fastboot devices` yourself (WDT returns to lk2nd ~2.5 min), dump FIRST:
python3 work/dump.py 200000 > work/glN.log      # header has "user faults" with pc/lr/regs
# only after the dump (it overwrites RAM): sh work/pullvar.sh work/var-glN.raw; python3 work/hfsjreplay.py in out;
# mount ro, crash reports in mobile/Library/Logs/CrashReporter (sudo allows mount/umount/cp/cat/find, not ls/mv).
```
- Symbolize bundle crash offsets with out/ios-gl/bundle.map (link map); full disasm:
  `llvm-objdump --macho -d out/ios-gl/Mali400GLDriverEX.bundle/Mali400GLDriverEX > work/gl-bundle.dis` (slow, ~2 min).
- Userspace logs: exy_drm_klog / kperf_log / mali_log -> sysctl kern.exylog -> "U: [gl]/[GL]/[pan]/[MALI]" lines.
  gles_mesa.c has format logs "[GL] tis" (texImageIOSurface) and "[GL] copy" (copy-back), capped counts.
- Framebuffer grab after reset (work/fbgrab.py 60000000 out.png) did NOT survive (noise) - don't rely on it.

### Key files
- gpu/ios-gl/: mali_gld.c (gld* entry, IOAcceleratorES open), gles_mesa.c (m0xnu EAGL/GLEngine glue, Lima fast
  paths inert via exy_lima_compat.h), drm_panfrost.c (libdrm shim), exy_screen.c, exy_arch_stubs.c, build.sh.
- gpu/mesa (mesa-rt clone, branch ios9; local patches: pan_device.c __APPLE__ tiler heap PAN_TILER_HEAP_MB=16,
  panfrost_kmod.c sched_setscheduler guard), gpu/build-ios9 (all archives: ninja the *.a targets),
  gpu/toolchain/drm/include/sys/{eventfd,timerfd}.h shims.
- xnushim5420/gpu.c: kernel user client (INFO/SUBMIT/KLOG, clientMemory slice map, clientClose slot 212 frees slot).
- work/dscexports.py + work/dsc/exports-935.txt: iOS 9.3.5 dyld-cache export list for the import check.

### Open issues / next steps
1. Verify gl6 (colours, SpringBoard stability). If the stale-ctx crash persists, get the SpringBoard .ips and
   symbolize; consider never freeing st contexts (leak) as a fallback.
2. Performance: every frame is copied back with glReadPixels (2560x1600 from WC memory) - expect low fps.
   Next: zero-copy (map IOSurface pages into the GPU AS like m0xnu's selector 10) or Panfrost linear RT + direct copy.
3. gputest clear job faults since the 96 MiB slice change (JS STATUS 0x58 DATA_INVALID) - selftest only, check
   its FBD/job addresses (work/iosbin/gputest.h) vs new slice layout; or drop the selftest from exytouchd.
4. Kernel selectors 6/7/10 (m0xnu Lima ABI) are still called by gles_mesa.c in places; they return unsupported.
5. Later: GPU DVFS/thermal, SMP, apps (only 4 GPU client slots of 96 MiB).

## Session 2026-12-06 late night: colours fixed, zero-copy IOSurfaces in progress

**R/B colour toggle - FIXED (root cause, no swizzle hacks).** A one-shot GPU self-test in gles_mesa.c
(`exy_rb_selftest`, backboardd first context, logs `[ST]`) showed that clears and texture sampling were fine, but
every Panfrost tile *preload* of a B8G8R8A8 render target swapped R/B. Cause: Midgard code reads the v6/v7
blendable-format tables (`pan_blendable_formats_v7` in pan_fb_preload.c blend-shader selection,
`pan_blendable_formats_v6` in `pan_raw_format_mask_midgard`), and exy_arch_stubs.c had zero-filled stubs for them.
Fix: build.sh now links libpan-format-v6/v7 (exclude regex is `pan-format-v(9|10|12|13|14)`), stubs removed
(backup exy_arch_stubs.c.bak). gl13 verified: `[ST] BGRA8 after_preload1/2/3` stable, readback stable ffb8a76e.
CPU-swizzle experiment (gl8) and RGBA8 swapchain experiment (gl11, black screen + backboardd restart loop) reverted.

**Open: only ~1/4 icons + slow.** `[GL] icon` trace (gl14): backboardd binds each 156x156 icon IOSurface once
(texImageIOSurface), seed 0, contents still empty at that time, never rebinds. Real iOS samples IOSurfaces
zero-copy, so later fills appear. Our glue copies once -> blank icons. Same copy design = full 2560x1600
readback + copy per frame -> slow.

**Zero-copy work (written, built, NOT yet booted - gl15 = work/xnu-gl15-boot.img, bundle installed in rootfs-exy.raw
but rootfs NOT flashed to p18):**
1. Kernel xnushim5420/gpu.c (backup work/gpu.c.bak-preimport): GPU_ABI 2, GPU_PT_SIZE 4 MiB,
   selector 3 IMPORT(uva,size)->gpu va (pmap_find_phys per page, MaliPtMapPages into per-client window
   0x80000000 + ci*256 MiB, max 96 imports, 32 MiB each), selector 4 RELEASE(gpu va), imports dropped in clientClose.
   SUBMIT does a full set/way D-cache clean+invalidate before and after the job when the client has imports
   (T628 not IO-coherent; IOSurface pages are cacheable). Kernel addrs from m0xnu: current_task 0x8003f97d,
   get_task_pmap 0x800517dd, pmap_find_phys 0x800b7cd5.
2. drm_panfrost.c: token "dma-buf" fds (EXY_IMP_FD_BASE 0x3E000000+idx) via `exy_import_fd(cpu,size)`;
   drmPrimeFDToHandle -> IMPORT -> BO with imp index; GET_BO_OFFSET returns gpu va; MMAP_BO offset
   0x200000000+(idx<<26) -> mmap returns the IOSurface CPU address; lseek(SEEK_END) gives size; munmap no-op;
   GEM_CLOSE -> RELEASE.
3. gles_mesa.c: `bind_iosurf_tex_zc` (non-inverted single-plane BGRA/RGBA/LA88/A8/L8 textures):
   screen->resource_from_handle(linear, stride=bpr) + st_context_teximage; slot->zc_tex keeps surface retained.
   Logs `[GL] zc tex` / `zc tex FAIL`. Copy path remains as fallback.
Next: boot gl15, check `[GL] zc tex`, `MALI: import`, faults, icons on camera. Then render targets zero-copy
(import the backboardd swapchain IOSurface as the RB -> drop per-frame glReadPixels), remove [ST]/icon/px diag logs.

**Charging:** lk2nd can't charge. To charge: boot LOS recovery, write stock Android SYSTEM
(~/n1memeline/chagallte/stockfw/flash/system.img, sparse -> simg2img) to p18, then boot stock boot.img.
Afterwards p18 must be rewritten with ipsw/extracted/ipad2_935/rootfs-exy.raw (flashpart.sh) before iOS boots again.

### MUIC / USB lockout (2026-12-06 ~19:30)
After booting stock boot.img from lk2nd, USB stopped enumerating everywhere (download mode, lk2nd, stock recovery;
host kernel log shows no attempts at all). Suspect: MAX77888 MUIC D+/D- switch state (survives reboots until the
battery is disconnected). Recovery: battery disconnect or full drain, or a 301k jig.
Written (not flashed yet):
- `work/muic/muic_max77888.h`: header-only bit-bang I2C driver (GPB3(6) SDA, GPB3(7) SCL @0x14010000+0xC0,
  MUIC 0x25; CTRL1 0x0C AP_USB 0x09 / AP_UART 0x1B, CTRL2 CPEn=1 LOWPWD=0, CTRL4 ADCMODE=always-on).
- lk2nd (~/n1memeline/lk2nd-v1awifi): `platform/exynos5420/muic.c`, called first in `udc_init` -> AP USB.
  Build: `make lk2nd-chagalllte TOOLCHAIN_PREFIX=arm-none-eabi- EXYNOS5420_MKBOOTIMG="python3 ~/n1memeline/tools/mkbootimg/mkbootimg.py"`
  -> build-lk2nd-chagalllte/lk2nd-chagalllte-boot.img (old: ~/n1memeline/chagallte/lk2nd-chagalllte-boot.img.bak-premuic).
- shim: `exy_muic_uart()` (drivers.c) from exy_sgx_start -> AP UART2 during iOS, logs "MUIC: AP UART ...".
  work/xnu-gl16-boot.img = gl15 (zero-copy) + MUIC UART. Download mode does NOT reset the MUIC: after iOS go via lk2nd.
To do once USB is back: heimdall flash --BOOT the new lk2nd, rewrite p18 with rootfs-exy.raw, boot gl16.

### lk2nd: big images flash directly from fastboot (2026-12-06 night)
- lk2nd now in BOOT (via `fastboot oem reboot-edl` -> heimdall --BOOT): MUIC -> AP USB in udc_init + eMMC busy fix.
- Fix (platform/exynos5420/mshc.c, backup ~/n1memeline/chagallte/mshc.c.bak-busy): wait_tran allowed only ~1 s for
  programming after each 512 KiB write and send_cmd only 1 s of DAT0 busy; eMMC GC on long sequential writes exceeds
  that. Now 15 s / 10 s (logs "mshc: card busy N ms").
- Partition name is `system` (alias of GPT SYSTEM), not `SYSTEM`.
- Verified: `fastboot flash system rootfs-exy.raw` (1.93 GB raw -> 4 sparse chunks, 140 s) + readback md5 match.
  p18 holds rootfs-exy.raw again (with the gl15 zero-copy bundle). Script: `work/fbflash.sh <img> [part]`
  (flash + chunked readback verify). Replaces flashpart.sh (LOS recovery + adb) in the iteration loop.
- Unexplained: on the OLD lk2nd a `fastboot flash lk2nd` (206 KB) hung with the menu on screen; not reproduced yet.

### cpu1mon: live USB debug monitor on core 1 (2026-12-06 night) - WORKS
- Source ~/exynos5/cpu1mon (start.S, mon.c, lib.c, lk2nd's udc-dwc3.c polled via compat/ headers). `make`.
- `mkxnu5420.py ... --mon ~/exynos5/cpu1mon/cpu1mon.bin` (needs cpus=1): image carries the monitor above `top`;
  the trampoline copies it to 0x5A000000 (reserved 0x5A000000-0x5C000000), sets SYSRAM_NS+0x1C, powers
  PMU ARM_CORE1 (0x10042080) and SEVs until the header state != 0. Shim keeps MUIC on USB (exy_mon_on).
- Core 1: own MMU (RAM 0x20000000-0xE0000000 Normal WBWA S, rest Device XN), ACTLR.SMP=1 -> coherent reads
  of core 0's memory; no interrupts; DWC3 polled; fastboot subset, serial `cpu1mon`.
- Host: ~/exynos5/cpu1mon/host/mon.py status|mlog|peek|poke|dump|fb|log (follows exy_log live)|sym|wdt off|reboot.
  work/dump.py works live unchanged (oem debug dump + get_staged). `mon.py wdt off` keeps iOS running.
- First run (gl21mon = gl20 bundle + monitor): monitor up 2 s after `fastboot boot`, live log/fb/dumps OK.
  iOS was ~3x slower (home screen ~4 min) with a tight poll loop; idle backoff added after (untested).
- Images: work/xnu-gl21mon-boot.img. NOTE vidrun.sh's "back in lk2nd" wait now sees cpu1mon immediately.

### Icons "cut off" ROOT CAUSE (found with cpu1mon, 2026-12-06)
- Raw 156x156 icon IOSurfaces (gl20 snapshot area dump) are already wrong before the GPU: icon mask drawn at
  half size (78 px, 1x) in a corner, artwork inside at 2x; Calendar text drawn at full size. GPU path is fine.
- Cause: DT `artwork-scale-factor 1` (iPad2 1x assets/masks) vs display-scale 2. Candidate fix: DT
  artwork-scale-factor 2 (+ matching artwork subtype) - NOT applied, rescale-type change needs user OK.

## Night 2026-12-07: icons, battery, buttons, zero-copy display, 1.6 GHz (current: work/xnu-gl36-boot.img)
Build any image with `sh work/build.sh <tag>` (same flags as gl22+, cpu1mon included, refreshes work/syms.txt).
Boot + capture: `KEEP=1 DARK=1 IMG=work/xnu-<tag>-boot.img sh work/monrun.sh <tag> 80` (DARK=1 blanks the panel).
- **Icons fixed**: the iPad 2 MobileIcons ships only 1x masks; at scale 2 they were drawn 78 px into 156 px bitmaps.
  `work/mkmasks2x.py` fits a superellipse to each 1x mask (CgBI PNG decoder included) and renders @2x versions;
  installed into rootfs-exy.raw MobileIcons.framework (AppIconMask@2x~ipad.png etc., DefaultIcon-*@2x).
- **Battery/charger**: `xnushim5420/battery.c` builds the tab's UEFI BatteryCore.c + GpioI2c.c unchanged
  (MAX17050 gauge bus 18, MAX77888 charger 0x66 / MUIC 0x25 bus 17, cable-based input/charge current, soft
  regulation, temperature hold) and publishes a native IOPMPowerSource (n94 addresses = k94, prologues checked).
  5 s thread_call. Status bar shows real % + bolt. Mirror for cpu1mon: `mon.py sym exy_batt 64`
  ('BATT', polls, ok, soc 0.01%, mV, mA, avg mA, 0.1C, rem, full, ext, chg_dtls, vbus_dtls, in mA, chg mA, hold).
  On a PC USB port the input limit is 475 mA: iOS + GPU still drains ~0.3-1 A net.
- **Buttons**: touch.c fills exy_touch_state.buttons from GPX0(5) Home, GPX2(2) Power, GPX0(2/3) Vol+/- (active
  low) and bumps seq on change; exytouchd sends HID report 2 in the fallback path. Home verified (Settings -> home).
  `mon.py key home|power|volup|voldown [ms]` fakes a press.
- **Zero-copy display surfaces**: backboardd's 2560x1600 IOSurfaces are zc textures (GPU renders into the surface
  pages), but every frame was still ReadPixels-copied onto itself. gles_mesa.c now treats zc_tex slots as zc
  (flush + wait, no copy). exytouchd poll rate 8/s -> 55/s. Also added bind_iosurf_rb_zc (IOSurface renderbuffers,
  unused by backboardd so far). Display swap gate 250 ms -> 50 ms (disp.c BLIT_MIN_TICKS); kernel blit = 15 ms
  (exy_disp_log.blit_us).
- **CPU 800 -> 1600 MHz**: `xnushim5420/cpufreq.c` builds UEFI CpuFreq/A15Dvfs.c unchanged (Samsung OPPs, ASV group
  0 + 25 mV), VDD_ARM = S2MPS11 B2CTRL2 0x28 (written 0x5C = 1.175 V, read back OK). Thermal guard: 800 MHz at
  >= 85 C (TMU, checked every 5 s), back up at <= 75 C. ~49 C at 800 MHz, ~75 C at 1600 MHz with the panel off.
  Init is deferred to the first battery tick and needs two identical, plausible B2CTRL2 reads; any failed level
  change drops to 800 MHz and switches DVFS off.
  **Governor (gl36)**: 200 ms thread_call; 1600 MHz while touch/keys change (exy_touch_activity, fake touches
  included) and 3 s after, else 800 MHz; the thermal guard only sets a hold flag. The display swap gate follows it
  (exy_blit_min_ms: 33 ms boosted, 100 ms idle). NB clock_interval_to_deadline(x, 1000) is x microseconds - the
  first governor ran every 200 us and thrashed the CPU. The home screen is never idle: the Clock icon's second
  hand redraws ~20x/s, each a 15 ms full-screen kernel blit -> partial (dirty-rect) blits would be the next win.
  Numbers: idle 800 MHz ~56 C, ~10 swaps/s, net -0.5 A on PC USB (was -1.06 A at fixed 1.6 GHz); swipes 24-29
  swaps/s (fps.sh left|right).
- **HSI2C7 race (fixed in gl30)**: touch.c's PMIC access had no lock; the touch probe (display thread) and other
  PMIC users interleaved transfers, reads returned the other thread's byte and the touch LDO24/LDO32
  read-modify-write wrote 0 (gl29: touch dead, every poll an I2C error). Probably also behind earlier "touch stopped
  reacting" reports. pmic_read/pmic_write now take a mutex. gl30: 50 touch polls/s, 0 errors, swipes ~27 swaps/s
  (disp.c gate 33 ms).
- Open: wallpaper shows short black horizontal runs at x~2140-2210 (home screen only, not in Settings); real
  finger touch untested (fake taps work).
- **Sleep/wake (open)**: `mon.py key power` -> iOS sleeps (black frame); `key home` -> lock screen renders, then
  backboardd stops: no more swaps, GPU jobs frozen, exy_disp_log.clients (VBL client notifications, s[0x92c])
  no longer advances while vsync ticks continue. Touch events still arrive (exytouchd events++). Suspect the IOMFB
  power-on / VBL-enable path after display-off is a no-op in the shim. Slide-to-unlock cannot be tested until fixed.
- **Wallpaper dashes (open, GPU bug)**: user confirmed they are on the panel too and never appeared in software
  rendering runs -> GPU path, not scanout/capture. Black runs exactly 32 px wide (= one 64-byte cache line at 1x, wallpaper drawn 2x)
  at x~2150-2210, also on the lock screen -> SpringBoard's 1262x1262 GL wallpaper pass. Likely dirty CPU lines
  (zero-filled IOSurface pages) written back over GPU output, or GPU TLB reuse after import release.
- **RTC (gl32)**: touch.c exy_rtc_hw_read/exy_rtc_hw_write talk to the S2MPS11 RTC (7-bit 0x06 on HSI2C7, binary
  24 h, UTC; rtc-sec.c sequences, PMIC mutex). At clock init HSI2C7 is not up yet, so the read path does its own
  early bring-up (gate, pins, AUTO mode). The RTC held 2013-01-01 (never set); `mon.py settime` writes host UTC via
  the battery tick and it persists across reboots (set 2026-12-07 00:22 UTC). iOS time zone is still the default
  (Pacific): set Europe/Berlin in Settings once touch works on the device. Debug: `mon.py sym exy_rtc_dbg 16`
  (calls, last result, failures, ok), exy_rtc_raw (ctrl, update, 7 time bytes).
- **After the 02:08 charge hand-off** (work/charge.sh: stock system + stock BOOT, userdata untouched) the SYSTEM
  partition holds stock Android: reflash `ipsw/extracted/ipad2_935/rootfs-exy.raw` (has the @2x masks, the
  gl36-era GL bundle and exytouchd) from lk2nd before booting iOS again. /var (userdata) is still var-sb2 + runtime.

### Tests that need the user (2026-12-07)
Boot: reflash rootfs-exy.raw (stock system is on SYSTEM after the charge hand-off), then
`KEEP=1 IMG=work/xnu-gl36-boot.img sh work/monrun.sh t1 80` (no DARK, panel on).
1. **Real finger touch**: tap an icon, swipe between home pages, scroll in Settings. Check the HSI2C7 fix really
   brought touch back (read `mon.py sym ts_polls`/errors if not).
2. **Multi-touch**: two/four-finger pinch/swipe (Gestures is on in Settings).
3. **Hardware buttons**: Home (from an app), Volume +/- (HUD should appear), Power (sleep).
4. **Sleep/wake**: Power, then Home -> lock screen; known to freeze after the first frame. Note what the panel shows.
5. **Slide to unlock** with a finger (fake swipes could not test it because of 4).
6. **Smoothness by eye**: page swipes, opening/closing Settings, Control Center (swipe up), compared to before.
7. **Wallpaper dashes**: still there? Same place on every page and the lock screen?
8. **Time zone**: Settings > General > Date & Time -> Europe/Berlin; check the clock against real time.
9. **Charging**: wall charger (TA) instead of the PC port; status bar bolt, `mon.py sym exy_batt 64`
   (input should go to 1800 mA, net current positive).
10. **Heat**: after ~10 min of use, does the back feel hot? (`mon.py sym exy_cpufreq 48`: temp, hot count)

### User test results 2026-12-07 (gl36, panel on)
- Touch works with a real finger; lock/unlock (Power, Home, slide) works with real input (the earlier wake stall
  was with fake input only). Home and Power work. Smooth by eye.
- Volume +/- show no HUD (key path or no audio device - open). Multi-touch untested.
- Black dashes still on the panel (GPU bug). Time zone set -> time correct instantly (RTC fine).
- Wall charger: detected as TA, input 1800 mA / charge 2200 mA set, but the one sample on TA was still -1.17 A avg
  (avg lags; panel on + GPU draws up to 2 A). Needs a longer TA run to confirm net charging.

## 2026-12-07 day: Cydia bootstrap, audio, Wi-Fi bring-up (work/xnu-gl40-boot.img)
- **Jailbreak (partial)**: Legacy-iOS-Kit freeze.tar.gz (Cydia bootstrap) installed by `work/jbinstall.sh` into
  rootfs-exy.raw + work/var-jb.raw; all 157 bootstrap Mach-O cdhashes in the trust cache (work/jb/jb.cdhash via
  work/jbhash.py, build.sh passes it). Root stays read-only: launchd's `mount -uw /` gets EPERM (needs the classic
  remount patch, e.g. clear MNT_ROOTFS on the root mount) - with "rw" in fstab the boot task fails and launchd
  shuts down. Postponed with the eMMC rework (user: replace the ramdisk/md partition scheme properly).
- **Touch**: exytouchd HID report uses fixed finger slots now; `exy_touch_mode` bit 0 (poke) forces the
  IOHIDEventSystemClient dispatch path. Multitouch still reported broken by the user (gl37) - untested since.
- **Audio works (user-confirmed: volume HUD + sound)**: audiohw.c builds the UEFI SpiCore/Wm5102Core/ExynosI2sCore
  unchanged (chagall: LDOENA GPG0(1), /RESET GPG0(6), SPI2 GPB1; PMU must be mapped 0x5000 for MAU_CONFIG 0x40E0);
  audio.c = m0xnu's IOAudio2Device layer (kext -0x1cd000) with an IDMA pump: CoreAudio ring mirrored into the
  DMA ring (0x59800000, 64 KiB) 192 frames ahead of the IDMA position; zero timestamps from IDMA wraps.
  Debug: exy_audio_stats, exy_audio_hw_dbg.
- **Wi-Fi bring-up works**: wlan.c builds UEFI Dwmci.c + BcmSdio.c + BcmWpa.c unchanged; firmware/NVRAM pack
  (work/wifi.pack) rides in the boot image via the new mkxnu `--blob 0x59900000:file` (trampoline copies it).
  BCM4354 rev 1 firmware up, MAC from NVRAM placeholder (00:90:4c:16:70:01; real one is in EFS). Reserved RAM:
  0x59800000 audio ring, 0x59900000 Wi-Fi pack, 0x59A00000 DMA pool, 0x59B00000 Broadcom state.
  Next: en0 + Apple80211 (m0xnu wifi.c layer) on top of BcmJoin/BcmWpa.

### Wi-Fi in iOS (work/xnu-gl52-boot.img): scan + Settings list work, join untested (needs a password)
- wifi.c = m0xnu's en0/IO80211Interface/Apple80211 layer (sections extracted from m0xnu wifi.c) on wlan.c's
  bus API (exy_wlan_ioctl/tx/join, RX + event callbacks, one mutex). Only kext address: IO80211Controller::
  getMetaClass 0x80d44c09 (work/kmeta.py, streaming + ulimit; the first version OOM-killed the host).
- DT: /chosen mac-address-wifi0, sdio local-mac-address = the tab's MAC (efs/wifi/.mac.info, WIFI_MAC), sdio vendor-id
  0x14e4; firmware cur_etheraddr set to the same MAC.
- configd never lists the shim's en0 in State:/Network/Interface (ifnet exists: getifaddrs shows en0/8843), so
  wifid stopped at "en0 does not exist in dynamic store". work/patch_wifid.py redirects both miss branches
  (0x4cfc6, 0x4d03e) to the IOKit lookup; wifid re-signed (original ents), cdhash in build.sh trust cache.
  Proper fix later: let IONetworkStack attach the interface so configd sees it.
- Scans: firmware "escan" (WLC_SCAN_RESULTS needs > the core's 1536-byte ioctl buffer); results arrive as
  WLC_E_ESCAN_RESULT (69) events, enabled in the event mask at bring-up. 13 x 2.4 GHz channels, hidden SSIDs skipped.
- Join path: Apple80211 ASSOCIATE gives the PMK (32 bytes at +72) -> exy_wlan_join = BcmJoin with that PMK
  (BcmWpaSetup + PMK override), BcmWpa answers the 4-way handshake, keys-installed -> link up events.
  No DHCP/IP check yet.
- Debug: exytouchd logs "[ps]" (process list) and "[if]" (interfaces) once a minute; wifid logs to the console
  (work/wifilog.py sets com.apple.wifi.plist LoggingFile=/dev/console in /var); exy_wifi_a80211 counters.
- `-mno-unaligned-access` is now global for the shim (an unaligned halfword load in the event parser panicked).

### Dock / backdrops (open)
The dock is flat #4D4D4D (stddev 0) = SpringBoardFoundation's defaultBackgroundColorForGraphicsQuality fallback.
iPad 2 = low graphics quality (per product list); in low quality the dock shows a precomputed blurred wallpaper
image (SBF startGeneratingBlursForRect / copyBlurForRect / _initWithIOSurface:scale:orientation:, i.e. CA renders
a gaussian-blurred backdrop into an IOSurface). That image never appears -> fallback gray. Likely CA's blur filter
path on our GL (Mesa) or the IOSurface render path. UIDeviceUsesLowQualityGraphics (suite com.apple.UIKit) can only
force LOW, not high (UIKit 0x252e9478). Not fixed.

### Touch daemon experiment (parked, user: don't get hung up on multitouch)
Boot tasks (keybagX) have no bootstrap port ([bs] bp=0) -> no IOHIDEventSystemClient, no configd. exytouchd now also
replaces /usr/libexec/ptpd (system-domain daemon, bootstrap works: lookups of com.apple.iohideventsystem and configd
succeed) but that instance hangs inside IOHIDEventSystemClientCreateWithType (ptpd's sandbox?). kern.exytouchmode
(rw sysctl) lets the daemon take over from keybagX once connected. Single touch unaffected (keybagX HID path).

### Sensors (gl61): hardware works
xnushim5420/sensors.c: legacy I2C3 (GPA1(2/3) func 3, SYS_I2C_CFG bit 3 = legacy, gate bit 9), probe with retries.
BMA255 0x18 (id FA, +-2 g, 1/1024 g), BMG160 0x68 (id 0F, 2000 dps), AK09911C 0x0C (id 48/05, /RESET GPG2(0) pulse,
cont. mode 2; read ST1..ST2 in one burst or it latches DOR), CM3323 0x10 (RGBW), cover hall GPX0(1) active low.
100 ms thread_call; kern.exysensors (struct exy_sensors) + `mon.py sym exy_sensors 64`. Not yet delivered to iOS.

## 2026-12-07 evening: Wi-Fi done, Cydia, SMP retry

- Wi-Fi works end to end (Settings join, DHCP, Safari HTTPS). Causes found: v1awifi BCM4354 firmware fails auth
  (status 2/5) -> chagall stock firmware; configd's plugin thread blocked in IPConfiguration load() ->
  gethostuuid() waits for the IOPlatformUUID resource, published only when an NVRAM controller registers ->
  shim publishes it (gpu.c, m0xnu's fix); first WPA handshake sometimes fails -> join retries; no escans during joins.
  Found with a configd thread dump from exytouchd (task_for_pid + thread_get_state + r7 frame walk).
- Cydia: LaunchServices rebuild (csstore in /var/containers/Data/System/<uuid>/Library/Caches) skips it;
  installd log: "+[MICodeSigningVerifier _validateSignatureAndCopyInfoForURL:...]: Failed to verify code signature
  of /Applications/Cydia.app : 0xe800801c (No code signature found.)". Tried: installd AllowAdHocSigning patch
  (0x473c4), thinning Cydia to its signed armv6 slice. Still skipped. Next: why libmis sees no signature.
- SMP: `--mon-core 3` puts cpu1mon on core 3, iOS on cores 0-2 (cpus=3). Cores 1/2 enter XNU. Broadcast
  forms now also for the two platform kexts' TLBIALL/ICIALLU/BPIALL. Still: launchd SIGSEGV / "Boot task failed:
  fstab", and once a kernel prefetch abort (fsr 0xF, permission) on core 2 at 0x80d44c08 =
  IO80211Controller::getMetaClass, called through an object's vtable from OSMetaClass code: the IO80211 kext
  text page was no longer executable on that core (kext memory released? the shim borrows IO80211 classes).

## 2026-12-07 night: real jailbreak kernel patches (Cydia) instead of patching installd

Patching installd's AllowAdHocSigning (0x473c4) was the wrong layer: installd reports
"0xe800801c No code signature found" because its own
`-[MIGlobalConfiguration codeSigningEnforcementIsDisabled]` consults the *kernel's*
enforcement state (csops + the enforcement globals). A real untether doesn't touch
installd at all - it disables code-signing enforcement in the kernel, and installd then
takes its "allowing bundle despite its ad-hoc signature" path.

Cloned LukeZGD/Legacy-iOS-Kit (ships EverPwnage for 9.0-9.3.4) and EverPwnage itself.
Its daibutsu `jailbreak.c` applies, on the live kernel: cs_enforcement_disable=1,
amfi_get_out_of_my_way=1, proc_enforce=0, PE_i_can_has_debugger_1/2=1, vm_fault_enter
(skip unsigned-page bail), NOP vm_map_enter/protect/csops/amfi_file_check_mmap/
sandbox_call/mapForIO/tfp0, mount bne->b, and nulls ~31 sandbox mac_policy_ops hooks.

We build the kernelcache (nothing checks its signature), so we apply the same set
statically at build time. Offsets were derived by compiling EverPwnage's patchfinder.c
on the host (tools/jb/pf_host.c) against our exact kernelcache (xnu-3248.61.1 S5L8940X,
13G36), not guessed - see tools/jb/README.md and tools/jb/offsets.txt. Implemented in
mkxnu5420.py:apply_jb_patches(). Boot-args already carry
cs_enforcement_disable=1 amfi_get_out_of_my_way=1; the PE_i_can_has_debugger patch is
what makes AMFI actually honour them (release kernels gate those args behind debug).
The static installd AllowAdHocSigning patch is now redundant and should be dropped once
the kernel patch is confirmed on-device to surface the Cydia icon.
