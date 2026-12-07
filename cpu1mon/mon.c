/*
 * cpu1mon: a live debug monitor on Cortex-A15 core 1 while XNU runs on core 0 (cpus=1).
 *
 * mkxnu5420.py --mon appends this image to the XNU boot image; the trampoline copies it to
 * MON_BASE, writes the entry to SYSRAM_NS + 0x1C and powers core 1 (PMU ARM_CORE1 = 3, sev),
 * like MpParkDxe / the shim's exy_cpu_start. Core 1 never takes an interrupt: it owns the
 * USB 3.0 DRD0 controller (lk2nd's DWC3 driver, polled) and speaks a fastboot subset, so the
 * host keeps using fastboot / work/dump.py:
 *
 *   getvar:<product|serialno|version|max-download-size>
 *   download:<size> / upload (fastboot stage / get_staged)
 *   oem debug dump <addr> <size>     stage memory for get_staged (same as lk2nd)
 *   oem peek <addr> [words]          read words (data aborts are caught)
 *   oem poke <addr> <value>          write a word
 *   oem fb                           stage the current FIMD1 window 0 scanout (2560x1600x4)
 *   oem wdt <off|kick>               stop / feed the watchdog the trampoline armed
 *   oem screen <off|on>              FIMD1 window 0 off/on (AMOLED shows black; oem fb still works)
 *   oem status / oem mlog            monitor state, monitor log ring
 *   reboot / reboot-bootloader / oem reboot-edl
 *
 * Core 1 maps RAM 0x20000000-0xE0000000 Normal WBWA inner shareable and has ACTLR.SMP set
 * (sboot does), so its reads snoop core 0's L1: kernel memory reads coherently. Everything
 * below 0x20000000 is Device, execute-never.
 */
#include "compat/lktypes.h"
#include "compat/string.h"
#include "compat/stdlib.h"
#include "compat/debug.h"
#include "compat/reg.h"
#include "compat/arch/ops.h"
#include "compat/dev/udc.h"
#include "mon.h"

int mon_snprintf(char *buf, size_t size, const char *fmt, ...) __attribute__((format(printf, 3, 4)));
void mon_udc_poll(void);

#define RAM_LO          0x20000000u
#define RAM_HI          0xE0000000u
#define PMU_SWRESET     0x10040400u
#define PMU_INFORM3     0x1004080Cu
#define WDT_WTCON       0x101D0000u
#define WDT_WTDAT       0x101D0004u
#define WDT_WTCNT       0x101D0008u
#define FIMD1_VIDW00ADD0B0 0x144000A0u
#define FIMD1_WINCON0   0x14400020u

void exynos5420_muic_usb(void) { /* the path is whatever lk2nd left: USB */ }

/* ---- MMU ---- */
static void mmu_init(void)
{
	uint32_t *tt = (uint32_t *)MON_TT;
	for (uint32_t i = 0; i < 4096u; i++) {
		uint32_t pa = i << 20;
		if (pa < RAM_LO)
			tt[i] = pa | 0x00000C16u;   /* shareable Device, AP=11, XN */
		else if (pa < RAM_HI)
			tt[i] = pa | 0x00011C0Eu;   /* Normal WBWA (TEX=001 C B), S, AP=11 */
		else
			tt[i] = 0;
	}
	__asm__ volatile(
		"dsb\n"
		"mcr p15, 0, %0, c2, c0, 2\n"        /* TTBCR = 0 (TTBR0 only, short descriptors) */
		"mcr p15, 0, %1, c2, c0, 0\n"        /* TTBR0: inner/outer WBWA, shareable */
		"mcr p15, 0, %2, c3, c0, 0\n"        /* DACR: domain 0 client */
		"mcr p15, 0, %0, c8, c7, 0\n"        /* TLBIALL */
		"mcr p15, 0, %0, c7, c5, 0\n"        /* ICIALLU */
		"dsb\nisb\n"
		:: "r"(0), "r"(MON_TT | 0x4Au), "r"(0x55555555u) : "memory");
	uint32_t actlr, sctlr;
	__asm__ volatile("mrc p15, 0, %0, c1, c0, 1" : "=r"(actlr));
	if (!(actlr & (1u << 6))) {
		actlr |= 1u << 6;               /* SMP: join coherency (ignored if NSACR forbids) */
		__asm__ volatile("mcr p15, 0, %0, c1, c0, 1\nisb" :: "r"(actlr));
	}
	__asm__ volatile("mrc p15, 0, %0, c1, c0, 0" : "=r"(sctlr));
	sctlr |= (1u << 0) | (1u << 2) | (1u << 11) | (1u << 12);   /* M, C, Z, I */
	sctlr &= ~((1u << 1) | (1u << 28) | (1u << 29));             /* no alignment faults, no TEX remap/AFE */
	__asm__ volatile("mcr p15, 0, %0, c1, c0, 0\nisb" :: "r"(sctlr) : "memory");
}

/* ---- USB transfers (polled) ---- */
static struct udc_endpoint *ep_in, *ep_out;
static struct udc_endpoint *eps[2];
static struct udc_request *req;
static volatile int online, xfer_done, xfer_status;
static volatile unsigned xfer_actual;

static void notify(struct udc_gadget *g, unsigned ev)
{
	(void)g;
	online = ev == UDC_EVENT_ONLINE;
	dprintf(INFO, "mon: usb %s\n", online ? "online" : "offline");
}

static struct udc_gadget gadget = {
	.notify = notify,
	.ifc_class = 0xff, .ifc_subclass = 0x42, .ifc_protocol = 0x03,
	.ifc_endpoints = 2,
	.ifc_string = "fastboot",
	.ept = eps,
};

static struct udc_device udcdev = {
	.vendor_id = 0x18d1, .product_id = 0xd00d, .version_id = 0x0100,
	.manufacturer = "exynos5", .product = "cpu1mon", .serialno = "cpu1mon",
};

/* Between polls spin in registers only (~10 us): back-to-back DWC3 register reads from this
 * core slowed core 0 down ~3x (iOS reached the home screen after ~4 min instead of ~70 s). */
static void relax(void)
{
	uint32_t n = 20000;
	__asm__ volatile("1: subs %0, %0, #1\n bne 1b" : "+r"(n));
}

static void poll(void)
{
	mon_udc_poll();
	HDR->alive++;
	relax();
}

static void req_done(struct udc_request *r, unsigned actual, int status)
{
	(void)r;
	xfer_actual = actual;
	xfer_status = status;
	xfer_done = 1;
}

static int xfer(struct udc_endpoint *ep, void *buf, unsigned len)
{
	if (!online)
		return -1;
	req->buf = buf;
	req->length = len;
	req->complete = req_done;
	xfer_done = 0;
	if (udc_request_queue(ep, req))
		return -1;
	while (!xfer_done) {
		poll();
		if (!online) {
			udc_request_cancel(ep, req);
			return -1;
		}
	}
	return xfer_status ? -1 : (int)xfer_actual;
}

static void reply(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
int mon_vsnprintf(char *buf, size_t size, const char *fmt, va_list ap);
static void reply(const char *fmt, ...)
{
	static char r[64];
	va_list ap;
	va_start(ap, fmt);
	mon_vsnprintf(r, sizeof(r), fmt, ap);
	va_end(ap);
	xfer(ep_in, r, strlen(r));
}

/* ---- staged buffer (upload) ---- */
static uintptr_t staged;
static uint32_t staged_len;

static bool is_ram(uintptr_t a, uint32_t len)
{
	return a >= RAM_LO && a < RAM_HI && len <= RAM_HI - a;
}

static void cmd_upload(void)
{
	reply("DATA%08x", staged_len);
	for (uint32_t off = 0; off < staged_len; ) {
		uint32_t n = staged_len - off;
		if (n > 32768u)
			n = 32768u;
		/* pull in what core 0 or a DMA master wrote: clean+invalidate is safe for everybody */
		if (is_ram(staged + off, n))
			arch_clean_invalidate_cache_range(staged + off, n);
		int r = xfer(ep_in, (void *)(staged + off), n);
		if (r < 0)
			return;
		off += (uint32_t)r;
	}
	reply("OKAY");
}

static void cmd_download(const char *arg)
{
	uint32_t len = (uint32_t)strtoul(arg, NULL, 16);
	if (!len || len > MON_DL_SIZE) {
		reply("FAILdata too large");
		return;
	}
	reply("DATA%08x", len);
	for (uint32_t got = 0; got < len; ) {
		uint32_t n = len - got;
		if (n > 32768u)
			n = 32768u;
		int r = xfer(ep_out, (void *)(MON_DL + got), n);
		if (r < 0)
			return;
		got += (uint32_t)r;
	}
	staged = MON_DL;
	staged_len = len;
	reply("OKAY");
}

static int peek(uintptr_t a, uint32_t *v)
{
	uint32_t before = HDR->aborts;
	__asm__ volatile("dsb" ::: "memory");
	if (is_ram(a, 4))
		arch_clean_invalidate_cache_range(a, 4);
	*v = *(volatile uint32_t *)a;
	__asm__ volatile("dsb" ::: "memory");
	return HDR->aborts == before ? 0 : -1;
}

static void cmd_peek(const char *arg)
{
	char *e;
	uintptr_t a = strtoul(arg, &e, 16) & ~3u;
	uint32_t n = (uint32_t)strtoul(e, NULL, 0);
	if (!n) n = 1;
	if (n > 256) n = 256;
	for (uint32_t i = 0; i < n; i += 4) {
		uint32_t w[4] = { 0 }, k;
		for (k = 0; k < 4 && i + k < n; k++)
			if (peek(a + 4 * (i + k), &w[k])) {
				reply("FAILdata abort at %08x dfsr %x", (unsigned)(a + 4 * (i + k)), HDR->dfsr);
				return;
			}
		if (k == 4)
			reply("INFO%08x: %08x %08x %08x %08x", (unsigned)(a + 4 * i), w[0], w[1], w[2], w[3]);
		else if (k == 3)
			reply("INFO%08x: %08x %08x %08x", (unsigned)(a + 4 * i), w[0], w[1], w[2]);
		else if (k == 2)
			reply("INFO%08x: %08x %08x", (unsigned)(a + 4 * i), w[0], w[1]);
		else
			reply("INFO%08x: %08x", (unsigned)(a + 4 * i), w[0]);
	}
	reply("OKAY");
}

static void cmd_poke(const char *arg)
{
	char *e;
	uintptr_t a = strtoul(arg, &e, 16) & ~3u;
	uint32_t v = (uint32_t)strtoul(e, NULL, 16);
	uint32_t before = HDR->aborts;
	*(volatile uint32_t *)a = v;
	__asm__ volatile("dsb" ::: "memory");
	if (is_ram(a, 4))
		arch_clean_cache_range(a, 4);
	if (HDR->aborts != before)
		reply("FAILdata abort dfsr %x", HDR->dfsr);
	else
		reply("OKAY");
}

static void cmd_dump(const char *arg)
{
	char *e;
	uintptr_t a = strtoul(arg, &e, 0);
	uint32_t n = (uint32_t)strtoul(e, NULL, 0);
	if (!n) {
		reply("FAILusage: oem debug dump <addr> <size>");
		return;
	}
	staged = a;
	staged_len = n;
	reply("OKAY");
}

static void cmd_mlog(void)
{
	volatile uint32_t *h = (volatile uint32_t *)MON_LOG;
	const char *text = (const char *)(MON_LOG + 8);
	const uint32_t cap = MON_LOG_SIZE - 8;
	uint32_t end = h[1], start = end > 2048u ? end - 2048u : 0;
	char line[60];
	uint32_t n = 0;
	for (uint32_t p = start; p < end; p++) {
		char c = text[p % cap];
		if (c == '\n' || n == sizeof(line) - 1) {
			line[n] = 0;
			reply("INFO%s", line);
			n = 0;
			if (c == '\n')
				continue;
		}
		line[n++] = c;
	}
	if (n) {
		line[n] = 0;
		reply("INFO%s", line);
	}
	reply("OKAY");
}

static void reset_to(uint32_t mode)
{
	reply("OKAY");
	mdelay(50);
	writel(0x12345670u | mode, PMU_INFORM3);
	__asm__ volatile("dsb" ::: "memory");
	writel(1, PMU_SWRESET);
	for (;;)
		;
}

static void handle(char *cmd)
{
	if (!strncmp(cmd, "getvar:", 7)) {
		const char *v = cmd + 7;
		if (!strcmp(v, "product")) reply("OKAYcpu1mon");
		else if (!strcmp(v, "serialno")) reply("OKAYcpu1mon");
		else if (!strcmp(v, "version")) reply("OKAY0.4");
		else if (!strcmp(v, "max-download-size")) reply("OKAY0x%08x", MON_DL_SIZE);
		else reply("FAILunknown variable");
	} else if (!strncmp(cmd, "download:", 9)) {
		cmd_download(cmd + 9);
	} else if (!strcmp(cmd, "upload")) {
		cmd_upload();
	} else if (!strncmp(cmd, "oem debug dump ", 15)) {
		cmd_dump(cmd + 15);
	} else if (!strncmp(cmd, "oem peek ", 9)) {
		cmd_peek(cmd + 9);
	} else if (!strncmp(cmd, "oem poke ", 9)) {
		cmd_poke(cmd + 9);
	} else if (!strcmp(cmd, "oem fb")) {
		staged = readl(FIMD1_VIDW00ADD0B0);
		staged_len = 2560u * 1600u * 4u;
		reply("INFOscanout %08x", (unsigned)staged);
		reply("OKAY");
	} else if (!strcmp(cmd, "oem wdt off")) {
		writel(readl(WDT_WTCON) & ~((1u << 5) | (1u << 0)), WDT_WTCON);
		reply("OKAY");
	} else if (!strcmp(cmd, "oem screen off") || !strcmp(cmd, "oem screen on")) {
		uint32_t w = readl(FIMD1_WINCON0);
		writel(cmd[11] == 'f' ? (w & ~1u) : (w | 1u), FIMD1_WINCON0);
		reply("OKAY");
	} else if (!strcmp(cmd, "oem wdt kick")) {
		writel(readl(WDT_WTDAT), WDT_WTCNT);
		reply("OKAY");
	} else if (!strcmp(cmd, "oem status")) {
		uint32_t mpidr, actlr, sctlr;
		__asm__ volatile("mrc p15, 0, %0, c0, c0, 5" : "=r"(mpidr));
		__asm__ volatile("mrc p15, 0, %0, c1, c0, 1" : "=r"(actlr));
		__asm__ volatile("mrc p15, 0, %0, c1, c0, 0" : "=r"(sctlr));
		reply("INFOmpidr %08x actlr %08x sctlr %08x", mpidr, actlr, sctlr);
		reply("INFOalive %u aborts %u wtcon %08x wtcnt %u", HDR->alive, HDR->aborts,
		      readl(WDT_WTCON), readl(WDT_WTCNT));
		reply("OKAY");
	} else if (!strcmp(cmd, "oem mlog")) {
		cmd_mlog();
	} else if (!strcmp(cmd, "reboot")) {
		reset_to(0x0);
	} else if (!strcmp(cmd, "reboot-bootloader")) {
		reset_to(0xA);
	} else if (!strcmp(cmd, "oem reboot-edl")) {
		reset_to(0x1);
	} else {
		reply("FAILunknown command");
	}
}

void mon_main(void)
{
	static char cmd[4097];

	HDR->state = 2;
	mmu_init();
	HDR->state = 3;
	uint32_t mpidr, actlr, cpsr;
	__asm__ volatile("mrc p15, 0, %0, c0, c0, 5" : "=r"(mpidr));
	__asm__ volatile("mrc p15, 0, %0, c1, c0, 1" : "=r"(actlr));
	__asm__ volatile("mrs %0, cpsr" : "=r"(cpsr));
	dprintf(INFO, "cpu1mon: mpidr %08x actlr %08x cpsr %08x\n", mpidr, actlr, cpsr);

	ep_in = udc_endpoint_alloc(UDC_TYPE_BULK_IN, 512);
	ep_out = udc_endpoint_alloc(UDC_TYPE_BULK_OUT, 512);
	eps[0] = ep_in;
	eps[1] = ep_out;
	req = udc_request_alloc();
	if (udc_init(&udcdev) || !ep_in || !ep_out || !req) {
		dprintf(CRITICAL, "cpu1mon: usb init failed\n");
		HDR->state = 0xDEAD0010u;
		for (;;)
			__asm__ volatile("wfe");
	}
	udc_register_gadget(&gadget);
	udc_start();
	HDR->state = 4;

	for (;;) {
		while (!online)
			poll();
		int n = xfer(ep_out, cmd, 4096);
		if (n <= 0)
			continue;
		cmd[n] = 0;
		dprintf(INFO, "cmd: %s\n", cmd);
		handle(cmd);
	}
}
