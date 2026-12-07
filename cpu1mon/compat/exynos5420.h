/* SPDX-License-Identifier: BSD-3-Clause */
#ifndef __EXYNOS_PRIV_H
#define __EXYNOS_PRIV_H

#include <stdint.h>

struct exynos_fb {
	uint32_t base;		/* physical == virtual */
	uint32_t end;		/* exclusive */
	unsigned width, height, bpp;
	unsigned window;
	uint32_t wincon;
};

int exynos_fb_discover(struct exynos_fb *out);
int exynos_fbcon_init(void);
void exynos_fbcon_putc(char c);
void exynos_fbcon_set_color(uint32_t color);

/* early_debug.S */
extern uint32_t exynos_early_fb;
void early_mark(unsigned idx, uint32_t color);
#define MARK_OK		0xFF00FF00
#define MARK_WARN	0xFFFFFF00
#define MARK_FAIL	0xFFFF0000
/* rows 0..95 belong to the asm post codes / exception dump */
#define EARLY_DEBUG_ROWS	96

/* mmc_wrapper.c: block backend for aboot's mmc_* API */
struct exynos_mmc_ops {
	const char *name;
	uint32_t (*block_size)(void);
	uint64_t (*capacity)(void);
	int (*read)(uint64_t addr, void *buf, uint32_t len);	/* 0 = ok */
	int (*write)(uint64_t addr, const void *buf, uint32_t len);
	int (*erase)(uint64_t addr, uint64_t len);
};
void exynos_mmc_register(const struct exynos_mmc_ops *ops);
void exynos_mshc_init(void);	/* internal eMMC */

void exynos_gic_init(void);
void exynos_timer_init(void);
uint64_t exynos_mct_read(void);

#endif
