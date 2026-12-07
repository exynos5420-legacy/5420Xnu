/*
 * FIMD1 display backend for IOMobileFramebuffer on Exynos 5420 (chagallte).
 *
 * sboot already powers the panel and FIMD1, scanning at 0x67000000 (2560x1600x4).
 * We just reconfigure the window base address for double-buffered swap.
 *
 * Kernel symbol addresses verified identical between n94 (iPhone 4S) and k94 (iPad 2).
 * IOMFB kext symbols shifted -0x1c3000 from n94.
 */
#include <stdint.h>

typedef uintptr_t (*ml_io_map_t)(uintptr_t pa, uint32_t size);
#define ml_io_map ((ml_io_map_t)0x800c0bf5)

#define iomfb_swap_complete ((void (*)(void *, int))0x80b76a55)
#define iomfb_vbl_notify    ((void (*)(void *, uint32_t))0x80b77375)
#define iomfb_start         ((int (*)(void *, void *))0x80b730b9)
#define tc_alloc            ((void *(*)(void (*)(void *, void *), void *))0x800456e9)
typedef int (*tc_enter_delayed_int_t)(void *, uint32_t, uint32_t, uint32_t,
                                      uint32_t, uint32_t, uint32_t, uint32_t, uint32_t);
#define tc_enter_delayed_int ((tc_enter_delayed_int_t)0x800465e9)
#define tc_enter_delayed(tc, dl) \
    tc_enter_delayed_int((tc), 0u, 0u, 0u, (uint32_t)(dl), (uint32_t)((dl) >> 32), 0u, 0u, 1u)

#define FIMD1_PA        0x14400000
#define FIMD_VIDCON0    0x000u
#define FIMD_VIDCON1    0x004u
#define FIMD_SHADOWCON  0x034u
#define VIDW00ADD0B0    0x0a0u
#define VIDW00ADD1B0    0x0d0u
#define VIDW00ADD2      0x100u
#define FIMD_VIDINTCON0 0x130u
#define FIMD_VIDINTCON1 0x134u
#define VIDINTCON0_VSYNC_EN ((1u << 15) | (1u << 12) | 1u)
#define VIDINTCON1_FRMPEND  (1u << 1)

/* Framebuffer geometry */
/* Panel (FIMD1 win0, landscape) */
#define DISP_W          2560
#define DISP_H          1600
#define DISP_STRIDE     (DISP_W * 4)
#define DISP_FB_SIZE    (DISP_STRIDE * DISP_H)

/* sboot leaves the FB at 0x67000000 (FIMD1 win0, 2560x1600 BGRA).
 * The panel is command-mode (i80): FIMD only sends a frame when SW-triggered.
 * sboot arms TE-based HW trigger; we use SW trigger for simplicity. */
#define SBOOT_FB_PA     0x67000000u
#define DISP_FB_PA      0x60000000u  /* ping buffer (outside XNU RAM) */
#define DISP_FB2_PA     0x61000000u  /* pong buffer */

/* Exynos5 timing block is at FIMD1_PA + 0x20000 */
#define FIMD1_TIMING_PA (FIMD1_PA + 0x20000u)
#define TRIGCON         0x1A4u
#define TRGMODE         (1u << 0)
#define SWTRGCMD        (1u << 1)

#define PHYS_TO_KV_OFF  0x60000000u  /* XNU ARM32: PA 0x20000000 -> VA 0x80000000 */
#define iomem_with_phys ((void *(*)(uint32_t, uint32_t, uint32_t))0x8035a161)
#define iomem_map_opt   ((void *(*)(void *, uint32_t))0x8035fc55)
#define iomap_get_va    ((uintptr_t (*)(void *))0x8035f955)
#define KIO_DIR_INOUT   3u
#define KIO_MAP_WCOMB   0x00000400u

#define clk_int_deadline ((void (*)(uint32_t, uint32_t, uint64_t *))0x8001edbd)
/* IOMobileFramebuffer VSYNC delivery to the +0x92c subscriber list (n94 0x80d376ed - 0x1c3000) */
typedef void (*iomfb_vbl_clients_t)(void *self, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t);
#define iomfb_vbl_clients ((iomfb_vbl_clients_t)0x80b746ed)
#define FOURCC_BGRA     0x42475241u
#define XNU_RAM_LO_PA   0x20000000u
#define XNU_RAM_END_PA  0x3ef00000u   /* PHYS + MEMSIZE */
#define FRAME_US        16667u

static uintptr_t fimd_va;
static uintptr_t fimd_timing_va;
static uint8_t *fb_va;
volatile uint32_t exy_disp_active_pa;
static void *vsync_tc;
static uint64_t vsync_next_dl;
/* Frame pacing (cpus=1: a full 16 MB blit per swap starved the whole system). A swap whose blit would come
 * sooner than BLIT_MIN_TICKS after the previous one stays pending (not completed) until a later VSYNC tick,
 * which also throttles CoreAnimation's render rate. Abs time base is 24 MHz. */
volatile uint32_t exy_blit_min_ms = 33u;      /* cpufreq governor: 33 ms active, 100 ms idle */
#define BLIT_MIN_TICKS  (24000ull * (uint64_t)exy_blit_min_ms)
static uint64_t last_blit;
static void *deferred_surf;

struct {
    uint32_t magic;      /* "disp" */
    uint32_t started;    /* 0x55 entering start, 0x100|ret after iomfb_start, 1 = start_hardware */
    uint32_t self;
    uint32_t swaps;
    uint32_t last_pa;
    uint32_t last_len;   /* source stride */
    uint32_t copied;     /* bytes of the last blit */
    uint32_t vsyncs;
    uint32_t ticks;
    uint32_t no_gate;
    uint32_t clients;
    uint32_t tc;
    uint32_t fb_va;
    uint32_t fail;       /* last blit failure code */
    uint32_t s278;
    uint32_t blit_us;    /* duration of the last blit */
} exy_disp_log __attribute__((aligned(64)));

extern uintptr_t mct;
extern void exy_clean_line(const void *p);

static inline uint32_t rd(uintptr_t a) { return *(volatile uint32_t *)a; }
static inline void wr(uintptr_t a, uint32_t v) { *(volatile uint32_t *)a = v; }

__attribute__((section(".drv.text")))
static void disp_flush_log(void)
{
    exy_clean_line(&exy_disp_log);
}

__attribute__((section(".drv.text")))
int exy_clcd_noop(void *self)
{
    (void)self;
    return 0;
}

__attribute__((section(".drv.text")))
static void panel_trigger(void)
{
    __asm__ volatile("dsb" ::: "memory");
    if (fimd_timing_va)
        wr(fimd_timing_va + TRIGCON, rd(fimd_timing_va + TRIGCON) | TRGMODE | SWTRGCMD);
}

__attribute__((section(".drv.text")))
static uint8_t *map_fb_wc(uint32_t pa)
{
    void *md = iomem_with_phys(pa, DISP_FB_SIZE, KIO_DIR_INOUT);
    if (md) {
        void *m = iomem_map_opt(md, KIO_MAP_WCOMB);
        if (m) {
            uintptr_t va = iomap_get_va(m);
            if (va)
                return (uint8_t *)va;
        }
    }
    return (uint8_t *)ml_io_map(pa, DISP_FB_SIZE);
}

/* Copy an IOSurface (plane 0, panel-sized 2560x1600 landscape) into the scanout buffer.
 * Source pages are resolved through the surface's IOMemoryDescriptor and read via the
 * kernel linear map (cached, coherent with CPU rendering). Returns rows copied. */
__attribute__((section(".drv.text")))
static uint32_t blit_surface(void *surf)
{
    typedef void *(*get_md_t)(void *surf, uint32_t plane);
    typedef uint32_t (*get_off_t)(void *surf, uint32_t plane);
    typedef uint32_t (*get_phys_t)(void *md, uint32_t off, uint32_t *len);

    if (!fb_va) {
        fb_va = map_fb_wc(SBOOT_FB_PA);
        exy_disp_log.fb_va = (uint32_t)(uintptr_t)fb_va;
        if (!fb_va) { exy_disp_log.fail = 1; return 0; }
    }
    void **svt = *(void ***)surf;
    void *md = ((get_md_t)svt[0x64 / 4])(surf, 0);
    if (!md) { exy_disp_log.fail = 2; return 0; }
    uint32_t base_off = ((get_off_t)svt[0x6c / 4])(surf, 0);
    uint32_t sstride = *(const uint32_t *)((const uint8_t *)surf + 0x68);
    if (!sstride || (sstride & 3u) || sstride > DISP_STRIDE * 4u)
        sstride = DISP_STRIDE;
    uint32_t w = sstride < DISP_STRIDE ? sstride : DISP_STRIDE;   /* bytes per row to copy */
    get_phys_t get_phys = (get_phys_t)(*(void ***)md)[0x84 / 4];
    exy_disp_log.last_len = sstride;
    uint64_t blit_t0 = 0;
    clk_int_deadline(0, 1000, &blit_t0);

    uint32_t rows = 0;
    for (uint32_t y = 0; y < DISP_H; y++) {
        uint32_t x = 0;
        while (x < w) {
            uint32_t seg = 0;
            uint32_t p = get_phys(md, base_off + y * sstride + x, &seg);
            if (!p || !seg || (p & 3u) || p < XNU_RAM_LO_PA || p >= XNU_RAM_END_PA) {
                exy_disp_log.fail = 3;
                exy_disp_log.last_pa = p;
                goto out;
            }
            if (y == 0 && x == 0)
                exy_disp_log.last_pa = p;
            uint32_t n = w - x;
            if (seg < n) n = seg;
            const uint32_t *src = (const uint32_t *)(uintptr_t)(p + PHYS_TO_KV_OFF);
            uint32_t *dst = (uint32_t *)(fb_va + y * DISP_STRIDE + x);
            uint32_t left = n;
            while (left >= 32u) {       /* 32-byte bursts: one write-combined line per stm */
                __asm__ volatile("ldmia %0!, {r3, r4, r5, r6, r8, r10, r11, r12}\n\t"
                                 "stmia %1!, {r3, r4, r5, r6, r8, r10, r11, r12}"
                                 : "+r"(src), "+r"(dst) : : "r3", "r4", "r5", "r6", "r8", "r10", "r11",
                                   "r12", "memory");
                left -= 32u;
            }
            for (; left >= 4u; left -= 4u)
                *dst++ = *src++;
            x += n;
        }
        rows++;
    }
out:
    {
        uint64_t t1 = 0;
        clk_int_deadline(0, 1000, &t1);
        exy_disp_log.blit_us = (uint32_t)((t1 - blit_t0) / 24u);
    }
    exy_disp_log.copied = rows;
    return rows;
}

__attribute__((section(".drv.text")))
void exy_clcd_swap_begin(uint8_t *self)
{
    if (*(void **)(self + 0x918))          /* a swap is already pending */
        return;
    uint8_t *req = *(uint8_t **)(self + 0x91c);
    if (!req)
        return;
    /* Pop req from the TAILQ (tqh_first +0x91c, tqh_last +0x920; req+12 next, req+16 prev). */
    void *next = *(void **)(req + 12);
    void **prev = *(void ***)(req + 16);
    if (next)
        *(void ***)((uint8_t *)next + 16) = prev;
    else
        *(void ***)(self + 0x920) = prev;
    *prev = next;
    *(void **)(self + 0x918) = req;

    void *s0 = *(void **)(req + 20), *s1 = *(void **)(req + 24), *s2 = *(void **)(req + 28);
    void *surf = s0 ? s0 : (s1 ? s1 : s2);
    if (surf) {
        uint64_t now = 0;
        clk_int_deadline(0, 1000, &now);
        if (now - last_blit >= BLIT_MIN_TICKS) {
            if (blit_surface(surf))
                panel_trigger();
            last_blit = now;
        } else {
            deferred_surf = surf;       /* blit + complete from a later VSYNC tick */
        }
    }
    exy_disp_log.swaps++;
    if (exy_disp_log.swaps <= 16u || (exy_disp_log.swaps & 31u) == 0u)
        disp_flush_log();
    /* completes on the next VSYNC tick (vbl_gated_action) */
}

__attribute__((section(".drv.text")))
static int vbl_gated_action(void *owner, void *a0, void *a1, void *a2, void *a3)
{
    (void)a1; (void)a2; (void)a3;
    uint32_t *s = (uint32_t *)owner;
    if (*(void **)((uint8_t *)owner + 0x918) && deferred_surf) {
        uint64_t now = 0;
        clk_int_deadline(0, 1000, &now);
        if (now - last_blit >= BLIT_MIN_TICKS) {
            if (blit_surface(deferred_surf))
                panel_trigger();
            last_blit = now;
            deferred_surf = 0;
        }
    }
    if (*(void **)((uint8_t *)owner + 0x918) && !deferred_surf)
        iomfb_swap_complete(owner, 1);
    iomfb_vbl_notify(owner, (uint32_t)(uintptr_t)a0);
    if (s[0x92c / 4]) {
        exy_disp_log.clients++;
        iomfb_vbl_clients(owner, s[0x58 / 4], s[0x5c / 4], s[0x60 / 4], s[0x64 / 4], s[0x68 / 4], s[0x6c / 4]);
    }
    if (!*(void **)((uint8_t *)owner + 0x918) && *(void **)((uint8_t *)owner + 0x91c))
        exy_clcd_swap_begin((uint8_t *)owner);
    return 0;
}

__attribute__((section(".drv.text")))
static void exy_vsync_tick(void *p0, void *p1)
{
    (void)p1;
    uint8_t *self = (uint8_t *)p0;
    uint64_t now = 0;
    clk_int_deadline(0, 1000, &now);
    if (!vsync_next_dl || vsync_next_dl + (uint64_t)FRAME_US * 24ull * 4ull < now)
        vsync_next_dl = now;
    vsync_next_dl += (uint64_t)FRAME_US * 24ull;
    if (vsync_next_dl <= now)
        vsync_next_dl = now + (uint64_t)FRAME_US * 24ull;
    tc_enter_delayed(vsync_tc, vsync_next_dl);
    exy_disp_log.ticks++;
    {
        extern uint32_t exy_bc[16];
        uint32_t cur = self ? *(volatile uint32_t *)(self + 0x9bc) : 0xEEu;
        uint32_t tgt = self ? *(volatile uint32_t *)(self + 0x9c0) : 0xEEu;
        if (cur != exy_bc[5] || tgt != exy_bc[6]) { exy_bc[7]++; exy_bc[8] = (uint32_t)now; }
        exy_bc[4]++; exy_bc[5] = cur; exy_bc[6] = tgt;
        /* thermal probe (1 Hz): TMU0..3 CURRENT_TEMP raw, max seen, APLL_CON0 */
        static uintptr_t tmu[4], cmu_cpu;
        if (!tmu[0]) {
            for (int i = 0; i < 4; i++) {
                tmu[i] = ml_io_map(0x10060000u + 0x4000u * (uint32_t)i, 0x1000);
                if (tmu[i]) wr(tmu[i] + 0x20u, rd(tmu[i] + 0x20u) | 1u);   /* TMU_CONTROL.core_en */
            }
            cmu_cpu = ml_io_map(0x10010000u, 0x1000);
        }
        if ((exy_bc[4] % 60u) == 1u && tmu[0]) {
            uint32_t packed = 0, mx = exy_bc[10];
            for (int i = 0; i < 4; i++) {
                uint32_t t = tmu[i] ? rd(tmu[i] + 0x40u) & 0xFFu : 0u;
                packed |= t << (8 * i);
                if (t > (mx & 0xFFu)) mx = t | ((uint32_t)(now / 24000000u) << 16);
            }
            exy_bc[9] = packed; exy_bc[10] = mx;
            exy_bc[11] = cmu_cpu ? rd(cmu_cpu + 0x100u) : 0u;   /* APLL_CON0 */
            exy_bc[12] = (uint32_t)(now / 24000000u);          /* seconds since MCT start */
        }
        exy_clean_line(exy_bc);
    }
    void *gate = self ? *(void **)(self + 0x970) : 0;
    if (!gate) {
        exy_disp_log.no_gate++;
        return;
    }
    typedef int (*run_action_t)(void *g, int (*fn)(void *, void *, void *, void *, void *),
                                void *a0, void *a1, void *a2, void *a3);
    void **gvt = *(void ***)gate;
    ((run_action_t)gvt[0x70 / 4])(gate, vbl_gated_action, (void *)(uintptr_t)(FRAME_US * 1000u), 0, 0, 0);
    exy_disp_log.vsyncs++;
    if ((exy_disp_log.vsyncs & 63u) == 1u)
        disp_flush_log();
}

__attribute__((section(".drv.text")))
int exy_clcd_start(void *self, void *provider)
{
    exy_disp_log.magic = 0x64697370u;
    exy_disp_log.started = 0x55u;
    disp_flush_log();
    int r = iomfb_start(self, provider);
    exy_disp_log.started = 0x100u | (uint32_t)(r & 0xff);
    {
        extern void exy_touch_probe(void);
        exy_touch_probe();
    }
    disp_flush_log();
    if (r && !vsync_tc) {
        vsync_tc = tc_alloc(exy_vsync_tick, self);
        exy_disp_log.tc = (uint32_t)(uintptr_t)vsync_tc;
        disp_flush_log();
        if (vsync_tc) {
            uint64_t dl = 0;
            clk_int_deadline(100, 1000000, &dl);
            tc_enter_delayed(vsync_tc, dl);
        }
    }
    return r;
}

__attribute__((section(".drv.text")))
void exy_clcd_s278(uint8_t *self)
{
    /* IOMobileFramebuffer slot 278 struct init, minus the PurpleGfxMem / default-surface
     * lookup that blocks forever without Apple VRAM (same object layout as n94). */
    for (uint32_t i = 0; i < 0x220; i += 4)
        *(uint32_t *)(self + 0x88 + i) = 0;
    for (uint32_t i = 0; i < 0x224; i += 4)
        *(uint32_t *)(self + 0x6f0 + i) = 0;
    *(uint32_t *)(self + 0xa6c) = 0;
    *(uint32_t *)(self + 0x138) = 0;
    *(uint32_t *)(self + 0x128) = ~0u;
    *(uint32_t *)(self + 0x12c) = ~0u;
    exy_disp_log.s278++;
    disp_flush_log();
}

__attribute__((section(".drv.text")))
int exy_clcd_verify_swap(void *self, uint8_t *req)
{
    (void)self;
    return req ? 1 : 0;
}

__attribute__((section(".drv.text")))
int exy_clcd_start_hardware(uint8_t *self, void *provider)
{
    (void)provider;
    if (!fimd_va) {
        fimd_va = ml_io_map(FIMD1_PA, 0x1000);
        fimd_timing_va = ml_io_map(FIMD1_TIMING_PA, 0x1000);
    }
    if (fimd_va)
        exy_disp_active_pa = rd(fimd_va + VIDW00ADD0B0);
    *(uint32_t *)(self + 0x998) = DISP_W;
    *(uint32_t *)(self + 0x99c) = DISP_H;
    *(uint32_t *)(self + 0x9bc) = 1;            /* current power state = on */
    *(uint32_t *)(self + 0x9c0) = 1;            /* target power state = on */
    *(uint32_t *)(self + 0x9e4) = FOURCC_BGRA;
    *(uint32_t *)(self + 0x9e8) = 1;
    *(uint32_t *)(self + 0x9ec) = 4;            /* bytes per pixel */
    *(uint32_t *)(self + 0x9f4) = DISP_STRIDE;
    *(uint32_t *)(self + 0xa04) = DISP_STRIDE;
    *(uint8_t  *)(self + 0xa18) = 1;            /* isMainDisplay */
    *(uint8_t  *)(self + 0xa1a) = 1;
    exy_disp_log.magic = 0x64697370u;
    exy_disp_log.started = 1;
    exy_disp_log.self = (uint32_t)(uintptr_t)self;
    disp_flush_log();
    return 1;
}

/* AppleKeyStore stubs — k94 addresses (AKS kext shifted -0x6000 from n94) */
#define aks_iomalloc ((void *(*)(uint32_t))0x80fb0775)

__attribute__((section(".drv.text")))
int exy_aks_get_device_state(void *aks, void *uc, uint32_t handle, uint32_t flags, uint8_t *out42)
{
    (void)aks; (void)uc; (void)handle; (void)flags;
    if (out42) {
        for (unsigned i = 0; i < 42u; i++)
            out42[i] = 0u;
        out42[4] = 3u;
        out42[20] = 4u;
    }
    return 0;
}

__attribute__((section(".drv.text")))
int exy_aks_get_config(void *aks, uint32_t handle, void **out_buf, uint32_t *out_len)
{
    static const char kEmptyPlist[] = "<?xml version=\"1.0\"?><plist version=\"1.0\"><dict/></plist>";
    (void)aks; (void)handle;
    if (!out_buf || !out_len)
        return 0;
    uint32_t n = (uint32_t)(sizeof(kEmptyPlist) - 1u);
    char *p = (char *)aks_iomalloc(n);
    if (!p)
        return -1;
    for (uint32_t i = 0; i < n; i++)
        p[i] = kEmptyPlist[i];
    *out_buf = p;
    *out_len = n;
    return 0;
}

static inline uint64_t aks_ror64(uint64_t v, unsigned s) { return (v >> s) | (v << (64u - s)); }
static inline uint64_t aks_rol64(uint64_t v, unsigned s) { return (v << s) | (v >> (64u - s)); }

static uint64_t aks_ld64(const uint8_t *p)
{
    uint64_t v = 0ull;
    for (unsigned i = 0; i < 8u; i++) v |= ((uint64_t)p[i]) << (i * 8u);
    return v;
}

static void aks_st64(uint8_t *p, uint64_t v)
{
    for (unsigned i = 0; i < 8u; i++) p[i] = (uint8_t)(v >> (i * 8u));
}

__attribute__((section(".drv.text")))
int exy_aks_find_aes(uint8_t *aks)
{
    if (!aks) return 0;
    *(uint32_t *)(aks + 0x88u) = 1u;
    *(uint32_t *)(aks + 0x8cu) = 64u;
    *(uint32_t *)(aks + 0x90u) = 63u;
    *(uint32_t *)(aks + 0x94u) = 64u;
    aks[0x98u] = 1u;
    return 1;
}

__attribute__((section(".drv.text")))
int exy_aks_hw_aes(void *aks, int enc, uint8_t *iv, uint8_t *cipher,
                   uint8_t *plain, uint32_t len, uint32_t key_sel,
                   const uint8_t *ukey, uint32_t ukey_len)
{
    (void)aks;
    if (!cipher || !plain || (len & 15u) != 0u || key_sel < 1u || key_sel > 7u)
        return 0;
    uint8_t kb[16];
    for (unsigned i = 0; i < 16u; i++)
        kb[i] = (uint8_t)(0x5au ^ (key_sel * 29u + i * 17u));
    if (key_sel == 3u && ukey && ukey_len) {
        uint32_t n = (ukey_len > 32u) ? 32u : ukey_len;
        for (uint32_t i = 0; i < n; i++)
            kb[i & 15u] ^= ukey[i];
    }
    uint64_t rk[32];
    uint64_t b = aks_ld64(kb), a = aks_ld64(kb + 8);
    for (unsigned i = 0; i < 32u; i++) {
        rk[i] = b;
        a = (aks_ror64(a, 8u) + b) ^ (uint64_t)i;
        b = aks_rol64(b, 3u) ^ a;
    }
    uint64_t iv0 = iv ? aks_ld64(iv) : 0ull;
    uint64_t iv1 = iv ? aks_ld64(iv + 8) : 0ull;
    for (uint32_t off = 0; off < len; off += 16u) {
        if (enc) {
            uint64_t y = aks_ld64(plain + off) ^ iv0;
            uint64_t x = aks_ld64(plain + off + 8u) ^ iv1;
            for (unsigned i = 0; i < 32u; i++) {
                x = (aks_ror64(x, 8u) + y) ^ rk[i];
                y = aks_rol64(y, 3u) ^ x;
            }
            aks_st64(cipher + off, y);
            aks_st64(cipher + off + 8u, x);
            iv0 = y; iv1 = x;
        } else {
            uint64_t c0 = aks_ld64(cipher + off);
            uint64_t c1 = aks_ld64(cipher + off + 8u);
            uint64_t y = c0, x = c1;
            for (int i = 31; i >= 0; i--) {
                y = aks_ror64(y ^ x, 3u);
                x = aks_rol64((x ^ rk[i]) - y, 8u);
            }
            aks_st64(plain + off, y ^ iv0);
            aks_st64(plain + off + 8u, x ^ iv1);
            iv0 = c0; iv1 = c1;
        }
    }
    if (iv) {
        aks_st64(iv, iv0);
        aks_st64(iv + 8, iv1);
    }
    return 1;
}

__attribute__((section(".drv.text")))
int exy_aks_wrap_key(void *aks, void *uc, int32_t bag, uint32_t keyclass,
                     uint32_t a4, uint32_t a5,
                     const uint8_t *in_key, uint32_t in_len,
                     uint8_t *out_buf, uint32_t *out_len, uint32_t *out_class)
{
    (void)aks; (void)uc; (void)bag; (void)a4; (void)a5;
    if (!in_key || !in_len || in_len > 64u || !out_len)
        return (int)0xe00002c2u;
    if (!out_buf) {
        *out_len = in_len + 8u;
        if (out_class) *out_class = keyclass;
        return 0;
    }
    if (*out_len < in_len + 8u)
        return (int)0xe00002c2u;
    out_buf[0] = 'A'; out_buf[1] = 'K'; out_buf[2] = 'S'; out_buf[3] = 'W';
    out_buf[4] = (uint8_t)(keyclass & 0xffu);
    out_buf[5] = (uint8_t)((keyclass >> 8) & 0xffu);
    out_buf[6] = (uint8_t)((keyclass >> 16) & 0xffu);
    out_buf[7] = (uint8_t)((keyclass >> 24) & 0xffu);
    for (uint32_t i = 0; i < in_len; i++)
        out_buf[8u + i] = (uint8_t)(in_key[i] ^ (uint8_t)(0x5au ^ (keyclass * 17u + i * 31u)));
    *out_len = in_len + 8u;
    if (out_class) *out_class = keyclass;
    return 0;
}

__attribute__((section(".drv.text")))
int exy_aks_unwrap_key(void *aks, void *uc, int32_t bag, uint32_t keyclass,
                       const uint8_t *in_wrapped, uint32_t in_len, uint32_t flags,
                       uint8_t *out_buf, uint32_t *out_len)
{
    (void)aks; (void)uc; (void)bag; (void)keyclass; (void)flags;
    if (!in_wrapped || in_len <= 8u || !out_len)
        return (int)0xe00002c2u;
    if (in_wrapped[0] != 'A' || in_wrapped[1] != 'K' || in_wrapped[2] != 'S' || in_wrapped[3] != 'W')
        return (int)0xe00002bcu;
    uint32_t plen = in_len - 8u;
    if (!out_buf) {
        *out_len = plen;
        return 0;
    }
    if (*out_len < plen)
        return (int)0xe00002c2u;
    uint32_t kc = (uint32_t)in_wrapped[4] | ((uint32_t)in_wrapped[5] << 8) |
                  ((uint32_t)in_wrapped[6] << 16) | ((uint32_t)in_wrapped[7] << 24);
    for (uint32_t i = 0; i < plen; i++)
        out_buf[i] = (uint8_t)(in_wrapped[8u + i] ^ (uint8_t)(0x5au ^ (kc * 17u + i * 31u)));
    *out_len = plen;
    return 0;
}
