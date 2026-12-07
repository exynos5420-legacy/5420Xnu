/* iOS 9 has no eventfd; Panfrost only uses it for perf-counter sessions (unused here). */
#pragma once
#include <errno.h>
#include <stdint.h>
typedef uint64_t eventfd_t;
static inline int eventfd(unsigned int initval, int flags) { (void)initval; (void)flags; errno = ENOSYS; return -1; }
static inline int eventfd_read(int fd, eventfd_t *v) { (void)fd; (void)v; errno = ENOSYS; return -1; }
static inline int eventfd_write(int fd, eventfd_t v) { (void)fd; (void)v; errno = ENOSYS; return -1; }
