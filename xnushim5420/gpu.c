/*
 * Mali-T628 MP6 under XNU. Step 1 (mkxnu5420 --gpu-demo): power up the GPU with the shared
 * MaliCore.c (UEFI/Windows driver core, copied unchanged into mali/), set up GPU address space 0,
 * run NULL / WRITE_VALUE / clear jobs and clear a strip of the video console framebuffer.
 * Results: RAM log ("MALI:" lines) and exy_gpu_log[].
 */
#include <stdint.h>
#include <stdarg.h>
#include "mali/MaliCore.c"

typedef uintptr_t (*ml_io_map_t)(uintptr_t pa, uint32_t size);
#define ml_io_map ((ml_io_map_t)0x800c0bf5)

extern uintptr_t mct;
extern void exy_putc(char c);
extern void exy_clean_line(const void *p);
extern void exy_touch_probe(void);
extern int exy_pmic_rd(uint8_t reg, uint8_t *v);
extern int exy_pmic_wr(uint8_t reg, uint8_t v);

/* [0] magic, [1] step reached, [2] GPU_ID, [3] shader_present, [4] power-up rc, [5] null job, [6] write zero,
 * [7] timestamp lo, [8] clear good pixels, [9] screen strip px, [10] B4CTRL1|B4CTRL2<<8|L27CTRL<<16, [11] clock Hz */
uint32_t exy_gpu_log[16] __attribute__((aligned(64)));

#define WORK_PA   0x40000000u          /* outside XNU RAM (0x20000000 + 0x1EF00000) */
#define BUF_SIZE  0x20000u
#define PT_SIZE   0x10000u
#define FB_PA     0x67000000u          /* sboot / video console framebuffer, 2560 x 1600 x 4 */
#define FB_STRIDE (2560u * 4u)
#define FB_ROWS   64u

__attribute__((section(".drv.text")))
void exy_mali_udelay(UINT32 us)
{
    volatile uint32_t *c = (volatile uint32_t *)(mct + 0x100);
    uint32_t t = *c;
    while (*c - t < 24u * us)
        ;
}

__attribute__((section(".drv.text")))
static void pr_num(uint64_t v, unsigned base, int width, char pad)
{
    char b[24];
    int n = 0;
    do { unsigned d = (unsigned)(v % base); b[n++] = (char)(d < 10 ? '0' + d : 'a' + d - 10); v /= base; } while (v);
    while (n < width) b[n++] = pad;
    while (n) exy_putc(b[--n]);
}

__attribute__((section(".drv.text")))
void exy_mali_printf(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    for (const char *p = fmt; *p; p++) {
        if (*p != '%') { exy_putc(*p); continue; }
        p++;
        char pad = ' ';
        int w = 0, l = 0;
        if (*p == '0') { pad = '0'; p++; }
        while (*p >= '0' && *p <= '9') w = w * 10 + (*p++ - '0');
        while (*p == 'l') { l++; p++; }
        switch (*p) {
        case 'x': case 'X': pr_num(l ? va_arg(ap, uint64_t) : va_arg(ap, uint32_t), 16, w, pad); break;
        case 'u': pr_num(l ? va_arg(ap, uint64_t) : va_arg(ap, uint32_t), 10, w, pad); break;
        case 'd': { int64_t v = l ? va_arg(ap, int64_t) : (int64_t)va_arg(ap, int32_t);
                    if (v < 0) { exy_putc('-'); v = -v; } pr_num((uint64_t)v, 10, w, pad); break; }
        case 'a': case 's': { const char *s = va_arg(ap, const char *); while (s && *s) exy_putc(*s++); break; }
        case 'r': pr_num(va_arg(ap, uintptr_t), 16, 0, ' '); break;
        case '%': exy_putc('%'); break;
        default: exy_putc('?'); break;
        }
    }
    va_end(ap);
}

__attribute__((section(".drv.text")))
static void glog(int i, uint32_t v)
{
    exy_gpu_log[i] = v;
    exy_clean_line(exy_gpu_log);
}

__attribute__((section(".drv.text")))
static INTN run_chain(EXYNOS_MALI *m, const char *what, UINT32 slot, UINT64 va)
{
    INTN r = MaliJobStart(m, slot, 0, va);
    if (r == 0)
        r = MaliJobWait(m, slot, 1000);
    exy_mali_printf("MALI: %a: slot %u -> %x\n", what, slot, (UINT32)r);
    if (r != 0)
        MaliLogFault(m, slot, 0);
    return r;
}

static EXYNOS_MALI mali;
static MALI_PT_POOL pool;

__attribute__((section(".drv.text")))
void exy_gpu_demo(void)
{
    EXYNOS_MALI *m = &mali;
    glog(0, 0x4D414C49u);  /* 'MALI' */
    glog(1, 1);
    exy_mali_printf("MALI: demo start\n");

    /* vdd_g3d = S2MPS11 BUCK4 (0x2B ctrl, 0x2C voltage: 600 mV + 6.25 mV/step), vg3ds = LDO27 (0x57) */
    exy_touch_probe();     /* brings up HSI2C7 */
    uint8_t c1 = 0xEE, c2 = 0xEE, l27 = 0xEE;
    exy_pmic_rd(0x2B, &c1);
    exy_pmic_rd(0x2C, &c2);
    exy_pmic_rd(0x57, &l27);
    exy_mali_printf("MALI: pmic B4CTRL1 %02x B4CTRL2 %02x (%u mV) L27CTRL %02x\n", c1, c2,
                    600u + (UINT32)c2 * 25u / 4u, l27);
    if (c2 != 0xEE && c2 < 0x40u) {           /* below 1.0 V: raise for 266 MHz */
        exy_pmic_wr(0x2C, 0x40u);
        exy_mali_udelay(1000);
        exy_pmic_rd(0x2C, &c2);
        exy_mali_printf("MALI: B4CTRL2 -> %02x\n", c2);
    }
    if (c1 != 0xEE && (c1 & 0xC0u) != 0xC0u) {
        exy_pmic_wr(0x2B, c1 | 0xC0u);
        exy_mali_udelay(1000);
        exy_pmic_rd(0x2B, &c1);
        exy_mali_printf("MALI: B4CTRL1 -> %02x\n", c1);
    }
    glog(10, c1 | (uint32_t)c2 << 8 | (uint32_t)l27 << 16);

    m->Gpu = ml_io_map(MALI_GPU_PHYS, 0x5000);
    m->Cmu = ml_io_map(MALI_CMU_TOP_PHYS, 0x1000);
    m->Pmu = ml_io_map(MALI_PMU_G3D_PHYS, 0x1000);
    uintptr_t work = ml_io_map(WORK_PA, BUF_SIZE + PT_SIZE);
    if (!m->Gpu || !m->Cmu || !m->Pmu || !work) {
        exy_mali_printf("MALI: map failed\n");
        return;
    }
    glog(1, 2);
    exy_mali_printf("MALI: before: VPLL_CON0 %08x SRC_TOP2 %08x GATE_IP_G3D %08x G3D status %x\n",
                    MmioRead32(m->Cmu + 0x170), MmioRead32(m->Cmu + 0x208), MmioRead32(m->Cmu + 0x930),
                    MmioRead32(m->Pmu + 0x84));
    INTN r = MaliPowerUp(m, 266);
    glog(4, (uint32_t)r);
    glog(2, m->GpuId);
    glog(3, m->ShaderPresent);
    glog(11, m->ClockHz);
    MaliLogState(m);
    if (r != 0) {
        exy_mali_printf("MALI: power-up failed at step %u\n", m->Step);
        return;
    }
    glog(1, 3);

    UINT8 *buf = (UINT8 *)work;
    ZeroMem(buf, BUF_SIZE);
    pool.Va = (UINT8 *)(work + BUF_SIZE);
    pool.Pa = WORK_PA + BUF_SIZE;
    pool.Size = PT_SIZE;
    if (MaliPtInit(&pool) || MaliPtMap(&pool, WORK_PA, WORK_PA, BUF_SIZE) ||
        MaliPtMap(&pool, FB_PA, FB_PA, FB_STRIDE * FB_ROWS)) {
        exy_mali_printf("MALI: page tables failed\n");
        return;
    }
    if (MaliAsEnable(m, 0, &pool) != 0) {
        exy_mali_printf("MALI: AS0 enable failed\n");
        MaliLogFault(m, 0, 0);
        return;
    }
    exy_mali_printf("MALI: AS0 up, page tables %u bytes\n", (UINT32)pool.Used);
    glog(1, 4);

    MALI_JOB_HEADER *null = (MALI_JOB_HEADER *)(buf + 0x000);
    MALI_WRITE_VALUE_JOB *wv = (MALI_WRITE_VALUE_JOB *)(buf + 0x040);
    volatile UINT32 *res = (volatile UINT32 *)(buf + 0x1000);

    MaliBuildNullJob(null, 1, 0);
    glog(5, (uint32_t)run_chain(m, "NULL job", MALI_SLOT_OTHER, WORK_PA));

    res[0] = res[1] = 0xFFFFFFFFu;
    MaliBuildWriteValueJob(wv, 1, 0, WORK_PA + 0x1000, MALI_WRITE_VALUE_ZERO);
    run_chain(m, "WRITE_VALUE zero", MALI_SLOT_OTHER, WORK_PA + 0x040);
    glog(6, res[0] | res[1]);
    exy_mali_printf("MALI: write zero result %08x%08x\n", res[1], res[0]);

    res[0] = res[1] = 0;
    MaliBuildNullJob(null, 1, WORK_PA + 0x040);
    MaliBuildWriteValueJob(wv, 2, 0, WORK_PA + 0x1000, MALI_WRITE_VALUE_TIMESTAMP);
    run_chain(m, "NULL -> WRITE_VALUE timestamp", MALI_SLOT_OTHER, WORK_PA);
    glog(7, res[0]);
    exy_mali_printf("MALI: timestamp %08x%08x\n", res[1], res[0]);
    glog(1, 5);

    MALI_FRAMEBUFFER *fbd = (MALI_FRAMEBUFFER *)(buf + 0x100);
    MALI_FRAGMENT_JOB *frag = (MALI_FRAGMENT_JOB *)(buf + 0x280);
    volatile UINT32 *px = (volatile UINT32 *)(buf + 0x4000);
    for (UINT32 i = 0; i < 256u * 64u; i++) px[i] = 0x01010101u;
    MaliBuildClearJob(frag, fbd, WORK_PA + 0x100, WORK_PA + 0x2000, WORK_PA + 0x4000, 256, 64, 256 * 4, 0xFF2080E0u);
    run_chain(m, "clear 256x64", MALI_SLOT_FRAGMENT, WORK_PA + 0x280);
    UINT32 good = 0;
    for (UINT32 i = 0; i < 256u * 64u; i++) good += px[i] == 0xFF2080E0u;
    glog(8, good);
    exy_mali_printf("MALI: clear: %u of %u pixels (first %08x last %08x)\n", good, 256u * 64u, px[0],
                    px[256u * 64u - 1u]);
    if (good == 256u * 64u) {
        MaliBuildClearJob(frag, fbd, WORK_PA + 0x100, WORK_PA + 0x2000, FB_PA, 2560, FB_ROWS, FB_STRIDE, 0xFF00C000u);
        run_chain(m, "clear screen strip", MALI_SLOT_FRAGMENT, WORK_PA + 0x280);
        uintptr_t fb = ml_io_map(FB_PA, 0x1000);
        glog(9, fb ? *(volatile UINT32 *)fb : 0xDEADu);
        exy_mali_printf("MALI: screen strip first pixel %08x\n", exy_gpu_log[9]);
        glog(1, 6);
    }
    exy_mali_printf("MALI: demo done\n");
}

/* ------------------------------------------------------------------------------------------------
 * --gpu: IMGSGX543 service + IMGSGXSharedUserClient vtable slots -> Mali-T628 user client (ABI v1).
 *
 * Memory: POOL_PA..+POOL_SIZE is physically contiguous RAM outside XNU, identity-mapped in GPU AS0
 * (GPU VA == PA). Client i gets slice i (CLIENT_SLICE bytes), mapped into its task through
 * clientMemoryForType(0) (write-combined, the GPU is not I/O coherent). Userspace (drm_panfrost.c)
 * sub-allocates BOs from its slice; a BO's GPU VA is slice_pa + offset.
 * Selectors:
 *   0 INFO   scalar_out[0..3] = gpu_id, slice_pa, slice_size, abi; struct_out = struct exy_gpu_params
 *   1 SUBMIT struct_in = { u64 jc; u32 requirements (bit0 FS); u32 pad }  (synchronous, serialized)
 *            scalar_out[0] = JS_STATUS (0 = done) or 0xFFFFFFFF on timeout
 *   2 KLOG   struct_in = NUL-terminated string -> RAM log
 * ---------------------------------------------------------------------------------------------- */
#define ioservice_start     ((int  (*)(void *, void *))0x80332405)
#define ioservice_stop      ((void (*)(void *, void *))0x80332409)
#define ioservice_register  ((void (*)(void *, uint32_t))0x80333001)
#define ioreg_set_prop_str  ((int  (*)(void *, const char *, const char *))0x8032e299)
#define iomem_with_phys     ((void *(*)(uint32_t, uint32_t, uint32_t))0x8035a161)
#define iolock_alloc        ((void *(*)(void))0x8032969d)
#define iolock_mach         ((void *(*)(void *))0x80329749)
#define lck_mtx_lock_fn     ((void (*)(void *))0x800c2ae9)
#define lck_mtx_unlock_fn   ((void (*)(void *))0x800c2b79)
#define iosleep_fn          ((void (*)(uint32_t))0x80328fd1)

#define KIO_SUCCESS     0u
#define KIO_NO_MEMORY   0xe00002bdu
#define KIO_BAD_ARG     0xe00002c2u
#define KIO_UNSUPPORTED 0xe00002c7u
#define KIO_IO_ERROR    0xe00002cau
#define KIO_DIR_INOUT   3u
#define KIO_MAP_WCOMB   0x400u          /* kIOMapWriteCombineCache */

#define POOL_PA         0x40000000u
#define CLIENT_SLICE    0x06000000u     /* 96 MiB per client (2560x1600 RTs + 16 MiB tiler heap) */
#define MAX_CLIENTS     4u              /* pool 0x40000000-0x58000000, below boot magic 0x5EF7F000 */
#define POOL_SIZE       (CLIENT_SLICE * MAX_CLIENTS)
#define GPU_PT_PA       (POOL_PA + POOL_SIZE)
#define GPU_PT_SIZE     0x00400000u     /* pool tables + per-client import windows */
#define SNAP_PA         (GPU_PT_PA + GPU_PT_SIZE)   /* 0x58400000 */
#define SNAP_SIZE       0x01000000u
#define GPU_ABI         2u              /* 2: + IMPORT(3) / RELEASE(4) */

/* Zero-copy import of wired user memory (IOSurfaces) into AS0. */
#define XNU_RAM_PA      0x20000000u
#define XNU_RAM_END     0x3EF00000u
#define IMP_WIN_BASE    0x80000000u
#define IMP_WIN_SIZE    0x10000000u     /* 256 MiB GPU VA per client */
#define IMP_MAX         256u
#define IMP_MAX_BYTES   0x02000000u
#define current_task_fn   ((void *(*)(void))0x8003f97d)
#define get_task_pmap_fn  ((void *(*)(void *))0x800517dd)
#define pmap_find_phys_fn ((uint32_t (*)(void *, uint32_t, uint32_t))0x800b7cd5)

struct io_ext_args {
    uint32_t version, selector, async_port;
    uint64_t *async_ref;
    uint32_t async_ref_cnt;
    const uint64_t *scalar_in;
    uint32_t scalar_in_cnt;
    const void *struct_in;
    uint32_t struct_in_cnt;
    void *struct_in_desc;
    uint64_t *scalar_out;
    uint32_t scalar_out_cnt;
    void *struct_out;
    uint32_t struct_out_cnt;
    void *struct_out_desc;
    uint32_t struct_out_max;
};

/* Raw feature registers for DRM_PANFROST_PARAM_* (offsets as in panfrost_regs.h). */
struct exy_gpu_params {
    uint32_t gpu_id, l2_features, core_features, tiler_features, mem_features, mmu_features;
    uint32_t as_present, js_present, shader_present, tiler_present, l2_present, stack_present;
    uint32_t thread_max_threads, thread_max_workgroup_size, thread_max_barrier_size, thread_features;
    uint32_t texture_features[4];
    uint32_t js_features[16];
    uint32_t coherency_features, afbc_features, thread_tls_alloc, nr_core_groups;
    uint32_t pool_gpu_va, slice_size, abi, clock_hz;
};

static void *gpu_mtx;
static int gpu_ready;
static void *gpu_clients[MAX_CLIENTS];
static uint32_t gpu_jobs, gpu_faults;
struct gpu_import { uint32_t va, size; };
static struct gpu_import gpu_imports[MAX_CLIENTS][IMP_MAX];
static uint32_t gpu_import_count[MAX_CLIENTS];

/* Clean + invalidate the whole data cache hierarchy by set/way (single CPU).
 * Mali-T628 is not IO-coherent with the A15 caches; imported pages are cacheable. */
__attribute__((section(".drv.text")))
static void dcache_flush_all(void)
{
    uint32_t clidr;
    __asm__ volatile("dsb\n mrc p15, 1, %0, c0, c0, 1" : "=r"(clidr));
    uint32_t loc = (clidr >> 24) & 7u;
    for (uint32_t lvl = 0; lvl < loc; lvl++) {
        if (((clidr >> (lvl * 3u)) & 7u) < 2u)
            continue;
        uint32_t ccsidr;
        __asm__ volatile("mcr p15, 2, %1, c0, c0, 0\n isb\n mrc p15, 1, %0, c0, c0, 0"
                         : "=r"(ccsidr) : "r"(lvl << 1));
        uint32_t lshift = (ccsidr & 7u) + 4u;
        uint32_t ways = (ccsidr >> 3) & 0x3FFu;
        uint32_t sets = (ccsidr >> 13) & 0x7FFFu;
        uint32_t wshift = ways ? (uint32_t)__builtin_clz(ways) : 0u;
        for (uint32_t w = 0; w <= ways; w++)
            for (uint32_t st = 0; st <= sets; st++) {
                uint32_t v = (w << wshift) | (st << lshift) | (lvl << 1);
                __asm__ volatile("mcr p15, 0, %0, c7, c14, 2" :: "r"(v));
            }
    }
    __asm__ volatile("dsb\n isb" ::: "memory");
}

__attribute__((section(".drv.text")))
static void gpu_import_unmap_locked(int ci, uint32_t idx)
{
    struct gpu_import *im = &gpu_imports[ci][idx];
    if (!im->size) return;
    MaliPtUnmap(&pool, im->va, im->size >> 12);
    MaliAsFlush(&mali, 0, im->va, im->size);
    im->va = im->size = 0;
    gpu_import_count[ci]--;
}

/* Map [uva, uva+size) of the calling task into the client's window. Returns GPU VA or 0. */
__attribute__((section(".drv.text")))
static uint32_t gpu_import_locked(int ci, uint32_t uva, uint32_t size)
{
    if (!uva || (uva & 0xFFFu) || !size || (size & 0xFFFu) || size > IMP_MAX_BYTES || uva + size < uva)
        return 0;
    void *task = current_task_fn();
    void *pmap = task ? get_task_pmap_fn(task) : 0;
    if (!pmap) return 0;
    int slot = -1;
    for (uint32_t i = 0; i < IMP_MAX; i++)
        if (!gpu_imports[ci][i].size) { slot = (int)i; break; }
    if (slot < 0) return 0;
    /* first fit in the window */
    uint32_t wbase = IMP_WIN_BASE + (uint32_t)ci * IMP_WIN_SIZE, va = wbase;
    for (;;) {
        int moved = 0;
        for (uint32_t i = 0; i < IMP_MAX; i++) {
            struct gpu_import *o = &gpu_imports[ci][i];
            if (o->size && va < o->va + o->size && o->va < va + size) { va = o->va + o->size; moved = 1; }
        }
        if (!moved) break;
    }
    if (va + size > wbase + IMP_WIN_SIZE) return 0;
    UINTN pfn[64];
    for (uint32_t off = 0; off < size; off += 64u * 0x1000u) {
        uint32_t n = (size - off) >> 12;
        if (n > 64u) n = 64u;
        for (uint32_t k = 0; k < n; k++) {
            uint32_t ppn = pmap_find_phys_fn(pmap, uva + off + k * 0x1000u, 0u);
            uint32_t pa = ppn << 12;
            if (!ppn || pa < XNU_RAM_PA || pa >= XNU_RAM_END) {
                if (off) { MaliPtUnmap(&pool, va, off >> 12); MaliAsFlush(&mali, 0, va, off); }
                exy_mali_printf("MALI: import %x+%x: page %x not RAM (%x)\n", uva, size, off + k * 0x1000u, pa);
                return 0;
            }
            pfn[k] = ppn;
        }
        if (MaliPtMapPages(&pool, va + off, pfn, n) != 0) {
            MaliPtUnmap(&pool, va, (off + n * 0x1000u) >> 12);
            MaliAsFlush(&mali, 0, va, off + n * 0x1000u);
            exy_mali_printf("MALI: import: page tables exhausted\n");
            return 0;
        }
    }
    MaliAsFlush(&mali, 0, va, size);
    gpu_imports[ci][slot].va = va;
    gpu_imports[ci][slot].size = size;
    gpu_import_count[ci]++;
    return va;
}

__attribute__((section(".drv.text")))
static void gpu_lock(void) { if (gpu_mtx) lck_mtx_lock_fn(gpu_mtx); }
__attribute__((section(".drv.text")))
static void gpu_unlock(void) { if (gpu_mtx) lck_mtx_unlock_fn(gpu_mtx); }

/* Power up + AS0 identity map of the pool. Caller holds the lock. */
__attribute__((section(".drv.text")))
static int gpu_init_locked(void)
{
    if (gpu_ready)
        return gpu_ready > 0 ? 0 : -1;
    EXYNOS_MALI *m = &mali;
    gpu_ready = -1;
    m->Gpu = ml_io_map(MALI_GPU_PHYS, 0x5000);
    m->Cmu = ml_io_map(MALI_CMU_TOP_PHYS, 0x1000);
    m->Pmu = ml_io_map(MALI_PMU_G3D_PHYS, 0x1000);
    uintptr_t pt = ml_io_map(GPU_PT_PA, GPU_PT_SIZE);
    if (!m->Gpu || !m->Cmu || !m->Pmu || !pt) {
        exy_mali_printf("MALI: uc map failed\n");
        return -1;
    }
    if (MaliPowerUp(m, 266) != 0) {
        exy_mali_printf("MALI: uc power-up failed at step %u\n", m->Step);
        return -1;
    }
    MaliLogState(m);
    pool.Va = (UINT8 *)pt;
    pool.Pa = GPU_PT_PA;
    pool.Size = GPU_PT_SIZE;
    if (MaliPtInit(&pool) || MaliPtMap(&pool, POOL_PA, POOL_PA, POOL_SIZE) || MaliAsEnable(m, 0, &pool)) {
        exy_mali_printf("MALI: uc AS0 setup failed (pt %u bytes)\n", (UINT32)pool.Used);
        return -1;
    }
    exy_mali_printf("MALI: uc ready, pool %08x+%08x, pt %u bytes\n", POOL_PA, POOL_SIZE, (UINT32)pool.Used);
    glog(2, m->GpuId);
    glog(3, m->ShaderPresent);
    gpu_ready = 1;
    return 0;
}

/* Slot index of a user client, allocating one on first use. Caller holds the lock. */
__attribute__((section(".drv.text")))
static int gpu_client(void *uc, int alloc)
{
    for (unsigned i = 0; i < MAX_CLIENTS; i++)
        if (gpu_clients[i] == uc)
            return (int)i;
    if (!alloc)
        return -1;
    for (unsigned i = 0; i < MAX_CLIENTS; i++)
        if (!gpu_clients[i]) {
            gpu_clients[i] = uc;
            exy_mali_printf("MALI: client %u = %x\n", i, (UINT32)(uintptr_t)uc);
            return (int)i;
        }
    return -1;
}

/* Run one job chain to completion. Caller holds the lock. */
__attribute__((section(".drv.text")))
static uint32_t gpu_run_locked(uint64_t jc, uint32_t req)
{
    EXYNOS_MALI *m = &mali;
    uint32_t slot = (req & 1u) ? MALI_SLOT_FRAGMENT : MALI_SLOT_OTHER;
    if (MaliJobStart(m, slot, 0, jc) != 0)
        return 0xFFFFFFFEu;
    /* busy-poll ~2 ms (most jobs), then sleep-poll up to 2 s */
    for (uint32_t i = 0; i < 2200u; i++) {
        uint32_t raw = MmioRead32(m->Gpu + 0x1000);  /* JOB_INT_RAWSTAT */
        if (raw & (1u << (slot + 16))) {
            uint32_t st = MmioRead32(m->Gpu + 0x1800 + slot * 0x80 + 0x24);
            MmioWrite32(m->Gpu + 0x1004, 1u << (slot + 16));
            if (gpu_faults++ < 16u) {
                exy_mali_printf("MALI: job fault jc %08x slot %u\n", (UINT32)jc, slot);
                MaliLogFault(m, slot, 0);
            }
            MmioWrite32(m->Gpu + 0x2004, 0xFFFFFFFFu);  /* MMU_INT_CLEAR */
            return st ? st : 0xFFFFFFFDu;
        }
        if (raw & (1u << slot)) {
            MmioWrite32(m->Gpu + 0x1004, 1u << slot);
            gpu_jobs++;
            return 0;
        }
        if (i < 200u)
            exy_mali_udelay(10);
        else
            iosleep_fn(1);
    }
    exy_mali_printf("MALI: job timeout jc %08x slot %u\n", (UINT32)jc, slot);
    MaliLogFault(m, slot, 0);
    return 0xFFFFFFFFu;
}

__attribute__((section(".drv.text")))
int exy_sgx_start(void *self, void *provider)
{
    if (!ioservice_start(self, provider))
        return 0;
    if (!gpu_mtx) {
        void *l = iolock_alloc();
        if (l) gpu_mtx = iolock_mach(l);
    }
    exy_mali_printf("MALI: sgx service start %x\n", (UINT32)(uintptr_t)self);
    {   /* IOPlatformUUID (m0xnu): XNU publishes it when an NVRAM controller registers and we have none, so
         * sys_gethostuuid() blocks forever -> configd's IPConfiguration load() never returns and configd's
         * plugin thread stalls (no KernelEventMonitor, no DHCP, no Network keys). */
        static int uuid_done;
        void *plat = *(void *const *)0x804587c4;                      /* gIOPlatform */
        if (!uuid_done && plat) {
            void *str = ((void *(*)(const char *))0x8031a9a1)("45584F53-3534-3230-8547-414C4C544531");   /* OSString::withCString */
            if (str) {
                void *(*get_prov)(void *) = *(void *(**)(void *))(*(uintptr_t *)plat + 0x1ccu);
                void *prov = get_prov(plat);
                if (prov) {
                    int (*set_prop)(void *, const char *, void *) = *(int (**)(void *, const char *, void *))(*(uintptr_t *)prov + 0x60u);
                    set_prop(prov, "IOPlatformUUID", str);
                }
                ((void (*)(const char *, void *))0x80333d61)("IOPlatformUUID", str);   /* IOService::publishResource */
                void (*rel)(void *) = *(void (**)(void *))(*(uintptr_t *)str + 0x14u);
                rel(str);
                uuid_done = 1;
                exy_mali_printf("MALI: IOPlatformUUID published\n");
            }
        }
    }
    {
        extern void exy_muic_uart(void);
        static int muic_done;
        if (!muic_done) { muic_done = 1; exy_muic_uart(); }
        extern void exy_battery_init(void *parent);
        exy_battery_init(self);
        extern void exy_audio_register(void *parent_service);
        exy_audio_register(self);
        extern void exy_wifi_set_parent(void *parent_service);
        extern void exy_wlan_start(void);
        extern void exy_sensors_init(void);
        if (0) exy_sensors_init();   /* disabled: touch I2C errors since sensors.c (investigating) */
        exy_wifi_set_parent(self);
        exy_wlan_start();
    }
    ioreg_set_prop_str(self, "IOUserClientClass", "IMGSGXSharedUserClient");
    ioservice_register(self, 0);
    return 1;
}

__attribute__((section(".drv.text")))
int exy_mali_uc_start(void *self, void *provider)
{
    return ioservice_start(self, provider);
}

__attribute__((section(".drv.text")))
void exy_mali_uc_stop(void *self, void *provider)
{
    gpu_lock();
    int i = gpu_client(self, 0);
    if (i >= 0) {
        gpu_clients[i] = 0;
        exy_mali_printf("MALI: client %u gone\n", (UINT32)i);
    }
    gpu_unlock();
    ioservice_stop(self, provider);
}

#define ioservice_terminate ((int (*)(void *, uint32_t))0x803362d9)   /* IOService::terminate(IOOptionBits) */

/* IOUserClient::clientClose (slot 212): runs on IOServiceClose and when the owning task dies. Free the GPU
 * slice right away (the slot would otherwise leak with every crashed GL process), then terminate -> stop(). */
__attribute__((section(".drv.text")))
int exy_mali_client_close(void *self)
{
    gpu_lock();
    int i = gpu_client(self, 0);
    if (i >= 0) {
        for (uint32_t k = 0; k < IMP_MAX; k++)
            gpu_import_unmap_locked(i, k);
        gpu_clients[i] = 0;
        exy_mali_printf("MALI: client %u closed\n", (UINT32)i);
    }
    gpu_unlock();
    ioservice_terminate(self, 0);
    return KIO_SUCCESS;
}

__attribute__((section(".drv.text")))
int exy_mali_external_method(void *self, uint32_t sel, void *a, void *desc, void *tgt, void *ref)
{
    (void)desc; (void)tgt; (void)ref;
    struct io_ext_args *args = a;
    if (!args)
        return (int)KIO_BAD_ARG;
    if (sel == 2u) {                       /* KLOG */
        const char *str = args->struct_in;
        if (str && args->struct_in_cnt) {
            for (uint32_t i = 0; i < args->struct_in_cnt && i < 200u && str[i]; i++)
                exy_putc(str[i]);
        }
        return (int)KIO_SUCCESS;
    }
    gpu_lock();
    uint32_t ret = KIO_SUCCESS;
    int ci = gpu_client(self, 1);
    if (ci < 0) { ret = KIO_NO_MEMORY; goto out; }
    if (gpu_init_locked() != 0) { ret = KIO_IO_ERROR; goto out; }
    switch (sel) {
    case 0: {                              /* INFO */
        EXYNOS_MALI *m = &mali;
        uint32_t spa = POOL_PA + (uint32_t)ci * CLIENT_SLICE;
        if (args->scalar_out && args->scalar_out_cnt >= 4u) {
            args->scalar_out[0] = m->GpuId;
            args->scalar_out[1] = spa;
            args->scalar_out[2] = CLIENT_SLICE;
            args->scalar_out[3] = GPU_ABI;
            args->scalar_out_cnt = 4;
        }
        if (args->struct_out && args->struct_out_cnt >= sizeof(struct exy_gpu_params)) {
            struct exy_gpu_params *p = args->struct_out;
            uintptr_t g = m->Gpu;
            p->gpu_id = m->GpuId; p->l2_features = m->L2Features; p->core_features = m->CoreFeatures;
            p->tiler_features = m->TilerFeatures; p->mem_features = m->MemFeatures;
            p->mmu_features = m->MmuFeatures; p->as_present = m->AsPresent; p->js_present = m->JsPresent;
            p->shader_present = m->ShaderPresent; p->tiler_present = m->TilerPresent;
            p->l2_present = m->L2Present; p->stack_present = MmioRead32(g + 0xE00);
            p->thread_max_threads = MmioRead32(g + 0xA0);
            p->thread_max_workgroup_size = MmioRead32(g + 0xA4);
            p->thread_max_barrier_size = MmioRead32(g + 0xA8);
            p->thread_features = MmioRead32(g + 0xAC);
            for (unsigned i = 0; i < 4; i++) p->texture_features[i] = MmioRead32(g + 0xB0 + 4 * i);
            for (unsigned i = 0; i < 16; i++) p->js_features[i] = MmioRead32(g + 0xC0 + 4 * i);
            p->coherency_features = MmioRead32(g + 0x300);
            p->afbc_features = 0;
            p->thread_tls_alloc = MmioRead32(g + 0x310);
            p->nr_core_groups = (m->L2Present & 0xFFFFu) == 0x11u ? 2u : 1u;
            p->pool_gpu_va = spa; p->slice_size = CLIENT_SLICE; p->abi = GPU_ABI; p->clock_hz = m->ClockHz;
            args->struct_out_cnt = sizeof(*p);
        }
        break;
    }
    case 1: {                              /* SUBMIT */
        const uint32_t *in = args->struct_in;
        if (!in || args->struct_in_cnt < 12u) { ret = KIO_BAD_ARG; break; }
        uint64_t jc = in[0] | (uint64_t)in[1] << 32;
        uint32_t spa = POOL_PA + (uint32_t)ci * CLIENT_SLICE;
        if (jc < spa || jc >= (uint64_t)spa + CLIENT_SLICE) { ret = KIO_BAD_ARG; break; }
        /* imported (cacheable) memory: push CPU writes out before, drop stale lines after */
        int coh = gpu_import_count[ci] != 0u;
        if (coh) dcache_flush_all();
        uint32_t st = gpu_run_locked(jc, in[2]);
        if (coh) dcache_flush_all();
        if (args->scalar_out && args->scalar_out_cnt >= 1u) {
            args->scalar_out[0] = st;
            args->scalar_out_cnt = 1;
        }
        break;
    }
    case 3: {                              /* IMPORT: (uva, size) -> gpu va (0 = failed) */
        if (!args->scalar_in || args->scalar_in_cnt < 2u || !args->scalar_out || args->scalar_out_cnt < 1u) {
            ret = KIO_BAD_ARG; break;
        }
        uint32_t va = gpu_import_locked(ci, (uint32_t)args->scalar_in[0], (uint32_t)args->scalar_in[1]);
        args->scalar_out[0] = va;
        args->scalar_out_cnt = 1;
        if (!va) ret = KIO_NO_MEMORY;
        break;
    }
    case 4: {                              /* RELEASE: (gpu va) */
        if (!args->scalar_in || args->scalar_in_cnt < 1u) { ret = KIO_BAD_ARG; break; }
        uint32_t va = (uint32_t)args->scalar_in[0];
        ret = KIO_BAD_ARG;
        for (uint32_t k = 0; k < IMP_MAX; k++)
            if (gpu_imports[ci][k].size && gpu_imports[ci][k].va == va) {
                gpu_import_unmap_locked(ci, k);
                ret = KIO_SUCCESS;
                break;
            }
        break;
    }
    default:
        ret = KIO_UNSUPPORTED;
    }
out:
    gpu_unlock();
    return (int)ret;
}

/* clientMemoryForType(type, &options, &memory) */
__attribute__((section(".drv.text")))
int exy_mali_client_memory(void *self, uint32_t type, void *options, void *memory)
{
    if (!memory || type > 1u)
        return (int)KIO_BAD_ARG;
    if (type == 1u) {   /* debug frame snapshot area (survives WDT reset; read with fastboot oem debug dump) */
        void *smd = iomem_with_phys(SNAP_PA, SNAP_SIZE, KIO_DIR_INOUT);
        if (!smd)
            return (int)KIO_IO_ERROR;
        if (options)
            *(uint32_t *)options = KIO_MAP_WCOMB;
        *(void **)memory = smd;
        return (int)KIO_SUCCESS;
    }
    gpu_lock();
    int ci = gpu_client(self, 1);
    gpu_unlock();
    if (ci < 0)
        return (int)KIO_NO_MEMORY;
    void *md = iomem_with_phys(POOL_PA + (uint32_t)ci * CLIENT_SLICE, CLIENT_SLICE, KIO_DIR_INOUT);
    if (!md)
        return (int)KIO_IO_ERROR;
    if (options)
        *(uint32_t *)options = KIO_MAP_WCOMB;
    *(void **)memory = md;
    return (int)KIO_SUCCESS;
}
