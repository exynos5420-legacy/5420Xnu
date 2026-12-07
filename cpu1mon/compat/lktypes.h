#ifndef LKTYPES_H
#define LKTYPES_H
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <stdarg.h>
typedef uintptr_t addr_t;
typedef long time_t;
enum handler_return { INT_NO_RESCHEDULE = 0, INT_RESCHEDULE };
#define ROUNDUP(a, b)   (((a) + ((b) - 1)) & ~((b) - 1))
#define ROUNDDOWN(a, b) ((a) & ~((b) - 1))
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#define MAX(a, b) ((a) > (b) ? (a) : (b))
#define countof(a) (sizeof(a) / sizeof((a)[0]))
void udelay(unsigned us);
void mdelay(unsigned ms);
#endif
