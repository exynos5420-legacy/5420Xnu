#pragma once
/*
 * cpu1mon memory layout (physical == virtual), reserved 0x5A000000-0x5C000000:
 *   +0x000000  image (code, data, bss)       < 0xE0000
 *   +0x0F0000  abort/undef stack (top)
 *   +0x100000  SVC stack (top), grows down to +0xF0000
 *   +0x200000  heap (bump allocator)         2 MiB
 *   +0x400000  L1 translation table          16 KiB
 *   +0x500000  monitor log ring              64 KiB
 *   0x5B000000 download buffer               16 MiB
 * Outside XNU RAM (0x20000000-0x3EF00000), the GPU pool/page tables/snapshot
 * (0x40000000-0x59400000), boot magic (0x5EF7F000) and the scanout buffers (0x60000000+).
 */
#define MON_BASE        0x5A000000u
#define MON_ABT_TOP     (MON_BASE + 0x0F0000u)
#define MON_STACK_TOP   (MON_BASE + 0x100000u)
#define MON_HEAP        (MON_BASE + 0x200000u)
#define MON_HEAP_END    (MON_BASE + 0x400000u)
#define MON_TT          (MON_BASE + 0x400000u)
#define MON_LOG         (MON_BASE + 0x500000u)
#define MON_LOG_SIZE    0x10000u
#define MON_DL          0x5B000000u
#define MON_DL_SIZE     0x01000000u

/* header at MON_BASE (start.S): +4 magic 'XMON', +8 alive counter, +12 state, +16 abort info */
struct mon_hdr {
	uint32_t branch, magic, alive, state;
	uint32_t aborts, dfsr, dfar, und_pc;
};
#define HDR ((volatile struct mon_hdr *)MON_BASE)
