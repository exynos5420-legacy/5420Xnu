/* Battery: MAX17050 fuel gauge + MAX77888 charger (cable-based input/charge current, soft regulation,
 * temperature hold, recharge), the tab's UEFI/Windows core built unchanged, published to iOS as a native
 * IOPMPowerSource (kernel addresses identical in n94 and k94 9.3.5, prologues checked). Polled every 5 s
 * from a thread_call. State mirrored in exy_batt for cpu1mon. */
#include <stdint.h>
#include "ExynosEnv.h"
#include "../uefi/Drivers/I2CDxe/GpioI2c.c"
#include "../uefi/Drivers/BatteryDxe/BatteryCore.c"

typedef uintptr_t (*ml_io_map_t)(uintptr_t pa, uint32_t size);
#define ml_io_map             ((ml_io_map_t)0x800c0bf5)
#define pm_ps_create          ((void *(*)(void))0x8034aa8d)
#define pm_ps_update_status   ((void  (*)(void *))0x8034ad6d)
#define pm_ps_set_ext_conn    ((void  (*)(void *, int))0x8034ae61)
#define pm_ps_set_ext_cap     ((void  (*)(void *, int))0x8034aebd)
#define pm_ps_set_batt_inst   ((void  (*)(void *, int))0x8034af19)
#define pm_ps_set_charging    ((void  (*)(void *, int))0x8034af75)
#define pm_ps_set_warn        ((void  (*)(void *, int))0x8034afd1)
#define pm_ps_set_crit        ((void  (*)(void *, int))0x8034b02d)
#define pm_ps_set_cur_cap     ((void  (*)(void *, uint32_t))0x8034b089)
#define pm_ps_set_max_cap     ((void  (*)(void *, uint32_t))0x8034b0dd)
#define pm_ps_set_time_rem    ((void  (*)(void *, int))0x8034b131)
#define pm_ps_set_amperage    ((void  (*)(void *, int))0x8034b189)
#define pm_ps_set_voltage     ((void  (*)(void *, uint32_t))0x8034b1e1)
#define pm_ps_set_adapter     ((void  (*)(void *, int))0x8034b291)
#define pm_ps_set_prop        ((void  (*)(void *, const void *, void *))0x8034ae1d)
#define ioservice_attach      ((int   (*)(void *, void *))0x803326dd)
#define ioservice_register    ((void  (*)(void *, uint32_t))0x80333001)
#define ossym_with_cstr       ((void *(*)(const char *))0x8031be39)
#define tc_alloc              ((void *(*)(void (*)(void *, void *), void *))0x800456e9)
#define tc_enter_delayed_raw  ((int   (*)(void *, uint32_t, uint32_t))0x80045cc5)
#define clk_int_deadline      ((void  (*)(uint32_t, uint32_t, uint64_t *))0x8001edbd)
#define K_OS_BOOL_TRUE        (*(void *const *)0x80458660)
#define K_OS_BOOL_FALSE       (*(void *const *)0x80458664)

UINTN exy_batt_gpio_va;

BOOLEAN EnvI2cRead(UINT32 Bus, UINT8 Addr, UINT8 Reg, UINT8 *Buf, UINTN Count)
{
    EXYNOS_I2C_MSG m[2] = { { Addr, 0, 1, &Reg }, { Addr, I2C_M_RD, (UINT16)Count, Buf } };
    return GpioI2cXfer(Bus, m, 2) == 2;
}

BOOLEAN EnvI2cWrite(UINT32 Bus, UINT8 Addr, UINT8 *Buf, UINTN Count)
{
    EXYNOS_I2C_MSG m = { Addr, 0, (UINT16)Count, Buf };
    return GpioI2cXfer(Bus, &m, 1) == 1;
}

/* cpu1mon-readable mirror: 'BATT', polls, ok, soc 0.01%, mV, mA, avg mA, 0.1C, rem mAh, full mAh,
 * ext, chg dtls, vbus dtls, input mA, charge mA, temp hold, cable[0..3] */
struct exy_batt_mirror {
    uint32_t magic, polls, ok, soc, mv; int32_t ma, avg_ma, deci_c;
    uint32_t rem_mah, full_mah, ext, chg_dtls, vbus_dtls, in_ma, chg_ma, hold; char cable[8];
};
volatile struct exy_batt_mirror exy_batt __attribute__((aligned(64)));

static void *ps, *tc;
static uint32_t last_soc = ~0u, last_ext = ~0u, last_chg = ~0u;

static void batt_publish(void)
{
    EXYNOS_BATTERY_STATUS s;
    if (!BatteryCoreGetStatus(&s)) { exy_batt.ok = 0; return; }
    uint32_t soc = (s.SocCentiPercent + 50u) / 100u;
    if (soc > 100u) soc = 100u;
    /* charging = the charger is in pre/fast/CV/top-off; full = done or 100 % on power */
    int ext = s.ExternalPower ? 1 : 0;
    int chg = ext && !s.TemperatureHold && s.ChargerDetails <= 3u;
    int full = ext && (s.ChargerDetails == 4u || soc >= 100u);
    exy_batt.ok = 1; exy_batt.soc = s.SocCentiPercent; exy_batt.mv = s.MilliVolts; exy_batt.ma = s.MilliAmps;
    exy_batt.avg_ma = s.AvgMilliAmps; exy_batt.deci_c = s.DeciCelsius; exy_batt.rem_mah = s.RemainingMah;
    exy_batt.full_mah = s.FullMah; exy_batt.ext = (uint32_t)ext; exy_batt.chg_dtls = s.ChargerDetails;
    exy_batt.vbus_dtls = s.VbusDetails; exy_batt.in_ma = s.InputLimitMa; exy_batt.chg_ma = s.ChargeCurrentMa;
    exy_batt.hold = s.TemperatureHold;
    for (int i = 0; i < 7; i++) { exy_batt.cable[i] = s.Cable[i]; if (!s.Cable[i]) break; }
    if (soc != last_soc || (uint32_t)ext != last_ext || (uint32_t)chg != last_chg) {
        exy_mali_printf("BATT: %u%% %umV %s%dmA ext %u chg %u (dtls %u) cable %s\n", soc, s.MilliVolts,
                        s.AvgMilliAmps < 0 ? "-" : "", (uint32_t)ABS(s.AvgMilliAmps), ext, chg,
                        s.ChargerDetails, s.Cable);
        last_soc = soc; last_ext = (uint32_t)ext; last_chg = (uint32_t)chg;
    }
    if (!ps)
        return;
    /* time remaining in minutes: gauge TTE when discharging, (full - rem) / current when charging */
    int trem = 0;
    if (chg && s.AvgMilliAmps > 50 && s.FullMah > s.RemainingMah)
        trem = (int)((s.FullMah - s.RemainingMah) * 60u / (uint32_t)s.AvgMilliAmps);
    else if (!ext)
        trem = (int)s.TimeToEmptyMin;
    pm_ps_set_batt_inst(ps, 1);
    pm_ps_set_max_cap(ps, 100u);
    pm_ps_set_cur_cap(ps, soc);
    pm_ps_set_voltage(ps, s.MilliVolts);
    pm_ps_set_amperage(ps, s.AvgMilliAmps);
    pm_ps_set_ext_conn(ps, ext);
    pm_ps_set_ext_cap(ps, ext);
    pm_ps_set_charging(ps, chg);
    pm_ps_set_warn(ps, (!ext && soc <= 15u) ? 1 : 0);
    pm_ps_set_crit(ps, (!ext && soc <= 3u) ? 1 : 0);
    pm_ps_set_time_rem(ps, trem);
    pm_ps_set_adapter(ps, ext ? (int)(s.InputLimitMa * 5u / 1000u) : 0);   /* watts at 5 V */
    void *fsym = ossym_with_cstr("FullyCharged");
    if (fsym) {
        pm_ps_set_prop(ps, fsym, full ? K_OS_BOOL_TRUE : K_OS_BOOL_FALSE);
        void (*rel)(void *) = *(void (**)(void *))(*(uintptr_t *)fsym + 0x14u);
        rel(fsym);
    }
    pm_ps_update_status(ps);
}

static void batt_tick(void *p0, void *p1)
{
    (void)p0; (void)p1;
    exy_batt.polls++;
    extern void exy_cpufreq_tick(void);
    exy_cpufreq_tick();
    extern void exy_rtc_service(void);
    exy_rtc_service();
    BatteryCorePoll();
    batt_publish();
    uint64_t dl = 0;
    clk_int_deadline(5000u, 1000000u, &dl);   /* 5 s, as BatteryCorePoll() expects */
    tc_enter_delayed_raw(tc, (uint32_t)dl, (uint32_t)(dl >> 32));
}

void exy_battery_init(void *parent)
{
    if (tc)
        return;
    exy_batt.magic = 0x54544142u;   /* 'BATT' */
    exy_batt_gpio_va = ml_io_map(0x14010000u, 0x1000);
    if (!exy_batt_gpio_va)
        return;
    if (!BatteryCoreInit())
        exy_mali_printf("BATT: gauge not answering\n");
    if (parent) {
        ps = pm_ps_create();
        if (ps && !ioservice_attach(ps, parent))
            ps = 0;
    }
    batt_publish();
    if (ps)
        ioservice_register(ps, 0);
    exy_mali_printf("BATT: IOPMPowerSource %s\n", ps ? "registered" : "MISSING");
    tc = tc_alloc(batt_tick, 0);
    if (tc) {
        uint64_t dl = 0;
        clk_int_deadline(5000u, 1000000u, &dl);
        tc_enter_delayed_raw(tc, (uint32_t)dl, (uint32_t)(dl >> 32));
    }
}
