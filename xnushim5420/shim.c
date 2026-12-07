/*
 * Exynos5420 platform shim for the XNU kernelcache (iPad target).
 *
 * Ported from m0xnu's Exynos 4412 shim. Key architectural changes from 4412:
 *   - Cortex-A15: 64-byte cache lines, integrated L2 (no PL310)
 *   - GIC-400 (GICv2): standard banked interface, no per-CPU register shift
 *   - SMP: big.LITTLE (A15+A7), only the A15 cluster is used
 *   - eMMC: dw_mmc ch0 is IDMAC-only (no PIO FIFO)
 *   - DRAM at 0x20000000 (3 GiB vs 1 GiB on 4412)
 *
 * Kernel symbol addresses below are PLACEHOLDERS from iPhone4,1 iOS 9.3.5.
 * They MUST be re-derived for whatever iPad kernelcache is targeted.
 */
#include <stdint.h>

/* ---- Exynos 5420 hardware addresses ---- */
#define MCT_PA          0x101C0000
#define GICD_PA         0x10481000
#define GICC_PA         0x10482000
#define PMU_PA          0x10040000
#define SYSRAM_PA       0x02073000  /* SYSRAM_NS: boot vector +0x1C, cpu state +0x28 (0x02020000 is secure) */
#define WDT_PA          0x101D0000
#define MSHC_PA         0x12200000  /* eMMC ch0 (IDMAC only) */

/* MCT Local Timers L0..L3 (MCT + 0x300 + cpu*0x100) -> per-CPU GIC PPI 12 (ID 28). */
#define TIMER_PPI_ID    28u   /* 4412 only; unused on 5420 */
#define MCT_L0_ID       152u  /* 5420: MCT L0..L3 = SPI 120..123 */
#define L_BASE(cpu)     (0x300u + ((cpu) << 8))
#define L_TCNTB         0x00u
#define L_ICNTB         0x08u
#define L_TCON          0x20u
#define L_INT_CSTAT     0x30u
#define L_INT_ENB       0x34u
#define L_WSTAT         0x40u

#define G_CNT_L         0x100
#define G_CNT_U         0x104
#define G_CNT_WSTAT     0x110
#define G_COMP0_L       0x200
#define G_COMP0_U       0x204
#define G_TCON          0x240
#define G_INT_CSTAT     0x244
#define G_INT_ENB       0x248
#define G_WSTAT         0x24c
#define G_TCON_START    (1 << 8)
#define G_TCON_COMP0_AUTO_INC (1 << 1)
#define G_TCON_COMP0_EN (1 << 0)

#define GICD_CTLR       0x000
#define GICD_TYPER      0x004
#define GICD_IGROUPR    0x080
#define GICD_ISENABLER  0x100
#define GICD_ICENABLER  0x180
#define GICD_ICPENDR    0x280
#define GICD_IPRIORITYR 0x400
#define GICD_ITARGETSR  0x800
#define GICC_CTLR       0x00
#define GICC_PMR        0x04

#define CPU_DECREMENTER 0x70        /* cpu_data: soft copy of the decrementer */
#define MIN_DECREMENTER 240         /* 10 us */

/* Kernel symbol addresses: verified identical for iPad2,2 iOS 9.3.5 (13G36)
 * and iPhone4,1 iOS 9.3.5 (13G36). Thumb bit set on Thumb entries. */
typedef uintptr_t (*ml_io_map_t)(uintptr_t pa, uint32_t size);
#define ml_io_map ((ml_io_map_t)0x800c0bf5)
#define cpu_signal_handler ((void (*)(void))0x800bd86d)
typedef void *buf_t;
#define buf_map       ((int (*)(buf_t, void **))0x800dad01)
#define buf_unmap     ((int (*)(buf_t))0x800dad55)
#define buf_biodone   ((void (*)(buf_t))0x800db15d)
#define buf_seterror  ((void (*)(buf_t, int))0x800da991)
#define buf_setresid  ((void (*)(buf_t, uint32_t))0x800daa0d)
#define buf_count     ((uint32_t (*)(buf_t))0x800da9f9)
#define buf_blkno     ((int64_t (*)(buf_t))0x800dac91)
#define buf_flags     ((int32_t (*)(buf_t))0x800da9cd)
#define buf_device    ((uint32_t (*)(buf_t))0x800dacb9)
#define mdevstrategy  ((void (*)(buf_t))0x800d4461)
#define MDEV_SECSIZE(minor) (*(uint32_t *)(0x8043d2bc + 0x24 * (minor) + 0x10))
#define B_READ        0x1

#define CPU_DATA_FROM_THREAD 0x5ac
#define CPU_IRQ_HANDLER 0xbc
#define GICD_SGIR       0xf00
#define GICC_IAR        0x0c
#define GICC_EOIR       0x10
#define IPI_SGI         0

#define CACHE_LINE      64u  /* Cortex-A15 */

/* eMMC registers (DesignWare MMC) */
#define MSHC_CTRL       0x000
#define MSHC_BLKSIZ     0x01c
#define MSHC_BYTCNT     0x020
#define MSHC_CMDARG     0x028
#define MSHC_CMD        0x02c
#define MSHC_RINTSTS    0x044
#define MSHC_STATUS     0x048
#define MSHC_BMOD       0x080
#define MSHC_PLDMND     0x084
#define MSHC_DBADDR     0x088
#define MSHC_IDSTS      0x08c
#define MSHC_DATA       0x200
/* eMMCP security bypass (5420 ch0 specific) */
#define MSHC_MPSBEGIN0  0x1200
#define MSHC_MPSEND0    0x1204
#define MSHC_MPSCTRL0   0x120c
#define MPSCTRL_BYPASS  ((1u<<7)|(1u<<6)|(1u<<5)|(1u<<4)|(1u<<0))

uintptr_t mct, gicd, gicc, wdt, mshc, pmu_va, sysram_va, boot_magic_va;
uintptr_t fimd_trig_va;
/* hang breadcrumbs (one cache line, written through):
 * [0] decirq stage (1 = in FIMD trigger access, 2 = done) [1] trigger count [3] MCT at trigger
 * [4] vsync ticks [5] IOMFB cur power [6] IOMFB target power [7] power-state changes [8] MCT at change */
uint32_t exy_bc[16] __attribute__((aligned(64)));
static uint32_t last_trig_mct;
uint32_t exy_ncpus = 1;
uint32_t exy_wdt_sec = 0;
volatile uint32_t exy_usb_hb;
uint64_t exy_deadline[4] __attribute__((aligned(8)));
uint32_t exy_smp_boot_info[5] __attribute__((aligned(32))) = {
    0x00020001u, 0x80000000u, 0x20000000u, 0x1ef00000u, 0u
};
uint32_t exy_smp_cpu_data_pa[4] __attribute__((aligned(32)));
uint32_t exy_smp_entered[4] __attribute__((aligned(32)));
uint32_t exy_smp_started __attribute__((aligned(32)));
uint32_t exy_smp_status[8] __attribute__((aligned(64)));
uint32_t exy_smp_regs[8][8] __attribute__((aligned(64)));   /* [0..3] entry: MPIDR CPSR SCTLR ACTLR NSACR CPACR (TTBR0 TTBR1 cpu0); [4..7] running: SCTLR ACTLR CPACR TTBR0 TTBR1 TTBCR DACR PRRR */   /* PMU status, SYSRAM cpu state */
extern char exy_smp_entry[];
static volatile uint32_t emmc_lock;
static uint64_t boot_mct0;
static int smp_ptd_cleaned;

uint32_t exy_mailbox[40] __attribute__((aligned(64)));
/* undef / pabt / dabt taps (fiq.S): lr, spsr, far, fsr, count per 64B line */
uint32_t exy_exc_log[112] __attribute__((aligned(64)));

struct {
    uint32_t sets, v, deadline, cnt, tcon, cstat, comp, signals;
    uint32_t active, pending, rpr, hppir, tb_calls, tb_last, dec_calls, irqs;
    uint32_t irq_handler, cpu_signal, pad[6];
} exy_dbg __attribute__((aligned(64)));

static void spin_lock(volatile uint32_t *lk);
static void spin_unlock(volatile uint32_t *lk);

/* A15: no PL310. Cache cleaning is just L1 clean-to-PoC via mcr + DSB.
 * The integrated L2 is handled transparently. */
static void clean_line(volatile void *p)
{
    uintptr_t va = (uintptr_t)p & ~(CACHE_LINE - 1u);
    __asm__ volatile("mcr p15, 0, %0, c7, c10, 1\ndsb" :: "r"(va) : "memory");
}

__attribute__((section(".drv.text")))
static void clean_range_pa(const void *p, uint32_t pa, uint32_t len)
{
    uintptr_t va0 = (uintptr_t)p & ~(CACHE_LINE - 1u);
    uint32_t n = ((uintptr_t)p - va0) + len;
    for (uint32_t off = 0; off < n; off += CACHE_LINE)
        __asm__ volatile("mcr p15, 0, %0, c7, c10, 1" :: "r"(va0 + off) : "memory");
    __asm__ volatile("dsb" ::: "memory");
}

static inline uint32_t rd(uintptr_t a) { return *(volatile uint32_t *)a; }
static inline void wr(uintptr_t a, uint32_t v) { *(volatile uint32_t *)a = v; }
static inline void wr8(uintptr_t a, uint8_t v) { *(volatile uint8_t *)a = v; }

static inline uint32_t cur_cpu_id(void)
{
    uint32_t mpidr;
    __asm__ volatile("mrc p15, 0, %0, c0, c0, 5" : "=r"(mpidr));
    return mpidr & 3u;
}

static void spin_lock(volatile uint32_t *lk)
{
    uint32_t tmp;
    __asm__ volatile(
        "1: ldrex %0, [%1]\n"
        "   cmp   %0, #0\n"
        "   bne   1b\n"
        "   mov   %0, #1\n"
        "   strex %0, %0, [%1]\n"
        "   cmp   %0, #0\n"
        "   bne   1b\n"
        "   dmb   ish\n"
        : "=&r"(tmp) : "r"(lk) : "cc", "memory");
}

static void spin_unlock(volatile uint32_t *lk)
{
    __asm__ volatile("dmb ish" ::: "memory");
    *lk = 0;
    __asm__ volatile("dsb\nsev" ::: "memory");
}

#define CPU_DATA_ENTRIES_PTR (*(uint32_t **)0x803e60b0u)

static uint8_t *cpu_data(void)
{
    uintptr_t thread;
    __asm__ volatile("mrc p15, 0, %0, c13, c0, 4" : "=r"(thread));
    return *(uint8_t **)(thread + CPU_DATA_FROM_THREAD);
}

static int find_cpu_by_id(void *iocpu, uint32_t *out_pa, uint8_t **out_va)
{
    uint32_t *e = CPU_DATA_ENTRIES_PTR;
    if (!e || !iocpu)
        return -1;
    for (int i = 0; i < 4; i++) {
        uint8_t *va = (uint8_t *)(uintptr_t)e[i * 4 + 1];
        if (va && *(void **)(va + 0x2c) == iocpu) {
            if (out_pa) *out_pa = e[i * 4 + 0];
            if (out_va) *out_va = va;
            return i;
        }
    }
    return -1;
}

/* GIC-400 on 5420: standard banked interface, no per-CPU register shift */
void exy_cpu_signal(void *source, void *target)
{
    (void)source;
    uint32_t me = cur_cpu_id();
    int dst = find_cpu_by_id(target, 0, 0);
    uint32_t mask = (dst >= 0) ? (1u << (uint32_t)dst) : (1u << me);
    exy_dbg.signals++;
    __asm__ volatile("dsb" ::: "memory");
    wr(gicd + GICD_SGIR, (mask << 16) | (1u << 15) | IPI_SGI);
}

/* SMP: Exynos 5420 A15 cores.
 * Secondary entry written to SYSRAM_NS + 0x1C (sboot iROM reads it).
 * Core power at PMU + 0x2000 + cpu*0x80.
 */
__attribute__((section(".drv.text")))
int exy_cpu_start(void *self, uint32_t start_paddr, uint32_t arg_paddr)
{
    (void)start_paddr; (void)arg_paddr;
    uint32_t cpu_pa = 0;
    uint8_t *cpu_va = 0;
    int cpu = find_cpu_by_id(self, &cpu_pa, &cpu_va);
    if (cpu <= 0 || cpu >= 4 || !cpu_pa || !cpu_va || !pmu_va || !sysram_va)
        return 0;

    uint8_t *cpu0 = (uint8_t *)(uintptr_t)CPU_DATA_ENTRIES_PTR[1];
    if (cpu0) {
        for (uint32_t off = 0x74; off <= 0x88; off += 4)
            *(uint32_t *)(cpu_va + off) = *(uint32_t *)(cpu0 + off);
        if (!*(void **)(cpu_va + CPU_IRQ_HANDLER))
            *(void **)(cpu_va + CPU_IRQ_HANDLER) = *(void **)(cpu0 + CPU_IRQ_HANDLER);
    }
    clean_range_pa(cpu_va, cpu_pa, 0x2c0);
    if (!smp_ptd_cleaned) {
        smp_ptd_cleaned = 1;
        clean_line((void *)0x800c7440u);
        if (exy_smp_boot_info[4])
            clean_range_pa((void *)(exy_smp_boot_info[4] + 0x60000000u),
                           exy_smp_boot_info[4], 0x8000u);
    }
    exy_smp_cpu_data_pa[cpu] = cpu_pa;
    exy_smp_started |= (1u << (uint32_t)cpu);
    clean_line(exy_smp_cpu_data_pa);
    clean_line(exy_smp_boot_info);
    clean_line(&exy_smp_started);

    /* Write physical secondary entry into SYSRAM NS boot vector.
     * 5420 TZ mode: single boot vector at SYSRAM_NS + 0x1C. */
    wr(sysram_va + 0x1Cu, (uint32_t)(uintptr_t)exy_smp_entry - 0x60000000u);
    __asm__ volatile("dsb" ::: "memory");

    /* Power on A15 core via PMU (0x10042000 + cpu*0x80). */
    uintptr_t cfg = pmu_va + 0x2000u + (uint32_t)cpu * 0x80u;
    if ((rd(cfg + 4u) & 3u) != 3u) {
        wr(cfg, 3u);
        for (int i = 0; i < 100000 && (rd(cfg + 4u) & 3u) != 3u; i++)
            ;
    }
    /* The secure firmware holds the powered core in WFE until it sees the
     * vector: keep signalling (MpParkDxe does the same) until it checks in. */
    volatile uint32_t *ent = &exy_smp_entered[cpu];
    uint32_t seen = *ent;
    for (int i = 0; i < 2000; i++) {
        __asm__ volatile("dsb\nsev" ::: "memory");
        __asm__ volatile("mcr p15, 0, %0, c7, c6, 1\ndsb" :: "r"(ent) : "memory");   /* DCIMVAC */
        if (*ent != seen)
            break;
        for (uint32_t t0 = rd(mct + G_CNT_L); rd(mct + G_CNT_L) - t0 < 2400u; )   /* 100 us */
            ;
    }
    if (!exy_smp_regs[0][0]) {
        uint32_t *g = exy_smp_regs[0];
        __asm__ volatile("mrc p15, 0, %0, c0, c0, 5" : "=r"(g[0]));
        __asm__ volatile("mrs %0, cpsr" : "=r"(g[1]));
        __asm__ volatile("mrc p15, 0, %0, c1, c0, 0" : "=r"(g[2]));
        __asm__ volatile("mrc p15, 0, %0, c1, c0, 1" : "=r"(g[3]));
        __asm__ volatile("mrc p15, 0, %0, c1, c1, 2" : "=r"(g[4]));
        __asm__ volatile("mrc p15, 0, %0, c1, c0, 2" : "=r"(g[5]));
        __asm__ volatile("mrc p15, 0, %0, c2, c0, 0" : "=r"(g[6]));   /* TTBR0 */
        __asm__ volatile("mrc p15, 0, %0, c2, c0, 1" : "=r"(g[7]));   /* TTBR1 */
        clean_line(g);
    }
    exy_smp_status[cpu] = rd(cfg + 4u);
    exy_smp_status[4 + cpu] = rd(sysram_va + 0x28u + (uint32_t)cpu * 4u);
    clean_line(exy_smp_status);
    wr(gicd + GICD_SGIR, (1u << (16u + (uint32_t)cpu)) | (1u << 15) | IPI_SGI);
    return 0;
}

__attribute__((section(".drv.text")))
void exy_cpu_quiesce(void *self)
{
    (void)self;
}

extern uint32_t exy_rtc_read_epoch(void);
extern void exy_rtc_write_epoch(uint32_t sec);

uint32_t exy_gmt_time(void) { return exy_rtc_read_epoch(); }
void exy_set_gmt_time(uint32_t sec) { exy_rtc_write_epoch(sec); }
int exy_get_utc_time(void *self, uint32_t *sec, uint32_t *usec)
{
    (void)self;
    if (sec) *sec = exy_rtc_read_epoch();
    if (usec) *usec = 0u;
    return 0;
}
void exy_set_utc_time(void *self, uint32_t sec, uint32_t usec)
{
    (void)self; (void)usec;
    exy_rtc_write_epoch(sec);
}

__attribute__((section(".drv.text")))
int exy_halt_restart(unsigned type)
{
    if (type != 0 && type != 1 && type != 3)
        return 0;
    if (boot_magic_va) {
        volatile uint32_t *dm = (volatile uint32_t *)(boot_magic_va + 0xff0u);
        if (*dm != 0x12345671u) {
            *dm = 0x12345670u;
            __asm__ volatile("dsb" ::: "memory");
        }
    }
    extern void exy_cpu_prep_reboot(void) __attribute__((weak));
    if (exy_cpu_prep_reboot)
        exy_cpu_prep_reboot();
    extern void exy_log_flush(void);
    exy_log_flush();
    wr(wdt + 0x04, 1);  /* WTDAT */
    wr(wdt + 0x08, 1);  /* WTCNT */
    for (;;)
        __asm__ volatile("wfi");
}

__attribute__((section(".drv.text")))
static void exy_set_boot_magic(uint32_t magic)
{
    if (boot_magic_va) {
        wr(boot_magic_va + 0xff0u, magic);
        __asm__ volatile("dsb" ::: "memory");
    }
    if (pmu_va) {
        wr(pmu_va + 0x808u, magic);  /* PMU INFORM2 */
        __asm__ volatile("dsb" ::: "memory");
    }
}

__attribute__((section(".drv.text")))
void exy_reboot_fastboot(void)
{
    exy_set_boot_magic(0x12345671u);
    exy_halt_restart(1u);
}

/* ---- eMMC via IDMAC (5420 ch0 is IDMAC-only, no PIO FIFO) ----
 *
 * Uses a chained DMA descriptor ring with a static bounce buffer.
 * The descriptor format is: {flags(32), size(32), addr(32), next(32)}.
 */

struct idmac_desc {
    uint32_t flags;
    uint32_t size;
    uint32_t addr;
    uint32_t next;
} __attribute__((aligned(16)));

#define IDMAC_OWN   (1u << 31)
#define IDMAC_CH    (1u << 4)   /* chained */
#define IDMAC_FS    (1u << 3)   /* first */
#define IDMAC_LD    (1u << 2)   /* last */

/* Static IDMAC resources in .drv.bss */
#define IDMAC_BOUNCE_SECTORS 128  /* 64 KiB */
static struct idmac_desc idmac_ring[2] __attribute__((section(".drv.data"), aligned(16)));
static uint32_t idmac_bounce[IDMAC_BOUNCE_SECTORS * 128]
    __attribute__((section(".drv.bss"), aligned(64)));

#define MSHC_ERRS  0xbfc2
#define MSHC_SPIN  20000000

__attribute__((section(".drv.text")))
static void mshc_bypass_security(void)
{
    wr(mshc + MSHC_MPSBEGIN0, 0);
    wr(mshc + MSHC_MPSEND0, 0xFFFFFFFF);
    wr(mshc + MSHC_MPSCTRL0, MPSCTRL_BYPASS);
}

__attribute__((section(".drv.text")))
static uint32_t emmc_idmac_xfer1(uint32_t lba, uint32_t nsectors, uint32_t *buf, int write)
{
    uint32_t bytes = nsectors * 512;
    uint32_t st, i;

    for (i = 0; i < MSHC_SPIN && (rd(mshc + MSHC_STATUS) & (1 << 9)); i++) ;

    /* Copy data to bounce buffer for writes */
    uint32_t *xbuf = buf;
    uint32_t use_bounce = 0;
    uintptr_t buf_pa = (uintptr_t)buf;
    /* If buffer is in virtual space (>= 0x80000000), we must use the bounce buffer */
    if (buf_pa >= 0x80000000u || ((uintptr_t)buf & 3u)) {
        use_bounce = 1;
        xbuf = idmac_bounce;
        if (write) {
            for (uint32_t w = 0; w < bytes / 4; w++)
                idmac_bounce[w] = buf[w];
        }
        buf_pa = (uintptr_t)idmac_bounce - 0x60000000u; /* VA to PA: VIRT-PHYS = 0x60000000 */
    } else {
        buf_pa = (uintptr_t)buf; /* already physical or identity-mapped */
    }

    /* Clean/invalidate cache over the buffer */
    for (uint32_t off = 0; off < bytes; off += CACHE_LINE)
        __asm__ volatile("mcr p15, 0, %0, c7, c14, 1" :: "r"((uintptr_t)xbuf + off) : "memory");
    __asm__ volatile("dsb" ::: "memory");

    /* Set up IDMAC descriptor */
    idmac_ring[0].flags = IDMAC_OWN | IDMAC_CH | IDMAC_FS | IDMAC_LD;
    idmac_ring[0].size  = bytes;
    idmac_ring[0].addr  = (uint32_t)buf_pa;
    idmac_ring[0].next  = (uint32_t)((uintptr_t)&idmac_ring[0] - 0x60000000u);

    for (uint32_t off = 0; off < sizeof(idmac_ring); off += CACHE_LINE)
        __asm__ volatile("mcr p15, 0, %0, c7, c14, 1" :: "r"((uintptr_t)&idmac_ring + off) : "memory");
    __asm__ volatile("dsb" ::: "memory");

    /* Reset IDMAC + FIFO */
    wr(mshc + MSHC_CTRL, rd(mshc + MSHC_CTRL) | (1u<<2) | (1u<<1)); /* DMA + FIFO reset */
    for (i = 0; i < MSHC_SPIN && (rd(mshc + MSHC_CTRL) & ((1u<<2)|(1u<<1))); i++) ;
    wr(mshc + MSHC_RINTSTS, ~0u);
    wr(mshc + MSHC_IDSTS + 0, ~0u);

    /* Enable IDMAC */
    wr(mshc + MSHC_CTRL, rd(mshc + MSHC_CTRL) | (1u << 25)); /* USE_IDMAC */
    wr(mshc + MSHC_BMOD, (1u << 7) | (1u << 1)); /* IDMAC enable + fixed burst */
    wr(mshc + MSHC_DBADDR, (uint32_t)((uintptr_t)&idmac_ring[0] - 0x60000000u));

    /* Issue CMD17/18 (read) or CMD24/25 (write) */
    wr(mshc + MSHC_BLKSIZ, 512);
    wr(mshc + MSHC_BYTCNT, bytes);
    wr(mshc + MSHC_CMDARG, lba);
    uint32_t cmd = (1u << 31) | (1u << 29) | (1u << 13) | (1u << 9) | (1u << 8) | (1u << 6);
    if (write) cmd |= (1u << 10);
    if (nsectors > 1) cmd |= (1u << 12) | (write ? 25 : 18);
    else cmd |= (write ? 24 : 17);
    wr(mshc + MSHC_CMD, cmd);

    /* Poll for completion */
    for (i = 0; i < MSHC_SPIN; i++) {
        st = rd(mshc + MSHC_RINTSTS);
        if (st & MSHC_ERRS)
            goto fail;
        if (st & (1 << 3)) /* DTO */
            break;
    }
    if (i >= MSHC_SPIN) { st = 1u << 31; goto fail; }

    /* Wait for auto stop (multi-block) */
    if (nsectors > 1) {
        for (i = 0; i < MSHC_SPIN && !(rd(mshc + MSHC_RINTSTS) & (1 << 14)); i++) ;
    }
    /* Wait for card programming (write) */
    if (write) {
        for (i = 0; i < MSHC_SPIN && (rd(mshc + MSHC_STATUS) & (1 << 9)); i++) ;
    }

    wr(mshc + MSHC_RINTSTS, ~0u);

    /* Invalidate cache and copy back for reads */
    if (!write) {
        for (uint32_t off = 0; off < bytes; off += CACHE_LINE)
            __asm__ volatile("mcr p15, 0, %0, c7, c6, 1" :: "r"((uintptr_t)xbuf + off) : "memory");
        __asm__ volatile("dsb" ::: "memory");
        if (use_bounce) {
            for (uint32_t w = 0; w < bytes / 4; w++)
                buf[w] = idmac_bounce[w];
        }
    }

    /* Disable IDMAC */
    wr(mshc + MSHC_CTRL, rd(mshc + MSHC_CTRL) & ~(1u << 25));
    wr(mshc + MSHC_BMOD, 0);
    return 0;

fail:
    wr(mshc + MSHC_RINTSTS, ~0u);
    wr(mshc + MSHC_CTRL, rd(mshc + MSHC_CTRL) & ~(1u << 25));
    wr(mshc + MSHC_BMOD, 0);
    return st;
}

/* One IDMAC descriptor holds at most 8191 bytes and the bounce buffer is 64 KiB:
 * split every request into 4 KiB transfers. */
#define EMMC_CHUNK_SECTORS 8u
__attribute__((section(".drv.text")))
static uint32_t emmc_idmac_xfer(uint32_t lba, uint32_t nsectors, uint32_t *buf, int write)
{
    while (nsectors) {
        uint32_t n = nsectors < EMMC_CHUNK_SECTORS ? nsectors : EMMC_CHUNK_SECTORS;
        uint32_t st = emmc_idmac_xfer1(lba, n, buf, write);
        if (st)
            return st;
        lba += n;
        nsectors -= n;
        buf += n * 128u;
    }
    return 0;
}

/* Exported for touch.c / other drivers that need DMA eMMC transfers */
uint32_t exy_emmc_idma_xfer(uint32_t lba, uint32_t n, uint32_t *p, int write)
{
    return emmc_idmac_xfer(lba, n, p, write);
}

uint32_t exy_emmc_lba;
uint32_t exy_var_lba, exy_var_sectors;
uint32_t exy_gpu_on;
void exy_gpu_demo(void);

struct {
    uint32_t reads, errors, pad[2];
    uint32_t ring[64][4];
} exy_emmc_log __attribute__((aligned(64)));
uint32_t exy_emmc_err[8] __attribute__((aligned(64)));   /* first failing xfer: lba, count|w, st, cpu|mtx, idx, va, STATUS, IDSTS */

/* FIXME: md1_add() uses MDEV layout offsets specific to the target kernelcache */
#define MDEV(minor)       ((uint32_t *)(0x8043d2bc + 0x24 * (minor))) /* FIXME */
#define MDEV_BMAJOR       (*(int *)0x80403be0) /* FIXME */
#define devfs_make_node   ((void *(*)(uint32_t, int, uint32_t, uint32_t, int, const char *, ...))0x80111c35) /* FIXME */

static const char md_node_fmt[] __attribute__((section(".drv.rodata"))) = "md%d";

__attribute__((section(".drv.text")))
static void md1_add(void)
{
    static volatile uint32_t done;
    uint32_t *md = MDEV(1);

    if (done || !exy_var_lba || (md[3] & 1))
        return;
    if (__sync_lock_test_and_set(&done, 1u))
        return;
    md[0] = md[1] = 0;
    md[2] = exy_var_sectors >> 3;
    md[4] = 512;
    md[5] = 1 | (uint32_t)MDEV_BMAJOR << 24;
    md[7] = (uint32_t)devfs_make_node(md[5], 1, 0, 5, 0600, md_node_fmt, 1);
    __asm__ volatile("dmb ish" ::: "memory");
    md[3] |= 1;
}

#define shim_iolock_alloc   ((void *(*)(void))0x8032969d) /* FIXME */
#define shim_iolock_mach    ((void *(*)(void *))0x80329749) /* FIXME */
#define shim_lck_mtx_lock   ((void (*)(void *))0x800c2ae9) /* FIXME */
#define shim_lck_mtx_unlock ((void (*)(void *))0x800c2b79) /* FIXME */
static void *volatile emmc_mtx;
volatile uint32_t exy_last_emmc_mct;

/* Raw /dev/rmdN (fsck_hfs etc.): memdev's mdevrw copies straight from the "RAM
 * disk" physical range, which for eMMC-backed md0/md1 is not memory. Route raw
 * I/O through physio() and exy_md_strategy instead (patched into mdevcdevsw). */
#define physio_k  ((int (*)(void (*)(buf_t), buf_t, int, int, unsigned (*)(buf_t), void *, int))0x802a67b9u)
#define minphys_k ((unsigned (*)(buf_t))0x802a6a01u)
#define mdevrw_k  ((int (*)(int, void *, int))0x800d4829u)
void exy_md_strategy(buf_t bp);
__attribute__((section(".drv.text")))
static int md_raw(int dev, void *uio, int ioflag, int flags)
{
    uint32_t minor = (uint32_t)dev & 0xffffff;
    if (!exy_emmc_lba || minor > 1 || (minor == 1 && !exy_var_lba))
        return mdevrw_k(dev, uio, ioflag);
    return physio_k(exy_md_strategy, 0, dev, flags, minphys_k, uio, 512);
}
__attribute__((section(".drv.text")))
int exy_md_read(int dev, void *uio, int ioflag) { return md_raw(dev, uio, ioflag, B_READ); }
__attribute__((section(".drv.text")))
int exy_md_write(int dev, void *uio, int ioflag) { return md_raw(dev, uio, ioflag, 0); }

__attribute__((section(".drv.text")))
void exy_md_strategy(buf_t bp)
{
    uint32_t minor = buf_device(bp) & 0xffffff;
    md1_add();
    if (__sync_lock_test_and_set(&exy_gpu_on, 0u)) {
        exy_gpu_demo();
    }
    if (!exy_emmc_lba || minor > 1 || (minor == 1 && !exy_var_lba)) {
        mdevstrategy(bp);
        return;
    }
    uint32_t count = buf_count(bp), err = 0, base = minor ? exy_var_lba : exy_emmc_lba;
    int64_t blkno = buf_blkno(bp);
    uint64_t sec_sz = MDEV_SECSIZE(minor);
    uint64_t limit = minor ? (uint64_t)exy_var_sectors << 9 : (uint64_t)MDEV(0)[2] << 12;
    uint64_t off = (blkno >= 0) ? ((uint64_t)blkno * sec_sz) : 0ull;
    int write = !(buf_flags(bp) & B_READ);
    void *va;
    int map_err = 0;
    if (write && minor == 0)
        err = 30;
    else if (blkno < 0 || !sec_sz || (uint64_t)blkno > limit / sec_sz ||
             ((off | count) & 511u) || off > limit || (uint64_t)count > limit - off)
        err = 22;
    else if (count && (map_err = buf_map(bp, &va)) == 0) {
        uint32_t lba = base + (uint32_t)(off >> 9), st;
        if (!emmc_mtx) {
            void *l = shim_iolock_alloc();
            void *m = l ? shim_iolock_mach(l) : 0;
            if (m) {
                uint32_t f;
                __asm__ volatile("mrs %0, cpsr\ncpsid if" : "=r"(f) :: "memory");
                spin_lock(&emmc_lock);
                if (!emmc_mtx)
                    emmc_mtx = m;
                spin_unlock(&emmc_lock);
                __asm__ volatile("msr cpsr_c, %0" :: "r"(f) : "memory");
            }
        }
        uint32_t cpsr = 0;
        void *mtx = emmc_mtx;
        if (!mtx) {
            __asm__ volatile("mrs %0, cpsr\ncpsid if" : "=r"(cpsr) :: "memory");
            spin_lock(&emmc_lock);
            mtx = emmc_mtx;
            if (mtx) {
                spin_unlock(&emmc_lock);
                __asm__ volatile("msr cpsr_c, %0" :: "r"(cpsr) : "memory");
            }
        }
        if (mtx)
            shim_lck_mtx_lock(mtx);
        uint32_t t0 = rd(mct + G_CNT_L);
        exy_last_emmc_mct = t0;
        /* 5420: IDMAC is the only transfer path */
        if ((st = emmc_idmac_xfer(lba, count >> 9, va, write))) {
            if (!exy_emmc_err[0]) {
                exy_emmc_err[0] = lba; exy_emmc_err[1] = count | (uint32_t)write << 31;
                exy_emmc_err[2] = st; exy_emmc_err[3] = cur_cpu_id() | (mtx ? 0x100u : 0u);
                exy_emmc_err[4] = exy_emmc_log.reads; exy_emmc_err[5] = (uint32_t)(uintptr_t)va;
                exy_emmc_err[6] = rd(mshc + MSHC_STATUS); exy_emmc_err[7] = rd(mshc + MSHC_IDSTS);
                clean_line(exy_emmc_err);
            }
            exy_emmc_log.errors++;
            err = 5;
        }
        exy_emmc_log.pad[0] += rd(mct + G_CNT_L) - t0;
        exy_emmc_log.pad[1] += count;
        uint32_t idx = exy_emmc_log.reads++;
        uint32_t *r = exy_emmc_log.ring[idx % 64];
        uint32_t sum = 0;
        for (uint32_t w = 0; w < (count < 64u ? count : 64u) / 4u; w++)
            sum += ((uint32_t *)va)[w];
        r[0] = lba; r[1] = count | (uint32_t)write << 31; r[2] = sum; r[3] = st;
        clean_line(r);
        clean_line(&exy_emmc_log);
        if (mtx) {
            shim_lck_mtx_unlock(mtx);
        } else {
            spin_unlock(&emmc_lock);
            __asm__ volatile("msr cpsr_c, %0" :: "r"(cpsr) : "memory");
        }
        buf_unmap(bp);
    } else if (count) {
        err = 5;
        uint32_t *r = exy_emmc_log.ring[exy_emmc_log.reads++ % 64];
        r[0] = (uint32_t)(off >> 9); r[1] = count | (uint32_t)write << 31;
        r[2] = (uint32_t)map_err; r[3] = 0xbb000005u;
        exy_emmc_log.errors++;
    }
    if (err && err != 5) {
        uint32_t *r = exy_emmc_log.ring[exy_emmc_log.reads++ % 64];
        r[0] = (uint32_t)(off >> 9); r[1] = count | (uint32_t)write << 31;
        r[2] = minor; r[3] = 0xee000000u | err;
        exy_emmc_log.errors++;
    }
    if (err && !exy_emmc_err[0]) {
        exy_emmc_err[0] = (uint32_t)(off >> 9) | 0x80000000u;
        exy_emmc_err[1] = count | (uint32_t)write << 31;
        exy_emmc_err[2] = 0xee000000u | err | (uint32_t)map_err << 8;
        exy_emmc_err[3] = cur_cpu_id() | minor << 4;
        exy_emmc_err[4] = (uint32_t)blkno; exy_emmc_err[5] = (uint32_t)(blkno >> 32);
        exy_emmc_err[6] = (uint32_t)sec_sz; exy_emmc_err[7] = buf_flags(bp);
        clean_line(exy_emmc_err);
    }
    if (err || (exy_emmc_log.reads & 63u) == 0u)
        clean_line(&exy_emmc_log);
    if (err)
        buf_seterror(bp, err);
    buf_setresid(bp, err ? count : 0);
    buf_biodone(bp);
}

/* ---- AIC-to-GIC translation (same as 4412 but no per-CPU GIC shift) ---- */

#define AIC_INFO        0x0004
#define AIC_CONFIG      0x0010
#define AIC_WHOAMI      0x2000
#define AIC_IACK        0x2004
#define AIC_IPI_SET     0x2008
#define AIC_TARGET      0x3000
#define AIC_SW_SET      0x4000
#define AIC_SW_CLR      0x4080
#define AIC_MASK_SET    0x4100
#define AIC_MASK_CLR    0x4180
#define AIC_HW_STATE    0x4200
#define AIC_EXT_INTS    192
#define AIC_IACK_HW     (1u << 16)
#define AIC_IACK_IPI    (4u << 16)
#define AIC_IACK_OTHER  1u
#define GICD_ISPENDR    0x200
#define GIC_WORDS       5

static const uint32_t aic_allow[GIC_WORDS];
static uint32_t aic_config;

struct {
    uint32_t reads, writes, iacks, last_iack, unk_rd, unk_wr, unk_val, hw;
} exy_aic_dbg __attribute__((aligned(64)));


static uint32_t aic_bits(uint32_t w, uint32_t v)
{
    if (w == 0 || w >= GIC_WORDS)
        return 0;
    /* AIC ext int 120..123 aliases GIC ID 152..155 = the MCT local timers,
     * which the shim owns. AppleInterruptController::start masks all. */
    if (w == MCT_L0_ID / 32u)
        v &= ~(0xfu << (MCT_L0_ID % 32u));
    return v;
}

static uint32_t aic_iack(void)
{
    for (;;) {
        uint32_t iar = rd(gicc + GICC_IAR), id = iar & 0x3ff;
        if (id == 1023)
            return 0;
        if (id >= MCT_L0_ID && id < MCT_L0_ID + 4u) {
            /* Raced past exy_irq_entry's HPPIR peek. Deactivate without
             * clearing the MCT: the level line re-pends it and the next
             * IRQ entry routes it through fleh_decirq. */
            wr(gicc + GICC_EOIR, iar);
            return 0;
        }
        if (id < 16) {
            wr(gicc + GICC_EOIR, iar);
            return AIC_IACK_IPI | AIC_IACK_OTHER;
        }
        if (id < 32) {
            wr(gicc + GICC_EOIR, iar);
            continue;
        }
        wr(gicd + GICD_ICENABLER + 4 * (id / 32), 1u << (id % 32));
        wr(gicc + GICC_EOIR, iar);
        exy_aic_dbg.hw++;
        return AIC_IACK_HW | (id - 32);
    }
}

uint32_t exy_aic_read(void *self, uint32_t off)
{
    (void)self;
    uint32_t v = 0, w = (off & 0x7f) / 4 + 1;
    exy_aic_dbg.reads++;
    if (off == AIC_INFO)
        v = ((exy_ncpus - 1u) << 16) | AIC_EXT_INTS;
    else if (off == AIC_CONFIG)
        v = aic_config;
    else if (off == AIC_WHOAMI)
        v = cur_cpu_id();
    else if (off == AIC_IACK) {
        v = aic_iack();
        exy_aic_dbg.iacks++;
        exy_aic_dbg.last_iack = v;
    } else if (off >= AIC_TARGET && off < AIC_TARGET + 4 * AIC_EXT_INTS) {
        uint32_t id = (off - AIC_TARGET) / 4 + 32;
        v = id < 32 * GIC_WORDS ? *(volatile uint8_t *)(gicd + GICD_ITARGETSR + id) : 0;
    } else if (off >= AIC_MASK_SET && off < AIC_MASK_CLR + 0x80)
        v = w < GIC_WORDS ? ~rd(gicd + GICD_ISENABLER + 4 * w) : ~0u;
    else if ((off >= AIC_HW_STATE && off < AIC_HW_STATE + 0x80) ||
             (off >= AIC_SW_SET && off < AIC_SW_CLR + 0x80))
        v = w < GIC_WORDS ? rd(gicd + GICD_ISPENDR + 4 * w) : 0;
    else
        exy_aic_dbg.unk_rd = off;
    return v;
}

void exy_aic_write(void *self, uint32_t off, uint32_t v)
{
    (void)self;
    uint32_t w = (off & 0x7f) / 4 + 1;
    exy_aic_dbg.writes++;
    if (off == AIC_CONFIG)
        aic_config = v;
    else if (off == AIC_IPI_SET) {
        uint32_t me = cur_cpu_id();
        uint32_t mask = (v & 0x0fu) | ((v & 0x80000000u) ? (1u << me) : 0u);
        if (!mask) mask = 1u << me;
        __asm__ volatile("dsb" ::: "memory");
        wr(gicd + GICD_SGIR, (mask << 16) | (1u << 15) | IPI_SGI);
    } else if (off >= AIC_TARGET && off < AIC_TARGET + 4 * AIC_EXT_INTS) {
        uint32_t id = (off - AIC_TARGET) / 4 + 32;
        if (id >= MCT_L0_ID && id < MCT_L0_ID + 4u)
            exy_aic_dbg.unk_val = v;   /* AIC tried to retarget our timer */
        else if (id < 32 * GIC_WORDS)
            wr8(gicd + GICD_ITARGETSR + id, v & 0xff);
    } else if (off >= AIC_SW_SET && off < AIC_SW_SET + 0x80) {
        uint32_t b = aic_bits(w, v);
        if (w < GIC_WORDS && b) wr(gicd + GICD_ISPENDR + 4 * w, b);
    } else if (off >= AIC_SW_CLR && off < AIC_SW_CLR + 0x80) {
        uint32_t b = aic_bits(w, v);
        if (w < GIC_WORDS && b) wr(gicd + GICD_ICPENDR + 4 * w, b);
    } else if (off >= AIC_MASK_SET && off < AIC_MASK_SET + 0x80) {
        uint32_t b = aic_bits(w, v);
        if (w < GIC_WORDS && b) wr(gicd + GICD_ICENABLER + 4 * w, b);
    } else if (off >= AIC_MASK_CLR && off < AIC_MASK_CLR + 0x80) {
        uint32_t b = (w < GIC_WORDS) ? aic_bits(w, v & aic_allow[w]) : 0u;
        if (w < GIC_WORDS && b) wr(gicd + GICD_ISENABLER + 4 * w, b);
    } else if (off != 0x200c && !(off >= 0x5000 && off < 0x6000)) {
        exy_aic_dbg.unk_wr = off;
        exy_aic_dbg.unk_val = v;
    }
}

void exy_irq(void *target, void *refcon, void *nub, int source)
{
    (void)target; (void)refcon; (void)nub; (void)source;
    exy_dbg.irqs++;
    clean_line(&exy_dbg.active);
    for (uint32_t ev; (ev = aic_iack()); )
        if (ev == (AIC_IACK_IPI | AIC_IACK_OTHER))
            cpu_signal_handler();
}

/* MCT register write with sync */
static void mct_wr(uint32_t off, uint32_t v)
{
    uint32_t stat, bit;
    if (off == G_CNT_L) {
        stat = G_CNT_WSTAT; bit = 1u << 0;
    } else if (off == G_CNT_U) {
        stat = G_CNT_WSTAT; bit = 1u << 1;
    } else if (off >= G_COMP0_L && off < G_TCON) {
        uint32_t c = (off - G_COMP0_L) >> 4;
        uint32_t hi = (off & 4u) ? 1u : 0u;
        stat = G_WSTAT; bit = 1u << (4u * c + hi);
    } else {
        stat = G_WSTAT; bit = 1u << 16;
    }
    wr(mct + off, v);
    for (int i = 0; i < 100000 && !(rd(mct + stat) & bit); i++)
        ;
    wr(mct + stat, bit);
}

static uint64_t mct_count(void)
{
    uint32_t hi, lo;
    do {
        hi = rd(mct + G_CNT_U);
        lo = rd(mct + G_CNT_L);
    } while (hi != rd(mct + G_CNT_U));
    return (uint64_t)hi << 32 | lo;
}

uintptr_t exy_timer_init(uintptr_t aic_unused)
{
    (void)aic_unused;
    mct = ml_io_map(MCT_PA, 0x1000);
    gicd = ml_io_map(GICD_PA, 0x2000);
    gicc = ml_io_map(GICC_PA, 0x2000);
    wdt = ml_io_map(WDT_PA, 0x1000);
    mshc = ml_io_map(MSHC_PA, 0x2000);
    pmu_va = ml_io_map(PMU_PA, 0x4000);
    sysram_va = ml_io_map(SYSRAM_PA, 0x1000);
    /* Reserved DRAM for boot magic (outside XNU MEMSIZE).
     * On 5420 with PHYS=0x20000000, this needs to be above MEMSIZE. */
    boot_magic_va = ml_io_map(0x5EF7F000u, 0x1000u);
    /* FIMD1 timing block (TRIGCON @ +0x1A4): the command-mode panel only shows
     * framebuffer contents after a software trigger. */
    fimd_trig_va = ml_io_map(0x14420000u, 0x1000u);

    /* eMMCP security bypass for ch0 */
    mshc_bypass_security();

    if (boot_magic_va) {
        wr(boot_magic_va + 0xff0u, 0x12345671u);
        __asm__ volatile("dsb" ::: "memory");
    }
    if (pmu_va)
        wr(pmu_va + 0x808u, 0x12345671u);

    wr(mct + G_INT_ENB, 0);
    wr(mct + G_INT_CSTAT, 0xf);
    uint32_t tcon = rd(mct + G_TCON) & ~0xffu;
    if (!(tcon & G_TCON_START)) {
        mct_wr(G_CNT_L, 0);
        mct_wr(G_CNT_U, 0);
    }
    mct_wr(G_TCON, tcon | G_TCON_START);
    boot_mct0 = mct_count();

    for (uint32_t c = 0; c < 4u; c++) {
        uintptr_t lb = mct + L_BASE(c);
        wr(lb + L_INT_ENB, 0u);
        wr(lb + L_TCON, 0u);
        for (int i = 0; i < 100000 && !(rd(lb + L_WSTAT) & (1u << 3)); i++) ;
        wr(lb + L_WSTAT, 1u << 3);
        wr(lb + L_INT_CSTAT, 3u);
        wr(lb + L_TCNTB, 1u);
        for (int i = 0; i < 100000 && !(rd(lb + L_WSTAT) & (1u << 0)); i++) ;
        wr(lb + L_WSTAT, 1u << 0);
        wr(lb + L_INT_ENB, 1u);
    }

    /* GIC-400 setup (5420: standard banked, no per-CPU shift) */
    wr(gicd + GICD_CTLR, 0);
    uint32_t regs = (rd(gicd + GICD_TYPER) & 0x1f) + 1;
    for (uint32_t i = 0; i < regs; i++) {
        wr(gicd + GICD_ICENABLER + 4 * i, ~0u);
        wr(gicd + GICD_ICPENDR + 4 * i, ~0u);
        wr(gicd + GICD_IGROUPR + 4 * i, ~0u);
    }
    for (uint32_t i = 0; i < 8 * regs; i++)
        wr(gicd + GICD_IPRIORITYR + 4 * i, 0x80808080);
    /* Non-secure: IGROUPR is RAZ/WI and sboot left everything group 1, so
     * the timer is an IRQ (see exy_irq_entry). Route MCT L0..L3 to CPU0..3. */
    for (uint32_t c = 0; c < 4u; c++) {
        wr8(gicd + GICD_ITARGETSR + MCT_L0_ID + c, 1u << c);
        wr8(gicd + GICD_IPRIORITYR + MCT_L0_ID + c, 0x00);
    }
    wr(gicd + GICD_CTLR, 3);
    wr(gicc + GICC_PMR, 0xf0);
    wr(gicc + GICC_CTLR, 0xf);
    wr(gicd + GICD_ISENABLER, 1u << IPI_SGI);
    wr(gicd + GICD_ISENABLER + 4u * (MCT_L0_ID / 32u), 0xfu << (MCT_L0_ID % 32u));   /* L0..L3 */
    exy_dbg.cnt = rd(gicd + GICD_ISENABLER + 4u * (MCT_L0_ID / 32u));
    exy_dbg.tcon = *(volatile uint8_t *)(gicd + GICD_ITARGETSR + MCT_L0_ID);
    clean_line(&exy_dbg);

    uint8_t *cpu = cpu_data();
    if (!*(void **)(cpu + CPU_IRQ_HANDLER))
        *(void **)(cpu + CPU_IRQ_HANDLER) = (void *)exy_irq;
    return mct;
}

static inline void mct_l_wr(uintptr_t lb, uint32_t off, uint32_t v, uint32_t wbit)
{
    wr(lb + off, v);
    for (int i = 0; i < 100000 && !(rd(lb + L_WSTAT) & wbit); i++)
        ;
    wr(lb + L_WSTAT, wbit);
}

static void arm_comparator(uint32_t cpu, uint32_t v)
{
    if (v < MIN_DECREMENTER)
        v = MIN_DECREMENTER;
    if (cpu == 0u && v > 24000u * 50u)
        v = 24000u * 50u;
    uint32_t icnt = (v + 1u) >> 1;
    if (icnt < 1u)
        icnt = 1u;
    if (icnt > 0x7fffffffu)
        icnt = 0x7fffffffu;
    uintptr_t lb = mct + L_BASE(cpu);
    uint32_t cpsr;
    __asm__ volatile("mrs %0, cpsr\ncpsid if" : "=r"(cpsr) :: "memory");
    exy_deadline[cpu] = mct_count() + v;
    mct_l_wr(lb, L_TCON, 0u, 1u << 3);
    wr(lb + L_INT_CSTAT, 3u);
    mct_l_wr(lb, L_ICNTB, icnt | 0x80000000u, 1u << 1);
    mct_l_wr(lb, L_TCON, 3u, 1u << 3);
    __asm__ volatile("msr cpsr_c, %0" :: "r"(cpsr) : "memory");
}

struct {
    uint32_t count, cpsr, hppir, ispend4, isen4, l0_cstat, l0_tcon, now;
    uint32_t last_set_now, last_set_lr, decirq_now, rpr;
    uint32_t probes, l0_icnto, pop_lo, pop_hi, gicc_ctlr, gicd_ctlr, pmr, l0_inten;
} exy_idle_dbg __attribute__((aligned(64)));

void exy_set_decrementer(uint32_t v, uint32_t b, uint32_t c, uint8_t *cpu)
{
    (void)b; (void)c;
    exy_idle_dbg.last_set_lr = (uint32_t)__builtin_return_address(0);
    uint32_t id = *(volatile uint16_t *)cpu & 3u;
    *(volatile uint32_t *)(cpu + CPU_DECREMENTER) = v;
    arm_comparator(id, v);
    if (!exy_smp_regs[4 + id][0]) {
        uint32_t *g = exy_smp_regs[4 + id];
        __asm__ volatile("mrc p15, 0, %0, c1, c0, 0" : "=r"(g[0]));
        __asm__ volatile("mrc p15, 0, %0, c1, c0, 1" : "=r"(g[1]));
        __asm__ volatile("mrc p15, 0, %0, c1, c0, 2" : "=r"(g[2]));
        __asm__ volatile("mrc p15, 0, %0, c2, c0, 0" : "=r"(g[3]));
        __asm__ volatile("mrc p15, 0, %0, c2, c0, 1" : "=r"(g[4]));
        __asm__ volatile("mrc p15, 0, %0, c2, c0, 2" : "=r"(g[5]));
        __asm__ volatile("mrc p15, 0, %0, c3, c0, 0" : "=r"(g[6]));   /* DACR */
        __asm__ volatile("mrc p15, 0, %0, c10, c2, 0" : "=r"(g[7]));
        clean_line(g);
    }
    if (id == 0u) {
        static uint32_t last_hb;
        static uint64_t last_hb_mct;
        uint64_t now = mct_count();
        uint32_t hb = exy_usb_hb;
        if (hb != last_hb || !last_hb_mct) {
            last_hb = hb;
            last_hb_mct = now;
        }
        /* Kernel is alive while timer ticks run: kick unconditionally (a real hang
         * stops the decrementer path and the WDT fires). */
        /* Liveness = the vsync thread_call (disp.c, exy_bc[4]) still advances. If threads stop being
         * scheduled while timer IRQs keep coming, stop kicking after 5 s so the WDT resets the board
         * with DRAM intact (a held-power reset loses it). Before the display starts, always kick. */
        static uint32_t last_vs;
        static uint64_t last_vs_mct;
        if (exy_bc[4] != last_vs || !last_vs_mct) { last_vs = exy_bc[4]; last_vs_mct = now; }
        int alive = !exy_bc[4] || (now - last_vs_mct) < 5ull * 24000000ull;
        if (!alive && !exy_bc[13]) {
            exy_bc[13] = 1u;                      /* stall detected */
            exy_bc[14] = (uint32_t)(now / 24000000u);
            clean_line(exy_bc);
        }
        if (alive && (!exy_wdt_sec || (now - boot_mct0) < (uint64_t)exy_wdt_sec * 24000000ull))
            wr(wdt + 0x08, rd(wdt + 0x04));  /* WTCNT = WTDAT */
    }
    exy_dbg.sets++;
    exy_idle_dbg.last_set_now = (uint32_t)mct_count();
    clean_line(&exy_idle_dbg);
    exy_dbg.v = v;
    exy_dbg.pad[id]++;
    clean_line(&exy_dbg);
    clean_line(&exy_dbg.active);
    clean_line(&exy_aic_dbg);
}



/* Patched over fleh_decirq's "blx rtclock_intr": ack the MCT local timer
 * (level SPI; deasserting drops the GIC pending state, no IAR/EOI needed),
 * mark the soft decrementer expired like exy_fiq did, then run the tick. */
#define rtclock_intr ((void (*)(unsigned))0x800cb74du)
void exy_decirq(unsigned is_user)
{
    uint32_t id = cur_cpu_id();
    wr(mct + L_BASE(id) + L_INT_CSTAT, 1u);
    *(volatile uint32_t *)(cpu_data() + CPU_DECREMENTER) = ~0u;
    exy_dbg.dec_calls++;
    if (fimd_trig_va) {
        uint32_t n = rd(mct + G_CNT_L);
        if (n - last_trig_mct >= 24000u * 50u) {   /* ~20 Hz panel refresh */
            last_trig_mct = n;
            exy_bc[0] = 1u; exy_bc[1]++; exy_bc[3] = n; clean_line(exy_bc);
            wr(fimd_trig_va + 0x1A4u, rd(fimd_trig_va + 0x1A4u) | 3u);   /* TRGMODE | SWTRGCMD */
            exy_bc[0] = 2u; clean_line(exy_bc);
        }
    }
    exy_idle_dbg.decirq_now = (uint32_t)mct_count();
    clean_line(&exy_idle_dbg);
    clean_line(&exy_dbg.active);
    rtclock_intr(is_user);
}

void *exy_tc_head;

void exy_amfi_init_tc(void **head)
{
    *head = exy_tc_head;
}

/* ---- Console log to RAM ---- */
#define LOG_MAGIC 0x474f4c58
#define LOG_SIZE  0x40000
struct exy_log_s { uint32_t magic, pos; char buf[0x40000]; };
struct exy_log_s exy_log;

void exy_log_flush(void)
{
    uint32_t end = exy_log.pos;
    uint32_t start = (end > 8192u) ? (end - 8192u) : 0u;
    for (uint32_t p = start & ~(CACHE_LINE - 1u); p <= end; p += CACHE_LINE)
        clean_line(&exy_log.buf[p % LOG_SIZE]);
    clean_line(&exy_log);
    __asm__ volatile("dsb" ::: "memory");
}

void exy_putc(char c)
{
    static uint32_t line_start, skip;
    if (skip) {
        skip = c != '\n';
        return;
    }
    uint32_t p = __sync_fetch_and_add(&exy_log.pos, 1u);
    char *slot = &exy_log.buf[p % LOG_SIZE];
    *slot = c;
    exy_log.magic = LOG_MAGIC;
    if (c == 'o' && p - line_start == 16u &&
        exy_log.buf[(line_start + 1u) % LOG_SIZE] == 'A') {
        exy_log.pos = line_start;
        skip = 1;
    }
    if (c == '\n') {
        line_start = p + 1u;
    }
    /* Write through to DRAM: a WDT reset drops dirty L2 lines, and the log
     * is read back from lk2nd after the reset. */
    clean_line(slot);
    clean_line(&exy_log);
}

/* ---- User fault logging ---- */
#define vm_fault_internal ((uint32_t (*)(void *, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t))0x800792c5) /* FIXME */
#define fault_selfpid ((int (*)(void))0x802a72c9) /* FIXME */
#define fault_task ((uint8_t *(*)(void))0x8003f97d) /* FIXME */
/* Failing user-map faults: {pid, kr, va, cpu|cpsr<<8.., r0..r12, sp, lr, pc, cpsr, DFAR, DFSR, IFAR, IFSR,
 * shared-region slide, ...} = 32 words per entry, 16 entries. */
struct {
    uint32_t count, pad[15];
    uint32_t ring[16][32];
} exy_fault_log __attribute__((aligned(64)));

__attribute__((section(".drv.text")))
uint32_t exy_user_vm_fault_c(void *map, uint32_t va, uint32_t prot, uint32_t wiring,
                             uint32_t a4, uint32_t a5, uint32_t a6, uint32_t a7, const uint32_t *ss)
{
    uint32_t kr = vm_fault_internal(map, va, prot, wiring, a4, a5, a6, a7);
    if (kr && kr != 14) {
        uint32_t *r = exy_fault_log.ring[exy_fault_log.count++ % 16];
        r[0] = (uint32_t)fault_selfpid();
        r[1] = kr;
        r[2] = va;
        r[3] = cur_cpu_id() | prot << 8;
        for (int i = 0; i < 17; i++)
            r[4 + i] = ss ? ss[i] : 0;            /* r0..r12, sp, lr, pc, cpsr */
        __asm__ volatile("mrc p15, 0, %0, c6, c0, 0" : "=r"(r[21]));
        __asm__ volatile("mrc p15, 0, %0, c5, c0, 0" : "=r"(r[22]));
        __asm__ volatile("mrc p15, 0, %0, c6, c0, 2" : "=r"(r[23]));
        __asm__ volatile("mrc p15, 0, %0, c5, c0, 1" : "=r"(r[24]));
        uint8_t *sr = *(uint8_t **)(fault_task() + 0x208);
        r[25] = sr ? *(uint32_t *)(sr + 0x68) : ~0u;
        for (uint32_t off = 0; off < 128u; off += 64u)
            clean_line((uint8_t *)r + off);
        clean_line(&exy_fault_log);
    }
    return kr;
}

__attribute__((naked)) uint32_t exy_user_vm_fault(void)
{
    __asm__ volatile(
        "push {r4, lr}\n"
        "sub sp, sp, #24\n"
        "ldr r12, [sp, #32]\n"
        "str r12, [sp]\n"
        "ldr r12, [sp, #36]\n"
        "str r12, [sp, #4]\n"
        "ldr r12, [sp, #40]\n"
        "str r12, [sp, #8]\n"
        "ldr r12, [sp, #44]\n"
        "str r12, [sp, #12]\n"
        "ldr r12, [sp, #144]\n"
        "str r12, [sp, #16]\n"
        "bl exy_user_vm_fault_c\n"
        "add sp, sp, #24\n"
        "pop {r4, pc}\n");
}
