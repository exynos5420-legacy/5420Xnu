#pragma once
#include "lktypes.h"
#define readl(a)     (*(volatile uint32_t *)(uintptr_t)(a))
#define writel(v, a) (*(volatile uint32_t *)(uintptr_t)(a) = (uint32_t)(v))
