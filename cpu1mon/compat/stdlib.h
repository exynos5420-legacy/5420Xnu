#pragma once
#include "lktypes.h"
void *calloc(size_t n, size_t sz);
void *malloc(size_t sz);
void free(void *p);
unsigned long strtoul(const char *s, char **end, int base);
