/*
 * MAX77888 MUIC (Galaxy Tab S chagallte / SM-T805) path control, header-only.
 *
 * The MUIC routes the micro-USB D+/D- lines to AP USB, AP UART, CP, audio or nothing. Its
 * CTRL1..CTRL4 state lives in the IF-PMIC and survives reboots until the battery is
 * disconnected, so a wrong path (e.g. left by a kernel) keeps USB dead in sboot download
 * mode, lk2nd and recovery alike.
 *
 * Bus: i2c-gpio "bus 17" (vendor board-universal5420-mfd.c): SDA GPB3(6), SCL GPB3(7),
 * board pull-ups. MUIC 7-bit address 0x25 (charger is 0x66).
 * Registers (vendor include/linux/mfd/max77803-private.h, drivers/misc/max77888-muic.c):
 *   CTRL1 0x0C  COMP2SW[5:3] COMN1SW[2:0]: 1 = AP USB (0x09), 3 = AP UART (0x1B), 0 = open
 *   CTRL2 0x0D  CPEn bit2 = 1, LOWPWD bit0 = 0 (switches powered), ACCDET bit5
 *   CTRL4 0x16  ADCMODE[7:6] = 0 always on
 *
 * The includer defines, before including:
 *   MUIC_MMIO_RD(addr) / MUIC_MMIO_WR(addr, v)  32-bit MMIO
 *   MUIC_UDELAY(us)
 *   MUIC_GPB_BASE                               virtual address of GPIO part 3 (PA 0x14010000)
 */
#ifndef MUIC_MAX77888_H
#define MUIC_MAX77888_H

#include <stdint.h>

#define MUIC_I2C_ADDR       0x25u
#define MUIC_REG_CTRL1      0x0Cu
#define MUIC_REG_CTRL2      0x0Du
#define MUIC_REG_CTRL4      0x16u
#define MUIC_CTRL1_AP_USB   0x09u
#define MUIC_CTRL1_AP_UART  0x1Bu
#define MUIC_CTRL1_SW_MASK  0x3Fu
#define MUIC_CTRL2_CPEN     (1u << 2)
#define MUIC_CTRL2_LOWPWD   (1u << 0)
#define MUIC_CTRL4_ADCMODE  (3u << 6)

#define MUIC_GPB3           0xC0u      /* bank offset in GPIO part 3 */
#define MUIC_SDA            6u
#define MUIC_SCL            7u
#define MUIC_HALF_US        5u         /* ~100 kHz */
#define MUIC_STRETCH_US     10000u

#define MUIC_CON  ((uintptr_t)(MUIC_GPB_BASE) + MUIC_GPB3 + 0x0u)
#define MUIC_DAT  ((uintptr_t)(MUIC_GPB_BASE) + MUIC_GPB3 + 0x4u)
#define MUIC_PUD  ((uintptr_t)(MUIC_GPB_BASE) + MUIC_GPB3 + 0x8u)

static inline void muic_line_release(unsigned pin)
{
	MUIC_MMIO_WR(MUIC_CON, MUIC_MMIO_RD(MUIC_CON) & ~(0xFu << (pin * 4u)));       /* input */
}

static inline void muic_line_low(unsigned pin)
{
	MUIC_MMIO_WR(MUIC_DAT, MUIC_MMIO_RD(MUIC_DAT) & ~(1u << pin));
	MUIC_MMIO_WR(MUIC_CON, (MUIC_MMIO_RD(MUIC_CON) & ~(0xFu << (pin * 4u))) | (1u << (pin * 4u)));
}

static inline unsigned muic_line_get(unsigned pin)
{
	return (MUIC_MMIO_RD(MUIC_DAT) >> pin) & 1u;
}

static inline int muic_scl_high(void)
{
	muic_line_release(MUIC_SCL);
	for (unsigned w = 0; !muic_line_get(MUIC_SCL); w++) {
		if (w >= MUIC_STRETCH_US)
			return 0;
		MUIC_UDELAY(1);
	}
	MUIC_UDELAY(MUIC_HALF_US);
	return 1;
}

static inline int muic_start(void)
{
	muic_line_release(MUIC_SDA);
	MUIC_UDELAY(MUIC_HALF_US);
	if (!muic_scl_high() || !muic_line_get(MUIC_SDA))
		return 0;
	muic_line_low(MUIC_SDA);
	MUIC_UDELAY(MUIC_HALF_US);
	muic_line_low(MUIC_SCL);
	MUIC_UDELAY(MUIC_HALF_US);
	return 1;
}

static inline void muic_stop(void)
{
	muic_line_low(MUIC_SDA);
	MUIC_UDELAY(MUIC_HALF_US);
	muic_scl_high();
	muic_line_release(MUIC_SDA);
	MUIC_UDELAY(MUIC_HALF_US);
}

/* 0 = ACK, 1 = NACK, -1 = SCL stuck */
static inline int muic_wbyte(uint8_t b)
{
	for (int bit = 7; bit >= 0; bit--) {
		if ((b >> bit) & 1u)
			muic_line_release(MUIC_SDA);
		else
			muic_line_low(MUIC_SDA);
		MUIC_UDELAY(MUIC_HALF_US);
		if (!muic_scl_high())
			return -1;
		muic_line_low(MUIC_SCL);
	}
	muic_line_release(MUIC_SDA);
	MUIC_UDELAY(MUIC_HALF_US);
	if (!muic_scl_high())
		return -1;
	int nack = (int)muic_line_get(MUIC_SDA);
	muic_line_low(MUIC_SCL);
	MUIC_UDELAY(MUIC_HALF_US);
	return nack;
}

static inline int muic_rbyte(uint8_t *out)
{
	uint8_t v = 0;
	muic_line_release(MUIC_SDA);
	for (int bit = 7; bit >= 0; bit--) {
		MUIC_UDELAY(MUIC_HALF_US);
		if (!muic_scl_high())
			return -1;
		v = (uint8_t)((v << 1) | muic_line_get(MUIC_SDA));
		muic_line_low(MUIC_SCL);
	}
	/* NACK (single byte read) */
	muic_line_release(MUIC_SDA);
	MUIC_UDELAY(MUIC_HALF_US);
	if (!muic_scl_high())
		return -1;
	muic_line_low(MUIC_SCL);
	MUIC_UDELAY(MUIC_HALF_US);
	*out = v;
	return 0;
}

static inline void muic_bus_init(void)
{
	MUIC_MMIO_WR(MUIC_PUD, MUIC_MMIO_RD(MUIC_PUD) & ~((3u << (MUIC_SDA * 2u)) | (3u << (MUIC_SCL * 2u))));
	MUIC_MMIO_WR(MUIC_DAT, MUIC_MMIO_RD(MUIC_DAT) & ~((1u << MUIC_SDA) | (1u << MUIC_SCL)));
	muic_line_release(MUIC_SDA);
	muic_line_release(MUIC_SCL);
	MUIC_UDELAY(20);
	/* bus recovery: clock out a slave stuck mid-byte holding SDA low */
	for (int i = 0; i < 9 && !muic_line_get(MUIC_SDA); i++) {
		muic_line_low(MUIC_SCL);
		MUIC_UDELAY(MUIC_HALF_US);
		muic_scl_high();
	}
	muic_stop();
}

static inline int muic_write(uint8_t reg, uint8_t val)
{
	int r = -1;
	if (muic_start() && muic_wbyte(MUIC_I2C_ADDR << 1) == 0 && muic_wbyte(reg) == 0 && muic_wbyte(val) == 0)
		r = 0;
	muic_stop();
	return r;
}

static inline int muic_read(uint8_t reg, uint8_t *val)
{
	int r = -1;
	if (muic_start() && muic_wbyte(MUIC_I2C_ADDR << 1) == 0 && muic_wbyte(reg) == 0 &&
	    muic_start() && muic_wbyte((MUIC_I2C_ADDR << 1) | 1u) == 0 && muic_rbyte(val) == 0)
		r = 0;
	muic_stop();
	return r;
}

/*
 * Force the D+/D- switch to AP USB (ctrl1_sw = MUIC_CTRL1_AP_USB) or AP UART (MUIC_CTRL1_AP_UART),
 * with the switches powered and the ADC in always-on mode. Returns 0 on success, and the
 * values read back before/after through *before / *after (CTRL1) when non-NULL.
 */
static inline int muic_set_path(uint8_t ctrl1_sw, uint8_t *before, uint8_t *after)
{
	uint8_t c1 = 0, c2 = 0, c4 = 0;
	muic_bus_init();
	if (muic_read(MUIC_REG_CTRL1, &c1) || muic_read(MUIC_REG_CTRL2, &c2) || muic_read(MUIC_REG_CTRL4, &c4))
		return -1;
	if (before)
		*before = c1;
	if (muic_write(MUIC_REG_CTRL4, (uint8_t)(c4 & ~MUIC_CTRL4_ADCMODE)) ||
	    muic_write(MUIC_REG_CTRL1, (uint8_t)((c1 & ~MUIC_CTRL1_SW_MASK) | ctrl1_sw)) ||
	    muic_write(MUIC_REG_CTRL2, (uint8_t)((c2 | MUIC_CTRL2_CPEN) & ~MUIC_CTRL2_LOWPWD)))
		return -1;
	if (muic_read(MUIC_REG_CTRL1, &c1))
		return -1;
	if (after)
		*after = c1;
	return (c1 & MUIC_CTRL1_SW_MASK) == ctrl1_sw ? 0 : -1;
}

#endif /* MUIC_MAX77888_H */
