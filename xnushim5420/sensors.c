/* Sensors on legacy s3c I2C3 (0x12C90000, GPA1(2) SDA / GPA1(3) SCL, function 3), chagall board-universal5420-
 * sensor.c: BMA255 accel 0x18, BMG160 gyro 0x68, AK09911C compass 0x0C (reset GPG2(0)), CM3323 RGBW light 0x10,
 * hall (cover) switch GPX0(1) active low. Polled every 100 ms from a thread_call; published as kern.exysensors
 * (struct exy_sensors) and mirrored in exy_sensors for cpu1mon. Raw units: accel 1/1024 g (+-2 g range),
 * gyro 1/16.4 dps (2000 dps range), compass 0.6 uT/LSB, light raw counts (40 ms). */
#include <stdint.h>

typedef uintptr_t (*ml_io_map_t)(uintptr_t pa, uint32_t size);
#define ml_io_map        ((ml_io_map_t)0x800c0bf5)
#define io_delay         ((void (*)(uint32_t us))0x80329111)
#define tc_alloc         ((void *(*)(void (*)(void *, void *), void *))0x800456e9)
#define tc_enter_delayed_raw ((int (*)(void *, uint32_t, uint32_t))0x80045cc5)
#define clk_int_deadline ((void (*)(uint32_t, uint32_t, uint64_t *))0x8001edbd)
#define sysctl_register_oid  ((void (*)(void *))0x802b3fa5)
#define sysctl_handle_opaque ((int (*)(void *, void *, int, void *))0x802b460d)
#define sysctl__kern_children ((void *)0x80412174)
extern void exy_mali_printf(const char *fmt, ...);

#define I2C3_PA      0x12C90000u
#define GPIO_B_PA    0x14010000u   /* GPA1 at +0x20 */
#define GPIO_LB_PA   0x14000000u   /* GPG2 at +0x0C0 (UEFI GpioDxe) */
#define GPX_PA       0x13400000u   /* GPX0 at +0xC00 */
#define CMU_PA       0x10020000u
#define SYSREG_PA    0x10050000u
#define IICCON 0x00u
#define IICSTAT 0x04u
#define IICDS 0x0Cu
#define IICLC 0x10u
#define CON ((1u << 7) | (1u << 6) | (1u << 5) | 1u)    /* ~65 kHz, like touch.c's slow setting */

struct exy_sensors {
    uint32_t magic, seq, present;          /* present: 1 accel, 2 gyro, 4 compass, 8 light */
    int16_t accel[3], gyro[3], mag[3];
    uint16_t rgbw[4];
    uint32_t cover_closed;
    uint32_t errs;
    uint32_t mag_st1;
} exy_sensors __attribute__((aligned(64)));

static uintptr_t i2c;
static inline uint32_t rd(uintptr_t a) { return *(volatile uint32_t *)a; }
static inline void wr(uintptr_t a, uint32_t v) { *(volatile uint32_t *)a = v; }

static int i2c_wait(void)
{
    for (uint32_t i = 0; i < 5000u; i++) { if (rd(i2c + IICCON) & (1u << 4)) return 0; io_delay(1); }
    return -1;
}
static void i2c_stop(uint32_t mode)
{
    wr(i2c + IICSTAT, mode);
    wr(i2c + IICCON, CON);
    for (uint32_t i = 0; i < 1000u && (rd(i2c + IICSTAT) & (1u << 5)); i++) io_delay(1);
}
static int xfer(uint8_t addr, const uint8_t *w, uint32_t wn, uint8_t *r, uint32_t rn)
{
    if (wn) {
        wr(i2c + IICCON, CON);
        wr(i2c + IICSTAT, 0xD0u);
        wr(i2c + IICDS, (uint32_t)addr << 1);
        wr(i2c + IICSTAT, 0xF0u);
        if (i2c_wait()) { i2c_stop(0xD0u); return -1; }
        if (rd(i2c + IICSTAT) & 1u) { i2c_stop(0xD0u); return -2; }
        for (uint32_t i = 0; i < wn; i++) {
            wr(i2c + IICDS, w[i]);
            wr(i2c + IICCON, CON);
            if (i2c_wait()) { i2c_stop(0xD0u); return -3; }
            if (rd(i2c + IICSTAT) & 1u) { i2c_stop(0xD0u); return -4; }
        }
        if (!rn) { i2c_stop(0xD0u); return 0; }
    }
    wr(i2c + IICSTAT, 0x90u);
    wr(i2c + IICDS, ((uint32_t)addr << 1) | 1u);
    wr(i2c + IICSTAT, 0xB0u);
    wr(i2c + IICCON, CON);
    if (i2c_wait()) { i2c_stop(0x90u); return -5; }
    if (rd(i2c + IICSTAT) & 1u) { i2c_stop(0x90u); return -6; }
    for (uint32_t i = 0; i < rn; i++) {
        wr(i2c + IICCON, i == rn - 1u ? (CON & ~(1u << 7)) : CON);
        if (i2c_wait()) { i2c_stop(0x90u); return -7; }
        r[i] = (uint8_t)rd(i2c + IICDS);
    }
    i2c_stop(0x90u);
    return 0;
}
static int rreg(uint8_t a, uint8_t reg, uint8_t *v, uint32_t n) { return xfer(a, &reg, 1, v, n); }
static int rreg_retry(uint8_t a, uint8_t reg, uint8_t *v, uint32_t n)
{
    int r = -1;
    for (int t = 0; t < 4 && r; t++) { r = rreg(a, reg, v, n); if (r) io_delay(2000); }
    return r;
}
static int wreg(uint8_t a, uint8_t reg, uint8_t v) { uint8_t b[2] = { reg, v }; return xfer(a, b, 2, 0, 0); }
static int wword(uint8_t a, uint8_t reg, uint16_t v) { uint8_t b[3] = { reg, (uint8_t)v, (uint8_t)(v >> 8) }; return xfer(a, b, 3, 0, 0); }

static uintptr_t gpx;
static void *tc;
static void poll_tick(void *p0, void *p1)
{
    (void)p0; (void)p1;
    uint8_t d[8];
    if ((exy_sensors.present & 1u) && !rreg(0x18, 0x02, d, 6))
        for (int i = 0; i < 3; i++) exy_sensors.accel[i] = (int16_t)(((uint16_t)d[i * 2 + 1] << 8) | (d[i * 2] & 0xF0u)) >> 4;
    else if (exy_sensors.present & 1u) exy_sensors.errs++;
    if ((exy_sensors.present & 2u) && !rreg(0x68, 0x02, d, 6))
        for (int i = 0; i < 3; i++) exy_sensors.gyro[i] = (int16_t)(((uint16_t)d[i * 2 + 1] << 8) | d[i * 2]);
    uint8_t m9[9];   /* ST1, HXL..HZH, TMPS, ST2 in one burst: reading ST2 releases the data registers */
    if ((exy_sensors.present & 4u) && !rreg(0x0C, 0x10, m9, 9) && ((exy_sensors.mag_st1 = m9[0]) & 1u))
        for (int i = 0; i < 3; i++) exy_sensors.mag[i] = (int16_t)(((uint16_t)m9[i * 2 + 2] << 8) | m9[i * 2 + 1]);
    if (exy_sensors.present & 8u)
        for (int i = 0; i < 4; i++) { uint8_t w[2]; if (!rreg(0x10, (uint8_t)(0x08 + i), w, 2)) exy_sensors.rgbw[i] = (uint16_t)(w[0] | (w[1] << 8)); }
    if (gpx) exy_sensors.cover_closed = !((rd(gpx + 0xC04u) >> 1) & 1u);
    exy_sensors.seq++;
    uint64_t dl = 0;
    clk_int_deadline(100u, 1000000u, &dl);
    tc_enter_delayed_raw(tc, (uint32_t)dl, (uint32_t)(dl >> 32));
}

static int sensors_sysctl(void *oidp, void *a1, int a2, void *req)
{
    (void)a1; (void)a2;
    struct exy_sensors s = exy_sensors;
    return sysctl_handle_opaque(oidp, &s, sizeof(s), req);
}
static struct { void *parent, *link; int number; uint32_t kind; void *arg1; int arg2; const char *name;
                void *handler; const char *fmt, *descr; int version, refcnt; } sensors_oid = {
    sysctl__kern_children, 0, -1, 5u | 0x80000000u | 0x10000000u | 0x00800000u, 0, 0, "exysensors",
    (void *)sensors_sysctl, "S,exy_sensors", "chagallte sensors", 1, 0
};

void exy_sensors_init(void)
{
    if (tc) return;
    exy_sensors.magic = 0x534E5253u;   /* 'SRNS' */
    i2c = ml_io_map(I2C3_PA, 0x1000);
    uintptr_t gpb = ml_io_map(GPIO_B_PA, 0x1000), cmu = ml_io_map(CMU_PA, 0x1000), sys = ml_io_map(SYSREG_PA, 0x1000);
    gpx = ml_io_map(GPX_PA, 0x1000);
    if (!i2c || !gpb || !cmu || !sys) return;
    wr(sys + 0x234u, rd(sys + 0x234u) & ~(1u << 3));                     /* channel 3 = legacy I2C */
    wr(cmu + 0x950u, rd(cmu + 0x950u) | (1u << 9));                      /* gate I2C3 */
    wr(gpb + 0x20u, (rd(gpb + 0x20u) & ~0xFF00u) | 0x3300u);             /* GPA1(2,3) function 3 */
    wr(gpb + 0x28u, (rd(gpb + 0x28u) & ~0xF0u));                         /* no pulls: board pull-ups */
    wr(i2c + IICLC, 0);
    wr(i2c + IICCON, CON);
    wr(i2c + IICSTAT, 0x10u);
    uint8_t id = 0, id2 = 0;
    int r;
    if (!(r = rreg_retry(0x18, 0x00, &id, 1)) && id == 0xFA) {                   /* BMA255 */
        wreg(0x18, 0x14, 0xB6); io_delay(3000);                           /* soft reset */
        wreg(0x18, 0x0F, 0x03); wreg(0x18, 0x10, 0x0C); wreg(0x18, 0x11, 0x00);   /* +-2 g, 125 Hz bw, normal */
        exy_sensors.present |= 1u;
    }
    exy_mali_printf("SENSORS: bma255 r=%d id=%x\n", r, id);
    if (!(r = rreg_retry(0x68, 0x00, &id, 1)) && id == 0x0F) {                   /* BMG160 */
        wreg(0x68, 0x0F, 0x00); wreg(0x68, 0x10, 0x07); wreg(0x68, 0x11, 0x00);   /* 2000 dps, 100 Hz, normal */
        exy_sensors.present |= 2u;
    }
    exy_mali_printf("SENSORS: bmg160 r=%d id=%x\n", r, id);
    {   /* AK09911C /RESET = GPG2(0): pulse low, then high (the vendor driver's ak09911c_reset) */
        uintptr_t lb = ml_io_map(GPIO_LB_PA, 0x1000);
        if (lb) {
            wr(lb + 0xC0u, (rd(lb + 0xC0u) & ~0xFu) | 1u);
            wr(lb + 0xC4u, rd(lb + 0xC4u) & ~1u); io_delay(100);
            wr(lb + 0xC4u, rd(lb + 0xC4u) | 1u); io_delay(1000);
        }
    }
    id = 0; id2 = 0;
    r = rreg_retry(0x0C, 0x00, &id, 1); rreg_retry(0x0C, 0x01, &id2, 1);
    if (!r && id == 0x48 && id2 == 0x05) {                                 /* AK09911C */
        wreg(0x0C, 0x31, 0x00); io_delay(200);
        wreg(0x0C, 0x31, 0x04);                                            /* continuous mode 2: 20 Hz */
        { uint8_t m = 0xEE; rreg(0x0C, 0x31, &m, 1); exy_mali_printf("SENSORS: ak09911 cntl2 %x\n", m); }
        exy_sensors.present |= 4u;
    }
    exy_mali_printf("SENSORS: ak09911 r=%d id=%x/%x\n", r, id, id2);
    r = wword(0x10, 0x00, 0x0000);                                         /* CM3323: enabled, 40 ms */
    if (!r) exy_sensors.present |= 8u;
    exy_mali_printf("SENSORS: cm3323 r=%d, present %x\n", r, exy_sensors.present);
    sysctl_register_oid(&sensors_oid);
    tc = tc_alloc(poll_tick, 0);
    if (tc) poll_tick(0, 0);
}
