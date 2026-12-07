#include <stdint.h>

uint32_t exy_touch_log[16] __attribute__((aligned(64)));

/*
 * Galaxy Tab S 10.5 touchscreen: Synaptics DSX (RMI4) at I2C0 address 0x20, ATTN on GPX1(6).
 * Stage 1: polled s3c I2C0 master + RMI4 page description table probe (logged to console).
 */
typedef uintptr_t (*ml_io_map_t)(uintptr_t pa, uint32_t size);
#define ml_io_map ((ml_io_map_t)0x800c0bf5)
#define io_delay  ((void (*)(uint32_t us))0x80329111)   /* IODelay */
extern void exy_putc(char c);
extern void exy_clean_line(const void *p);

#define I2C0_PA      0x12C60000u
#define IICCON       0x00u
#define IICSTAT      0x04u
#define IICDS        0x0Cu
#define IICLC        0x10u
#define GPIO_B_PA    0x14010000u   /* gpa0 a1 a2 b0 b1 b2 b3 b4 h0, 0x20 apart */
#define GPB3CON      0xC0u
#define GPB3PUD      0xC8u
#define CMU_PA       0x10020000u
#define GATE_IP_PERIC 0x950u       /* bit 6: I2C0 */
#define TS_ADDR      0x20u

#define SYSREG_PA    0x10050000u
#define SYS_I2C_CFG  0x234u        /* bit n = 1: channel n on HSI2C; 0: legacy s3c I2C */
static uintptr_t i2c0, gpiob, cmu, sysreg;

static inline uint32_t trd(uintptr_t a) { return *(volatile uint32_t *)a; }
static inline void twr(uintptr_t a, uint32_t v) { *(volatile uint32_t *)a = v; }

__attribute__((section(".drv.text")))
static void tputs(const char *s) { while (*s) exy_putc(*s++); }
__attribute__((section(".drv.text")))
static void tputx(uint32_t v, int n)
{
    static const char h[] = "0123456789abcdef";
    for (int sh = (n - 1) * 4; sh >= 0; sh -= 4)
        exy_putc(h[(v >> sh) & 15u]);
}

/* IICCON: ACK enable(7) | Tx clk /512 (6) | IRQ enable(5) | pending(4) | prescaler(3:0) */
#define IICCON_SLOW  ((1u << 7) | (1u << 6) | (1u << 5) | 1u)    /* PCLK/512/2 ~65 kHz */
#define IICCON_FAST  ((1u << 7) | (1u << 5) | 15u)              /* PCLK/16/16 ~258 kHz */
static uint32_t iiccon_base = IICCON_SLOW;
#define IICCON_BASE  iiccon_base

__attribute__((section(".drv.text")))
static int i2c_wait(void)
{
    for (uint32_t i = 0; i < 20000u; i++) {
        if (trd(i2c0 + IICCON) & (1u << 4))
            return 0;
        io_delay(1);
    }
    return -1;
}

__attribute__((section(".drv.text")))
static void i2c_stop(uint32_t mode)
{
    twr(i2c0 + IICSTAT, mode);                 /* busy=0 -> STOP */
    twr(i2c0 + IICCON, IICCON_BASE);           /* clear pending */
    for (uint32_t i = 0; i < 1000u && (trd(i2c0 + IICSTAT) & (1u << 5)); i++)
        io_delay(1);
}

/* write `wn` bytes, then (optionally) repeated-start and read `rn` bytes */
__attribute__((section(".drv.text")))
static int i2c_xfer(uint8_t addr, const uint8_t *w, uint32_t wn, uint8_t *r, uint32_t rn)
{
    if (wn) {
        twr(i2c0 + IICCON, IICCON_BASE);
        twr(i2c0 + IICSTAT, 0xD0u);            /* master tx, output enable */
        twr(i2c0 + IICDS, (uint32_t)addr << 1);
        twr(i2c0 + IICSTAT, 0xF0u);            /* START */
        if (i2c_wait()) { i2c_stop(0xD0u); return -1; }
        if (trd(i2c0 + IICSTAT) & 1u) { i2c_stop(0xD0u); return -2; }   /* no ACK */
        for (uint32_t i = 0; i < wn; i++) {
            twr(i2c0 + IICDS, w[i]);
            twr(i2c0 + IICCON, IICCON_BASE);   /* clear pending -> send */
            if (i2c_wait()) { i2c_stop(0xD0u); return -3; }
            if (trd(i2c0 + IICSTAT) & 1u) { i2c_stop(0xD0u); return -4; }
        }
        if (!rn) { i2c_stop(0xD0u); return 0; }
    }
    twr(i2c0 + IICSTAT, 0x90u);                /* master rx, output enable */
    twr(i2c0 + IICDS, ((uint32_t)addr << 1) | 1u);
    twr(i2c0 + IICSTAT, 0xB0u);                /* (repeated) START */
    twr(i2c0 + IICCON, IICCON_BASE);
    if (i2c_wait()) { i2c_stop(0x90u); return -5; }
    if (trd(i2c0 + IICSTAT) & 1u) { i2c_stop(0x90u); return -6; }
    for (uint32_t i = 0; i < rn; i++) {
        uint32_t con = IICCON_BASE;
        if (i == rn - 1u)
            con &= ~(1u << 7);                 /* NACK the last byte */
        twr(i2c0 + IICCON, con);
        if (i2c_wait()) { i2c_stop(0x90u); return -7; }
        r[i] = (uint8_t)trd(i2c0 + IICDS);
    }
    i2c_stop(0x90u);
    return 0;
}

__attribute__((section(".drv.text")))
static int i2c0_init(void)
{
    if (i2c0)
        return 0;
    i2c0 = ml_io_map(I2C0_PA, 0x1000);
    gpiob = ml_io_map(GPIO_B_PA, 0x1000);
    cmu = ml_io_map(CMU_PA, 0x1000);
    sysreg = ml_io_map(SYSREG_PA, 0x1000);
    if (!i2c0 || !gpiob || !cmu || !sysreg)
        return -1;
    twr(sysreg + SYS_I2C_CFG, trd(sysreg + SYS_I2C_CFG) & ~1u);
    twr(cmu + GATE_IP_PERIC, trd(cmu + GATE_IP_PERIC) | (1u << 6));
    /* GPB3[0]=SDA, GPB3[1]=SCL: function 2, pull-up */
    twr(gpiob + GPB3CON, (trd(gpiob + GPB3CON) & ~0xFFu) | 0x22u);
    twr(gpiob + GPB3PUD, (trd(gpiob + GPB3PUD) & ~0xFu) | 0xFu);
    twr(i2c0 + IICLC, 0);
    twr(i2c0 + IICCON, IICCON_BASE);
    twr(i2c0 + IICSTAT, 0x10u);                /* output enable, idle */
    return 0;
}

/* ---- S2MPS11 PMIC on HSI2C7 (0x12CD0000, gpb2-2/3 func 3, gate USI3 = PERIC bit 13) ----
 * Touch supplies: LDO24 (VDD 3.3 V) and LDO32 (VIO 1.9 V), off by default.
 * CTRL = enable[7:6] (3 = on) | vsel[5:0], 800 mV + 50 mV steps. */
#define HSI2C7_PA      0x12CD0000u
#define HS_CTL         0x00u
#define HS_FIFO_CTL    0x04u
#define HS_TRAILIG     0x08u
#define HS_INT_EN      0x20u
#define HS_INT_STAT    0x24u
#define HS_FIFO_STAT   0x30u
#define HS_TXDATA      0x34u
#define HS_RXDATA      0x38u
#define HS_CONF        0x40u
#define HS_AUTO_CONF   0x44u
#define HS_TIMEOUT     0x48u
#define HS_TRANS_STAT  0x50u
#define HS_TIMING_FS1  0x60u
#define HS_TIMING_FS2  0x64u
#define HS_TIMING_FS3  0x68u
#define HS_TIMING_SLA  0x6Cu
#define HS_ADDR        0x70u
#define HS_INT_I2C     (1u << 9)
#define PMIC_ADDR      0x66u
#define S2MPS11_L24CTRL 0x54u
#define S2MPS11_L32CTRL 0x5Cu
static uintptr_t hs7;

__attribute__((section(".drv.text")))
static int hs_poll_fifo(int rx)
{
    uint32_t bit = rx ? (1u << 24) : (1u << 7);    /* RX empty / TX full */
    for (uint32_t i = 0; i < 10000u; i++) {
        if (!(trd(hs7 + HS_FIFO_STAT) & bit))
            return 0;
        if (trd(hs7 + HS_INT_STAT) & HS_INT_I2C) {
            if (rx && !(trd(hs7 + HS_FIFO_STAT) & bit))
                return 0;
            return -1;
        }
        io_delay(1);
    }
    return -2;
}

__attribute__((section(".drv.text")))
static int hs_wait_trx(void)
{
    for (uint32_t i = 0; i < 10000u; i++) {
        uint32_t is = trd(hs7 + HS_INT_STAT);
        twr(hs7 + HS_INT_STAT, is);
        if (!(is & HS_INT_I2C)) { io_delay(1); continue; }
        uint32_t ts = trd(hs7 + HS_TRANS_STAT);
        if (ts & (1u << 2)) return -10;            /* no ACK */
        if (ts & (1u << 3)) return -11;            /* no device */
        if (ts & (1u << 1)) return -12;            /* arbitration lost */
        if (ts & (1u << 4)) return -13;            /* auto timeout */
        return 0;
    }
    return -14;
}

__attribute__((section(".drv.text")))
static void hs_idle(void)
{
    for (uint32_t i = 0; i < 10000u && (trd(hs7 + HS_TRANS_STAT) & (1u << 17)); i++)
        io_delay(1);
    twr(hs7 + HS_CTL, 1u);                         /* FUNC_MODE_I2C, done */
}

__attribute__((section(".drv.text")))
static void hs_prepare(uint8_t chip, uint32_t len, int rx, int stop)
{
    uint32_t conf = len | (1u << 31) | (stop ? (1u << 17) : 0);
    twr(hs7 + HS_TIMEOUT, trd(hs7 + HS_TIMEOUT) & ~(1u << 31));
    twr(hs7 + HS_ADDR, (uint32_t)chip << 10);
    twr(hs7 + HS_CTL, (rx ? (1u << 6) : (1u << 7)) | (1u << 3) | 1u);
    twr(hs7 + HS_AUTO_CONF, conf | (rx ? (1u << 16) : 0));
    twr(hs7 + HS_INT_STAT, HS_INT_I2C);
}

__attribute__((section(".drv.text")))
static int hs_write(uint8_t chip, const uint8_t *b, uint32_t n, int stop)
{
    int r = 0;
    hs_prepare(chip, n, 0, stop);
    for (uint32_t i = 0; i < n; i++) {
        if ((r = hs_poll_fifo(0)))
            break;
        twr(hs7 + HS_TXDATA, b[i]);
    }
    if (!r)
        r = hs_wait_trx();
    if (stop)
        hs_idle();
    else
        twr(hs7 + HS_CTL, 1u);
    return r;
}

/* HSI2C7 is shared by the touch probe (display thread), the GPU and cpufreq (thread_call): without a lock
 * their transfers interleave, reads return another thread's byte and read-modify-writes clobber registers
 * (seen: touch LDO24/LDO32 written to 0 -> touch dead). Sleeping mutex, created race-free on first use. */
#define pm_iolock_alloc  ((void *(*)(void))0x8032969d)
#define pm_iolock_mach   ((void *(*)(void *))0x80329749)
#define pm_mtx_lock      ((void (*)(void *))0x800c2ae9)
#define pm_mtx_unlock    ((void (*)(void *))0x800c2b79)
static void *volatile pmic_mtx;
__attribute__((section(".drv.text")))
static void pmic_lock(void)
{
    if (!pmic_mtx) {
        void *l = pm_iolock_alloc();
        void *m = l ? pm_iolock_mach(l) : 0;
        if (m) (void)__sync_bool_compare_and_swap(&pmic_mtx, (void *)0, m);
    }
    if (pmic_mtx) pm_mtx_lock(pmic_mtx);
}
__attribute__((section(".drv.text")))
static void pmic_unlock(void) { if (pmic_mtx) pm_mtx_unlock(pmic_mtx); }

__attribute__((section(".drv.text")))
static int pmic_read_nolock(uint8_t reg, uint8_t *v)
{
    int r = hs_write(PMIC_ADDR, &reg, 1, 0);
    if (r) { hs_idle(); return r; }
    hs_prepare(PMIC_ADDR, 1, 1, 1);
    if (!(r = hs_poll_fifo(1)))
        *v = (uint8_t)trd(hs7 + HS_RXDATA);
    if (!r)
        r = hs_wait_trx();
    hs_idle();
    return r;
}

__attribute__((section(".drv.text")))
static int pmic_read(uint8_t reg, uint8_t *v)
{
    pmic_lock();
    int r = pmic_read_nolock(reg, v);
    pmic_unlock();
    return r;
}

__attribute__((section(".drv.text")))
static int pmic_write(uint8_t reg, uint8_t v)
{
    uint8_t b[2] = { reg, v };
    pmic_lock();
    int r = hs_write(PMIC_ADDR, b, 2, 1);
    pmic_unlock();
    return r;
}

__attribute__((section(".drv.text")))
static void pmic_ldo(const char *name, uint8_t reg, uint8_t val)
{
    uint8_t before = 0xEE, after = 0xEE;
    int r1 = pmic_read(reg, &before);
    int r2 = pmic_write(reg, val);
    int r3 = pmic_read(reg, &after);
    tputs("EXYTOUCH: "); tputs(name);
    tputs(" "); tputx(before, 2); tputs("->"); tputx(after, 2);
    tputs(" r="); tputx((uint32_t)r1, 2); tputs(","); tputx((uint32_t)r2, 2);
    tputs(","); tputx((uint32_t)r3, 2); exy_putc('\n');
}

/* Bring up HSI2C7 (keep sboot's timing if present) and switch on the touch supplies. */
__attribute__((section(".drv.text")))
static int touch_power_on(void)
{
    int r = -1;
    hs7 = ml_io_map(HSI2C7_PA, 0x1000);
    if (!hs7 || !cmu)
        return -1;
    twr(cmu + GATE_IP_PERIC, trd(cmu + GATE_IP_PERIC) | (1u << 13));
    tputs("EXYTOUCH: gpb2con="); tputx(trd(gpiob + 0xA0u), 8);
    tputs(" pud="); tputx(trd(gpiob + 0xA8u), 4); exy_putc('\n');
    /* gpb2-2 = SDA7, gpb2-3 = SCL7: function 3, pull-up */
    twr(gpiob + 0xA0u, (trd(gpiob + 0xA0u) & ~0xFF00u) | 0x3300u);
    twr(gpiob + 0xA8u, (trd(gpiob + 0xA8u) & ~0xF0u) | 0xF0u);
    tputs("EXYTOUCH: hs7 ctl="); tputx(trd(hs7 + HS_CTL), 8);
    tputs(" conf="); tputx(trd(hs7 + HS_CONF), 8);
    tputs(" fs1="); tputx(trd(hs7 + HS_TIMING_FS1), 8);
    tputs(" fs2="); tputx(trd(hs7 + HS_TIMING_FS2), 8);
    tputs(" fs3="); tputx(trd(hs7 + HS_TIMING_FS3), 8);
    tputs(" ts="); tputx(trd(hs7 + HS_TRANS_STAT), 8);
    exy_putc('\n');
    for (int attempt = 0; attempt < 2; attempt++) {
    if (attempt) {
        twr(hs7 + HS_CTL, trd(hs7 + HS_CTL) | (1u << 31));     /* SW reset */
        twr(hs7 + HS_CTL, trd(hs7 + HS_CTL) & ~(1u << 31));
    }
    if (attempt || !(trd(hs7 + HS_TIMING_FS3) | trd(hs7 + HS_TIMING_FS2))) {
        /* aclk66 66 MHz -> 100 kHz: div 1, clk_cycle 322 (u-boot formula, ftl 0) */
        uint32_t cyc = 322u, l = cyc / 2u;
        twr(hs7 + HS_TIMING_FS1, l << 24 | l << 16 | l << 8);
        twr(hs7 + HS_TIMING_FS2, (l / 2u) << 24 | l << 8 | l);
        twr(hs7 + HS_TIMING_FS3, 1u << 16 | cyc);
        twr(hs7 + HS_TIMING_SLA, l / 2u);
    }
    twr(hs7 + HS_TRAILIG, 0xFFu);
    twr(hs7 + HS_CONF, trd(hs7 + HS_CONF) | (1u << 31));     /* AUTO mode */
    twr(hs7 + HS_INT_EN, HS_INT_I2C);
    twr(hs7 + HS_FIFO_CTL, 3u);
    twr(hs7 + HS_CTL, 1u);
    uint8_t id = 0xEE;
    r = pmic_read(0x00, &id);
    tputs("EXYTOUCH: pmic id="); tputx(id, 2); tputs(" r="); tputx((uint32_t)r, 8);
    tputs(" is="); tputx(trd(hs7 + HS_INT_STAT), 8);
    tputs(" ts="); tputx(trd(hs7 + HS_TRANS_STAT), 8);
    tputs(" fs="); tputx(trd(hs7 + HS_FIFO_STAT), 8);
    tputs(" ac="); tputx(trd(hs7 + HS_AUTO_CONF), 8); exy_putc('\n');
    if (!r)
        break;
    }
    if (r)
        return r;
    pmic_ldo("ldo24", S2MPS11_L24CTRL, 0xC0u | 50u);    /* 3.3 V */
    pmic_ldo("ldo32", S2MPS11_L32CTRL, 0xC0u | 22u);    /* 1.9 V */
    for (int i = 0; i < 200; i++)                       /* RMI4 startup: 100 ms + margin */
        io_delay(1000);
    return 0;
}

/* ---- RMI4 probe + F12 finger reading + kern.exytouch sysctl ---- */
#define GPX_PA       0x13400000u
#define GPX1CON      0xC20u
#define GPX1DAT      0xC24u
#define TS_W         2560u
#define TS_H         1600u
#define NF           5u

struct exy_finger { uint8_t id, down; uint16_t x, y, pad; };
struct exy_touch_state { uint32_t seq, chip, buttons, count; struct exy_finger f[NF]; };
static struct exy_touch_state ts_state;
/* Fake touch input for testing without a finger: a debugger writes f[]/count, then seq (non-zero). */
volatile struct exy_touch_state exy_touch_fake __attribute__((aligned(64)));
volatile uint32_t exy_touch_activity;
volatile uint32_t exy_touch_mode;       /* bit 0: exytouchd uses IOHIDEventSystemClient dispatch (cpu1mon poke) */   /* bumps on any touch/key change (cpufreq governor) */
static uintptr_t gpx;
static uint8_t f01_data, f01_ctrl, f12_q, f12_c, f12_d;
static uint32_t f12_d1_off = 0, f12_d1_size = 8u * NF, max_x = TS_W - 1u, max_y = TS_H - 1u;
static uint32_t ts_ready, ts_polls, ts_reads, ts_logged, ts_errs;

__attribute__((section(".drv.text")))
static int rmi_read(uint8_t reg, uint8_t *b, uint32_t n) { return i2c_xfer(TS_ADDR, &reg, 1, b, n); }
__attribute__((section(".drv.text")))
static int rmi_write1(uint8_t reg, uint8_t v) { uint8_t w[2] = { reg, v }; return i2c_xfer(TS_ADDR, w, 2, 0, 0); }

/* RMI4 register descriptor at qaddr (size-of-presence, presence, structure):
 * returns offset + size of register `want`, or -1 if absent. */
__attribute__((section(".drv.text")))
static int rmi_desc_find(uint8_t qaddr, uint32_t want, uint32_t *off, uint32_t *size)
{
    uint8_t psz = 0, pb[16], sb[96];
    if (rmi_read(qaddr, &psz, 1) || !psz || psz > sizeof(pb)) return -2;
    if (rmi_read(qaddr + 1u, pb, psz)) return -3;
    uint32_t po = 1, ssz = pb[0];
    if (!pb[0]) { po = 3; ssz = pb[1] | (uint32_t)pb[2] << 8; }
    if (!ssz || ssz > sizeof(sb) || rmi_read(qaddr + 2u, sb, ssz)) return -4;
    uint32_t so = 0, acc = 0;
    for (uint32_t r = 0; r < (psz - po) * 8u && so < ssz; r++) {
        if (!(pb[po + r / 8u] & (1u << (r % 8u)))) continue;
        uint32_t sz = sb[so];
        if (!sz) {
            sz = sb[so + 1u] | (uint32_t)sb[so + 2u] << 8; so += 3u;
            if (!sz) { sz = sb[so] | (uint32_t)sb[so + 1u] << 8 | (uint32_t)sb[so + 2u] << 16 | (uint32_t)sb[so + 3u] << 24; so += 4u; }
        } else
            so++;
        while (so < ssz && (sb[so++] & 0x80u)) ;
        if (r == want) { *off = acc; *size = sz; return 0; }
        acc += sz;
    }
    return -1;
}

__attribute__((section(".drv.text")))
static void tlog3(const char *s, uint32_t a, uint32_t b, uint32_t c)
{
    tputs("EXYTOUCH: "); tputs(s); tputx(a, 8); exy_putc(' '); tputx(b, 8); exy_putc(' '); tputx(c, 8); exy_putc('\n');
}

__attribute__((section(".drv.text")))
static void f12_setup(void)
{
    uint8_t q0 = 0, b[4];
    uint32_t off = 0, sz = 0;
    int r = rmi_read(f12_q, &q0, 1);
    tlog3("f12 q0 ", (uint32_t)r, q0, f12_q);
    r = rmi_desc_find(f12_q + 1u, 8u, &off, &sz);              /* ctrl8: sensor max x/y */
    if (!r && !rmi_read(f12_c + off, b, 4)) {
        uint32_t mx = b[0] | (uint32_t)b[1] << 8, my = b[2] | (uint32_t)b[3] << 8;
        if (mx > 100u && my > 100u) { max_x = mx; max_y = my; }
    }
    tlog3("f12 ctrl8 ", (uint32_t)r, off, max_x << 16 | max_y);
    r = rmi_desc_find(f12_q + 7u, 1u, &off, &sz);              /* data1: finger objects */
    if (!r) { f12_d1_off = off; if (sz && sz < f12_d1_size) f12_d1_size = sz; }
    tlog3("f12 data1 ", (uint32_t)r, off, sz);
    /* F01 ctrl0: nosleep (bit 2) + configured (bit 7), normal mode */
    uint8_t c0 = 0;
    r = rmi_read(f01_ctrl, &c0, 1);
    int w = rmi_write1(f01_ctrl, (uint8_t)((c0 & ~3u) | 0x84u));
    uint8_t c1[2] = {0};
    rmi_read(f01_ctrl + 1u, c1, 2);                            /* interrupt enable */
    tlog3("f01 ctrl0/w/ien ", (uint32_t)r << 16 | c0, (uint32_t)w, c1[0] | (uint32_t)c1[1] << 8);
    /* ATTN GPX1(6) as input */
    gpx = ml_io_map(GPX_PA, 0x1000);
    if (gpx) twr(gpx + GPX1CON, trd(gpx + GPX1CON) & ~(0xFu << 24));
    /* try the fast clock; keep it only if a read still works */
    iiccon_base = IICCON_FAST;
    uint8_t st = 0;
    r = rmi_read(f01_data, &st, 1);
    if (r) iiccon_base = IICCON_SLOW;
    tlog3("fast/status/attn ", (uint32_t)r, st, gpx ? (trd(gpx + GPX1DAT) >> 6) & 1u : 0xEEu);
    ts_state.chip = 0x3710u;
    ts_ready = 1;
}

__attribute__((section(".drv.text")))
static void ts_poll(void)
{
    ts_polls++;
    if (!ts_ready) return;
    int attn = gpx ? !((trd(gpx + GPX1DAT) >> 6) & 1u) : 1;
    if (!attn && (ts_polls & 15u)) return;                     /* fallback read every 16th poll */
    uint8_t irq[2], d[8u * NF];
    if (rmi_read(f01_data + 1u, irq, 1)) { ts_errs++; return; }
    if (rmi_read(f12_d + f12_d1_off, d, f12_d1_size)) { ts_errs++; return; }
    ts_reads++;
    struct exy_touch_state n = ts_state;
    uint32_t cnt = 0;
    for (uint32_t i = 0; i < NF; i++) {
        const uint8_t *o = d + i * 8u;
        struct exy_finger *f = &n.f[i];
        if (i * 8u + 8u > f12_d1_size || !o[0] || o[0] == 0xFFu) { f->down = 0; continue; }
        uint32_t x = o[1] | (uint32_t)o[2] << 8, y = o[3] | (uint32_t)o[4] << 8;
        if (x > max_x) x = max_x;
        if (y > max_y) y = max_y;
        f->id = (uint8_t)(i + 1u);
        f->down = 1;
        f->x = (uint16_t)((max_x - x) * (TS_W - 1u) / max_x);   /* touchscreen-inverted-x */
        f->y = (uint16_t)((max_y - y) * (TS_H - 1u) / max_y);   /* touchscreen-inverted-y */
        cnt++;
        if (ts_logged < 40u && (!ts_state.f[i].down || i == 0)) {
            ts_logged++;
            tlog3("t ", i << 8 | o[0], x << 16 | y, (uint32_t)f->x << 16 | f->y);
        }
    }
    int changed = cnt != ts_state.count;
    for (uint32_t i = 0; i < NF && !changed; i++)
        changed = n.f[i].down != ts_state.f[i].down ||
                  (n.f[i].down && (n.f[i].x != ts_state.f[i].x || n.f[i].y != ts_state.f[i].y));
    if (changed) {
        n.count = cnt;
        n.seq++;
        exy_touch_activity++;
        ts_state = n;
    }
}

/* kern.exytouch (opaque struct exy_touch_state), polled by /usr/libexec/exytouchd */
struct sysctl_oid {
    void *parent; void *link; int number; uint32_t kind; void *arg1; int arg2;
    const char *name; int (*handler)(struct sysctl_oid *, void *, int, void *);
    const char *fmt; const char *descr; int version; int refcnt;
};
#define sysctl_register_oid  ((void (*)(struct sysctl_oid *))0x802b3fa5)
#define sysctl_handle_opaque ((int (*)(struct sysctl_oid *, void *, int, void *))0x802b460d)
#define sysctl__kern_children ((void *)0x80412174)

__attribute__((section(".drv.text")))
static int exytouch_sysctl(struct sysctl_oid *oidp, void *a1, int a2, void *req)
{
    (void)a1; (void)a2;
    static uint32_t first;
    if (!first) { first = 1; tlog3("first kern.exytouch read ", ts_ready, max_x, max_y); }
    /* several readers (keybagX + the ptpd daemon instance): one I2C0 poll at a time, others get the last state */
    static volatile uint32_t ts_busy;
    if (__sync_bool_compare_and_swap(&ts_busy, 0u, 1u)) {
        ts_poll();
        __sync_lock_release(&ts_busy);
    }
    struct exy_touch_state s = ts_state;
    if (exy_touch_fake.seq) {          /* injected by cpu1mon (mon.py touch): overrides the panel */
        static uint32_t last_fake;
        s = *(const struct exy_touch_state *)&exy_touch_fake;
        if (s.seq != last_fake) { last_fake = s.seq; exy_touch_activity++; }
    }
    /* keys, active low: Home GPX0(5), Power GPX2(2), Vol+ GPX0(2), Vol- GPX0(3) -> bits 0..3 (exytouchd order).
     * A change bumps seq (high bits) so exytouchd dispatches it even without touch activity. */
    static uint32_t last_keys, key_seq;
    uint32_t keys = 0;
    if (gpx) {
        uint32_t x0 = trd(gpx + 0xC04u), x2 = trd(gpx + 0xC44u);
        keys = (!((x0 >> 5) & 1u) ? 1u : 0u) | (!((x2 >> 2) & 1u) ? 2u : 0u) |
               (!((x0 >> 2) & 1u) ? 4u : 0u) | (!((x0 >> 3) & 1u) ? 8u : 0u);
    }
    keys |= exy_touch_fake.buttons & 0xFu;      /* cpu1mon: mon.py key */
    {   /* book cover (hall switch, sensors.c): closing = Power press (sleep), opening = Home press (wake).
         * ~12 polls (~200 ms at exytouchd's 60 Hz) of key down per edge. */
        extern struct { uint32_t magic, seq, present; int16_t a[9]; uint16_t rgbw[4]; uint32_t cover_closed; } exy_sensors;
        static uint32_t cover_last = 2u, pulse, pulse_key;
        uint32_t c = exy_sensors.cover_closed;
        if (exy_sensors.magic == 0x534E5253u && c != cover_last) {
            if (cover_last != 2u) { pulse = 12u; pulse_key = c ? 2u /* Power */ : 1u /* Home */; }
            cover_last = c;
        }
        if (pulse) { pulse--; keys |= pulse_key; }
    }
    if (keys != last_keys) { last_keys = keys; key_seq++; exy_touch_activity++; }
    s.buttons = keys;
    s.chip = (s.chip & 0xFFFFu) | ((exy_touch_mode & 0xFFu) << 16);
    s.seq += key_seq << 24;
    return sysctl_handle_opaque(oidp, &s, sizeof(s), req);
}

static struct sysctl_oid exytouch_oid = {
    sysctl__kern_children, 0, -1 /* OID_AUTO */,
    5u /* CTLTYPE_OPAQUE */ | 0x80000000u /* RD */ | 0x10000000u /* ANYBODY */ | 0x00800000u /* LOCKED */,
    0, 0, "exytouch", exytouch_sysctl, "S,exy_touch_state", "chagallte touch", 1, 0
};

/* kern.exytouchmode (rw, anybody): exytouchd's daemon instance (in place of ptpd, has a bootstrap port) sets
 * bit 0 once its IOHIDEventSystemClient is connected; the keybagX boot-task instance (no bootstrap port, raw HID
 * reports) sees it in exy_touch_state.chip bit 16 and goes quiet. */
__attribute__((section(".drv.text")))
static int exytouchmode_sysctl(struct sysctl_oid *oidp, void *a1, int a2, void *req)
{
    (void)a1; (void)a2;
    uint32_t v = exy_touch_mode;
    int r = sysctl_handle_opaque(oidp, &v, sizeof(v), req);
    exy_touch_mode = v;
    return r;
}
static struct sysctl_oid exytouchmode_oid = {
    sysctl__kern_children, 0, -1 /* OID_AUTO */,
    5u /* CTLTYPE_OPAQUE */ | 0xC0000000u /* RW */ | 0x10000000u /* ANYBODY */ | 0x00800000u /* LOCKED */,
    0, 0, "exytouchmode", exytouchmode_sysctl, "I", "exytouchd owner", 1, 0
};

/* kern.exylog: userspace writes a 128-byte NUL-padded string -> kernel RAM log */
static char exylog_buf[128];
__attribute__((section(".drv.text")))
static int exylog_sysctl(struct sysctl_oid *oidp, void *a1, int a2, void *req)
{
    (void)a1; (void)a2;
    for (uint32_t i = 0; i < sizeof(exylog_buf); i++) exylog_buf[i] = 0;
    int r = sysctl_handle_opaque(oidp, exylog_buf, sizeof(exylog_buf), req);
    if (exylog_buf[0]) {
        tputs("U: ");
        for (uint32_t i = 0; i < sizeof(exylog_buf) - 1u && exylog_buf[i]; i++)
            if (exylog_buf[i] != '\n') exy_putc(exylog_buf[i]);
        exy_putc('\n');
    }
    return r;
}
static struct sysctl_oid exylog_oid = {
    sysctl__kern_children, 0, -1,
    5u | 0xC0000000u /* RW */ | 0x10000000u | 0x00800000u,
    0, 0, "exylog", exylog_sysctl, "S", "userspace -> kernel log", 1, 0
};

/* Probe: page 0 PDT entries from 0xE9 down, 6 bytes each:
 * {query, cmd, ctrl, data, int_src|version, function} */
__attribute__((section(".drv.text")))
void exy_touch_probe(void)
{
    static int done;
    if (done) return;
    done = 1;
    tputs("EXYTOUCH: i2c0 init ");
    int r = i2c0_init();
    tputx((uint32_t)r, 2);
    tputs(" gate=");
    tputx(cmu ? trd(cmu + GATE_IP_PERIC) : 0, 8);
    tputs(" gpb3con=");
    tputx(gpiob ? trd(gpiob + GPB3CON) : 0, 8);
    exy_putc('\n');
    if (r) return;
    r = touch_power_on();
    tputs("EXYTOUCH: power "); tputx((uint32_t)r, 8); exy_putc('\n');
    uint8_t sel[2] = { 0xFFu, 0x00u };          /* page select = 0 */
    r = i2c_xfer(TS_ADDR, sel, 2, 0, 0);
    exy_touch_log[0] = (uint32_t)r;
    int have01 = 0, have12 = 0;
    for (uint32_t a = 0xE9u; a >= 0x0Au; a -= 6u) {
        uint8_t reg = (uint8_t)a, e[6] = {0};
        r = i2c_xfer(TS_ADDR, &reg, 1, e, 6);
        tputs("EXYTOUCH: pdt ");
        tputx(a, 2);
        tputs(" r=");
        tputx((uint32_t)r, 8);
        tputs(" =");
        for (int i = 0; i < 6; i++) { exy_putc(' '); tputx(e[i], 2); }
        exy_putc('\n');
        if (r || !e[5] || e[5] == 0xFFu)
            break;
        if (e[5] == 0x01u) { f01_ctrl = e[2]; f01_data = e[3]; have01 = 1; }
        if (e[5] == 0x12u) { f12_q = e[0]; f12_c = e[2]; f12_d = e[3]; have12 = 1; }
    }
    if (have01 && have12)
        f12_setup();
    sysctl_register_oid(&exytouch_oid);
    sysctl_register_oid(&exylog_oid);
    sysctl_register_oid(&exytouchmode_oid);
    tlog3("sysctl kern.exytouch oid ", (uint32_t)exytouch_oid.number, ts_ready, (uint32_t)(uintptr_t)&exytouch_oid);
    exy_clean_line(exy_touch_log);
}

/* S2MPS11 RTC (7-bit 0x06, same HSI2C7): binary time, 24 h mode as Samsung's kernel sets it, UTC.
 * Read sequence of rtc-sec.c: UPDATE (0x02) |= RUDR, &= ~WUDR, wait 1 ms, read SEC..YEAR (0x04..0x0A).
 * May run before the touch probe (clock init): maps HSI2C7 itself and keeps sboot's controller setup. */
#define RTC_ADDR 0x06u
__attribute__((section(".drv.text")))
static int rtc_rd_nolock(uint8_t reg, uint8_t *v, uint32_t n)
{
    int r = hs_write(RTC_ADDR, &reg, 1, 0);
    if (r) { hs_idle(); return r; }
    hs_prepare(RTC_ADDR, n, 1, 1);
    for (uint32_t i = 0; i < n && !r; i++)
        if (!(r = hs_poll_fifo(1)))
            v[i] = (uint8_t)trd(hs7 + HS_RXDATA);
    if (!r)
        r = hs_wait_trx();
    hs_idle();
    return r;
}

uint8_t exy_rtc_raw[9];
__attribute__((section(".drv.text")))
int exy_rtc_hw_read(uint32_t *y, uint32_t *mo, uint32_t *d, uint32_t *h, uint32_t *mi, uint32_t *s)
{
    if (!hs7) {
        /* early (clock init, before the touch probe): same bring-up as touch_power_on, no supplies */
        uintptr_t c = ml_io_map(CMU_PA, 0x1000), g = ml_io_map(GPIO_B_PA, 0x1000), h = ml_io_map(HSI2C7_PA, 0x1000);
        if (!c || !g || !h)
            return -1;
        twr(c + GATE_IP_PERIC, trd(c + GATE_IP_PERIC) | (1u << 13));
        twr(g + 0xA0u, (trd(g + 0xA0u) & ~0xFF00u) | 0x3300u);
        twr(g + 0xA8u, (trd(g + 0xA8u) & ~0xF0u) | 0xF0u);
        if (!(trd(h + HS_TIMING_FS3) | trd(h + HS_TIMING_FS2))) {
            uint32_t cyc = 322u, l = cyc / 2u;
            twr(h + HS_TIMING_FS1, l << 24 | l << 16 | l << 8);
            twr(h + HS_TIMING_FS2, (l / 2u) << 24 | l << 8 | l);
            twr(h + HS_TIMING_FS3, 1u << 16 | cyc);
            twr(h + HS_TIMING_SLA, l / 2u);
        }
        twr(h + HS_TRAILIG, 0xFFu);
        twr(h + HS_CONF, trd(h + HS_CONF) | (1u << 31));
        twr(h + HS_INT_EN, HS_INT_I2C);
        twr(h + HS_FIFO_CTL, 3u);
        twr(h + HS_CTL, 1u);
        hs7 = h;
    }
    if (pmic_mtx) pm_mtx_lock(pmic_mtx);
    uint8_t ctrl = 0, upd = 0, t[7];
    int r = rtc_rd_nolock(0x00, &ctrl, 1);
    if (!r) r = rtc_rd_nolock(0x02, &upd, 1);
    if (!r) {
        uint8_t w[2] = { 0x02, (uint8_t)((upd | 0x01u) & ~0x10u) };
        r = hs_write(RTC_ADDR, w, 2, 1);
    }
    if (!r) {
        io_delay(1000);
        r = rtc_rd_nolock(0x04, t, 7);
    }
    if (pmic_mtx) pm_mtx_unlock(pmic_mtx);
    if (r)
        return r;
    exy_rtc_raw[0] = ctrl; exy_rtc_raw[1] = upd;
    for (int i = 0; i < 7; i++) exy_rtc_raw[2 + i] = t[i];
    *s = t[0] & 0x7Fu;
    *mi = t[1] & 0x7Fu;
    *h = (ctrl & 0x02u) ? (t[2] & 0x1Fu) : ((t[2] & 0x0Fu) + ((t[2] & 0x40u) ? 12u : 0u));
    *d = t[4] & 0x1Fu;
    *mo = t[5] & 0x0Fu;
    *y = 2000u + (t[6] & 0x7Fu);
    if (*s > 59u || *mi > 59u || *h > 23u || !*d || *d > 31u || !*mo || *mo > 12u || *y < 2015u)
        return -20;
    return 0;
}

__attribute__((section(".drv.text")))
int exy_rtc_hw_write(uint32_t y, uint32_t mo, uint32_t d, uint32_t h, uint32_t mi, uint32_t s, uint32_t wday)
{
    if (!hs7 || y < 2000u || y > 2099u)
        return -1;
    uint8_t w[8] = { 0x04, (uint8_t)s, (uint8_t)mi, (uint8_t)(h | (h >= 12u ? 0x40u : 0u)), (uint8_t)(1u << (wday & 7u)),
                     (uint8_t)d, (uint8_t)mo, (uint8_t)(y - 2000u) };
    if (pmic_mtx) pm_mtx_lock(pmic_mtx);
    uint8_t ctrl = 0, upd = 0;
    int r = rtc_rd_nolock(0x00, &ctrl, 1);
    if (!r && !(ctrl & 0x02u)) {                 /* 24 h, binary (rtc-sec.c init) */
        uint8_t c[2] = { 0x00, (uint8_t)((ctrl | 0x02u) & ~0x01u) };
        r = hs_write(RTC_ADDR, c, 2, 1);
    }
    if (!r) r = hs_write(RTC_ADDR, w, 8, 1);
    if (!r) r = rtc_rd_nolock(0x02, &upd, 1);
    if (!r) {
        uint8_t u[2] = { 0x02, (uint8_t)((upd | 0x10u) & ~0x01u) };   /* WUDR: latch the new time */
        r = hs_write(RTC_ADDR, u, 2, 1);
    }
    if (pmic_mtx) pm_mtx_unlock(pmic_mtx);
    io_delay(1000);
    return r;
}

/* PMIC access for other drivers (gpu.c); HSI2C7 comes up in exy_touch_probe(). */
__attribute__((section(".drv.text")))
int exy_pmic_rd(uint8_t reg, uint8_t *v) { return hs7 ? pmic_read(reg, v) : -1; }
__attribute__((section(".drv.text")))
int exy_pmic_wr(uint8_t reg, uint8_t v) { return hs7 ? pmic_write(reg, v) : -1; }
