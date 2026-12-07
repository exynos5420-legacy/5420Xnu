#!/usr/bin/env python3
"""Build out/xnu.bin: a flat memory image for lk2nd to boot iOS 9.3.5 (iPad 2)
on Samsung Galaxy Tab S 10.5 (chagallte, Exynos 5420).

Fork of m0xnu/tools/mkxnu.py adapted for:
  - iPad 2,2 (k94) iOS 9.3.5 kernelcache (13G36)
  - Exynos 5420 SoC (DRAM at 0x20000000, GIC-400, MCT at 0x101C0000)
  - xnushim5420 (Cortex-A15, IDMAC eMMC, no PL310/SCU)
  - lk2nd boot (raw binary, no U-Boot FIT)

Usage: mkxnu5420.py [--args "-v cpus=1"] [--ramdisk rd.dmg] [-o out/xnu.bin]
"""
import argparse, hashlib, os, struct, subprocess, tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
KERNEL = os.path.join(ROOT, "build/fw/kernelcache.k94.935.macho")   # scripts/mkrootfs.py
DTREE = os.path.join(ROOT, "build/fw/DeviceTree.k94ap.bin")

# --- Exynos 5420 platform constants ---
PHYS, VIRT = 0x20000000, 0x80000000
MEMSIZE = 0x1EF00000          # 495 MiB XNU RAM (keep same as m0xnu for now)
MAGIC = 0x584E5542            # "BUNX"
WDT = 0x101D0000              # Exynos 5420 watchdog
MCT = 0x101C0000              # Exynos 5420 MCT
PMU = 0x10040000
PMU_WDT_DISABLE = PMU + 0x0408  # AUTOMATIC_WDT_RESET_DISABLE
PMU_WDT_MASK    = PMU + 0x040C  # MASK_WDT_RESET_REQUEST
GICD_PA = 0x10481000
GICC_PA = 0x10482000
WDT_SECONDS = 21
PAGE = 0x1000

# DeviceTree fixups for Exynos 5420
WIFI_MAC = bytes.fromhex(os.environ.get("WIFI_MAC", "02:00:54:58:45:01").replace(":", ""))  # your tab: efs/wifi/.mac.info
DT_SET = {
    # iBoot normally fills these; MobileGestalt/wifid see no Wi-Fi hardware without them
    ("chosen", "mac-address-wifi0"): WIFI_MAC,
    ("sdio", "local-mac-address"): WIFI_MAC,
    ("sdio", "vendor-id"): 0x14e4,
    ("cpu0", "timebase-frequency"): 24_000_000,   # XXTI 24 MHz
    ("cpu0", "fixed-frequency"): 24_000_000,
    ("cpu0", "clock-frequency"): 1_800_000_000,   # Cortex-A15 @ 1.8 GHz
    ("cpu0", "bus-frequency"): 400_000_000,        # AXI 400 MHz
    ("cpu0", "memory-frequency"): 800_000_000,     # LPDDR3 800 MHz
    ("cpu0", "peripheral-frequency"): 66_700_000,  # PCLK ~66.7 MHz
    ("arm-io", "ranges"): (0, 0x10000000, 0x10000000),
    ("uart0", "reg"): (0x02C20000, 0x1000),  # Exynos 5420 UART2 @ 0x12C20000 (S5L UART = same regs)
    ("pram", "reg"): (PHYS + MEMSIZE, 0x10000),
    ("chosen", "random-seed"): os.urandom,
    ("chosen", "nvram-proxy-data"): lambda n: nvram_image(n),
    ("chosen", "display-scale"): 2,
    ("product", "artwork-scale-factor"): 2,  # 2x artwork (icons/masks), matches display-scale
    ("chosen", "board-id"): 0x34,          # k94ap (iPad2,2) — TODO verify
    ("chosen", "chip-id"): 0x8940,         # S5L8940X (A5) — same as n94
    ("chosen", "unique-chip-id"): (0x45585935, 0x34323000),  # "EXY5420\0"
    ("clcd", "dot-pitch"): 288,            # Tab S 10.5": 2560x1600 @ 10.5" ~ 288 PPI
}

DT_RENAME = {
    ("device-tree", "secure-root-prefix"): "x-secure-root-prefix",
    ("arm-io", "bus-timeout"): "x-bus-timeout",
    ("cpu0", "function-cpu_idle"): "x-function-cpu_idle",
    ("cpu0", "function-platform_cache"): "x-function-platform_cache",
    ("cpu0", "function-enable_core"): "x-function-enable_core",
    ("cpu1", "function-cpu_idle"): "x-function-cpu_idle",
    ("cpu1", "function-platform_cache"): "x-function-platform_cache",
    ("cpu1", "function-enable_core"): "x-function-enable_core",
    ("cpu2", "function-cpu_idle"): "x-function-cpu_idle",
    ("cpu2", "function-platform_cache"): "x-function-platform_cache",
    ("cpu2", "function-enable_core"): "x-function-enable_core",
    ("cpu3", "function-cpu_idle"): "x-function-cpu_idle",
    ("cpu3", "function-platform_cache"): "x-function-platform_cache",
    ("cpu3", "function-enable_core"): "x-function-enable_core",
}

ARM_IO_KEEP = {"aic", "uart0"}
TOP_OFF = {"buttons", "dock", "charger", "baseband", "backlight", "sacm"}


def nvram_image(n):
    def part(sig, size, name, body=b""):
        h = bytearray(struct.pack("<BBH12s", sig, 0, size // 16, name))
        c = h[0]
        for b in h[2:]:
            c += b
            c = (c & 0xFF) + (c >> 8)
        h[1] = c
        return bytes(h) + body + bytes(size - 16 - len(body))
    half = n // 2 & ~15
    common_vars = b"platform-uuid=TBSIOSEXY5420001!\x00"
    img = part(0x70, half, b"common", common_vars) + part(0x7F, n - half, b"wwwwwwwwwwww")
    assert len(img) == n and n % 16 == 0
    return img


def align(x, a):
    return (x + a - 1) & ~(a - 1)


def p2v(p):
    return p - PHYS + VIRT


def v2p(v):
    return v - VIRT + PHYS


def macho_segments(m):
    assert struct.unpack_from("<II", m) == (0xFEEDFACE, 12), "need 32-bit ARM Mach-O"
    segs, entry, off = [], None, 28
    for _ in range(struct.unpack_from("<I", m, 16)[0]):
        cmd, size = struct.unpack_from("<II", m, off)
        if cmd == 1:
            name = m[off + 8:off + 24].rstrip(b"\0").decode()
            va, vs, fo, fs = struct.unpack_from("<IIII", m, off + 24)
            if vs:
                segs.append((name, va, vs, fo, fs))
        elif cmd == 5:
            entry = struct.unpack_from("<I", m, off + 16 + 15 * 4)[0]
        off += size
    return sorted(segs, key=lambda s: s[1]), entry


# --- branch encodings (identical to mkxnu.py) ---

def arm_blx(site, target):
    """ARM-state BLX <imm> at site to a Thumb function at target."""
    off = (target & ~1) - (site + 8)
    assert off % 2 == 0 and -(1 << 25) <= off < (1 << 25)
    return struct.pack("<I", 0xFA000000 | (((off >> 1) & 1) << 24) | ((off >> 2) & 0xFFFFFF))


def thumb_blx(site, target):
    assert target % 4 == 0
    off = target - ((site + 4) & ~3)
    assert -(1 << 24) <= off < (1 << 24)
    s = (off >> 24) & 1
    i1, i2 = (off >> 23) & 1, (off >> 22) & 1
    j1, j2 = (~i1 ^ s) & 1, (~i2 ^ s) & 1
    hi, lo = (off >> 12) & 0x3FF, (off >> 2) & 0x3FF
    return 0xF000 | (s << 10) | hi, 0xC000 | (j1 << 13) | (j2 << 11) | (lo << 1)


def thumb_bl(site, target):
    assert target & 1
    off = (target & ~1) - (site + 4)
    assert -(1 << 24) <= off < (1 << 24)
    s = (off >> 24) & 1
    i1, i2 = (off >> 23) & 1, (off >> 22) & 1
    j1, j2 = (~i1 ^ s) & 1, (~i2 ^ s) & 1
    return 0xF000 | (s << 10) | ((off >> 12) & 0x3FF), 0xD000 | (j1 << 13) | (j2 << 11) | ((off >> 1) & 0x7FF)


def thumb_call_target(site, h1, h2):
    if h2 & 0x1000:
        s, hi = (h1 >> 10) & 1, h1 & 0x3FF
        j1, j2, lo = (h2 >> 13) & 1, (h2 >> 11) & 1, h2 & 0x7FF
        i1, i2 = (~(j1 ^ s)) & 1, (~(j2 ^ s)) & 1
        off = (s << 24) | (i1 << 23) | (i2 << 22) | (hi << 12) | (lo << 1)
        off -= (s << 25)
        return (site + 4 + off) | 1
    assert h2 & 0xD000 == 0xC000
    s, hi = (h1 >> 10) & 1, h1 & 0x3FF
    j1, j2, lo = (h2 >> 13) & 1, (h2 >> 11) & 1, (h2 >> 1) & 0x3FF
    i1, i2 = (~(j1 ^ s)) & 1, (~(j2 ^ s)) & 1
    off = (s << 24) | (i1 << 23) | (i2 << 22) | (hi << 12) | (lo << 2)
    off -= (s << 25)
    return ((site + 4) & ~3) + off


def macho_cdhash(data):
    magic, _, _, _, ncmds, _, _ = struct.unpack_from("<7I", data, 0)
    assert magic == 0xFEEDFACE
    off = 28
    for _ in range(ncmds):
        cmd, cmdsize = struct.unpack_from("<II", data, off)
        if cmd == 0x1D:
            doff, dsize = struct.unpack_from("<II", data, off + 8)
            smagic, _, count = struct.unpack_from(">III", data, doff)
            assert smagic == 0xFADE0CC0
            for i in range(count):
                slot, boff = struct.unpack_from(">II", data, doff + 12 + i * 8)
                bmagic, blen = struct.unpack_from(">II", data, doff + boff)
                if slot == 0 and bmagic == 0xFADE0C02:
                    return hashlib.sha1(data[doff + boff:doff + boff + blen]).digest()
            raise ValueError("no CodeDirectory in LC_CODE_SIGNATURE")
        off += cmdsize
    raise ValueError("no LC_CODE_SIGNATURE in Mach-O")


def load_trust_cache_hashes(paths):
    hashes = []
    for p in paths:
        data = open(p, "rb").read()
        if data[:4] == b"\xce\xfa\xed\xfe":
            hashes.append(macho_cdhash(data))
        else:
            for line in data.decode().splitlines():
                s = line.split("#", 1)[0].strip()
                if s:
                    h = bytes.fromhex(s)
                    assert len(h) == 20
                    hashes.append(h)
    return hashes


def pack_trust_cache(hashes):
    uniq = sorted(set(hashes))
    uuid = hashlib.sha1(b"".join(uniq)).digest()[:16]
    return struct.pack("<I16sI", 0, uuid, len(uniq)) + b"".join(uniq)


def assemble(src, base):
    with tempfile.TemporaryDirectory() as d:
        s, o, e, b = (os.path.join(d, n) for n in ("a.S", "a.o", "a.elf", "a.bin"))
        open(s, "w").write(".global _start\n_start:\n" + src)
        subprocess.run(["arm-none-eabi-as", "-march=armv7-a", s, "-o", o], check=True)
        subprocess.run(["arm-none-eabi-ld", f"-Ttext={base:#x}", o, "-o", e], check=True)
        subprocess.run(["arm-none-eabi-objcopy", "-O", "binary", e, b], check=True)
        return open(b, "rb").read()


# --- Exynos 5420 trampoline ---
# No SCU (CCI-400 handles coherency), no PL310 (integrated L2), no APLL ramp.
# Just: arm WDT, enable GIC group 1 from NS, jump to XNU.

MON_PA = 0x5A000000         # cpu1mon (~/exynos5/cpu1mon), outside XNU RAM / GPU pool / scanout


MON_CORE = 1                # cpu1mon core (--mon-core); XNU must not use it (cpus <= MON_CORE)


def mon_start_asm(mon_phys, mon_len):
    """Copy cpu1mon to MON_PA and release core 1 into it (as MpParkDxe / exy_cpu_start):
    entry -> SYSRAM_NS + 0x1C, PMU ARM_CORE1_CONFIGURATION = LOCAL_PWR_EN, sev until the
    monitor marks its header (+12) or 100 ms pass."""
    if not mon_len:
        return ""
    return f"""
	@ cpu1mon: copy {mon_len:#x} bytes {mon_phys:#x} -> {MON_PA:#x}, start core {MON_CORE}
	ldr	r0, ={mon_phys:#x}
	ldr	r1, ={MON_PA:#x}
	ldr	r2, ={(mon_len + 3) // 4:#x}
5:	ldr	r3, [r0], #4
	str	r3, [r1], #4
	subs	r2, r2, #1
	bne	5b
	ldr	r1, ={MON_PA + 12:#x}
	mov	r3, #0
	str	r3, [r1]
	dsb
	ldr	r0, =0x0207301C		@ SYSRAM_NS + 0x1C: secondary entry
	ldr	r1, ={MON_PA:#x}
	str	r1, [r0]
	dsb
	ldr	r0, ={0x10042000 + 0x80 * MON_CORE:#x}		@ PMU ARM_CORE{MON_CORE}_CONFIGURATION
	ldr	r1, [r0, #4]
	and	r1, r1, #3
	cmp	r1, #3
	movne	r1, #3
	strne	r1, [r0]
	ldr	r4, ={MON_PA + 12:#x}
	ldr	r6, =0x101C0100		@ MCT G_CNT_L (24 MHz)
	ldr	r7, [r6]
	ldr	r8, =2400000		@ 100 ms
6:	dsb
	sev
	ldr	r1, [r4]
	cmp	r1, #0
	bne	7f
	ldr	r1, [r6]
	sub	r1, r1, r7
	cmp	r1, r8
	blo	6b
7:
"""


def blob_copy_asm(blobs):
    """Copy (src_phys, dst_phys, len) blobs to reserved RAM before XNU runs (e.g. Wi-Fi firmware)."""
    out = ""
    for i, (src, dst, n) in enumerate(blobs):
        out += f"""
	@ blob {i}: copy {n:#x} bytes {src:#x} -> {dst:#x}
	ldr	r0, ={src:#x}
	ldr	r1, ={dst:#x}
	ldr	r2, ={(n + 3) // 4:#x}
1:	ldr	r3, [r0], #4
	str	r3, [r1], #4
	subs	r2, r2, #1
	bne	1b
	dsb
"""
    return out


def trampoline(mailbox, boot_args, entry, stop, mon=(0, 0), blobs=()):
    count = int(66_700_000 / 256 / 128 * WDT_SECONDS)  # PCLK ~66.7 MHz
    if count >= 0x10000:
        count = 0xFFFF
    return f"""
	.syntax unified
	.arm
	cpsid	if
	ldr	r0, ={mailbox:#x}
	ldr	r1, ={MAGIC:#x}
	mov	r2, #1
	mov	r3, #0
	stmia	r0, {{r1, r2, r3}}
	str	r3, [r0, #12]
	str	r3, [r0, #16]
	str	r3, [r0, #20]
	str	r3, [r0, #24]
	@ lines 16-23 black (trampoline reached)
	ldr	r4, =0x67000000 + 2560 * 16 * 4
	ldr	r5, =0xFF000000		@ ARGB black
	mov	r6, #2560 * 8
4:	str	r5, [r4], #4
	subs	r6, r6, #1
	bne	4b
	dsb
	ldr	r4, =0x144201A4
	ldr	r5, [r4]
	orr	r5, r5, #3
	str	r5, [r4]
	dsb
	@ Exynos 5420 WDT at 0x101D0000
	@ PMU WDT reset enable: clear AUTOMATIC_WDT_RESET_DISABLE + MASK_WDT_RESET_REQUEST
	ldr	r0, ={PMU + 0x0408:#x}	@ AUTOMATIC_WDT_RESET_DISABLE
	str	r3, [r0]
	ldr	r0, ={PMU + 0x040C:#x}	@ MASK_WDT_RESET_REQUEST
	str	r3, [r0]
	ldr	r0, ={WDT:#x}
	ldr	r1, ={count:#x}
	str	r1, [r0, #4]		@ WTDAT
	str	r1, [r0, #8]		@ WTCNT
	ldr	r1, =0xff39		@ prescaler 255, enable, /128, reset enable
	str	r1, [r0]
	@ GIC-400: sboot already configured secure side and left us non-secure.
	@ Just make sure GICD_CTLR group 1 is enabled (NS alias).
	ldr	r0, ={GICD_PA:#x}
	ldr	r1, [r0]
	orr	r1, r1, #1		@ enable group 1
	str	r1, [r0]
	dsb
	@ Exynos 5420: CCI-400 handles coherency, L2 is integrated in A15 cluster.
	@ No SCU enable, no PL310 init, no APLL ramp needed.
	@ No SCR/SMC — we are already non-secure from sboot.
{blob_copy_asm(blobs)}
{mon_start_asm(*mon)}
	{"b ." if stop else ""}
	ldr	r0, ={boot_args:#x}
	ldr	pc, ={entry:#x}
	.ltorg
"""


def stub(mailbox):
    return f"""
	.syntax unified
	.arm
	mrc	p15, 0, r12, c1, c0, 0
	ldr	r11, ={mailbox:#x}
	tst	r12, #1
	addne	r11, r11, #{VIRT - PHYS:#x}
	ldr	r12, ={MAGIC:#x}
	str	r12, [r11]
	str	lr, [r11, #4]
	str	sp, [r11, #8]
	mrs	r12, cpsr
	str	r12, [r11, #12]
	add	r12, r11, #64
	stmia	r12, {{r0-r3}}
	mcr	p15, 0, r11, c7, c14, 1
	mcr	p15, 0, r12, c7, c14, 1
	dsb
	b	.
	.ltorg
"""


def dt_add_cpus(dt, ncpus):
    if ncpus <= 2:
        return dt

    def parse_node(buf, off):
        nprops, nchildren = struct.unpack_from("<II", buf, off)
        off += 8
        props = []
        for _ in range(nprops):
            pname = buf[off:off + 32].split(b"\0")[0].decode()
            ln = struct.unpack_from("<I", buf, off + 32)[0] & 0x7FFFFFFF
            val = bytes(buf[off + 36:off + 36 + ln])
            props.append([pname, val])
            off += 36 + align(ln, 4)
        children = []
        for _ in range(nchildren):
            c, off = parse_node(buf, off)
            children.append(c)
        return [props, children], off

    def emit_node(node):
        props, children = node
        out = bytearray(struct.pack("<II", len(props), len(children)))
        for pname, val in props:
            out += pname.encode().ljust(32, b"\0")
            out += struct.pack("<I", len(val))
            out += val + bytes(align(len(val), 4) - len(val))
        for c in children:
            out += emit_node(c)
        return bytes(out)

    def prop_map(props):
        return {p[0]: p for p in props}

    root, end = parse_node(dt, 0)
    assert end <= len(dt)
    for child in root[1]:
        cname = prop_map(child[0])["name"][1].split(b"\0")[0].decode()
        if cname == "cpus":
            cpu1 = next(c for c in child[1] if prop_map(c[0])["name"][1].startswith(b"cpu1\0"))
            for idx in range(2, ncpus):
                clone = [[list(p) for p in cpu1[0]], []]
                pm = prop_map(clone[0])
                pm["name"][1] = f"cpu{idx}\0".encode()
                pm["reg"][1] = struct.pack("<I", idx)
                pm["AAPL,phandle"][1] = struct.pack("<I", (0x1e + idx) << 24)
                ipi_self = 0xc0 + 2 * idx
                ipi_other = ipi_self + 1
                pmu_irq = 0x87 + 4 * idx
                pm["interrupts"][1] = struct.pack("<3I", ipi_self, pmu_irq, ipi_other)
                pm["function-ipi_dispatch"][1] = struct.pack("<3I", 0x0e000000, 0x49504944, ipi_self)
                pm["function-ipi_dispatch_other"][1] = struct.pack("<3I", 0x0e000000, 0x49504944, ipi_other)
                pm["function-enable_core"][1] = struct.pack("<3I", 0x10000000, 0x436f7265, 1 << idx)
                child[1].append(clone)
        elif cname == "arm-io":
            for sub in child[1]:
                sname = prop_map(sub[0])["name"][1].split(b"\0")[0].decode()
                if sname == "aic":
                    pm = prop_map(sub[0])
                    pm["#main-cpus"][1] = struct.pack("<I", ncpus)
                    pm["ipid-mask"][1] = struct.pack("<6I", (1 << (2 * ncpus)) - 1, 0, 0, 0, 0, 0)
                    td = []
                    for idx in range(ncpus):
                        td.extend((0x87 + 4 * idx, 1 << idx))
                    pm["target-destinations"][1] = struct.pack(f"<{len(td)}I", *td)
    return emit_node(root)


def dt_fixup(dt, ramdisk=None, keep=ARM_IO_KEEP):
    dt = bytearray(dt)

    def walk(off, parent=None):
        nprops, nchildren = struct.unpack_from("<II", dt, off)
        off += 8
        name, props = None, {}
        for _ in range(nprops):
            ln = struct.unpack_from("<I", dt, off + 32)[0]
            struct.pack_into("<I", dt, off + 32, ln & 0x7FFFFFFF)
            pname = dt[off:off + 32].split(b"\0")[0].decode()
            props[pname] = (off + 36, ln & 0x7FFFFFFF)
            if pname == "name":
                name = dt[off + 36:off + 36 + (ln & 0x7FFFFFFF)].split(b"\0")[0].decode()
            off += 36 + align(ln & 0x7FFFFFFF, 4)
        for (node, pname), val in DT_SET.items():
            if node == name and pname in props:
                if callable(val):
                    val = val(props[pname][1])
                if not isinstance(val, bytes):
                    val = struct.pack(f"<{len(val)}I", *val) if isinstance(val, tuple) else struct.pack("<I", val)
                assert props[pname][1] == len(val)
                dt[props[pname][0]:props[pname][0] + len(val)] = val
        for (node, pname), new in DT_RENAME.items():
            if node == name and pname in props:
                o = props[pname][0] - 36
                dt[o:o + 32] = new.encode().ljust(32, b"\0")
        if ramdisk and name == "memory-map":
            o, ln = props["MemoryMapReserved-0"]
            assert ln == 8
            dt[o - 36:o - 4] = b"RAMDisk".ljust(32, b"\0")
            dt[o:o + 8] = struct.pack("<II", *ramdisk)
        if (parent == "arm-io" and name not in keep) or (parent == "device-tree" and name in TOP_OFF):
            for k in ["compatible"] if "compatible" in props else ["device_type", "name"]:
                if k in props:
                    o, ln = props[k]
                    dt[o:o + ln] = b"disabled".ljust(ln, b"\0")[:ln - 1].ljust(ln, b"\0")
        for _ in range(nchildren):
            off = walk(off, name)
        return off

    assert walk(0) <= len(dt)
    return bytes(dt)


# --- Framebuffer (Exynos 5420 FIMD1, 2560x1600) ---
FB_PA = 0x67000000   # sboot FIMD1 win0 FB (from lk2nd boot log)
FB_W, FB_H, FB_BPP = 2560, 1600, 32


def boot_args(top, dt_phys, dt_len, cmdline, fb=False):
    cmd_b = cmdline.encode()
    if len(cmd_b) >= 256:
        raise ValueError(f"boot-args too long ({len(cmd_b)} >= 256 bytes): {cmdline!r}")
    vdisp = 0 if "-v" in cmdline.split() else 1
    video = (FB_PA, vdisp, FB_W * FB_BPP // 8, FB_W, FB_H, FB_BPP) if fb else (0, 0, 0, 0, 0, 0)
    ba = struct.pack("<HHIIII6IIII256sII", 1, 2, VIRT, PHYS, MEMSIZE, top, *video,
                     0, p2v(dt_phys), dt_len, cmd_b, 0, MEMSIZE)
    assert len(ba) == 0x140
    return ba


# --- iPad 2 (k94) iOS 9.3.5 kernel addresses ---
# Core kernel (__TEXT, __DATA): IDENTICAL to iPhone 4S (n94)
# PRELINK_TEXT: different kext layout

STUB_AREA = (0x800c5110, 0x800c6000)
HDR_AREA = (0x80001a20, 0x80002000)
SHIM_DIR = os.path.join(ROOT, "xnushim5420")

# iPad 2 DRV_AREA: AppleVXE380 __text (shifted from n94 by -0x1A000)
DRV_AREA = (0x810e6a48, 0x8110aef8)
DRV_KEXT_MATCH = (b"vxe,s5l8940x", b"vxe,s5l8945x")
PRELINK_INFO_VA, PRELINK_INFO_SIZE = 0x811ec000, 0xa8000

# Core kernel patches (all in __TEXT — identical between n94 and k94)
TIMER_INIT_SITE = 0x80388958
TIMER_INIT_ORIG = bytes.fromhex("42f214016ff0004242 50 42f2100101224250 42f21801002c4250".replace(" ", ""))
AMFI_BOOTARG_GATE = 0x80764fec
AMFI_BOOTARG_ORIG = bytes.fromhex("71d0")
AMFI_TC_INIT_SITE = 0x807650da
AMFI_TC_INIT_ORIG = bytes.fromhex("c0f80080")
TBD_OPS = 0x803f5790
USER_FAULT_SITE = 0x800ccbc2
ICACHE_INV_ALL = 0x800bd0fc     # InvalidatePoU_Icache: mcr ICIALLU
VM_FAULT_INTERNAL = 0x800792c5

# HOOKS: all in __TEXT, identical to n94
HOOKS = {
    0x803891bc: (bytes.fromhex("b0b502af04464df2"), "exy_putc"),
    0x80366e40: (bytes.fromhex("b0b502af05460c46"), "exy_cpu_signal"),
    0x800287bc: (bytes.fromhex("b0b502af4df69e65"), "exy_tap_conslog"),
    0x80364c94: (bytes.fromhex("80b56f4682b043f6"), "exy_gmt_time"),
    0x80364cc4: (bytes.fromhex("014643f61e30c0f2"), "exy_set_gmt_time"),
    0x80363c08: (bytes.fromhex("b0b502af0d460168"), "exy_get_utc_time"),
    0x80363c20: (bytes.fromhex("0268d2f888231047"), "exy_set_utc_time"),
    0x8055189c: (bytes.fromhex("f0b503af4df8048d"), "exy_get_utc_time"),
    0x80551938: (bytes.fromhex("b0b502af87b01748"), "exy_set_utc_time"),
    0x800ce390: (bytes.fromhex("b0b502af48f24e10"), "exy_cons_putc"),
    0x80364390: (bytes.fromhex("f0b503af2de9000d"), "exy_halt_restart"),
}

# VTABLE_HOOKS: iPad 2 addresses (re-derived from k94 PRELINK_TEXT)
VTABLE_HOOKS = {
    # AppleInterruptController (AIC kext shifted -0xD000 from n94)
    0x80eff420: (0x80efe5a9, "exy_aic_read"),
    0x80eff424: (0x80efe5c1, "exy_aic_write"),
    # memdev (in __DATA — identical)
    0x80404908: (0x800d4461, "exy_md_strategy"),
    # AppleARMCPU (identical between n94 and k94)
    0x80579038: (0x8054cb9d, "exy_cpu_quiesce"),
    0x8057903c: (0x8054cbcd, "exy_cpu_start"),
    # IOAudio2Device (IOAudio2Family kext shifted -0x1cd000 from n94)
    0x809452cc: (0x80333951, "exy_audio_get_wl"),
    0x80945440: (0x80941f21, "exy_audio_start_io"),
    0x80945444: (0x80941f6d, "exy_audio_stop_io"),
    0x8094546c: (0x80942381, "exy_audio_set_ctrl"),
    0x80945470: (0x80942391, "exy_audio_set_mctrl"),
    0x80945480: (0x809423f5, "exy_audio_change_sr"),
    0x80945484: (0x809423fd, "exy_audio_change_fmt"),
    0x80945488: (0x80942405, "exy_audio_set_active"),
    0x8094548c: (0x80942409, "exy_audio_m7"),
    0x80945490: (0x80942411, "exy_audio_m12"),
    0x80945494: (0x80942415, "exy_audio_get_out_buf"),
    0x80945498: (0x8094241d, "exy_audio_get_in_buf"),
    0x8094549c: (0x80942425, "exy_audio_get_ctrl_buf"),
}

EMMC_SYSTEM_LBA = 327680       # mmcblk0p18 start (sysfs); PIT offsets use other units
EMMC_USERDATA_LBA = 6103040     # mmcblk0p21 start (sysfs); md1 = first 1 GiB (var.raw)
EMMC_VAR_SECTORS = 1 << 21      # 1 GiB
EMMC_ROOT_SIZE = 0x7ffff000
MDEV_CDEVSW = 0x80410030        # memdev cdevsw {open, close, read, write, ioctl, ...}
MDEVRW = 0x800d4829
TBD_OPS_ORIG = struct.pack("<4I", 0x800c8bcc, 0x800c8be0, 0x800c8c0c, 0x800c8c20)
EXC_VECTORS = 0x803e6044           # ExceptionVectorsTable (reset, undef, swi, pabt, dabt, addrexc, irq, decirq)
IRQ_VECTOR_SLOT = 0x803e605c       # ExceptionVectorsTable (0x803e6044) slot 6: irq
FLEH_IRQ = 0x800c68e0
DECIRQ_RTCLOCK_CALL = 0x800c6c08   # fleh_decirq: blx rtclock_intr (ARM -> Thumb)
RTCLOCK_INTR = 0x800cb74c
IDLE_CHECK_CALL = 0x800bd330       # cpu_idle: bl deadline check (0x800cbd6c)
IDLE_WFI_CALL = 0x800bd420         # cpu_idle: blx arm_wfi
ARM_WFI = 0x800c835c

# KPATCH: core kernel binary fixes (all __TEXT — identical)
KPATCH = {
    0x800be3a4: (bytes.fromhex("dbf80000"), bytes.fromhex("5bf8040c")),
    0x8027bb8a: (bytes.fromhex("4af60041" "0546" "cff62341" "0622"),
                 bytes.fromhex("44f24021" "0546" "c0f20f01" "0022")),
    0x8054c5c2: (bytes.fromhex("59d0"), bytes.fromhex("00bf")),
}

SCTLR_V_SITE, SCTLR_V_ORIG, SCTLR_V_NOHI = 0x800c7400, 0xE3877B0E, 0xE3877B06


def build_shim(text_va, data_va):
    cflags = ["-mthumb", "-march=armv7-a", "-mfloat-abi=soft", "-fcall-used-r9", "-Os", "-mno-unaligned-access",
              "-ffreestanding", "-fno-builtin", "-nostdlib", "-Wall", "-Werror"]
    with tempfile.TemporaryDirectory() as d:
        elf = os.path.join(d, "shim.elf")
        drvs = []
        for src in ("gpu.c", "disp.c", "touch.c", "drivers.c", "audio.c", "wifi.c", "battery.c", "cpufreq.c", "audiohw.c", "wlan.c", "sensors.c"):
            obj = os.path.join(d, src[:-2] + ".o")
            extra = (["-mno-unaligned-access", f"-I{SHIM_DIR}/mali"] if src == "gpu.c" else
                     ["-mno-unaligned-access", f"-I{SHIM_DIR}/batt"] if src in ("battery.c", "audiohw.c") else
                     ["-mno-unaligned-access", f"-I{SHIM_DIR}/cpufreq"] if src == "cpufreq.c" else
                     ["-mno-unaligned-access", f"-I{SHIM_DIR}/wlan"] if src == "wlan.c" else [])
            subprocess.run(["arm-none-eabi-gcc", *cflags, *extra, "-c", "-o", obj, f"{SHIM_DIR}/{src}"], check=True)
            subprocess.run(["arm-none-eabi-objcopy", "--prefix-alloc-sections=.drv", obj], check=True)
            drvs.append(obj)
        subprocess.run(["arm-none-eabi-gcc", *cflags,
                        f"-Wl,--defsym=TEXT_BASE={text_va:#x}", f"-Wl,--defsym=DATA_BASE={data_va:#x}",
                        f"-Wl,--defsym=DRV_BASE={DRV_AREA[0]:#x}",
                        f"-Wl,-T,{SHIM_DIR}/shim.ld", "-Wl,-e,0", "-o", elf,
                        f"{SHIM_DIR}/fiq.S", f"{SHIM_DIR}/taps.S", f"{SHIM_DIR}/shim.c", *drvs, "-lgcc"], check=True)
        # Every allocated section must land in .text/.drv/.data: an orphan (e.g. a doubly
        # prefixed .drv.drv.text) is linked right after .text, over live kernel code, and
        # never copied into the image.
        sh = subprocess.run(["arm-none-eabi-readelf", "-SW", elf], capture_output=True, text=True, check=True).stdout
        for line in sh.splitlines():
            f = line.replace("[ ", "[").split()
            if len(f) > 7 and f[0].startswith("[") and "A" in f[7] and f[1] not in (".text", ".drv", ".data"):
                raise SystemExit(f"shim: orphan allocated section {f[1]} at {f[3]}")
        st = subprocess.run(["arm-none-eabi-readelf", "-sW", elf], capture_output=True, text=True, check=True).stdout
        syms = {f[7]: int(f[1], 16) for f in (l.split() for l in st.splitlines())
                if len(f) == 8 and f[0][:-1].isdigit() and f[6] != "UND"}
        out = []
        for sec in (".text", ".data", ".drv"):
            b = os.path.join(d, sec[1:] + ".bin")
            subprocess.run(["arm-none-eabi-objcopy", "-O", "binary", "-j", sec, elf, b], check=True)
            out.append(open(b, "rb").read())
        return out[0], out[1], out[2], syms


# daibutsu / EverPwnage kernel patch set for this exact kernelcache
# (xnu-3248.61.1 S5L8940X, 13G36 / iPad2,2 9.3.5). Offsets were produced by
# compiling LukeZGD/EverPwnage's patchfinder.c on the host against this kernel
# (work/jb/pf_host.c) -- same code a real untether runs on-device, so the sites
# match the published jailbreak rather than being guessed. Applied statically to
# the kernelcache (we build it; nothing checks its signature) instead of at
# runtime via an exploit. This is what lets installd register and iOS launch an
# ad-hoc-signed app like Cydia: installd's -[MIGlobalConfiguration
# codeSigningEnforcementIsDisabled] consults the kernel's enforcement state, and
# with cs_enforcement_disable + PE_i_can_has_debugger set it takes the "allowing
# bundle despite its ad-hoc signature" path instead of 0xe800801c.
JB_SBOPS = 0x80f8b338          # sandbox mac_policy_ops table
JB_SB_ZERO = (                 # mpo_* fields daibutsu nulls out (offsetof into mac_policy_ops)
    72, 144, 360, 632, 1336, 480, 980, 1008, 1016, 1020, 1024, 1028, 1032, 1036, 1040,
    1044, 1056, 1060, 1068, 1080, 1100, 1104, 1108, 1112, 1116, 1120, 1124, 1128, 1132,
    1212, 1264)


def apply_jb_patches(img, v2p, start):
    def w32(va, val):
        struct.pack_into("<I", img, v2p(va) - start, val)

    def cur(va):
        return struct.unpack_from("<I", img, v2p(va) - start)[0]

    NOP = 0xbf00bf00
    # code patches: neutralise the signature / enforcement checks
    for va, old16 in ((0x8007e234, 0xf026),   # vm_map_enter
                      (0x8007faa4, 0xf021),   # vm_map_protect
                      (0x809c4722, 0xf040),   # mapForIO (kIOReturnLockedWrite)
                      (0x802c2b42, 0xd00c),   # csops
                      (0x8076489a, 0x2800),   # amfi_file_check_mmap
                      (0x80f17748, 0xf003),   # sandbox: _mac_vnode_check* i_can_has_debugger gate
                      (0x802fded8, 0xf000)):  # task_for_pid 0 (tfp0)
        assert struct.unpack_from("<H", img, v2p(va) - start)[0] == old16, f"JB code {va:#x}"
        w32(va, NOP)
    # vm_fault_enter: skip the "page not validly signed" bail (movs r2,#1)
    o = v2p(0x80076f1e) - start
    assert struct.unpack_from("<H", img, o)[0] == 0x69ba, "JB vm_fault_enter"
    struct.pack_into("<H", img, o, 0x2201)
    # mount: bne.n -> b.n so MNT_UPDATE remounts of / are allowed (byte 0xd1 -> 0xe0)
    o = v2p(0x800f1381) - start
    assert img[o] == 0xd1, "JB mount"
    img[o] = 0xe0
    # data globals
    assert cur(0x80404124) == 1, "JB proc_enforce"
    w32(0x80404124, 0)                         # proc_enforce = 0
    w32(0x803a92c4, 1)                         # PE_i_can_has_debugger_1 = 1
    w32(0x80457070, 1)                         # PE_i_can_has_debugger_2 = 1
    # AMFI: amfi_get_out_of_my_way (byte-1) and cs_enforcement_disable
    oa = v2p(0x80780bf0) - start
    assert img[oa] == 0 and img[oa + 1] == 0, "JB cs_enforcement"
    img[oa] = 1
    img[oa + 1] = 1
    # sandbox: null the vnode/proc/mmap/exec mac hooks. Sanity-check the table base
    # via hooks known to be populated (exec, cred_label_update_execve); not every
    # slot is used, so the rest are zeroed idempotently like daibutsu does.
    assert cur(JB_SBOPS + 1032) & 0xfff00000 == 0x80f00000, "JB sbops base (vnode_check_exec)"
    assert cur(JB_SBOPS + 72) & 0xfff00000 == 0x80f00000, "JB sbops base (cred_update_execve)"
    for off in JB_SB_ZERO:
        w32(JB_SBOPS + off, 0)
    print(f"[mkxnu] jailbreak: cs_enforcement/AMFI/sandbox patched "
          f"({len(JB_SB_ZERO)} mac hooks nulled)")


def build(cps, stop, cmdline, ramdisk=None, emmc_root=False, fb=False, trust_cache=(),
          disp=False, gpu=False, gpu_demo=False, emmc_var=False, mon=None, blobs=()):
    m = open(KERNEL, "rb").read()
    segs, entry = macho_segments(m)
    start = v2p(segs[0][1])
    kend = v2p(max(va + vs for _, va, vs, _, _ in segs))

    text_va, gap_end = STUB_AREA
    assert m[text_va - segs[0][1] + segs[0][3]:gap_end - segs[0][1] + segs[0][3]].count(0) == gap_end - text_va

    ncpus = 1
    for tok in cmdline.split():
        if tok.startswith("cpus=") and tok[5:].isdigit():
            ncpus = max(1, min(4, int(tok[5:])))

    dt = dt_add_cpus(open(DTREE, "rb").read(), ncpus)
    dt_phys = align(kend, PAGE)
    ba_phys = align(dt_phys + len(dt), PAGE)
    tr_phys = ba_phys + PAGE
    data_phys = tr_phys + PAGE
    shim, shim_data, drv, syms = build_shim(text_va, p2v(data_phys))
    assert text_va + len(shim) <= gap_end, f"shim overflows the gap by {text_va + len(shim) - gap_end:#x}"
    assert DRV_AREA[0] + len(drv) <= DRV_AREA[1], f"drivers overflow DRV_AREA by {DRV_AREA[0] + len(drv) - DRV_AREA[1]:#x}"
    stub_va = HDR_AREA[0]
    mailbox = v2p(syms["exy_mailbox"])
    rd = open(ramdisk, "rb").read() if ramdisk else b""
    tc = pack_trust_cache(load_trust_cache_hashes(trust_cache)) if trust_cache else b""
    tc_phys = align(data_phys + len(shim_data), PAGE)
    rd_phys = align(tc_phys + len(tc), PAGE)
    top = align(rd_phys + len(rd), 0x4000)
    assert top <= PHYS + MEMSIZE, f"image top {top:#x} exceeds XNU RAM end {PHYS + MEMSIZE:#x}"
    # cpu1mon rides above top (XNU's free memory): the trampoline copies it out before XNU runs
    mon_phys = top
    img_end = top + (len(mon) if mon else 0)
    blob_place = []                                  # (src_phys, dst_phys, data), after the monitor
    for dst, data in blobs:
        img_end = align(img_end, 0x10)
        blob_place.append((img_end, dst, data))
        img_end += len(data)
        assert not (PHYS <= dst < PHYS + MEMSIZE), f"blob {dst:#x} inside XNU RAM"
    assert img_end <= PHYS + MEMSIZE

    keep = set(ARM_IO_KEEP)
    if disp:
        keep.add("clcd")
    if gpu:
        keep.add("sgx")
    dt = dt_fixup(dt, (rd_phys, len(rd)) if rd else (rd_phys, EMMC_ROOT_SIZE) if emmc_root else None, keep)

    img = bytearray(img_end - start)

    def put(phys, data):
        o = phys - start
        assert 0 <= o and o + len(data) <= len(img)
        img[o: o + len(data)] = data

    for _, va, vs, fo, fs in segs:
        put(v2p(va), m[fo:fo + min(fs, vs)])
    for va, (old, new) in KPATCH.items():
        o = v2p(va) - start
        assert img[o:o + len(old)] == old, f"KPATCH {va:#x}: unexpected bytes"
        img[o:o + len(new)] = new
    put(v2p(text_va), shim)
    put(data_phys, shim_data)
    put(v2p(syms["exy_ncpus"]), struct.pack("<I", ncpus))
    put(v2p(syms["exy_smp_boot_info"]) + 16, struct.pack("<I", top))
    put(v2p(DRV_AREA[0]), drv)

    info_lo = v2p(PRELINK_INFO_VA) - start
    for name in DRV_KEXT_MATCH:
        n = img.count(name, info_lo, info_lo + PRELINK_INFO_SIZE)
        assert n == 1, f"{name}: {n} matches in __PRELINK_INFO"
        o = img.index(name, info_lo, info_lo + PRELINK_INFO_SIZE)
        img[o:o + len(name)] = b"vxe,disabled"

    if emmc_root:
        put(v2p(syms["exy_emmc_lba"]), struct.pack("<I", EMMC_SYSTEM_LBA))
        # raw /dev/rmdN read/write -> physio(exy_md_strategy)
        for slot, sym in ((MDEV_CDEVSW + 8, "exy_md_read"), (MDEV_CDEVSW + 12, "exy_md_write")):
            o = v2p(slot) - start
            assert struct.unpack_from("<I", img, o)[0] == MDEVRW, f"mdevcdevsw {slot:#x}"
            struct.pack_into("<I", img, o, syms[sym])
    if tc:
        put(tc_phys, tc)
        put(v2p(syms["exy_tc_head"]), struct.pack("<I", p2v(tc_phys)))

    o = v2p(AMFI_BOOTARG_GATE) - start
    assert img[o:o + len(AMFI_BOOTARG_ORIG)] == AMFI_BOOTARG_ORIG
    img[o:o + 2] = bytes.fromhex("00bf")

    o = v2p(AMFI_TC_INIT_SITE) - start
    assert img[o:o + len(AMFI_TC_INIT_ORIG)] == AMFI_TC_INIT_ORIG
    img[o:o + 4] = struct.pack("<HH", *thumb_bl(AMFI_TC_INIT_SITE, syms["exy_amfi_init_tc"]))

    o = v2p(TIMER_INIT_SITE) - start
    assert img[o:o + len(TIMER_INIT_ORIG)] == TIMER_INIT_ORIG
    call = struct.pack("<HH", *thumb_bl(TIMER_INIT_SITE, syms["exy_timer_init"]))
    img[o:o + 26] = call + bytes.fromhex("00bf") * 9 + bytes.fromhex("002c00bf")

    o = v2p(TBD_OPS) - start
    assert img[o:o + 16] == TBD_OPS_ORIG
    img[o:o + 16] = struct.pack("<4I", *(syms[s] for s in (
        "exy_fiq", "exy_get_timebase", "exy_get_decrementer", "exy_set_decrementer")))

    # Non-secure 5420: timer is an IRQ, not FIQ. Pre-dispatch the IRQ vector
    # (timer -> fleh_decirq) and hook fleh_decirq's rtclock_intr call.
    o = v2p(IRQ_VECTOR_SLOT) - start
    assert struct.unpack_from("<I", img, o)[0] == FLEH_IRQ
    struct.pack_into("<I", img, o, syms["exy_irq_entry"])
    o = v2p(DECIRQ_RTCLOCK_CALL) - start
    assert img[o:o + 4] == arm_blx(DECIRQ_RTCLOCK_CALL, RTCLOCK_INTR)
    img[o:o + 4] = arm_blx(DECIRQ_RTCLOCK_CALL, syms["exy_decirq"])

    # Diagnostic exception taps: undef / pabt / dabt vector slots
    for slot, orig, sym in ((EXC_VECTORS + 4, 0x800c6048, "exy_undef_tap"),
                            (EXC_VECTORS + 12, 0x800c651c, "exy_pabt_tap"),
                            (EXC_VECTORS + 16, 0x800c6690, "exy_dabt_tap")):
        o = v2p(slot) - start
        assert struct.unpack_from("<I", img, o)[0] == orig, f"vector slot {slot:#x}"
        struct.pack_into("<I", img, o, syms[sym])

    # SMP on Cortex-A15: InvalidatePoU_Icache uses ICIALLU, which on the iPad 2's
    # A9 (ACTLR.FW) was broadcast; the A15 has no FW bit and a PIPT I-cache, so
    # the other cores kept stale code for recycled pages (random user crashes).
    # Make it ICIALLUIS (+ the A9-only BPIALL is covered: A15 BTB needs no flush).
    o = v2p(ICACHE_INV_ALL) - start
    assert struct.unpack_from("<I", img, o)[0] == 0xee070f15, "ICIALLU site"
    struct.pack_into("<I", img, o, 0xee070f11)
    # Same for the local TLB flushes (flush_core_tlb / flush_core_tlb_asid):
    # TLBIALL -> TLBIALLIS, TLBIASID -> TLBIASIDIS.
    # The two platform kexts carry their own copies (TLBIALL, ICIALLU, BPIALL): broadcast those as well.
    for va, old_w, new_w in ((0x800c8444, 0xee080f17, 0xee080f13),
                             (0x800c84a0, 0xee080f57, 0xee080f53),
                             (0x80e7e72c, 0xee080f17, 0xee080f13), (0x8104372c, 0xee080f17, 0xee080f13),
                             (0x80e8a140, 0xee070f15, 0xee070f11), (0x81045d70, 0xee070f15, 0xee070f11),
                             (0x80e7e880, 0xee070fd5, 0xee070fd1), (0x81043880, 0xee070fd5, 0xee070fd1)):
        o = v2p(va) - start
        assert struct.unpack_from("<I", img, o)[0] == old_w, f"TLB op at {va:#x}"
        struct.pack_into("<I", img, o, new_w)

    apply_jb_patches(img, v2p, start)

    # TEX remap: XNU loads PRRR = 0x1f08022a (NS1=1, NS0=0), so Normal pages whose PTE has S=0 are
    # non-shareable -> no cross-core D-cache coherency on the A15. Set NS0 too (PRRR 0x1f0c022a) so every
    # Normal mapping is inner shareable. common start path (boot cpu + secondaries): movt r11, #0x1f08.
    o = v2p(0x800c73e0) - start
    assert struct.unpack_from("<I", img, o)[0] == 0xe341bf08, "PRRR movt"
    struct.pack_into("<I", img, o, 0xe341bf0c)

    o = v2p(USER_FAULT_SITE) - start
    assert img[o:o + 4] == struct.pack("<HH", *thumb_bl(USER_FAULT_SITE, VM_FAULT_INTERNAL))
    img[o:o + 4] = struct.pack("<HH", *thumb_bl(USER_FAULT_SITE, syms["exy_user_vm_fault"]))

    for va, (orig, sym) in HOOKS.items():
        assert va % 4 == 0
        o = v2p(va) - start
        assert img[o:o + len(orig)] == orig, f"HOOK {va:#x} ({sym}): unexpected bytes {img[o:o + 8].hex()}"
        img[o:o + 8] = bytes.fromhex("dff800f0") + struct.pack("<I", syms[sym])

    for va, (orig, sym) in VTABLE_HOOKS.items():
        o = v2p(va) - start
        assert img[o:o + 4] == struct.pack("<I", orig), f"vtable slot {va:#x}: expected {orig:#x}, got {struct.unpack_from('<I', img, o)[0]:#x}"
        img[o:o + 4] = struct.pack("<I", syms[sym])

    if gpu_demo:
        put(v2p(syms["exy_gpu_on"]), struct.pack("<I", 1))
    if emmc_var:
        put(v2p(syms["exy_var_lba"]), struct.pack("<I", EMMC_USERDATA_LBA))
        put(v2p(syms["exy_var_sectors"]), struct.pack("<I", EMMC_VAR_SECTORS))

    if disp:
        # AKS patches: AppleKeyStore kext shifted -0x6000 from n94 to k94
        for aks_va, orig_b, new_b in (
            (0x80f9a986, "00f0f9fc", "002000bf"),  # no-effaceable-storage=1
            (0x80f9b25c, "15f002fc", "002000bf"),  # waitForMatchingService("IOAESAccelerator") -> NULL
            (0x80f9bb10, "90b5", "7047"),           # wait_for_systembag() -> bx lr
            (0x80f9c4b4, "0020", "0420"),           # sel 7 get_lock_state: init state = 4 (unlocked)
            (0x80f9c504, "fdf7a0ff", "002000bf"),   # sel 7 bl aks_get_lock_state -> movs r0, #0; nop
            (0x80f9d6be, "58b9", "0be0"),           # cbnz -> b.n
            (0x80f9d6d4, "f4d0", "00bf"),           # beq -> nop
            (0x80f9d74c, "f4d0", "00bf"),           # sel 17 beq -> nop
            (0x80f9d7d2, "f4d0", "00bf"),           # beq -> nop
            (0x80f9d8b0, "f4d0", "00bf"),           # beq -> nop
            (0x80f9decc, "72d0", "00bf"),           # beq -> nop
            (0x80f9dfca, "f4d0", "00bf"),           # beq -> nop
            # cprotect patches (in __TEXT, identical between n94/k94)
            (0x8026bfa6, "2d26", "0026"),           # cprotect_get_class: movs r6, #45 -> #0
            (0x8026c0d4, "2d25", "0025"),           # cprotect_set_class: movs r5, #45 -> #0
            (0x8028d554, "2d20", "0020"),           # fcntl cprotect: movs r0, #45 -> #0
            (0x8028d616, "2d20", "0020"),           # fcntl F_GETPROTECTIONLEVEL: movs r0, #45 -> #0
        ):
            o = v2p(aks_va) - start
            orig = bytes.fromhex(orig_b)
            assert img[o:o + len(orig)] == orig, f"AKS {aks_va:#x}: unexpected bytes {img[o:o+len(orig)].hex()}"
            img[o:o + len(orig)] = bytes.fromhex(new_b)

        # AKS function hooks (shifted -0x6000)
        for aks_fn_va, orig_h, aks_sym in (
            (0x80f99ef0, "b0b502af83b0bd68", "exy_aks_get_device_state"),
            (0x80fa95a4, "f0b503af82b01546", "exy_aks_get_config"),
            (0x80f9b234, "f0b503af05462c46", "exy_aks_find_aes"),
            (0x80f9935c, "f0b503af2de9000d", "exy_aks_hw_aes"),
            (0x80f9adec, "f0b503af2de90005", "exy_aks_wrap_key"),
            (0x80f9affc, "f0b503af2de90005", "exy_aks_unwrap_key"),
        ):
            assert aks_fn_va % 4 == 0
            aks_o = v2p(aks_fn_va) - start
            orig = bytes.fromhex(orig_h)
            assert img[aks_o:aks_o + 8] == orig, f"AKS hook {aks_fn_va:#x} ({aks_sym}): unexpected bytes {img[aks_o:aks_o+8].hex()}"
            img[aks_o:aks_o + 8] = bytes.fromhex("dff800f0") + struct.pack("<I", syms[aks_sym])

        # IOSurface patches (kext unchanged between n94/k94)
        for surf_va, orig_b, new_b in (
            (0x80616806, "d0b1", "1ae0"),  # cbz r0 -> b.n (skip /vram lookup)
            (0x80616850, "e0b1", "1ce0"),  # cbz r0 -> b.n (skip /arm-io/edram lookup)
        ):
            o = v2p(surf_va) - start
            orig = bytes.fromhex(orig_b)
            assert img[o:o + len(orig)] == orig, f"IOSurface {surf_va:#x}: unexpected bytes"
            img[o:o + len(orig)] = bytes.fromhex(new_b)

        # CLCD/IOMobileFramebuffer vtable patches (shifted -0x1c3000)
        iomfb_vt = v2p(0x80b80700) - start
        for vt_va, s270_orig in ((0x80ba72f0, 0x80b88eb5), (0x80ba79e4, 0x80b8a959)):
            clcd_vt = v2p(vt_va) - start
            assert struct.unpack_from("<I", img, clcd_vt + 270 * 4)[0] == s270_orig
            for slot in (43, 122, 139, 211, 221, *range(236, 312)):
                img[clcd_vt + slot * 4:clcd_vt + slot * 4 + 4] = img[iomfb_vt + slot * 4:iomfb_vt + slot * 4 + 4]
            for slot, val in ((90, syms["exy_clcd_start"]),
                              (146, 0x80b74099),   # IOMobileFramebuffer::newUserClient (shifted)
                              (262, 0x80b79eb9), (263, 0x80b79eb9),
                              (270, syms["exy_clcd_start_hardware"]),
                              (272, syms["exy_clcd_swap_begin"]),
                              (275, syms["exy_clcd_verify_swap"]),
                              (278, syms["exy_clcd_s278"]),
                              (312, syms["exy_clcd_noop"])):
                struct.pack_into("<I", img, clcd_vt + slot * 4, val)

    if gpu:
        old_b, new_b = b"IMGSGX543GLDriver", b"Mali400GLDriverEX"
        assert len(old_b) == len(new_b)
        assert img.count(old_b, info_lo, info_lo + PRELINK_INFO_SIZE) == 1
        bo = img.index(old_b, info_lo, info_lo + PRELINK_INFO_SIZE)
        img[bo:bo + len(old_b)] = new_b
        # SGX/Mali vtables (shifted -0x1c3000)
        sgx_vt, uc_vt = v2p(0x80c3e2b8) - start, v2p(0x80c3ecc4) - start
        for vt, slot, orig, new in (
            (sgx_vt, 90, 0x80c2e651, syms["exy_sgx_start"]),
            (sgx_vt, 91, 0x80c2f6f5, 0x80332409),   # IOService::stop (kernel, no shift)
            (sgx_vt, 146, 0x80c321b1, 0x803397c1),   # IOService::newUserClient (kernel, no shift)
            (uc_vt, 90, 0x80c1da35, syms["exy_mali_uc_start"]),
            (uc_vt, 91, 0x80c1db09, syms["exy_mali_uc_stop"]),
            (uc_vt, 208, 0x80c1e28d, syms["exy_mali_external_method"]),
            (uc_vt, 212, 0x80c1dba1, syms["exy_mali_client_close"]),   # IOUserClient::clientClose
            (uc_vt, 218, 0x8036e199, syms["exy_mali_client_memory"]),
        ):
            assert struct.unpack_from("<I", img, vt + slot * 4)[0] == orig
            struct.pack_into("<I", img, vt + slot * 4, new)

    put(dt_phys, dt)
    put(rd_phys, rd)
    put(ba_phys, boot_args(top, dt_phys, len(dt), cmdline, fb))

    code = assemble(stub(mailbox), stub_va)
    put(v2p(stub_va), code)

    put(v2p(syms["exy_wifi_mac"]), WIFI_MAC)       # wlan.c programs it into the BCM4354 (cur_etheraddr)
    if mon:
        put(mon_phys, mon)
        put(v2p(syms["exy_mon_on"]), struct.pack("<I", 1))
    for src, dst, data in blob_place:
        put(src, data)
    tramp_code = assemble(trampoline(mailbox, ba_phys, v2p(entry), stop,
                                     (mon_phys, len(mon)) if mon else (0, 0),
                                     [(src, dst, len(data)) for src, dst, data in blob_place]), tr_phys)
    assert len(tramp_code) <= PAGE
    put(tr_phys, tramp_code)

    for va, mode in cps:
        o = v2p(va) - start
        if mode == "a":
            from struct import pack
            off = stub_va - (va + 8)
            assert off % 4 == 0 and -(1 << 25) <= off < (1 << 25)
            img[o:o + 4] = struct.pack("<I", 0xEB000000 | ((off >> 2) & 0xFFFFFF))
        else:
            img[o:o + 4] = struct.pack("<HH", *thumb_blx(va, stub_va))

    info = dict(start=start, entry=v2p(entry), stub=stub_va, shim=text_va, shim_data=data_phys,
                dt=dt_phys, boot_args=ba_phys, tramp=tr_phys, mailbox=mailbox, top=top, ncpus=ncpus,
                log=v2p(syms["exy_log"]), smp=v2p(syms["exy_smp_entered"]))
    return bytes(img), info


LK2ND_LOAD = 0x20008000  # ABOOT_FORCE_KERNEL_ADDR from lk2nd config

def relocator_stub(xnu_start, xnu_size, tramp_pa):
    """ARM stub loaded at LK2ND_LOAD: copies xnu.bin into place, jumps to trampoline.

    lk2nd calls entry(0, machtype, tags) with caches/MMU off.
    Layout at LK2ND_LOAD: [stub (512 bytes)] [xnu.bin payload]
    Stub copies payload from LK2ND_LOAD+512 to xnu_start, then jumps to tramp_pa.
    """
    stub_size = 512
    src = LK2ND_LOAD + stub_size
    words = (xnu_size + 3) // 4
    fb = 0x67000000
    stride = 2560
    safe = (max(xnu_start, src) + xnu_size + 0x100000) & ~0xFFFFF
    # lk2nd's cmd_boot zeroes bytes 8-15 (kernel64_hdr.text_offset "HACK") and
    # probes the arm64 magic at 0x38, so keep 0x04-0x3F free of code.
    return assemble(f"""
	.syntax unified
	.arm
	b	0f
	.space	0x3C
0:	cpsid	if
	@ clear top half to black
	ldr	r0, ={fb:#x}
	ldr	r1, =0xFF000000		@ ARGB black
	ldr	r2, ={stride * 800}	@ 800 lines = top half
2:	str	r1, [r0], #4
	subs	r2, r2, #1
	bne	2b
	@ clear bottom half to black
	ldr	r1, =0xFF000000		@ ARGB black
	ldr	r2, ={stride * 800}
5:	str	r1, [r0], #4
	subs	r2, r2, #1
	bne	5b
	dsb
	@ SW trigger: command-mode panel needs explicit push
	ldr	r0, =0x144201A4		@ FIMD1 timing + TRIGCON
	ldr	r1, [r0]
	orr	r1, r1, #3		@ TRGMODE | SWTRGCMD
	str	r1, [r0]
	dsb
	@ The copy destination overlaps this stub, so run the copy loop from
	@ scratch RAM above both payload ranges. copyfn uses no literals.
	adr	r0, copyfn
	ldr	r1, ={safe:#x}
	mov	r2, #(copyfn_end - copyfn) / 4
4:	ldr	r3, [r0], #4
	str	r3, [r1], #4
	subs	r2, r2, #1
	bne	4b
	dsb
	isb
	ldr	r0, ={xnu_start:#x}	@ dst
	ldr	r1, ={src:#x}		@ src (right after this stub)
	ldr	r2, ={words:#x}		@ word count
	ldr	r4, ={tramp_pa:#x}
	ldr	r5, ={fb:#x}
	ldr	r6, ={stride * 400}
	ldr	r7, =0x144201A4		@ FIMD1 timing + TRIGCON
	ldr	r8, =0xFF000000		@ ARGB black
	ldr	pc, ={safe:#x}
	.ltorg
	.balign	4
copyfn:
1:	ldr	r3, [r1], #4
	str	r3, [r0], #4
	subs	r2, r2, #1
	bne	1b
	dsb
	@ top 400 lines black again (copy done)
3:	str	r8, [r5], #4
	subs	r6, r6, #1
	bne	3b
	dsb
	ldr	r1, [r7]
	orr	r1, r1, #3
	str	r1, [r7]
	dsb
	isb
	bx	r4
copyfn_end:
""", LK2ND_LOAD), stub_size


def bootimg(xnu_bin, info, out):
    stub_code, stub_size = relocator_stub(info['start'], len(xnu_bin), info['tramp'])
    assert len(stub_code) <= stub_size, f"relocator stub too large ({len(stub_code)} > {stub_size})"
    payload = stub_code.ljust(stub_size, b'\x00') + xnu_bin
    # Android boot image v0 (what mkbootimg --base 0x20000000 --kernel_offset 0x8000 --tags_offset 0x100
    # --pagesize 2048 writes): header page, then the kernel padded to the page size; no ramdisk.
    import hashlib
    page = 2048
    base = 0x20000000
    sha = hashlib.sha1(payload + struct.pack("<I", len(payload)) + struct.pack("<I", 0) + struct.pack("<I", 0)).digest()
    hdr = struct.pack("<8s10I16s512s32s1024s", b"ANDROID!", len(payload), base + 0x8000, 0, 0,
                      0, 0, base + 0x100, page, 0, 0, b"", b"", sha.ljust(32, b"\0"), b"")
    with open(out, "wb") as f:
        f.write(hdr.ljust(page, b"\0"))
        f.write(payload.ljust((len(payload) + page - 1) // page * page, b"\0"))
    print(f"Wrote {out}: {os.path.getsize(out)} bytes (fastboot boot ready)")
    print(f"  relocator: {LK2ND_LOAD:#x} -> copies {len(xnu_bin)} bytes to {info['start']:#x}")
    print(f"  trampoline: {info['tramp']:#x}")


def main():
    ap = argparse.ArgumentParser(description="Build XNU boot image for Exynos 5420 (chagallte)")
    ap.add_argument("--cp", action="append", default=[], help="VADDR:a|t checkpoint")
    ap.add_argument("--stop", action="store_true", help="stop in the trampoline")
    ap.add_argument("--args", default="-v cpus=1 debug=0x8 serial=3")
    ap.add_argument("--ramdisk", help="raw HFS+ image to boot as root (adds rd=md0)")
    ap.add_argument("--emmc-root", action="store_true")
    ap.add_argument("--fb", action="store_true", help=f"2560x1600x32 framebuffer at {FB_PA:#x}")
    ap.add_argument("--disp", action="store_true", help="enable display (CLCD/AKS/IOSurface patches)")
    ap.add_argument("--gpu", action="store_true", help="enable GPU (SGX->Mali vtable patches)")
    ap.add_argument("--gpu-demo", action="store_true", help="Mali demo on first root I/O")
    ap.add_argument("--emmc-var", action="store_true",
                    help="with --emmc-root: /dev/md1 = first 1 GiB of USERDATA, read-write (/private/var)")
    ap.add_argument("--wdt-sec", type=int, default=0,
                    help="stop kicking the watchdog after N seconds (0 = never; reset ~21s later)")
    ap.add_argument("--normal-boot", action="store_true",
                    help="rootdev=md0 instead of rd=md0: launchd runs normal Boot tasks (fstab mounts md1 on /private/var)")
    ap.add_argument("--trust-cache", action="append", default=[])
    ap.add_argument("--blob", action="append", default=[], help="PA:file copied to reserved RAM at boot")
    ap.add_argument("--mon", help="cpu1mon.bin: start the USB debug monitor on --mon-core (XNU needs cpus <= that core)")
    ap.add_argument("--mon-core", type=int, default=1, help="A15 core for cpu1mon (1..3, default 1)")
    ap.add_argument("--bootimg", action="store_true",
                    help="also produce <out>-boot.img for lk2nd 'fastboot boot'")
    ap.add_argument("-o", default=os.path.join(ROOT, "build/xnu.bin"))
    global MON_CORE
    a = ap.parse_args()
    cps = [(int(v, 0), mode) for v, mode in (c.split(":") for c in a.cp)]
    assert all(mode in ("a", "t") for _, mode in cps)
    assert not (a.ramdisk and a.emmc_root)
    assert 1 <= a.mon_core <= 3
    MON_CORE = a.mon_core
    if a.mon:
        nc = next((int(t[5:]) for t in a.args.split() if t.startswith("cpus=") and t[5:].isdigit()), 1)
        assert nc <= a.mon_core, f"cpus={nc} would start core {a.mon_core}, which runs cpu1mon"
    # launchd treats rd=md0 as the restore environment and skips fstab; rootdev= also selects the root
    root = (" rootdev=md0" if a.normal_boot else " rd=md0") if a.ramdisk or a.emmc_root else ""
    args = a.args + root
    img, info = build(cps, a.stop, args, a.ramdisk, a.emmc_root, a.fb, a.trust_cache,
                      disp=a.disp, gpu=a.gpu, gpu_demo=a.gpu_demo, emmc_var=a.emmc_var,
                      mon=open(a.mon, "rb").read() if a.mon else None,
                      blobs=[(int(b.split(":", 1)[0], 0), open(b.split(":", 1)[1], "rb").read()) for b in a.blob])

    os.makedirs(os.path.dirname(a.o) or ".", exist_ok=True)
    open(a.o, "wb").write(img)
    print(f"Wrote {a.o}: {len(img)} bytes")
    print(" ".join(f"{k}={v:#x}" for k, v in info.items()))

    if a.wdt_sec:
        sv, _, _, ssyms = build_shim(STUB_AREA[0], p2v(info["shim_data"]))
        o = info["shim_data"] - info["start"] + (ssyms["exy_wdt_sec"] - p2v(info["shim_data"]))
        img = bytearray(img)
        assert struct.unpack_from("<I", img, o)[0] == 0
        struct.pack_into("<I", img, o, a.wdt_sec)
        img = bytes(img)
        open(a.o, "wb").write(img)
        print(f"watchdog deadline: {a.wdt_sec}s")

    if a.bootimg:
        bootimg_out = a.o.replace(".bin", "-boot.img")
        if bootimg_out == a.o:
            bootimg_out = a.o + ".boot.img"
        bootimg(img, info, bootimg_out)


if __name__ == "__main__":
    main()
