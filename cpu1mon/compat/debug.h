#pragma once
#include "lktypes.h"
#define CRITICAL 0
#define ALWAYS 0
#define INFO 1
#define SPEW 2
int mon_printf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
#define dprintf(level, ...) do { if ((level) <= INFO) mon_printf(__VA_ARGS__); } while (0)
