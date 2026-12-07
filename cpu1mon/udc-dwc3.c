// SPDX-License-Identifier: BSD-3-Clause
/*
 * Exynos5420 USB 3.0 DRD0 (Synopsys DWC3) in device mode, high speed only,
 * behind the generic udc_* API (include/dev/udc.h) so aboot's fastboot
 * (hsusb path, <= 32 KiB per request) runs on it.
 *
 * Port of Exynos5420Pkg Drivers/UsbFnDxe (Dwc3.c core/EP0/transfer logic,
 * Board.c clocks + DRD PHY), which follows the downstream kernel's
 * exynos-drd.c / exynos_ss_udc.c / setup-usb-phy.c.  The lk side (gadget,
 * descriptors, standard requests) is the one of platform/exynos4/udc-dwc2.c.
 *
 * One TRB (two for an EP0 IN reply that needs a ZLP) per physical endpoint;
 * every transfer goes through a bounce buffer, so request buffers need no
 * alignment and OUT lengths can be rounded up to the packet size.
 */
#include <debug.h>
#include <reg.h>
#include <stdlib.h>
#include <string.h>
#include <malloc.h>
#include <kernel/thread.h>
#include <arch/ops.h>
#include <arch/defines.h>
#include <platform/interrupts.h>
#include <platform/timer.h>
#include <platform/iomap.h>
#include <dev/udc.h>
#include "exynos5420.h"

#define REG(x)			(EXYNOS_USB3_DRD0_BASE + (x))
#define PHY(x)			(EXYNOS_USB3_DRD0_PHY + (x))

/* ---- clocks / PMU (Board.c) ------------------------------------------- */

#define CLK_SRC_FSYS		(EXYNOS_CMU_BASE + 0x10244)
#define CLK_SRC_MASK_FSYS	(EXYNOS_CMU_BASE + 0x10340)
#define CLK_DIV_FSYS0		(EXYNOS_CMU_BASE + 0x10548)
#define CLK_GATE_IP_FSYS	(EXYNOS_CMU_BASE + 0x10944)
#define SRC_FSYS_USBDRD30_MASK	(0x7u << 20)		/* 0 = XXTI 24 MHz */
#define SRC_MASK_FSYS_USBDRD30	(1u << 20)
#define DIV_FSYS0_USBDRD30_MASK	(0xFu << 24)
#define DIV_FSYS0_USBPHY30_MASK	(0xFu << 16)
#define GATE_IP_FSYS_USBDRD30_0	((1u << 19) | (1u << 25))

#define PMU_USBDEV_PHY_CONTROL	(EXYNOS_PMU_BASE + 0x0704)

/* ---- DRD PHY (regs-usb3-drd-phy.h) ------------------------------------ */

#define PHY_LINKSYSTEM		0x04
#define PHY_UTMI		0x08
#define PHY_CLKRST		0x10
#define PHY_REG0		0x14
#define PHY_REG1		0x18
#define PHY_PARAM0		0x1C
#define PHY_PARAM1		0x20
#define PHY_TEST		0x28
#define PHY_BATCHG		0x30
#define PHY_RESUME		0x34

#define LINKSYSTEM_XHCI_VERSION_CONTROL	(1u << 27)
#define LINKSYSTEM_FLADJ(x)	((x) << 1)
#define UTMI_OTGDISABLE		(1u << 6)
#define UTMI_FORCESUSPEND	(1u << 1)
#define UTMI_FORCESLEEP		(1u << 0)
#define CLKRST_SSC_REF_CLK_SEL(x) ((x) << 23)
#define CLKRST_SSC_EN		(1u << 20)
#define CLKRST_REF_SSP_EN	(1u << 19)
#define CLKRST_MPLL_MULTIPLIER(x) ((x) << 11)
#define CLKRST_FSEL(x)		((x) << 5)
#define CLKRST_RETENABLEN	(1u << 4)
#define CLKRST_REFCLKSEL(x)	((x) << 2)
#define CLKRST_PORTRESET	(1u << 1)
#define CLKRST_COMMONONN	(1u << 0)
#define CLKSEL_24M		0x5
#define REG0_CR_WRITE		(1u << 19)
#define REG0_CR_DATA_IN(x)	((x) << 2)
#define REG0_CR_CAP_DATA	(1u << 1)
#define REG0_CR_CAP_ADDR	(1u << 0)
#define REG1_CR_ACK		(1u << 0)
#define TEST_POWERDOWN_SSP	(1u << 3)
#define TEST_POWERDOWN_HSP	(1u << 2)
#define PARAM0_SQRXTUNE_MASK	(0x7u << 6)
#define PARAM0_SQRXTUNE(x)	((x) << 6)
#define PARAM0_TXVREFTUNE_MASK	(0xFu << 22)
#define PARAM0_TXVREFTUNE(x)	((x) << 22)

/* ---- DWC3 global / device registers ----------------------------------- */

#define GSBUSCFG0		0xC100
#define GSBUSCFG1		0xC104
#define GRXTHRCFG		0xC10C
#define GCTL			0xC110
#define GSNPSID			0xC120
#define GUCTL			0xC12C
#define GUSB2PHYCFG		0xC200
#define GUSB3PIPECTL		0xC2C0
#define GEVNTADRLO		0xC400
#define GEVNTADRHI		0xC404
#define GEVNTSIZ		0xC408
#define GEVNTCOUNT		0xC40C

#define GSBUSCFG0_INCR16	(1u << 3)
#define GSBUSCFG0_INCR		(1u << 0)
#define GSBUSCFG1_BREQLIMIT(x)	((x) << 8)
#define GRXTHRCFG_PKTCNTSEL	(1u << 29)
#define GRXTHRCFG_PKTCNT(x)	((x) << 24)
#define GRXTHRCFG_PKTCNT_MASK	(0xFu << 24)
#define GRXTHRCFG_MAXBURST(x)	((x) << 19)
#define GRXTHRCFG_MAXBURST_MASK	(0x1Fu << 19)
#define GCTL_PWRDNSCALE(x)	((x) << 19)
#define GCTL_PWRDNSCALE_MASK	(0x1FFFu << 19)
#define GCTL_U2RSTECN		(1u << 16)
#define GCTL_PRTCAPDIR_MASK	(0x3u << 12)
#define GCTL_PRTCAPDIR_DEVICE	(0x2u << 12)
#define GCTL_CORESOFTRESET	(1u << 11)
#define GCTL_RAMCLKSEL_MASK	(0x3u << 6)
#define GCTL_DISSCRAMBLE	(1u << 3)
#define GUCTL_HSTINAUTORETRY	(1u << 14)
#define GUSB2PHYCFG_PHYSOFTRST	(1u << 31)
#define GUSB2PHYCFG_TRDTIM(x)	((x) << 10)
#define GUSB2PHYCFG_TRDTIM_MASK	(0xFu << 10)
#define GUSB2PHYCFG_ENBLSLPM	(1u << 8)
#define GUSB2PHYCFG_SUSPHY	(1u << 6)
#define GUSB2PHYCFG_PHYIF	(1u << 3)
#define GUSB3PIPECTL_PHYSOFTRST	(1u << 31)
#define GUSB3PIPECTL_DELAYP1P2P3(x) ((x) << 19)
#define GUSB3PIPECTL_DELAYP1P2P3_MASK (0x7u << 19)
#define GUSB3PIPECTL_SUSPSSPHY	(1u << 17)
#define GEVNTSIZ_INTMASK	(1u << 31)

#define DCFG			0xC700
#define DCTL			0xC704
#define DEVTEN			0xC708
#define DSTS			0xC70C
#define DALEPENA		0xC720
#define DEPCMDPAR2(n)		(0xC800 + (n) * 0x10)
#define DEPCMDPAR1(n)		(0xC804 + (n) * 0x10)
#define DEPCMDPAR0(n)		(0xC808 + (n) * 0x10)
#define DEPCMD(n)		(0xC80C + (n) * 0x10)

#define DCFG_NUMP(x)		((x) << 17)
#define DCFG_PERFRINT(x)	((x) << 10)
#define DCFG_DEVADDR_MASK	(0x7Fu << 3)
#define DCFG_DEVADDR(x)		((x) << 3)
#define DCFG_DEVSPD_HS		0
#define DCTL_RUNSTOP		(1u << 31)
#define DCTL_CSFTRST		(1u << 30)
#define DCTL_TSTCTL_MASK	(0xFu << 1)
#define DEVTEN_ULSTCNG		(1u << 3)
#define DEVTEN_CONNECTDONE	(1u << 2)
#define DEVTEN_USBRST		(1u << 1)
#define DEVTEN_DISCONN		(1u << 0)
#define DSTS_DEVCTRLHLT		(1u << 22)
#define DSTS_CONNECTSPD(x)	((x) & 0x7)
#define CONNECTSPD_HS		0

#define DEPCMD_PARAM(x)		((x) << 16)
#define DEPCMD_XFERRSCIDX(x)	(((x) >> 16) & 0x7F)
#define DEPCMD_STATUS(x)	(((x) >> 12) & 0xF)
#define DEPCMD_HIPRI_FORCERM	(1u << 11)
#define DEPCMD_CMDACT		(1u << 10)
#define DEPCMD_DEPCFG		0x1
#define DEPCMD_DEPXFERCFG	0x2
#define DEPCMD_DEPSSTALL	0x4
#define DEPCMD_DEPCSTALL	0x5
#define DEPCMD_DEPSTRTXFER	0x6
#define DEPCMD_DEPENDXFER	0x8
#define DEPCMD_DEPSTARTCFG	0x9

#define DEPCFG0_CFGACTION(x)	((x) << 30)
#define DEPCFG0_FIFONUM(x)	((x) << 17)
#define DEPCFG0_MPS(x)		((x) << 3)
#define DEPCFG0_EPTYPE(x)	((x) << 1)
#define DEPCFG1_EPNUM(x)	((x) << 26)
#define DEPCFG1_EPDIR		(1u << 25)
#define DEPCFG1_XFERNRDYEN	(1u << 10)
#define DEPCFG1_XFERCMPLEN	(1u << 8)

struct dwc3_trb {
	uint32_t buf_lo, buf_hi;
	uint32_t size;			/* BUFSIZ[23:0], TRBSTS[31:28] */
	uint32_t ctrl;
};

#define TRB_SIZE_MASK		0x00FFFFFFu
#define TRB_CTRL_IOC		(1u << 11)
#define TRB_CTRL_ISP_IMI	(1u << 10)
#define TRB_CTRL_TRBCTL(x)	((x) << 4)
#define TRB_CTRL_CHN		(1u << 2)
#define TRB_CTRL_LST		(1u << 1)
#define TRB_CTRL_HWO		(1u << 0)
#define TRBCTL_NORMAL		1
#define TRBCTL_CONTROL_SETUP	2
#define TRBCTL_CONTROL_STATUS2	3
#define TRBCTL_CONTROL_STATUS3	4
#define TRBCTL_CONTROL_DATA	5

#define EVT_IS_DEVICE(e)	(((e) & 1) != 0)
#define EVT_DEVT_TYPE(e)	(((e) >> 1) & 0x7F)
#define DEPEVT_EPNUM(e)		(((e) >> 1) & 0x1F)
#define DEPEVT_TYPE(e)		(((e) >> 6) & 0xF)
#define DEPEVT_XFERCOMPLETE	1
#define DEPEVT_XFERNOTREADY	3
#define DEPEVT_CTL_STATUS(e)	(((e) >> 12) & 0x3)
#define CTL_STATUS_SETUP	0
#define CTL_STATUS_DATA		1
#define CTL_STATUS_STATUS	2
#define DEVT_TYPE(e)		(((e) >> 8) & 0xF)
#define DEVT_DISCONN		0
#define DEVT_USBRST		1
#define DEVT_CONNECTDONE	2

/* ---- sizes ------------------------------------------------------------ */

#define MAX_EPS			4		/* EP0 + 1..3 per direction */
#define PHYS_EPS		(MAX_EPS * 2)	/* phys = 2 * num + in */
#define EP0_MPS			64
#define EP0_BUF			512
#define BULK_BUF		(32 * 1024)	/* aboot MAX_USBFS_BULK_SIZE */
#define EVENT_BUF_SIZE		4096
#define TRB_SLOT		64		/* own cache line per endpoint */

#define TYPE_DEVICE		1
#define TYPE_CONFIGURATION	2
#define TYPE_STRING		3
#define TYPE_INTERFACE		4
#define TYPE_ENDPOINT		5

/* ---- state ------------------------------------------------------------ */

struct udc_endpoint {
	unsigned num;
	bool in;
	unsigned maxpkt;
	unsigned type;			/* USB endpoint type: 2 = bulk, 3 = intr */
	struct udc_request *req;	/* in flight */
};

struct phys_ep {
	bool started;
	uint8_t resource;
	unsigned programmed;
	bool halted;
	uint8_t *bounce;
	unsigned bounce_size;
};

enum ep0_state { EP0_IDLE, EP0_SETUP, EP0_DATA, EP0_WAIT_STATUS, EP0_STATUS };

static struct udc_device *dev_info;
static struct udc_gadget *the_gadget;
static struct udc_endpoint *in_ep[MAX_EPS], *out_ep[MAX_EPS];
static unsigned next_in = 1, next_out = 1;

static struct phys_ep pep[PHYS_EPS];
static struct dwc3_trb *trbs;		/* PHYS_EPS slots of TRB_SLOT bytes */
static uint8_t *setup_buf;
static uint32_t *event_buf;
static unsigned event_idx;

static enum ep0_state ep0_state;
static bool ep0_three_stage, ep0_dir_in;
static unsigned pending_status_phys;
static bool status_pending;

static uint8_t configuration;
static bool online, eps_configured;

#define PHYS(num, in)		((num) * 2 + ((in) ? 1 : 0))
#define TRB(phys)		((struct dwc3_trb *)((uint8_t *)trbs + (phys) * TRB_SLOT))

/* ---- helpers ---------------------------------------------------------- */

static void clean(void *p, unsigned len)
{
	arch_clean_cache_range((addr_t)p & ~(CACHE_LINE - 1),
			       ROUNDUP(len + ((addr_t)p & (CACHE_LINE - 1)), CACHE_LINE));
}

static void inval(void *p, unsigned len)
{
	arch_invalidate_cache_range((addr_t)p & ~(CACHE_LINE - 1),
				    ROUNDUP(len + ((addr_t)p & (CACHE_LINE - 1)), CACHE_LINE));
}

static bool poll_clear(uint32_t reg, uint32_t mask, unsigned us)
{
	while (readl(reg) & mask) {
		if (!us--)
			return false;
		udelay(1);
	}
	return true;
}

static bool poll_set(uint32_t reg, uint32_t mask, unsigned us)
{
	while (!(readl(reg) & mask)) {
		if (!us--)
			return false;
		udelay(1);
	}
	return true;
}

static void rmw(uint32_t reg, uint32_t clr, uint32_t set)
{
	writel((readl(reg) & ~clr) | set, reg);
}

/* ---- board: clocks + PHY ---------------------------------------------- */

static void board_clock_init(void)
{
	rmw(CLK_SRC_FSYS, SRC_FSYS_USBDRD30_MASK, 0);
	rmw(CLK_DIV_FSYS0, DIV_FSYS0_USBDRD30_MASK | DIV_FSYS0_USBPHY30_MASK, 0);
	rmw(CLK_SRC_MASK_FSYS, 0, SRC_MASK_FSYS_USBDRD30);
	rmw(CLK_GATE_IP_FSYS, 0, GATE_IP_FSYS_USBDRD30_0);
}

/* exynos5_usb_phy30_init() for DRD0, 24 MHz reference */
static void board_phy_init(void)
{
	uint32_t v;

	writel(1, PMU_USBDEV_PHY_CONTROL);

	writel(0, PHY(PHY_REG0));
	writel(0x24d4e6e4, PHY(PHY_PARAM0));
	writel(0, PHY(PHY_RESUME));
	writel(LINKSYSTEM_XHCI_VERSION_CONTROL | LINKSYSTEM_FLADJ(0x20),
	       PHY(PHY_LINKSYSTEM));
	writel(0x03fff020, PHY(PHY_PARAM1));
	writel(0x00000004, PHY(PHY_BATCHG));
	rmw(PHY(PHY_TEST), TEST_POWERDOWN_SSP | TEST_POWERDOWN_HSP, 0);
	writel(UTMI_OTGDISABLE, PHY(PHY_UTMI));

	v = CLKRST_REFCLKSEL(3) | CLKRST_FSEL(CLKSEL_24M) |
	    CLKRST_MPLL_MULTIPLIER(0x68) | CLKRST_SSC_REF_CLK_SEL(0x88) |
	    CLKRST_PORTRESET | CLKRST_RETENABLEN | CLKRST_REF_SSP_EN |
	    CLKRST_SSC_EN | CLKRST_COMMONONN;
	writel(v, PHY(PHY_CLKRST));
	udelay(10);
	writel(v & ~CLKRST_PORTRESET, PHY(PHY_CLKRST));

	/* exynos5_usb_phy30_tune(), peripheral: squelch 0%, TX vref +10% */
	rmw(PHY(PHY_PARAM0), PARAM0_SQRXTUNE_MASK | PARAM0_TXVREFTUNE_MASK,
	    PARAM0_SQRXTUNE(0x3) | PARAM0_TXVREFTUNE(0xB));
}

static void phy_cr_handshake(uint32_t v, uint32_t cmd)
{
	unsigned t;

	writel(v | cmd, PHY(PHY_REG0));
	for (t = 100; t && !(readl(PHY(PHY_REG1)) & REG1_CR_ACK); t--)
		udelay(1);
	writel(v, PHY(PHY_REG0));
	for (t = 100; t && (readl(PHY(PHY_REG1)) & REG1_CR_ACK); t--)
		udelay(1);
}

static void phy_cr_write(uint16_t addr, uint16_t data)
{
	uint32_t v = REG0_CR_DATA_IN(addr);

	writel(v, PHY(PHY_REG0));
	phy_cr_handshake(v, REG0_CR_CAP_ADDR);
	v = REG0_CR_DATA_IN(data);
	writel(v, PHY(PHY_REG0));
	phy_cr_handshake(v, REG0_CR_CAP_DATA);
	phy_cr_handshake(v, REG0_CR_WRITE);
}

static void board_phy_exit(void)
{
	writel(UTMI_OTGDISABLE | UTMI_FORCESUSPEND | UTMI_FORCESLEEP, PHY(PHY_UTMI));
	rmw(PHY(PHY_CLKRST), CLKRST_REF_SSP_EN | CLKRST_SSC_EN | CLKRST_COMMONONN, 0);
	rmw(PHY(PHY_TEST), 0, TEST_POWERDOWN_SSP | TEST_POWERDOWN_HSP);
	writel(0, PMU_USBDEV_PHY_CONTROL);
}

/* ---- endpoint commands / TRBs ----------------------------------------- */

static uint32_t depcmd(unsigned phys, uint32_t cmd, uint32_t p0, uint32_t p1,
		       uint32_t p2)
{
	uint32_t r;

	writel(p2, REG(DEPCMDPAR2(phys)));
	writel(p1, REG(DEPCMDPAR1(phys)));
	writel(p0, REG(DEPCMDPAR0(phys)));
	writel(cmd | DEPCMD_CMDACT, REG(DEPCMD(phys)));
	if (!poll_clear(REG(DEPCMD(phys)), DEPCMD_CMDACT, 1000)) {
		dprintf(CRITICAL, "udc: DEPCMD %x on ep%u timed out\n", cmd, phys);
		return 0xFFFFFFFF;
	}
	r = readl(REG(DEPCMD(phys)));
	if (DEPCMD_STATUS(r))
		dprintf(CRITICAL, "udc: DEPCMD %x on ep%u status %x\n", cmd, phys,
			DEPCMD_STATUS(r));
	return r;
}

static int start_trb(unsigned phys, void *buf, unsigned len, unsigned trbctl,
		     bool zlp)
{
	struct dwc3_trb *t = TRB(phys);
	uint32_t ctrl = TRB_CTRL_TRBCTL(trbctl) | TRB_CTRL_HWO;
	uint32_t r;

	if (!(phys & 1))
		ctrl |= TRB_CTRL_ISP_IMI;	/* OUT: short packet ends it */

	t[0].buf_lo = (uint32_t)buf;
	t[0].buf_hi = 0;
	t[0].size = len & TRB_SIZE_MASK;
	if (zlp) {
		t[0].ctrl = ctrl | TRB_CTRL_CHN;
		t[1].buf_lo = (uint32_t)buf;
		t[1].buf_hi = 0;
		t[1].size = 0;
		t[1].ctrl = ctrl | TRB_CTRL_LST | TRB_CTRL_IOC;
	} else {
		t[0].ctrl = ctrl | TRB_CTRL_LST | TRB_CTRL_IOC;
	}
	clean(t, TRB_SLOT);

	r = depcmd(phys, DEPCMD_DEPSTRTXFER, 0, (uint32_t)t, 0);
	if (r == 0xFFFFFFFF || DEPCMD_STATUS(r)) {
		t[0].ctrl = 0;
		clean(t, TRB_SLOT);
		return -1;
	}
	pep[phys].resource = DEPCMD_XFERRSCIDX(r);
	pep[phys].programmed = len;
	pep[phys].started = true;
	return 0;
}

static unsigned trb_done(unsigned phys)
{
	struct dwc3_trb *t = TRB(phys);
	unsigned left;

	inval(t, TRB_SLOT);
	left = t[0].size & TRB_SIZE_MASK;
	return left <= pep[phys].programmed ? pep[phys].programmed - left : 0;
}

static void end_xfer(unsigned phys)
{
	if (!pep[phys].started)
		return;
	depcmd(phys, DEPCMD_DEPENDXFER | DEPCMD_PARAM(pep[phys].resource) |
	       DEPCMD_HIPRI_FORCERM, 0, 0, 0);
	udelay(100);	/* core retires the transfer resource */
	pep[phys].started = false;
}

/* ---- EP0 -------------------------------------------------------------- */

static void ep0_arm_setup(void)
{
	ep0_state = EP0_SETUP;
	status_pending = false;
	inval(setup_buf, 64);
	if (start_trb(0, setup_buf, 8, TRBCTL_CONTROL_SETUP, false))
		dprintf(CRITICAL, "udc: cannot arm SETUP\n");
}

static void ep0_stall(void)
{
	end_xfer(0);
	end_xfer(1);
	depcmd(0, DEPCMD_DEPSSTALL, 0, 0, 0);
	ep0_arm_setup();
}

static void ep0_start_status(unsigned phys)
{
	ep0_state = EP0_STATUS;
	start_trb(phys, pep[phys].bounce, 0,
		  ep0_three_stage ? TRBCTL_CONTROL_STATUS3 : TRBCTL_CONTROL_STATUS2,
		  false);
}

/* data stage done or no data stage: the status stage may go */
static void ep0_status_ready(void)
{
	ep0_state = EP0_WAIT_STATUS;
	if (status_pending)
		ep0_start_status(pending_status_phys);
}

static void ep0_reply(const void *data, unsigned len, unsigned wlength)
{
	unsigned n = len < wlength ? len : wlength;

	if (n > EP0_BUF)
		n = EP0_BUF;
	if (!ep0_three_stage || !ep0_dir_in) {
		ep0_stall();
		return;
	}
	memcpy(pep[1].bounce, data, n);
	clean(pep[1].bounce, EP0_BUF);
	ep0_state = EP0_DATA;
	/* shorter than asked and a multiple of the packet size: ZLP */
	if (start_trb(1, pep[1].bounce, n, TRBCTL_CONTROL_DATA,
		      n < wlength && n && !(n % EP0_MPS)))
		ep0_stall();
}

/* ---- descriptors ------------------------------------------------------ */

static unsigned build_string(uint8_t *buf, const char *s)
{
	unsigned n = 2;

	while (s && *s && n < 254) {
		buf[n++] = *s++;
		buf[n++] = 0;
	}
	buf[0] = n;
	buf[1] = TYPE_STRING;
	return n;
}

static unsigned build_config(uint8_t *b)
{
	unsigned n = 9, i;
	unsigned neps = the_gadget ? the_gadget->ifc_endpoints : 0;

	b[n++] = 9; b[n++] = TYPE_INTERFACE; b[n++] = 0; b[n++] = 0;
	b[n++] = neps;
	b[n++] = the_gadget ? the_gadget->ifc_class : 0xFF;
	b[n++] = the_gadget ? the_gadget->ifc_subclass : 0;
	b[n++] = the_gadget ? the_gadget->ifc_protocol : 0;
	b[n++] = 4;

	for (i = 0; i < neps; i++) {
		struct udc_endpoint *e = the_gadget->ept[i];

		b[n++] = 7; b[n++] = TYPE_ENDPOINT;
		b[n++] = e->num | (e->in ? 0x80 : 0);
		b[n++] = e->type;
		b[n++] = e->maxpkt & 0xFF; b[n++] = e->maxpkt >> 8;
		b[n++] = e->type == 3 ? 1 : 0;
	}

	b[0] = 9; b[1] = TYPE_CONFIGURATION;
	b[2] = n & 0xFF; b[3] = n >> 8;
	b[4] = 1;		/* interfaces */
	b[5] = 1;		/* configuration value */
	b[6] = 0;
	b[7] = 0x80;		/* bus powered */
	b[8] = 250;		/* 500 mA */
	return n;
}

static void get_descriptor(unsigned value, unsigned wlength)
{
	uint8_t buf[256];
	unsigned len;

	switch (value >> 8) {
	case TYPE_DEVICE:
		memset(buf, 0, 18);
		buf[0] = 18; buf[1] = TYPE_DEVICE;
		buf[2] = 0x00; buf[3] = 0x02;		/* USB 2.0 */
		buf[7] = EP0_MPS;
		buf[8] = dev_info->vendor_id & 0xFF;  buf[9] = dev_info->vendor_id >> 8;
		buf[10] = dev_info->product_id & 0xFF; buf[11] = dev_info->product_id >> 8;
		buf[12] = dev_info->version_id & 0xFF; buf[13] = dev_info->version_id >> 8;
		buf[14] = 1; buf[15] = 2; buf[16] = 3;	/* strings */
		buf[17] = 1;				/* configurations */
		ep0_reply(buf, 18, wlength);
		return;
	case TYPE_CONFIGURATION:
		len = build_config(buf);
		ep0_reply(buf, len, wlength);
		return;
	case TYPE_STRING:
		switch (value & 0xFF) {
		case 0:
			buf[0] = 4; buf[1] = TYPE_STRING; buf[2] = 0x09; buf[3] = 0x04;
			len = 4;
			break;
		case 1: len = build_string(buf, dev_info->manufacturer); break;
		case 2: len = build_string(buf, dev_info->product); break;
		case 3: len = build_string(buf, dev_info->serialno); break;
		case 4: len = build_string(buf, the_gadget ? the_gadget->ifc_string : ""); break;
		default:
			ep0_stall();
			return;
		}
		ep0_reply(buf, len, wlength);
		return;
	default:
		/* device qualifier / other speed: not dual-speed capable */
		ep0_stall();
		return;
	}
}

/* ---- bulk endpoints --------------------------------------------------- */

static void complete_req(struct udc_endpoint *ept, unsigned actual, int status)
{
	struct udc_request *req = ept->req;

	ept->req = NULL;
	if (req && req->complete)
		req->complete(req, actual, status);
}

static void fail_all(void)
{
	unsigned i;

	for (i = 1; i < MAX_EPS; i++) {
		if (in_ep[i] && in_ep[i]->req)
			complete_req(in_ep[i], 0, -1);
		if (out_ep[i] && out_ep[i]->req)
			complete_req(out_ep[i], 0, -1);
	}
}

static int bulk_start(struct udc_endpoint *ept)
{
	unsigned phys = PHYS(ept->num, ept->in);
	struct udc_request *req = ept->req;
	unsigned len = req->length;

	if (len > pep[phys].bounce_size)
		len = pep[phys].bounce_size;
	if (ept->in) {
		memcpy(pep[phys].bounce, req->buf, len);
		clean(pep[phys].bounce, len ?: 1);
	} else {
		/* OUT buffer sizes must be a multiple of the packet size */
		len = ROUNDUP(len ?: 1, ept->maxpkt);
		if (len > pep[phys].bounce_size)
			len = pep[phys].bounce_size;
		inval(pep[phys].bounce, len);
	}
	return start_trb(phys, pep[phys].bounce, len, TRBCTL_NORMAL, false);
}

static void bulk_complete(unsigned phys)
{
	struct udc_endpoint *ept = (phys & 1) ? in_ep[phys >> 1] : out_ep[phys >> 1];
	unsigned done;

	if (!pep[phys].started)
		return;
	pep[phys].started = false;
	done = trb_done(phys);
	if (!ept || !ept->req)
		return;
	if (!ept->in) {
		if (done > ept->req->length)
			done = ept->req->length;
		inval(pep[phys].bounce, pep[phys].programmed);
		memcpy(ept->req->buf, pep[phys].bounce, done);
		/* aboot invalidates the buffer afterwards (it assumes DMA):
		 * push the CPU copy to RAM first */
		clean(ept->req->buf, done ?: 1);
	}
	complete_req(ept, done, 0);
}

static void activate_endpoints(void)
{
	unsigned i, d;

	if (eps_configured || !the_gadget)
		return;

	/* new configuration: transfer resources from index 2 (0/1 = EP0) */
	depcmd(0, DEPCMD_DEPSTARTCFG | DEPCMD_PARAM(2), 0, 0, 0);

	for (i = 1; i < MAX_EPS; i++) {
		for (d = 0; d < 2; d++) {
			struct udc_endpoint *e = d ? in_ep[i] : out_ep[i];
			unsigned phys = PHYS(i, d);

			if (!e)
				continue;
			depcmd(phys, DEPCMD_DEPCFG,
			       DEPCFG0_EPTYPE(e->type) | DEPCFG0_MPS(e->maxpkt) |
			       (d ? DEPCFG0_FIFONUM(i) : 0),
			       DEPCFG1_EPNUM(i) | (d ? DEPCFG1_EPDIR : 0) |
			       DEPCFG1_XFERCMPLEN, 0);
			depcmd(phys, DEPCMD_DEPXFERCFG, 1, 0, 0);
			rmw(REG(DALEPENA), 0, 1u << phys);
			pep[phys].halted = false;
		}
	}
	eps_configured = true;
}

static void deactivate_endpoints(void)
{
	unsigned phys;

	for (phys = 2; phys < PHYS_EPS; phys++) {
		end_xfer(phys);
		if (pep[phys].halted) {
			depcmd(phys, DEPCMD_DEPCSTALL, 0, 0, 0);
			pep[phys].halted = false;
		}
	}
	writel(0x3, REG(DALEPENA));
	eps_configured = false;
	configuration = 0;
	fail_all();
	if (online) {
		online = false;
		if (the_gadget && the_gadget->notify)
			the_gadget->notify(the_gadget, UDC_EVENT_OFFLINE);
	}
}

/* ---- control requests ------------------------------------------------- */

static void ep0_setup(void)
{
	uint8_t *s = setup_buf;
	uint8_t type = s[0], request = s[1];
	uint16_t value = s[2] | (s[3] << 8);
	uint16_t index = s[4] | (s[5] << 8);
	uint16_t length = s[6] | (s[7] << 8);
	uint16_t status = 0;
	unsigned phys;

	ep0_three_stage = length != 0;
	ep0_dir_in = (type & 0x80) != 0;
	ep0_state = ep0_three_stage ? EP0_DATA : EP0_WAIT_STATUS;

	/* class / vendor requests and host-to-device data: nothing to offer */
	if ((type & 0x60) != 0 || (ep0_three_stage && !ep0_dir_in)) {
		ep0_stall();
		return;
	}

	switch (request) {
	case SET_ADDRESS:
		/* DWC3 wants the new address before the status stage */
		rmw(REG(DCFG), DCFG_DEVADDR_MASK, DCFG_DEVADDR(value & 0x7F));
		ep0_status_ready();
		break;
	case GET_DESCRIPTOR:
		get_descriptor(value, length);
		break;
	case SET_CONFIGURATION:
		configuration = value;
		if (value) {
			activate_endpoints();
			if (!online) {
				online = true;
				if (the_gadget && the_gadget->notify)
					the_gadget->notify(the_gadget, UDC_EVENT_ONLINE);
			}
		}
		ep0_status_ready();
		break;
	case GET_CONFIGURATION:
		ep0_reply(&configuration, 1, length);
		break;
	case GET_STATUS:
		if ((type & 0x1F) == 2) {
			phys = PHYS(index & 0xF, index & 0x80);
			if ((index & 0xF) && phys < PHYS_EPS && pep[phys].halted)
				status = 1;
		}
		ep0_reply(&status, 2, length);
		break;
	case CLEAR_FEATURE:
	case SET_FEATURE:
		if ((type & 0x1F) == 2 && value == 0) {
			phys = PHYS(index & 0xF, index & 0x80);
			if ((index & 0xF) && phys < PHYS_EPS) {
				depcmd(phys, request == SET_FEATURE ?
				       DEPCMD_DEPSSTALL : DEPCMD_DEPCSTALL, 0, 0, 0);
				pep[phys].halted = request == SET_FEATURE;
			}
		}
		ep0_status_ready();
		break;
	case SET_INTERFACE:
		ep0_status_ready();
		break;
	default:
		ep0_stall();
		break;
	}
}

static void ep0_xfer_complete(unsigned phys)
{
	pep[phys].started = false;

	switch (ep0_state) {
	case EP0_SETUP:
		inval(setup_buf, 64);
		status_pending = false;
		ep0_setup();
		break;
	case EP0_DATA:
		ep0_status_ready();
		break;
	default:
		ep0_arm_setup();
		break;
	}
}

static void ep0_xfer_not_ready(unsigned phys, uint32_t ev)
{
	unsigned stage = DEPEVT_CTL_STATUS(ev);

	/* new SETUP while the last request is unfinished: take the new one */
	if (stage == CTL_STATUS_SETUP && ep0_state != EP0_SETUP) {
		end_xfer(0);
		end_xfer(1);
		ep0_arm_setup();
		return;
	}

	switch (ep0_state) {
	case EP0_SETUP:
		if (stage != CTL_STATUS_SETUP)
			ep0_stall();
		break;
	case EP0_DATA:
		if (stage == CTL_STATUS_DATA && ((phys & 1) != 0) != ep0_dir_in)
			ep0_stall();
		break;
	case EP0_WAIT_STATUS:
		if (stage == CTL_STATUS_DATA)
			ep0_stall();
		else if (stage == CTL_STATUS_STATUS)
			ep0_start_status(phys);
		break;
	default:
		break;
	}
	if (ep0_state == EP0_DATA && stage == CTL_STATUS_STATUS) {
		/* host moved on before our data finished: remember it */
		status_pending = true;
		pending_status_phys = phys;
	}
}

/* ---- events ----------------------------------------------------------- */

static void on_bus_reset(void)
{
	rmw(REG(DCTL), DCTL_TSTCTL_MASK, 0);
	rmw(REG(GUSB2PHYCFG), GUSB2PHYCFG_SUSPHY, 0);
	rmw(REG(GUSB3PIPECTL), GUSB3PIPECTL_SUSPSSPHY, 0);

	deactivate_endpoints();

	if (!(ep0_state == EP0_SETUP && pep[0].started)) {
		end_xfer(0);
		end_xfer(1);
		ep0_arm_setup();
	}
	rmw(REG(DCFG), DCFG_DEVADDR_MASK, 0);
}

static void on_connect_done(void)
{
	unsigned spd = DSTS_CONNECTSPD(readl(REG(DSTS)));

	dprintf(INFO, "udc: connected, %s speed\n",
		spd == CONNECTSPD_HS ? "high" : "full");

	/* USB 2.0 link: SuperSpeed PHY idle (WORKAROUND TD 7.23) */
	rmw(REG(GUSB3PIPECTL), 0, GUSB3PIPECTL_SUSPSSPHY);
	phy_cr_write(0x1000, 0x0);

	depcmd(0, DEPCMD_DEPCFG, DEPCFG0_MPS(EP0_MPS) | DEPCFG0_CFGACTION(2),
	       DEPCFG1_XFERNRDYEN | DEPCFG1_XFERCMPLEN, 0);
	depcmd(1, DEPCMD_DEPCFG, DEPCFG0_MPS(EP0_MPS) | DEPCFG0_CFGACTION(2),
	       DEPCFG1_EPDIR | DEPCFG1_XFERNRDYEN | DEPCFG1_XFERCMPLEN, 0);
}

static void handle_event(uint32_t ev)
{
	unsigned phys;

	if (EVT_IS_DEVICE(ev)) {
		if (EVT_DEVT_TYPE(ev) != 0)
			return;
		switch (DEVT_TYPE(ev)) {
		case DEVT_USBRST:
			on_bus_reset();
			break;
		case DEVT_CONNECTDONE:
			on_connect_done();
			break;
		case DEVT_DISCONN:
			dprintf(INFO, "udc: disconnected\n");
			deactivate_endpoints();
			break;
		default:
			break;
		}
		return;
	}

	phys = DEPEVT_EPNUM(ev);
	if (phys >= PHYS_EPS)
		return;
	switch (DEPEVT_TYPE(ev)) {
	case DEPEVT_XFERCOMPLETE:
		if (phys < 2)
			ep0_xfer_complete(phys);
		else
			bulk_complete(phys);
		break;
	case DEPEVT_XFERNOTREADY:
		if (phys < 2)
			ep0_xfer_not_ready(phys, ev);
		break;
	default:
		break;
	}
}

static enum handler_return udc_irq(void *arg)
{
	uint32_t count, ev;
	unsigned rounds;

	for (rounds = 0; rounds < 8; rounds++) {
		count = readl(REG(GEVNTCOUNT)) & 0xFFFC;
		if (!count)
			break;
		inval(event_buf, EVENT_BUF_SIZE);
		while (count) {
			ev = event_buf[event_idx / 4];
			event_idx = (event_idx + 4) % EVENT_BUF_SIZE;
			handle_event(ev);
			writel(4, REG(GEVNTCOUNT));
			count -= 4;
		}
	}
	return INT_RESCHEDULE;
}

/* ---- core bring-up ---------------------------------------------------- */

static int core_init(void)
{
	uint32_t id, rel, v;

	board_clock_init();

	/* whatever was left running: stop it first */
	rmw(REG(DCTL), DCTL_RUNSTOP, 0);
	poll_set(REG(DSTS), DSTS_DEVCTRLHLT, 10000);

	id = readl(REG(GSNPSID));
	if ((id >> 16) != 0x5533) {
		dprintf(CRITICAL, "udc: no DWC3 (GSNPSID %08x)\n", id);
		return -1;
	}
	rel = id & 0xFFFF;
	if (rel == 0x131a)
		rel = 0x180a;	/* 1.80a reports a wrong release number */

	/* exynos_drd_init() + exynos_drd_phy_set() */
	v = readl(REG(GCTL));
	v &= ~(GCTL_PWRDNSCALE_MASK | GCTL_DISSCRAMBLE | GCTL_RAMCLKSEL_MASK);
	v |= GCTL_PWRDNSCALE(24000000 / 16000) | GCTL_U2RSTECN;
	writel(v, REG(GCTL));

	rmw(REG(GCTL), 0, GCTL_CORESOFTRESET);
	rmw(REG(GUSB2PHYCFG), 0, GUSB2PHYCFG_PHYSOFTRST);
	rmw(REG(GUSB3PIPECTL), 0, GUSB3PIPECTL_PHYSOFTRST);
	board_phy_init();
	rmw(REG(GUSB2PHYCFG), GUSB2PHYCFG_PHYSOFTRST, 0);
	rmw(REG(GUSB3PIPECTL), GUSB3PIPECTL_PHYSOFTRST, 0);
	rmw(REG(GCTL), GCTL_CORESOFTRESET, 0);

	rmw(REG(GUSB2PHYCFG),
	    GUSB2PHYCFG_SUSPHY | GUSB2PHYCFG_ENBLSLPM | GUSB2PHYCFG_TRDTIM_MASK,
	    GUSB2PHYCFG_TRDTIM(9));
	rmw(REG(GUSB3PIPECTL), GUSB3PIPECTL_SUSPSSPHY, 0);

	/* device role, then device core soft reset */
	rmw(REG(GCTL), GCTL_PRTCAPDIR_MASK, GCTL_PRTCAPDIR_DEVICE);
	rmw(REG(DCTL), 0, DCTL_CSFTRST);
	if (!poll_clear(REG(DCTL), DCTL_CSFTRST, 100000)) {
		dprintf(CRITICAL, "udc: DCTL.CSftRst stuck\n");
		return -1;
	}

	/* exynos_drd_config() */
	writel(GSBUSCFG0_INCR16 | GSBUSCFG0_INCR, REG(GSBUSCFG0));
	writel(GSBUSCFG1_BREQLIMIT(3), REG(GSBUSCFG1));
	if (rel >= 0x190a && rel <= 0x210a) {
		rmw(REG(GUCTL), 0, GUCTL_HSTINAUTORETRY);
		rmw(REG(GRXTHRCFG), GRXTHRCFG_PKTCNT_MASK | GRXTHRCFG_MAXBURST_MASK,
		    GRXTHRCFG_PKTCNTSEL | GRXTHRCFG_PKTCNT(3) | GRXTHRCFG_MAXBURST(3));
	}
	if (rel <= 0x210a) {
		rmw(REG(GUSB3PIPECTL), GUSB3PIPECTL_DELAYP1P2P3_MASK,
		    GUSB3PIPECTL_DELAYP1P2P3(1));
		rmw(REG(GUSB2PHYCFG), 0, GUSB2PHYCFG_PHYIF);
	}
	/* los_bias, LOW_VBOOST quirk, rx eq 4 (CONFIG_V1A) */
	phy_cr_write(0x15, 0xA409);
	phy_cr_write(0x12, 0x8000);
	phy_cr_write(0x1006, 0xC80);

	/* high speed only, no LPM */
	writel(DCFG_NUMP(3) | DCFG_PERFRINT(2) | DCFG_DEVSPD_HS, REG(DCFG));

	/* event buffer 0, interrupt enabled */
	event_idx = 0;
	writel(0, REG(GEVNTADRHI));
	writel((uint32_t)event_buf, REG(GEVNTADRLO));
	writel(GEVNTSIZ_INTMASK | EVENT_BUF_SIZE, REG(GEVNTSIZ));
	writel(readl(REG(GEVNTCOUNT)), REG(GEVNTCOUNT));
	writel(EVENT_BUF_SIZE, REG(GEVNTSIZ));
	writel(DEVTEN_CONNECTDONE | DEVTEN_USBRST | DEVTEN_DISCONN, REG(DEVTEN));

	/* EP0: physical 0 = OUT, 1 = IN */
	depcmd(0, DEPCMD_DEPSTARTCFG, 0, 0, 0);
	depcmd(0, DEPCMD_DEPCFG, DEPCFG0_MPS(EP0_MPS),
	       DEPCFG1_XFERNRDYEN | DEPCFG1_XFERCMPLEN, 0);
	depcmd(1, DEPCMD_DEPCFG, DEPCFG0_MPS(EP0_MPS),
	       DEPCFG1_EPDIR | DEPCFG1_XFERNRDYEN | DEPCFG1_XFERCMPLEN, 0);
	depcmd(0, DEPCMD_DEPXFERCFG, 1, 0, 0);
	depcmd(1, DEPCMD_DEPXFERCFG, 1, 0, 0);
	writel(0x3, REG(DALEPENA));

	dprintf(INFO, "udc: DWC3 %x, GCTL %08x DCFG %08x\n", rel,
		readl(REG(GCTL)), readl(REG(DCFG)));
	return 0;
}

static void *dma_alloc(unsigned size)
{
	void *p = memalign(4096, ROUNDUP(size, CACHE_LINE));

	if (p) {
		memset(p, 0, size);
		arch_clean_invalidate_cache_range((addr_t)p, ROUNDUP(size, CACHE_LINE));
	}
	return p;
}

/* ---- udc API ---------------------------------------------------------- */

struct udc_request *udc_request_alloc(void)
{
	return calloc(1, sizeof(struct udc_request));
}

void udc_request_free(struct udc_request *req)
{
	free(req);
}

struct udc_endpoint *udc_endpoint_alloc(unsigned type, unsigned maxpkt)
{
	struct udc_endpoint *e;
	bool in = type == UDC_TYPE_BULK_IN || type == UDC_TYPE_INTR_IN;
	unsigned *next = in ? &next_in : &next_out;
	unsigned phys;

	if (*next >= MAX_EPS)
		return NULL;
	e = calloc(1, sizeof(*e));
	if (!e)
		return NULL;
	e->num = (*next)++;
	e->in = in;
	e->maxpkt = maxpkt;
	e->type = (type == UDC_TYPE_INTR_IN || type == UDC_TYPE_INTR_OUT) ? 3 : 2;

	phys = PHYS(e->num, in);
	if (!pep[phys].bounce) {
		pep[phys].bounce = dma_alloc(BULK_BUF);
		pep[phys].bounce_size = BULK_BUF;
	}
	if (!pep[phys].bounce) {
		free(e);
		return NULL;
	}
	if (in)
		in_ep[e->num] = e;
	else
		out_ep[e->num] = e;
	return e;
}

void udc_endpoint_free(struct udc_endpoint *ept)
{
	if (ept->in)
		in_ep[ept->num] = NULL;
	else
		out_ep[ept->num] = NULL;
	free(ept);
}

int udc_request_queue(struct udc_endpoint *ept, struct udc_request *req)
{
	int ret;

	enter_critical_section();
	if (!online || ept->req || pep[PHYS(ept->num, ept->in)].started) {
		exit_critical_section();
		return -1;
	}
	ept->req = req;
	ret = bulk_start(ept);
	if (ret)
		ept->req = NULL;
	exit_critical_section();
	return ret;
}

int udc_request_cancel(struct udc_endpoint *ept, struct udc_request *req)
{
	enter_critical_section();
	if (ept->req == req) {
		end_xfer(PHYS(ept->num, ept->in));
		ept->req = NULL;
	}
	exit_critical_section();
	return 0;
}

/*
 * aboot's fastboot_init() passes pointers into its own stack frame (the
 * serial number buffer): copy everything the descriptors need now.
 */
static struct udc_device dev_copy;
static char str_manufacturer[64], str_product[64], str_serial[64];

void exynos5420_muic_usb(void);

int udc_init(struct udc_device *devinfo)
{
	uint8_t *pool;

	exynos5420_muic_usb();

	dev_copy = *devinfo;
	strlcpy(str_manufacturer, devinfo->manufacturer ?: "", sizeof(str_manufacturer));
	strlcpy(str_product, devinfo->product ?: "", sizeof(str_product));
	strlcpy(str_serial, devinfo->serialno ?: "", sizeof(str_serial));
	dev_copy.manufacturer = str_manufacturer;
	dev_copy.product = str_product;
	dev_copy.serialno = str_serial;
	dev_info = &dev_copy;

	/* [event buffer 4K][TRB slots + SETUP 4K][EP0 bounce x2 1K] */
	pool = dma_alloc(EVENT_BUF_SIZE + 4096 + 2 * EP0_BUF);
	if (!pool) {
		dprintf(CRITICAL, "udc: out of memory\n");
		return -1;
	}
	event_buf = (uint32_t *)pool;
	trbs = (struct dwc3_trb *)(pool + EVENT_BUF_SIZE);
	setup_buf = pool + EVENT_BUF_SIZE + PHYS_EPS * TRB_SLOT;
	pep[0].bounce = pool + EVENT_BUF_SIZE + 4096;
	pep[0].bounce_size = EP0_BUF;
	pep[1].bounce = pep[0].bounce + EP0_BUF;
	pep[1].bounce_size = EP0_BUF;

	return core_init();
}

int udc_register_gadget(struct udc_gadget *gadget)
{
	if (the_gadget) {
		dprintf(CRITICAL, "udc: only one gadget supported\n");
		return -1;
	}
	the_gadget = gadget;
	return 0;
}

int udc_start(void)
{
	register_int_handler(EXYNOS_IRQ_USB3_DRD0, udc_irq, NULL);
	ep0_arm_setup();
	unmask_interrupt(EXYNOS_IRQ_USB3_DRD0);
	rmw(REG(DCTL), 0, DCTL_RUNSTOP);
	if (!poll_clear(REG(DSTS), DSTS_DEVCTRLHLT, 1000))
		dprintf(CRITICAL, "udc: controller did not start\n");
	dprintf(INFO, "udc: started\n");
	return 0;
}

/* Disconnect and stop all DMA before the next OS reclaims the memory. */
int udc_stop(void)
{
	unsigned i;

	mask_interrupt(EXYNOS_IRQ_USB3_DRD0);
	rmw(REG(DCTL), DCTL_RUNSTOP, 0);
	for (i = 0; i < 10; i++) {
		/* the core only halts with an empty event buffer */
		writel(readl(REG(GEVNTCOUNT)) & 0xFFFC, REG(GEVNTCOUNT));
		if (poll_set(REG(DSTS), DSTS_DEVCTRLHLT, 100))
			break;
	}
	writel(0, REG(DEVTEN));
	writel(GEVNTSIZ_INTMASK, REG(GEVNTSIZ));
	writel(readl(REG(GEVNTCOUNT)) & 0xFFFC, REG(GEVNTCOUNT));
	writel(0, REG(GEVNTADRLO));
	board_phy_exit();
	ep0_state = EP0_IDLE;
	online = false;
	return 0;
}

/* cpu1mon: no interrupts on this core - the main loop polls the event buffer */
void mon_udc_poll(void)
{
	udc_irq(NULL);
}
