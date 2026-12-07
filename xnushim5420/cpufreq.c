/* A15 cluster DVFS: the tab's UEFI A15Dvfs.c built unchanged (Samsung's OPP table, ASV group 0 + 25 mV, i.e.
 * worst-case voltages), VDD_ARM = S2MPS11 BUCK2 (B2CTRL2 0x28, 600 mV + 6.25 mV/step) over HSI2C7.
 * sboot leaves the cluster at 800 MHz. Policy: FAST_LEVEL while the hottest TMU is below 75 C, 800 MHz from
 * 85 C (one-point trimmed TMU, checked every 5 s from the battery thread_call). State in exy_cpufreq. */
#include <stdint.h>
#include "Base.h"
#include "../uefi/Drivers/CpuFreq/A15Dvfs.c"

typedef uintptr_t (*ml_io_map_t)(uintptr_t pa, uint32_t size);
#define ml_io_map ((ml_io_map_t)0x800c0bf5)
extern int exy_pmic_rd(uint8_t reg, uint8_t *v);
extern int exy_pmic_wr(uint8_t reg, uint8_t v);
extern void exy_mali_udelay(uint32_t us);
extern void exy_mali_printf(const char *fmt, ...);

#define PMIC_B2CTRL2   0x28u
#define FAST_LEVEL     2u          /* gA15Opp[2] = 1600 MHz */
#define SLOW_LEVEL     10u         /* 800 MHz, the sboot setting */
#define HOT_C          85
#define COOL_C         75

struct { uint32_t magic, mhz, level, uv, temp_c, changes, errs, hot, boosts, idle_ms; } exy_cpufreq
    __attribute__((aligned(64)));

/* load governor: FAST while the display swaps or touch/keys change, SLOW after IDLE_MS without either;
 * 200 ms thread_call. Thermal guard (5 s, battery tick) can force SLOW. */
#define tc_alloc              ((void *(*)(void (*)(void *, void *), void *))0x800456e9)
#define tc_enter_delayed_raw  ((int   (*)(void *, uint32_t, uint32_t))0x80045cc5)
#define clk_int_deadline      ((void  (*)(uint32_t, uint32_t, uint64_t *))0x8001edbd)
#define GOV_MS   200u
#define IDLE_MS  3000u
extern volatile uint32_t exy_touch_activity;
extern volatile uint32_t exy_blit_min_ms;
extern struct { uint32_t magic, started, self, swaps; } exy_disp_log;
static void *gov_tc;
static uint32_t gov_idle;
static int thermal_hold;

static A15_DVFS dvfs;
static uintptr_t tmu[4];

static INTN set_vdd(VOID *ctx, UINT32 uv)
{
    (void)ctx;
    uint8_t code = (uint8_t)((uv - 600000u + 6249u) / 6250u), rb = 0;
    if (exy_pmic_wr(PMIC_B2CTRL2, code) != 0 || exy_pmic_rd(PMIC_B2CTRL2, &rb) != 0 || rb != code) {
        exy_cpufreq.errs++;
        return -1;
    }
    exy_mali_udelay(200);           /* ramp (>= 6.25 mV/us) + settle */
    exy_cpufreq.uv = uv;
    return 0;
}

static void stall(UINTN us) { exy_mali_udelay((uint32_t)us); }

static int max_temp_c(void)
{
    int mx = -100;
    for (int i = 0; i < 4; i++) {
        if (!tmu[i]) continue;
        uint32_t te1 = MmioRead32(tmu[i] + 0x0u) & 0xFFu;      /* TRIMINFO: 25 C code */
        uint32_t raw = MmioRead32(tmu[i] + 0x40u) & 0xFFu;     /* CURRENT_TEMP */
        if (!te1 || !raw) continue;
        int t = (int)raw - (int)te1 + 25;
        if (t > mx) mx = t;
    }
    return mx;
}

static void go(UINTN level)
{
    if (dvfs.Level == level) return;
    INTN r = A15SetLevel(&dvfs, level);
    if (r != 0) {
        exy_mali_printf("CPUFREQ: level %u failed (%d), DVFS off\n", (uint32_t)level, (int)r);
        if (dvfs.Level != SLOW_LEVEL && A15SetLevel(&dvfs, SLOW_LEVEL) != 0)
            exy_mali_printf("CPUFREQ: fallback to 800 MHz failed\n");
        exy_cpufreq.level = (uint32_t)dvfs.Level;
        exy_cpufreq.mhz = A15ArmClockHz(&dvfs) / 1000000u;
        dvfs.Cmu = 0;
        return;
    }
    exy_cpufreq.level = (uint32_t)dvfs.Level;
    exy_cpufreq.mhz = A15ArmClockHz(&dvfs) / 1000000u;
    exy_cpufreq.changes++;
    exy_mali_printf("CPUFREQ: -> level %u: %d, now %u MHz, vdd %u uV\n", (uint32_t)level, (int)r,
                    exy_cpufreq.mhz, exy_cpufreq.uv);
}

static int init_done;
void exy_cpufreq_init(void);
static void gov_tick(void *p0, void *p1)
{
    (void)p0; (void)p1;
    if (dvfs.Cmu) {
        /* active = touch/key change only: the home screen redraws ~20x/s on its own (Clock icon second
         * hand), so swaps say nothing about the user. A tap's app launch fits in the 3 s hold. */
        static uint32_t last_touch;
        uint32_t tch = exy_touch_activity;
        int active = tch != last_touch;
        last_touch = tch;
        if (active) gov_idle = 0;
        else if (gov_idle < IDLE_MS) gov_idle += GOV_MS;
        exy_cpufreq.idle_ms = gov_idle;
        if (thermal_hold || gov_idle >= IDLE_MS) go(SLOW_LEVEL);
        else if (dvfs.Level != FAST_LEVEL) { exy_cpufreq.boosts++; go(FAST_LEVEL); }
        exy_blit_min_ms = (gov_idle >= IDLE_MS) ? 100u : 33u;   /* disp.c swap gate follows the user */
    }
    if (!dvfs.Cmu) return;                       /* DVFS switched off: stop the governor */
    uint64_t dl = 0;
    clk_int_deadline(GOV_MS, 1000000u, &dl);   /* scale: ns per unit -> ms */
    tc_enter_delayed_raw(gov_tc, (uint32_t)dl, (uint32_t)(dl >> 32));
}

void exy_cpufreq_tick(void)
{
    if (!init_done) { init_done = 1; exy_cpufreq_init(); return; }
    if (!dvfs.Cmu) return;
    int t = max_temp_c();
    exy_cpufreq.temp_c = (uint32_t)t;
    if (t >= HOT_C) { exy_cpufreq.hot++; thermal_hold = 1; }
    else if (t <= COOL_C) thermal_hold = 0;
}

void exy_cpufreq_init(void)
{
    if (dvfs.Cmu) return;
    exy_cpufreq.magic = 0x51455246u;   /* 'FREQ' */
    dvfs.Cmu = ml_io_map(0x10010000u, 0x2000);
    dvfs.CmuTop = ml_io_map(0x10020000u, 0x1000);
    for (int i = 0; i < 4; i++)
        tmu[i] = ml_io_map(0x10060000u + 0x4000u * (uint32_t)i, 0x1000);
    if (!dvfs.Cmu || !dvfs.CmuTop) { dvfs.Cmu = 0; return; }
    dvfs.SetVdd = set_vdd;
    dvfs.Stall = stall;
    dvfs.Level = A15FindLevel(&dvfs);
    /* two identical reads in a plausible VDD_ARM range (0.80..1.30 V) or no DVFS at all */
    uint8_t b2 = 0, b2b = 0xFF;
    int pr = exy_pmic_rd(PMIC_B2CTRL2, &b2) | exy_pmic_rd(PMIC_B2CTRL2, &b2b);
    if (pr == 0 && (b2 != b2b || b2 < 0x20u || b2 > 0x70u))
        pr = -2;
    exy_cpufreq.uv = pr == 0 ? 600000u + b2 * 6250u : 0u;
    exy_cpufreq.level = (uint32_t)dvfs.Level;
    exy_cpufreq.mhz = A15ArmClockHz(&dvfs) / 1000000u;
    exy_mali_printf("CPUFREQ: boot level %u, %u MHz, vdd %u uV (pmic rd %d), %d C\n", (uint32_t)dvfs.Level,
                    exy_cpufreq.mhz, exy_cpufreq.uv, pr, max_temp_c());
    /* unknown boot state: only proceed from a known table level with a readable PMIC */
    if (dvfs.Level >= A15_OPP_COUNT || pr != 0) { dvfs.Cmu = 0; return; }
    gov_tc = tc_alloc(gov_tick, 0);
    if (!gov_tc) { dvfs.Cmu = 0; return; }
    gov_tick(0, 0);
}
