/* Panfrost build of m0xnu's gles_mesa.c: the Lima zero-copy / direct-scanout fast paths are compiled but
 * inert (lima_resource() returns NULL, map_iosurf_zc_va gets no GPU VA from the kernel), so every IOSurface
 * goes through the generic glReadPixels copy path. */
#ifndef EXY_LIMA_COMPAT_H
#define EXY_LIMA_COMPAT_H
#include <stdbool.h>
#include <stdint.h>
struct lima_context;
struct lima_screen;
struct lima_bo { uint32_t va, offset, handle, size, flags; bool cacheable; };
struct lima_level { uint32_t stride, offset; };
struct lima_resource { struct lima_bo *bo; bool tiled; struct lima_level levels[1]; uint32_t reload, bo_gen; };
static inline struct lima_resource *lima_resource(const void *r) { (void)r; return NULL; }
static inline void *lima_bo_map(struct lima_bo *bo) { (void)bo; return NULL; }
static inline void lima_bo_unreference(struct lima_bo *bo) { (void)bo; }
static inline void lima_flush_job_accessing_bo(struct lima_context *c, struct lima_bo *bo, bool w) { (void)c; (void)bo; (void)w; }
static inline struct lima_bo *lima_bo_create_external(struct lima_screen *s, uint32_t va, uint32_t size)
{ (void)s; (void)va; (void)size; return NULL; }
static inline bool lima_bo_wait(struct lima_bo *bo, uint32_t op, uint64_t t) { (void)bo; (void)op; (void)t; return true; }
static inline struct lima_bo *lima_bo_create(struct lima_screen *s, uint32_t size, uint32_t flags)
{ (void)s; (void)size; (void)flags; return NULL; }
static inline uint32_t lima_next_bo_gen(void) { return 0; }
static __thread int lima_force_linear;
static __thread uint32_t lima_external_va;
static __thread int lima_skip_bo_zero;
#endif
