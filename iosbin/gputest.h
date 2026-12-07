/* One-shot Mali-T628 user-client self-test (kernel ABI v1 in xnushim5420/gpu.c), logged via kern.exylog. */
extern uint32_t mach_task_self_;
extern kern_return_t IOServiceOpen(io_service_t svc, uint32_t task, uint32_t type, uint32_t *conn);
extern kern_return_t IOConnectCallMethod(uint32_t conn, uint32_t sel, const uint64_t *in, uint32_t in_cnt,
                                         const void *sin, size_t sin_cnt, uint64_t *out, uint32_t *out_cnt,
                                         void *sout, size_t *sout_cnt);
extern kern_return_t IOConnectMapMemory(uint32_t conn, uint32_t type, uint32_t task, uintptr_t *addr,
                                        size_t *size, uint32_t options);

static void gt_log(const char *fmt, uint32_t a, uint32_t b, uint32_t c, uint32_t d)
{
    char s[128];
    snprintf(s, sizeof(s), fmt, a, b, c, d);
    dlog(s);
}

static void gt_hdr(volatile uint32_t *j, uint32_t type, uint32_t index, uint64_t next)
{
    for (unsigned i = 0; i < 8; i++) j[i] = 0;
    j[4] = 1u | (type << 1) | (index << 16);      /* 64-bit descriptors */
    j[6] = (uint32_t)next; j[7] = (uint32_t)(next >> 32);
}

static uint32_t gt_submit(uint32_t conn, uint64_t jc, uint32_t req)
{
    uint32_t in[3] = { (uint32_t)jc, (uint32_t)(jc >> 32), req };
    uint64_t st = 0xEEEEu; uint32_t n = 1;
    kern_return_t kr = IOConnectCallMethod(conn, 1, 0, 0, in, sizeof(in), &st, &n, 0, 0);
    return kr ? (uint32_t)kr : (uint32_t)st;
}

static void gpu_selftest(void)
{
    io_service_t svc = 0;
    for (int t = 0; t < 50 && !svc; t++) {
        svc = IOServiceGetMatchingService(kIOMasterPortDefault, IOServiceMatching("IOAcceleratorES"));
        if (!svc) usleep(200000u);
    }
    gt_log("[gputest] svc=%x\n", svc, 0, 0, 0);
    if (!svc) return;
    uint32_t conn = 0;
    kern_return_t kr = IOServiceOpen(svc, mach_task_self_, 0, &conn);
    gt_log("[gputest] open kr=%x conn=%x\n", (uint32_t)kr, conn, 0, 0);
    if (kr || !conn) return;
    uint64_t o[4] = {0}; uint32_t on = 4;
    uint32_t prm[64]; size_t pn = sizeof(prm);
    kr = IOConnectCallMethod(conn, 0, 0, 0, 0, 0, o, &on, prm, &pn);
    gt_log("[gputest] info kr=%x id=%x slice=%x size=%x\n", (uint32_t)kr, (uint32_t)o[0], (uint32_t)o[1], (uint32_t)o[2]);
    gt_log("[gputest] params n=%u shaders=%x tex0=%x thr=%x\n", (uint32_t)pn, prm[8], prm[16], prm[12]);
    if (kr) return;
    uintptr_t va = 0; size_t sz = 0;
    kr = IOConnectMapMemory(conn, 0, mach_task_self_, &va, &sz, 1u);
    gt_log("[gputest] map kr=%x va=%x size=%x\n", (uint32_t)kr, (uint32_t)va, (uint32_t)sz, 0);
    if (kr || !va) return;
    uint64_t g = o[1];
    volatile uint32_t *w = (volatile uint32_t *)va;
    /* NULL job */
    gt_hdr(w, 1, 1, 0);
    gt_log("[gputest] null job st=%x\n", gt_submit(conn, g, 0), 0, 0, 0);
    /* WRITE_VALUE zero at +0x1000 */
    volatile uint32_t *r = w + 0x1000 / 4;
    r[0] = r[1] = 0xFFFFFFFFu;
    volatile uint32_t *wv = w + 0x40 / 4;
    gt_hdr(wv, 2, 1, 0);
    wv[8] = (uint32_t)(g + 0x1000); wv[9] = 0; wv[10] = 3; wv[11] = 0;
    uint32_t st = gt_submit(conn, g + 0x40, 0);
    gt_log("[gputest] write_value st=%x result=%x%08x\n", st, r[1], r[0], 0);
    /* clear 256x64 at +0x4000 (fragment, MaliBuildClearJob layout) */
    volatile uint32_t *px = w + 0x4000 / 4;
    for (unsigned i = 0; i < 256u * 64u; i++) px[i] = 0x01010101u;
    volatile uint32_t *fbd = w + 0x100 / 4, *P = fbd + 8, *T = fbd + 48;
    for (unsigned i = 0; i < 80; i++) fbd[i] = 0;
    fbd[1] = 31;
    P[0] = (0x688u << 6) | (3u << 18) | (2u << 26) | (1u << 28) | (1u << 29) | (1u << 31);
    P[1] = (2u << 11) | (5u << 18);
    P[3] = 255u | (63u << 16);
    P[12] = (uint32_t)(g + 0x4000); P[14] = 1024;
    P[24] = P[25] = P[26] = P[27] = 0xFF2080E0u;
    uint64_t pl = g + 0x2000;
    T[0] = 512; T[1] = 4096; T[2] = (uint32_t)pl; T[4] = (uint32_t)(pl + 512); T[6] = (uint32_t)pl; T[8] = (uint32_t)pl;
    volatile uint32_t *fj = w + 0x280 / 4;
    gt_hdr(fj, 9, 1, 0);
    fj[8] = 0; fj[9] = (255u >> 4) | ((63u >> 4) << 16); fj[10] = (uint32_t)(g + 0x100); fj[11] = 0;
    st = gt_submit(conn, g + 0x280, 1);
    uint32_t good = 0;
    for (unsigned i = 0; i < 256u * 64u; i++) good += px[i] == 0xFF2080E0u;
    gt_log("[gputest] clear st=%x good=%u first=%x last=%x\n", st, good, px[0], px[256u * 64u - 1u]);
}
