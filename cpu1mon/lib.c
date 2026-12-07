/* cpu1mon: freestanding runtime (string, printf, bump heap, cache ops, MCT delay). */
#include "compat/lktypes.h"
#include "compat/string.h"
#include "compat/stdlib.h"
#include "compat/malloc.h"
#include "compat/arch/ops.h"
#include "mon.h"

void *memcpy(void *d, const void *s, size_t n)
{
	uint8_t *dp = d;
	const uint8_t *sp = s;
	if ((((uintptr_t)dp | (uintptr_t)sp) & 3u) == 0) {
		while (n >= 32) {
			uint32_t *dw = (uint32_t *)dp;
			const uint32_t *sw = (const uint32_t *)sp;
			dw[0] = sw[0]; dw[1] = sw[1]; dw[2] = sw[2]; dw[3] = sw[3];
			dw[4] = sw[4]; dw[5] = sw[5]; dw[6] = sw[6]; dw[7] = sw[7];
			dp += 32; sp += 32; n -= 32;
		}
		while (n >= 4) {
			*(uint32_t *)dp = *(const uint32_t *)sp;
			dp += 4; sp += 4; n -= 4;
		}
	}
	while (n--)
		*dp++ = *sp++;
	return d;
}

void *memset(void *d, int c, size_t n)
{
	uint8_t *p = d;
	while (n--)
		*p++ = (uint8_t)c;
	return d;
}

int memcmp(const void *a, const void *b, size_t n)
{
	const uint8_t *x = a, *y = b;
	for (; n; n--, x++, y++)
		if (*x != *y)
			return *x - *y;
	return 0;
}

size_t strlen(const char *s)
{
	size_t n = 0;
	while (s[n])
		n++;
	return n;
}

size_t strlcpy(char *d, const char *s, size_t n)
{
	size_t l = strlen(s);
	if (n) {
		size_t c = l < n - 1 ? l : n - 1;
		memcpy(d, s, c);
		d[c] = 0;
	}
	return l;
}

int strncmp(const char *a, const char *b, size_t n)
{
	for (; n; n--, a++, b++) {
		if (*a != *b)
			return (uint8_t)*a - (uint8_t)*b;
		if (!*a)
			return 0;
	}
	return 0;
}

int strcmp(const char *a, const char *b)
{
	return strncmp(a, b, (size_t)-1);
}

unsigned long strtoul(const char *s, char **end, int base)
{
	unsigned long v = 0;
	while (*s == ' ')
		s++;
	if ((base == 0 || base == 16) && s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
		s += 2;
		base = 16;
	}
	if (!base)
		base = 10;
	for (;; s++) {
		int d;
		if (*s >= '0' && *s <= '9') d = *s - '0';
		else if (*s >= 'a' && *s <= 'f') d = *s - 'a' + 10;
		else if (*s >= 'A' && *s <= 'F') d = *s - 'A' + 10;
		else break;
		if (d >= base)
			break;
		v = v * (unsigned long)base + (unsigned long)d;
	}
	if (end)
		*end = (char *)s;
	return v;
}

/* ---- heap: bump allocator, never frees ---- */
static uintptr_t heap = MON_HEAP;

void *memalign(size_t align, size_t sz)
{
	uintptr_t p = (heap + align - 1) & ~(uintptr_t)(align - 1);
	if (p + sz > MON_HEAP_END)
		return NULL;
	heap = p + sz;
	return (void *)p;
}

void *malloc(size_t sz) { return memalign(64, sz); }
void *calloc(size_t n, size_t sz) { void *p = malloc(n * sz); if (p) memset(p, 0, n * sz); return p; }
void free(void *p) { (void)p; }

/* ---- cache maintenance by MVA to PoC (broadcast to the inner shareable domain) ---- */
#define LINE 64u
void arch_clean_cache_range(addr_t s, size_t len)
{
	for (addr_t a = s & ~(addr_t)(LINE - 1); a < s + len; a += LINE)
		__asm__ volatile("mcr p15, 0, %0, c7, c10, 1" :: "r"(a) : "memory");
	__asm__ volatile("dsb" ::: "memory");
}

void arch_invalidate_cache_range(addr_t s, size_t len)
{
	for (addr_t a = s & ~(addr_t)(LINE - 1); a < s + len; a += LINE)
		__asm__ volatile("mcr p15, 0, %0, c7, c6, 1" :: "r"(a) : "memory");
	__asm__ volatile("dsb" ::: "memory");
}

void arch_clean_invalidate_cache_range(addr_t s, size_t len)
{
	for (addr_t a = s & ~(addr_t)(LINE - 1); a < s + len; a += LINE)
		__asm__ volatile("mcr p15, 0, %0, c7, c14, 1" :: "r"(a) : "memory");
	__asm__ volatile("dsb" ::: "memory");
}

/* ---- MCT global counter (24 MHz, started by sboot/lk2nd/the shim; read only here) ---- */
#define MCT_G_CNT_L (*(volatile uint32_t *)0x101C0100u)
void udelay(unsigned us)
{
	uint32_t t0 = MCT_G_CNT_L, n = us * 24u;
	while (MCT_G_CNT_L - t0 < n)
		;
}

void mdelay(unsigned ms)
{
	while (ms--)
		udelay(1000);
}

/* ---- printf ---- */
struct out { char *buf; size_t size, len; };

static void put(struct out *o, char c)
{
	if (o->len + 1 < o->size)
		o->buf[o->len] = c;
	o->len++;
}

int mon_vsnprintf(char *buf, size_t size, const char *fmt, va_list ap)
{
	struct out o = { buf, size, 0 };
	for (; *fmt; fmt++) {
		if (*fmt != '%') {
			put(&o, *fmt);
			continue;
		}
		fmt++;
		char pad = ' ';
		unsigned width = 0;
		if (*fmt == '0') { pad = '0'; fmt++; }
		while (*fmt >= '0' && *fmt <= '9')
			width = width * 10 + (unsigned)(*fmt++ - '0');
		while (*fmt == 'l' || *fmt == 'z' || *fmt == 'h')
			fmt++;
		if (*fmt == '#') fmt++;
		char tmp[16];
		unsigned n = 0;
		const char *s = NULL;
		switch (*fmt) {
		case 'd': {
			int v = va_arg(ap, int);
			unsigned u = v < 0 ? (unsigned)-v : (unsigned)v;
			do tmp[n++] = (char)('0' + u % 10); while (u /= 10);
			if (v < 0) tmp[n++] = '-';
			break;
		}
		case 'u': {
			unsigned u = va_arg(ap, unsigned);
			do tmp[n++] = (char)('0' + u % 10); while (u /= 10);
			break;
		}
		case 'p':
		case 'x':
		case 'X': {
			unsigned u = va_arg(ap, unsigned);
			do tmp[n++] = "0123456789abcdef"[u & 15]; while (u >>= 4);
			break;
		}
		case 'c':
			tmp[n++] = (char)va_arg(ap, int);
			break;
		case 's':
			s = va_arg(ap, const char *);
			if (!s) s = "(null)";
			break;
		default:
			put(&o, '%');
			if (*fmt) put(&o, *fmt); else fmt--;
			continue;
		}
		if (s) {
			for (size_t l = strlen(s); l < width; l++) put(&o, ' ');
			while (*s) put(&o, *s++);
		} else {
			for (; n < width; width--) put(&o, pad);
			while (n) put(&o, tmp[--n]);
		}
	}
	if (size)
		buf[o.len < size ? o.len : size - 1] = 0;
	return (int)o.len;
}

int mon_snprintf(char *buf, size_t size, const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	int r = mon_vsnprintf(buf, size, fmt, ap);
	va_end(ap);
	return r;
}

/* Log ring at MON_LOG: [0] magic, [4] total bytes written, then text (wraps). */
int mon_printf(const char *fmt, ...)
{
	char line[160];
	va_list ap;
	va_start(ap, fmt);
	int n = mon_vsnprintf(line, sizeof(line), fmt, ap);
	va_end(ap);
	if (n > (int)sizeof(line) - 1)
		n = sizeof(line) - 1;
	volatile uint32_t *h = (volatile uint32_t *)MON_LOG;
	char *text = (char *)(MON_LOG + 8);
	const uint32_t cap = MON_LOG_SIZE - 8;
	if (h[0] != 0x474F4C4Du) { h[0] = 0x474F4C4Du; h[1] = 0; }
	uint32_t pos = h[1];
	for (int i = 0; i < n; i++)
		text[(pos + (uint32_t)i) % cap] = line[i];
	h[1] = pos + (uint32_t)n;
	return n;
}
