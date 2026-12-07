#pragma once
#include "../lktypes.h"
typedef enum handler_return (*int_handler)(void *arg);
static inline void register_int_handler(unsigned v, int_handler h, void *a) { (void)v; (void)h; (void)a; }
static inline void mask_interrupt(unsigned v) { (void)v; }
static inline void unmask_interrupt(unsigned v) { (void)v; }
