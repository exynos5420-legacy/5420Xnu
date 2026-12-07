/*
 * Galaxy Tab S 10.5 (chagallte) peripheral drivers stub.
 *
 * Hardware inventory (from board-chagall-*.c):
 *   PMIC:    S2MPS11 on HSI2C (IRQ via EINT24)
 *   Audio:   WM5102 on SPI2 (Wolfson Florida codec)
 *   Touch:   Synaptics DSX on I2C (addr 0x20, ATTN GPX1(6))
 *   Display: FIMD1 + MIPI-DSI, 2560x1600
 *   WiFi:    BCM4354 SDIO (different from S3's BCM4334)
 *   Keys:    VOL_UP GPX0(2), VOL_DOWN GPX0(3), POWER GPX2(2), HOME GPX0(5)
 *
 * FIXME: All kernel symbol addresses are iPhone4,1 iOS 9.3.5 placeholders.
 */
#include <stdint.h>

typedef uintptr_t (*ml_io_map_t)(uintptr_t pa, uint32_t size);
#define ml_io_map ((ml_io_map_t)0x800c0bf5) /* FIXME: iPad kernelcache */

extern uintptr_t mct, mshc;

/* A15: no PL310. Cache ops are just L1 mcr + DSB (integrated L2 is transparent). */
#define CACHE_LINE 64u
void exy_clean_line(const void *p)
{
    uintptr_t va = (uintptr_t)p & ~(CACHE_LINE - 1u);
    __asm__ volatile("mcr p15, 0, %0, c7, c10, 1\ndsb" :: "r"(va) : "memory");
}

__attribute__((unused))
static void dma_clean_range(const void *p, uint32_t len)
{
    uintptr_t a = (uintptr_t)p & ~(CACHE_LINE - 1u);
    uintptr_t end = (uintptr_t)p + len;
    for (uintptr_t x = a; x < end; x += CACHE_LINE)
        __asm__ volatile("mcr p15, 0, %0, c7, c10, 1" :: "r"(x) : "memory");
    __asm__ volatile("dsb" ::: "memory");
}

__attribute__((unused))
static void dma_clean_inv_range(const void *p, uint32_t len)
{
    uintptr_t a = (uintptr_t)p & ~(CACHE_LINE - 1u);
    uintptr_t end = (uintptr_t)p + len;
    for (uintptr_t x = a; x < end; x += CACHE_LINE)
        __asm__ volatile("mcr p15, 0, %0, c7, c14, 1" :: "r"(x) : "memory");
    __asm__ volatile("dsb" ::: "memory");
}

__attribute__((unused))
static void dma_inv_range(const void *p, uint32_t len)
{
    uintptr_t a = (uintptr_t)p & ~(CACHE_LINE - 1u);
    uintptr_t end = (uintptr_t)p + len;
    for (uintptr_t x = a; x < end; x += CACHE_LINE)
        __asm__ volatile("mcr p15, 0, %0, c7, c6, 1" :: "r"(x) : "memory");
    __asm__ volatile("dsb" ::: "memory");
}

void exy_dma_inv_l2_sync(void)
{
    __asm__ volatile("dsb" ::: "memory");
}

/* ---- Exynos 5420 GPIO ---- */
#define GPIO_PART1_PA   0x13400000  /* GPA0..GPB4, GPC0..GPC4 */
#define GPIO_PART2_PA   0x13410000  /* GPD0..GPD1, GPY0..GPY7, GPX0..GPX3 */
#define GPIO_PART3_PA   0x14000000  /* GPE0..GPE1, GPF0..GPF1, GPG0..GPG2, GPJ4 */
#define GPIO_PART4_PA   0x14010000  /* GPA2, GPH0 */
static uintptr_t gpio1_va, gpio2_va, gpio3_va;

/* ---- HSI2C on Exynos 5420 ---- */
#define HSI2C4_PA       0x12CA0000  /* PMIC (S2MPS11) */
#define HSI2C5_PA       0x12CB0000
#define HSI2C_CTL       0x00
#define HSI2C_FIFO_CTL  0x04
#define HSI2C_TRAILIG   0x08
#define HSI2C_CLK_CTL   0x0c
#define HSI2C_CLK_SLOT  0x10
#define HSI2C_INT_EN    0x20
#define HSI2C_INT_STAT  0x24
#define HSI2C_ERR_STAT  0x2c
#define HSI2C_FIFO_STAT 0x30
#define HSI2C_TX_DATA   0x34
#define HSI2C_RX_DATA   0x38
#define HSI2C_CONF      0x40
#define HSI2C_AUTO_CONF 0x44
#define HSI2C_TIMEOUT   0x48
#define HSI2C_ADDR      0x4c
static uintptr_t hsi2c4_va;

/* ---- RTC (S2MPS11 built-in RTC, I2C address 0x0C) ---- */
#define S2MPS11_I2C_ADDR     0xCC  /* 7-bit 0x66 */
#define S2MPS11_RTC_I2C_ADDR 0x0C  /* 7-bit 0x06 */
#define S2MPS11_RTC_SEC  0x18
#define S2MPS11_RTC_MIN  0x19
#define S2MPS11_RTC_HOUR 0x1a
#define S2MPS11_RTC_WDAY 0x1b
#define S2MPS11_RTC_DATE 0x1c
#define S2MPS11_RTC_MON  0x1d
#define S2MPS11_RTC_YEAR 0x1e
#define S2MPS11_RTC_UDR  0x17
#define S2MPS11_RTC_CTRL 0x16

static uint32_t epoch_offset;

static uint32_t bcd2bin(uint8_t v) { return (v >> 4) * 10 + (v & 0xf); }
__attribute__((unused))
static uint8_t bin2bcd(uint32_t v) { return (uint8_t)(((v / 10) << 4) | (v % 10)); }

/* Stub: HSI2C reads from S2MPS11 RTC — needs real HSI2C implementation */
__attribute__((unused))
static int hsi2c_read_reg(uintptr_t base, uint8_t slave, uint8_t reg, uint8_t *out)
{
    (void)base; (void)slave; (void)reg; (void)out;
    /* TODO: implement HSI2C byte transfer for S2MPS11 */
    return -1;
}

__attribute__((unused))
static int hsi2c_write_reg(uintptr_t base, uint8_t slave, uint8_t reg, uint8_t val)
{
    (void)base; (void)slave; (void)reg; (void)val;
    return -1;
}

__attribute__((unused))
static uint32_t rtc_to_epoch(uint8_t y, uint8_t mo, uint8_t d, uint8_t h, uint8_t mi, uint8_t s)
{
    uint32_t year = 2000u + bcd2bin(y);
    uint32_t mon = bcd2bin(mo);
    uint32_t day = bcd2bin(d);
    uint32_t hour = bcd2bin(h & 0x3f);
    uint32_t min = bcd2bin(mi);
    uint32_t sec = bcd2bin(s);
    if (mon <= 2) { mon += 12; year--; }
    uint32_t days = 365u * year + year / 4u - year / 100u + year / 400u
                  + (153u * (mon - 3u) + 2u) / 5u + day - 719469u;
    return days * 86400u + hour * 3600u + min * 60u + sec;
}

extern int exy_rtc_hw_read(uint32_t *y, uint32_t *mo, uint32_t *d, uint32_t *h, uint32_t *mi, uint32_t *s);
static uint32_t days_from_civil(uint32_t year, uint32_t mon, uint32_t day)
{
    if (mon <= 2) { mon += 12; year--; }
    return 365u * year + year / 4u - year / 100u + year / 400u + (153u * (mon - 3u) + 2u) / 5u + day - 719469u;
}

uint32_t exy_rtc_epoch_raw;    /* last good RTC read, for cpu1mon */
int32_t exy_rtc_dbg[4];        /* calls, last result, failures, ok */
uint32_t exy_rtc_read_epoch(void)
{
    uint32_t y, mo, d, h, mi, s;
    int r = exy_rtc_hw_read(&y, &mo, &d, &h, &mi, &s);
    exy_rtc_dbg[0]++; exy_rtc_dbg[1] = r;
    if (r) exy_rtc_dbg[2]++; else exy_rtc_dbg[3]++;
    if (r != 0)
        return exy_rtc_epoch_raw ? exy_rtc_epoch_raw + epoch_offset : epoch_offset;
    exy_rtc_epoch_raw = days_from_civil(y, mo, d) * 86400u + h * 3600u + mi * 60u + s;
    return exy_rtc_epoch_raw + epoch_offset;
}

/* cpu1mon `mon.py settime` pokes host UTC here; the battery tick writes it to the RTC (persists) */
extern int exy_rtc_hw_write(uint32_t y, uint32_t mo, uint32_t d, uint32_t h, uint32_t mi, uint32_t s, uint32_t wday);
volatile uint32_t exy_rtc_set_req;
void exy_rtc_service(void)
{
    uint32_t t = exy_rtc_set_req;
    if (!t) return;
    exy_rtc_set_req = 0;
    uint32_t days = t / 86400u, rem = t % 86400u;
    uint32_t wday = (days + 4u) % 7u;           /* 1970-01-01 was a Thursday */
    /* civil_from_days (Howard Hinnant) */
    uint32_t z = days + 719468u, era = z / 146097u, doe = z - era * 146097u;
    uint32_t yoe = (doe - doe / 1460u + doe / 36524u - doe / 146096u) / 365u;
    uint32_t y = yoe + era * 400u, doy = doe - (365u * yoe + yoe / 4u - yoe / 100u);
    uint32_t mp = (5u * doy + 2u) / 153u, d = doy - (153u * mp + 2u) / 5u + 1u;
    uint32_t m = mp < 10u ? mp + 3u : mp - 9u;
    if (m <= 2u) y++;
    int r = exy_rtc_hw_write(y, m, d, rem / 3600u, (rem / 60u) % 60u, rem % 60u, wday);
    exy_rtc_dbg[1] = r ? r : 0x5e7;            /* 0x5e7 = set ok */
}

void exy_rtc_write_epoch(uint32_t sec)
{
    epoch_offset = sec - exy_rtc_read_epoch() + epoch_offset;
}

/* ---- Synaptics DSX touchscreen ---- */
#define SYNAPTICS_I2C_ADDR  0x20
#define SYNAPTICS_ATTN_GPIO 0  /* GPX1(6) offset within GPIO part2 — TODO */
struct exy_touch_state {
    int16_t x, y;
    uint8_t pressed;
    uint8_t pad[3];
};

void exy_pmic_and_touch_init(void)
{
    gpio1_va = ml_io_map(GPIO_PART1_PA, 0x1000);
    gpio2_va = ml_io_map(GPIO_PART2_PA, 0x1000);
    gpio3_va = ml_io_map(GPIO_PART3_PA, 0x1000);
    hsi2c4_va = ml_io_map(HSI2C4_PA, 0x1000);
    /* TODO: S2MPS11 PMIC init, Synaptics touch init */
}

void exy_touch_poll(struct exy_touch_state *out)
{
    if (out) {
        out->x = out->y = 0;
        out->pressed = 0;
    }
    /* TODO: poll Synaptics DSX over I2C */
}

/* ---- GPIO keys ---- */
#define GPX0_DAT_OFF  0xC24  /* GPIO part2: GPX0 data register */
#define GPX2_DAT_OFF  0xC64  /* GPIO part2: GPX2 data register */

__attribute__((unused))
static uint32_t gpio_read_keys(void)
{
    if (!gpio2_va) return 0;
    uint32_t gpx0 = *(volatile uint32_t *)(gpio2_va + GPX0_DAT_OFF);
    uint32_t gpx2 = *(volatile uint32_t *)(gpio2_va + GPX2_DAT_OFF);
    uint32_t keys = 0;
    if (!(gpx0 & (1u << 2))) keys |= 1; /* VOL_UP */
    if (!(gpx0 & (1u << 3))) keys |= 2; /* VOL_DOWN */
    if (!(gpx2 & (1u << 2))) keys |= 4; /* POWER */
    if (!(gpx0 & (1u << 5))) keys |= 8; /* HOME */
    return keys;
}

/* ---- Peripheral driver poll (called from GPU demo loop) ---- */
void exy_drivers_init(void *parent_service)
{
    (void)parent_service;
    exy_pmic_and_touch_init();
}

uint32_t exy_drv_poll_sz(void *out, uint32_t max_sz)
{
    (void)out; (void)max_sz;
    return 0; /* TODO: return touch events, key events */
}

int exy_drv_set_brightness(uint8_t level)
{
    (void)level;
    return -1; /* TODO: S2MPS11 backlight control */
}

int exy_drv_set_led(uint8_t r, uint8_t g, uint8_t b)
{
    (void)r; (void)g; (void)b;
    return -1; /* Tab S has no notification LED */
}

int exy_drv_vibrate(uint32_t ms)
{
    (void)ms;
    return -1; /* TODO: if Tab S has haptic motor */
}

void exy_drv_power_sync(void) { }

int exy_drv_set_volume(uint8_t vol)
{
    (void)vol;
    return -1; /* TODO: WM5102 volume control */
}

int exy_drv_audio_tone(uint16_t hz, uint16_t ms)
{
    (void)hz; (void)ms;
    return -1; /* TODO: I2S + WM5102 tone generation */
}

int exy_drv_set_torch(uint8_t level)
{
    (void)level;
    return -1; /* Tab S has no torch */
}

void exy_cpu_prep_reboot(void)
{
    /* TODO: put PMIC/codec into safe state before WDT reset */
}

void exy_log_flush(void);

/* ---- MAX77888 MUIC: route micro-USB D+/D- to AP UART2 (iOS has no USB gadget) ----
 * The new lk2nd (platform/exynos5420/muic.c) switches it back to AP USB in udc_init, so
 * fastboot keeps working after a WDT reset. Download mode (sboot) does NOT reset it: after an
 * iOS run, go through lk2nd before using heimdall. */
extern void exy_mali_udelay(uint32_t us);
extern void exy_mali_printf(const char *fmt, ...);
static uintptr_t muic_gpb_va;
#define MUIC_MMIO_RD(a)     (*(volatile uint32_t *)(a))
#define MUIC_MMIO_WR(a, v)  (*(volatile uint32_t *)(a) = (v))
#define MUIC_UDELAY(us)     exy_mali_udelay(us)
#define MUIC_GPB_BASE       muic_gpb_va
#include "muic_max77888.h"

uint32_t exy_mon_on = 0;   /* mkxnu --mon: cpu1mon owns USB on core 1, keep the MUIC on USB */

void exy_muic_uart(void)
{
    if (exy_mon_on) {
        exy_mali_printf("MUIC: left on USB (cpu1mon)\n");
        return;
    }
    if (!muic_gpb_va)
        muic_gpb_va = ml_io_map(GPIO_PART4_PA, 0x1000);   /* GPB3 lives at 0x14010000 + 0xC0 */
    if (!muic_gpb_va)
        return;
    uint32_t con = MUIC_MMIO_RD(MUIC_CON), dat = MUIC_MMIO_RD(MUIC_DAT), pud = MUIC_MMIO_RD(MUIC_PUD);
    muic_bus_init();
    uint32_t idle = MUIC_MMIO_RD(MUIC_DAT);
    uint8_t id = 0xEE;
    int rid = muic_read(0x00, &id);
    {   /* same bus, charger/PMIC side of the MAX77888 (7-bit 0x66): is the bus alive at all? */
        int rc = -1; uint8_t cv = 0xEE;
        if (muic_start() && muic_wbyte(0x66u << 1) == 0 && muic_wbyte(0x00) == 0 &&
            muic_start() && muic_wbyte((0x66u << 1) | 1u) == 0 && muic_rbyte(&cv) == 0)
            rc = 0;
        muic_stop();
        exy_mali_printf("MUIC: probe 0x66 reg0 rd %d = %x\n", rc, cv);
        exy_mali_printf("MUIC: bus scan acks:");
        for (uint8_t a = 0x08; a < 0x78; a++) {
            int ack = muic_start() && muic_wbyte((uint8_t)(a << 1)) == 0;
            muic_stop();
            if (ack) exy_mali_printf(" %x", a);
        }
        exy_mali_printf("\n");
    }
    uint8_t before = 0, after = 0;
    int r = muic_set_path(MUIC_CTRL1_AP_UART, &before, &after);
    exy_mali_printf("MUIC: gpb3 con %x dat %x pud %x idle-dat %x (sda %u scl %u), id rd %d = %x\n",
                    con, dat, pud, idle, (idle >> MUIC_SDA) & 1u, (idle >> MUIC_SCL) & 1u, rid, id);
    exy_mali_printf("MUIC: AP UART %s (ctrl1 %x -> %x)\n", r ? "FAILED" : "ok", before, after);
}
