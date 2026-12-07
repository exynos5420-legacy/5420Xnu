#pragma once
#include "lktypes.h"
void *memcpy(void *d, const void *s, size_t n);
void *memset(void *d, int c, size_t n);
int memcmp(const void *a, const void *b, size_t n);
size_t strlen(const char *s);
size_t strlcpy(char *d, const char *s, size_t n);
int strncmp(const char *a, const char *b, size_t n);
int strcmp(const char *a, const char *b);
