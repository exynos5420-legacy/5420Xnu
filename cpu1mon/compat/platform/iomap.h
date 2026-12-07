/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Exynos5420 (SM-P900 v1awifi) physical memory map.
 * Values from the downstream kernel (mach-exynos/include/mach/map.h,
 * regs-pmu.h) and Exynos5420Pkg (Exynos5420Pkg.dec), which boots on the
 * tablet.
 */
#ifndef __PLATFORM_EXYNOS5420_IOMAP_H
#define __PLATFORM_EXYNOS5420_IOMAP_H

#define EXYNOS_DRAM_BASE	0x20000000
/* 3 GiB fitted; sboot reports System RAM up to 0xDF9FFFFF, the rest is its. */
#define EXYNOS_DRAM_SIZE	0xBFA00000

#define EXYNOS_PERIPH_BASE	0x00000000
#define EXYNOS_PERIPH_SIZE	0x20000000

#define EXYNOS_CHIPID_BASE	0x10000000
#define EXYNOS_CMU_BASE		0x10010000
#define EXYNOS_PMU_BASE		0x10040000
#define EXYNOS_MCT_BASE		0x101C0000
#define EXYNOS_WDT_BASE		0x101D0000
#define EXYNOS_COMBINER_BASE	0x10440000
#define EXYNOS_GIC_DIST_BASE	0x10481000
#define EXYNOS_GIC_CPU_BASE	0x10482000
#define EXYNOS_USB3_DRD0_BASE	0x12000000
#define EXYNOS_USB3_DRD0_PHY	0x12100000
#define EXYNOS_MMC0_BASE	0x12200000	/* internal eMMC (dw_mmc) */
#define EXYNOS_UART2_BASE	0x12C20000
#define EXYNOS_FIMD1_BASE	0x14400000

/* GPIO blocks for dt-bindings/lk2nd/gpio-exynos.h (lk2nd/hw/gpio/exynos.c):
 * 1 = pinctrl_0 (gpy7, gpx0-3), 2 = pinctrl_1 (gpc, gpd1, gpy0-6),
 * 3 = pinctrl_3 (gpa, gpb, gph0) */
#define EXYNOS_GPIO_PART1_BASE	0x13400000
#define EXYNOS_GPIO_PART2_BASE	0x13410000
#define EXYNOS_GPIO_PART3_BASE	0x14010000

/* PMU */
#define EXYNOS_PMU_SWRESET	(EXYNOS_PMU_BASE + 0x0400)
#define EXYNOS_PMU_INFORM2	(EXYNOS_PMU_BASE + 0x0808)
#define EXYNOS_PMU_INFORM3	(EXYNOS_PMU_BASE + 0x080C)

/* MCT global timer is clocked straight from fin_pll */
#define EXYNOS_MCT_HZ		24000000

/*
 * GIC INTIDs (SPI n = INTID n + 32).  MCT G_COMP0 reaches the GIC through
 * the interrupt combiner, group 23 bit 3; combiner group N drives SPI N.
 */
#define EXYNOS_IRQ_MCT_G0	(32 + 23)
#define EXYNOS_MCT_G0_COMBINER_GROUP	23
#define EXYNOS_MCT_G0_COMBINER_BIT	3
#define EXYNOS_IRQ_USB3_DRD0	(32 + 72)

#endif
