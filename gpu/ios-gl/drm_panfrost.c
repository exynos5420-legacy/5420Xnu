/*
 * libdrm (panfrost uAPI) -> Exynos 5420 Mali-T628 IOAcceleratorES bridge for Mesa Panfrost on iOS 9.
 *
 * Kernel side: xnushim5420/gpu.c, user-client ABI v1. Each client owns one physically contiguous slice
 * that is identity-mapped in GPU address space 0 (GPU VA == PA) and mapped once into this task through
 * IOConnectMapMemory(type 0). BOs are sub-allocated here; a BO's GPU VA is slice_pa + offset and its CPU
 * address is slice_va + offset. Submits are synchronous in the kernel, so every BO and syncobj is idle
 * as soon as DRM_IOCTL_PANFROST_SUBMIT returns.
 */
#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <dlfcn.h>
#include <stdio.h>
#include <stdarg.h>
#include <time.h>
#include <sys/mman.h>
#include <sys/time.h>
#include <pthread.h>
#include <xf86drm.h>
#include "panfrost_drm.h"

#define EXY_FAKE_DRM_FD   999
#define EXY_SEL_INFO      0u
#define EXY_SEL_SUBMIT    1u
#define EXY_SEL_IMPORT    3u
#define EXY_SEL_RELEASE   4u
#define EXY_IMP_FD_BASE   0x3E000000       /* token "dma-buf" fds for imported user memory */
#define EXY_IMP_MMAP_BASE 0x200000000ull   /* fake mmap offsets: base + (idx << 26) */
#define MAX_IMPORTS       256u
#define EXY_SEL_KLOG      2u
#define EXY_MMAP_BASE     0x100000000ull   /* fake mmap offsets: base + BO offset */
#define EXY_EXEC_WINDOW   0x01000000u      /* Midgard: executable BOs must not cross 16 MiB */
#define MAX_BOS           8192u

extern uint32_t mach_task_self_;
extern uint64_t mach_absolute_time(void);
extern int IOConnectMapMemory(uint32_t connect, uint32_t memoryType, uint32_t intoTask,
                              uintptr_t *atAddress, size_t *ofSize, uint32_t options);
extern int IOConnectCallMethod(uint32_t conn, uint32_t sel, const uint64_t *in, uint32_t in_cnt,
                               const void *sin, size_t sin_cnt, uint64_t *out, uint32_t *out_cnt,
                               void *sout, size_t *sout_cnt);
extern void mali_log(const char *fmt, ...);

/* Set by mali_gld.c (gldCreateDevice) before the Panfrost screen is created. */
uint32_t mali_iokit_conn = 0;
uint32_t mali_work_pa = 0;      /* slice PA == GPU VA */
uint32_t mali_work_size = 0;    /* slice size */

/* Raw feature registers from the kernel (struct exy_gpu_params in gpu.c). */
struct exy_gpu_params {
    uint32_t gpu_id, l2_features, core_features, tiler_features, mem_features, mmu_features;
    uint32_t as_present, js_present, shader_present, tiler_present, l2_present, stack_present;
    uint32_t thread_max_threads, thread_max_workgroup_size, thread_max_barrier_size, thread_features;
    uint32_t texture_features[4];
    uint32_t js_features[16];
    uint32_t coherency_features, afbc_features, thread_tls_alloc, nr_core_groups;
    uint32_t pool_gpu_va, slice_size, abi, clock_hz;
};

static pthread_mutex_t drm_mtx = PTHREAD_MUTEX_INITIALIZER;
static struct exy_gpu_params g_params;
static int g_params_ok;
static uintptr_t g_slice_va;
static size_t g_slice_mapped;

struct exy_bo {
    uint32_t handle;     /* 0 = free slot */
    uint32_t off, size;
    uint32_t flags;
    int imp;             /* import index + 1 (0 = pool BO) */
};

/* Imported user memory (IOSurfaces): token fd -> wired pages mapped into the GPU AS by the kernel. */
struct exy_import {
    uintptr_t cpu;
    uint32_t size, gpu_va;
    uint32_t live;       /* token issued */
    uint32_t handle;     /* BO handle once imported, 0 = not yet */
};
static struct exy_import g_imps[MAX_IMPORTS];
extern int IOConnectCallScalarMethod(uint32_t conn, uint32_t sel, const uint64_t *in, uint32_t in_cnt,
                                     uint64_t *out, uint32_t *out_cnt);
static struct exy_bo g_bos[MAX_BOS];
static uint32_t g_handle_gen = 1;
static uint32_t g_jobs, g_job_errs;

/* kern.exylog sysctl (shim, 128-byte records): works before/without an IOAcceleratorES connection. */
extern int sysctlbyname(const char *name, void *oldp, size_t *oldlenp, void *newp, size_t newlen);
void exy_drm_klog(const char *s)
{
    if (!s)
        return;
    size_t n = strlen(s);
    for (size_t o = 0; o < n; o += 120u) {
        char k[128];
        size_t c = n - o < 120u ? n - o : 120u;
        memset(k, 0, sizeof(k));
        memcpy(k, s + o, c);
        (void)sysctlbyname("kern.exylog", 0, 0, k, sizeof(k));
    }
}

static void klogf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void klogf(const char *fmt, ...)
{
    char b[192];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(b, sizeof(b), fmt, ap);
    va_end(ap);
    exy_drm_klog(b);
}

static int ensure_params_locked(void)
{
    if (g_params_ok)
        return 0;
    if (!mali_iokit_conn)
        return -ENODEV;
    uint64_t o[4] = {0};
    uint32_t on = 4;
    size_t pn = sizeof(g_params);
    if (IOConnectCallMethod(mali_iokit_conn, EXY_SEL_INFO, 0, 0, 0, 0, o, &on, &g_params, &pn) != 0 ||
        pn < sizeof(g_params))
        return -EIO;
    mali_work_pa = (uint32_t)o[1];
    mali_work_size = (uint32_t)o[2];
    g_params_ok = 1;
    return 0;
}

static uintptr_t ensure_slice_map_locked(void)
{
    if (g_slice_va)
        return g_slice_va;
    if (!mali_iokit_conn)
        return 0;
    uintptr_t va = 0;
    size_t sz = 0;
    if (IOConnectMapMemory(mali_iokit_conn, 0, mach_task_self_, &va, &sz, 1u /* kIOMapAnywhere */) == 0 && va) {
        g_slice_va = va;
        g_slice_mapped = sz;
        klogf("[pan] slice pa %x mapped at %lx size %lx\n", mali_work_pa, (unsigned long)va, (unsigned long)sz);
    }
    return g_slice_va;
}

/* Debug frame snapshot area (kernel memory type 1, PA 0x58400000, 16 MiB, survives WDT reset). */
void *exy_snap_map(size_t *size)
{
    static uintptr_t va;
    static size_t sz;
    if (!va && mali_iokit_conn &&
        IOConnectMapMemory(mali_iokit_conn, 1, mach_task_self_, &va, &sz, 1u /* kIOMapAnywhere */) != 0)
        va = 0;
    if (size) *size = sz;
    return (void *)va;
}

/* ---- BO sub-allocator: first fit over the slice, 4 KiB granules ---- */

#define MAX_PAGES 65536u                  /* up to 256 MiB slices */
static uint32_t g_pagemap[MAX_PAGES / 32u];  /* 1 = page in use */

static int page_used(uint32_t pg) { return (g_pagemap[pg >> 5] >> (pg & 31u)) & 1u; }

static void pages_mark(uint32_t off, uint32_t size, int used)
{
    for (uint32_t pg = off >> 12, e = (off + size) >> 12; pg < e; pg++) {
        if (used) g_pagemap[pg >> 5] |= 1u << (pg & 31u);
        else      g_pagemap[pg >> 5] &= ~(1u << (pg & 31u));
    }
}

/* First fit; executable BOs may not cross a 16 MiB GPU VA boundary (Midgard 24-bit PC). */
static int find_gap_locked(uint32_t size, int exec, uint32_t *out)
{
    uint32_t npages = mali_work_size >> 12, need = size >> 12, run = 0;
    if (npages > MAX_PAGES) npages = MAX_PAGES;
    for (uint32_t pg = 0; pg < npages; pg++) {
        if (exec && run == 0) {
            uint32_t va = mali_work_pa + (pg << 12);
            if (va / EXY_EXEC_WINDOW != (va + size - 1u) / EXY_EXEC_WINDOW) {
                if (size > EXY_EXEC_WINDOW)
                    return -1;
                uint32_t next = ((va / EXY_EXEC_WINDOW) + 1u) * EXY_EXEC_WINDOW - mali_work_pa;
                pg = (next >> 12) - 1u;
                continue;
            }
        }
        if (page_used(pg)) { run = 0; continue; }
        if (++run == need) {
            *out = (pg + 1u - need) << 12;
            return 0;
        }
    }
    return -1;
}

static void imp_release_locked(int i);
static void bo_free(struct exy_bo *b)
{
    if (b->imp)
        imp_release_locked(b->imp - 1);
    else
        pages_mark(b->off, b->size, 0);
    memset(b, 0, sizeof(*b));
}

static struct exy_bo *bo_get(uint32_t h)
{
    if (!h)
        return NULL;
    struct exy_bo *b = &g_bos[h % MAX_BOS];
    return b->handle == h ? b : NULL;
}

static int bo_create_locked(uint32_t size, uint32_t flags, uint32_t *handle, uint64_t *gpu_va)
{
    size = (size + 0xFFFu) & ~0xFFFu;
    if (!size)
        return -EINVAL;
    uint32_t off;
    if (find_gap_locked(size, !(flags & PANFROST_BO_NOEXEC), &off) != 0) {
        static unsigned oom;
        if (oom++ < 8)
            klogf("[pan] OOM size %x flags %x slice %x\n", size, flags, mali_work_size);
        return -ENOMEM;
    }
    for (unsigned tries = 0; tries < MAX_BOS; tries++) {
        uint32_t h = g_handle_gen++;
        if (!h || (h % MAX_BOS) == 0)
            continue;
        struct exy_bo *b = &g_bos[h % MAX_BOS];
        if (b->handle)
            continue;
        b->handle = h;
        b->off = off;
        b->size = size;
        b->flags = flags;
        pages_mark(off, size, 1);
        *handle = h;
        *gpu_va = (uint64_t)mali_work_pa + off;
        return 0;
    }
    return -ENOSPC;
}

/* ---- libdrm entry points used by Mesa Panfrost ---- */

drmVersionPtr drmGetVersion(int fd)
{
    (void)fd;
    drmVersionPtr v = (drmVersionPtr)calloc(1, sizeof(*v));
    if (!v)
        return NULL;
    v->version_major = 1;
    v->version_minor = 1;   /* no timestamps (1.3), labels (1.4), coherency/WB mmap (1.6) */
    v->name = strdup("panfrost");
    v->name_len = 8;
    v->date = strdup("20261206");
    v->date_len = 8;
    v->desc = strdup("Exynos 5420 Mali-T628 MP6 (iOS 9 shim)");
    v->desc_len = (int)strlen(v->desc);
    return v;
}

void drmFreeVersion(drmVersionPtr v)
{
    if (!v)
        return;
    free(v->name);
    free(v->date);
    free(v->desc);
    free(v);
}

int drmGetDevice2(int fd, uint32_t flags, drmDevicePtr *device)
{
    (void)fd; (void)flags;
    if (!device)
        return -EINVAL;
    drmDevicePtr d = (drmDevicePtr)calloc(1, sizeof(*d));
    if (!d)
        return -ENOMEM;
    d->bustype = DRM_BUS_PLATFORM;
    *device = d;
    return 0;
}

void drmFreeDevice(drmDevicePtr *device)
{
    if (device && *device) {
        free(*device);
        *device = NULL;
    }
}

static int get_param_locked(struct drm_panfrost_get_param *p)
{
    int r = ensure_params_locked();
    if (r)
        return r;
    const struct exy_gpu_params *g = &g_params;
    uint64_t v;
    switch (p->param) {
    case DRM_PANFROST_PARAM_GPU_PROD_ID:            v = g->gpu_id >> 16; break;
    case DRM_PANFROST_PARAM_GPU_REVISION:           v = g->gpu_id & 0xFFFFu; break;
    case DRM_PANFROST_PARAM_SHADER_PRESENT:         v = g->shader_present; break;
    case DRM_PANFROST_PARAM_TILER_PRESENT:          v = g->tiler_present; break;
    case DRM_PANFROST_PARAM_L2_PRESENT:             v = g->l2_present; break;
    case DRM_PANFROST_PARAM_STACK_PRESENT:          v = g->stack_present; break;
    case DRM_PANFROST_PARAM_AS_PRESENT:             v = g->as_present; break;
    case DRM_PANFROST_PARAM_JS_PRESENT:             v = g->js_present; break;
    case DRM_PANFROST_PARAM_L2_FEATURES:            v = g->l2_features; break;
    case DRM_PANFROST_PARAM_CORE_FEATURES:          v = g->core_features; break;
    case DRM_PANFROST_PARAM_TILER_FEATURES:         v = g->tiler_features; break;
    case DRM_PANFROST_PARAM_MEM_FEATURES:           v = g->mem_features; break;
    case DRM_PANFROST_PARAM_MMU_FEATURES:           v = g->mmu_features; break;
    case DRM_PANFROST_PARAM_THREAD_FEATURES:        v = g->thread_features; break;
    case DRM_PANFROST_PARAM_MAX_THREADS:            v = g->thread_max_threads; break;
    case DRM_PANFROST_PARAM_THREAD_MAX_WORKGROUP_SZ: v = g->thread_max_workgroup_size; break;
    case DRM_PANFROST_PARAM_THREAD_MAX_BARRIER_SZ:  v = g->thread_max_barrier_size; break;
    case DRM_PANFROST_PARAM_COHERENCY_FEATURES:     v = g->coherency_features; break;
    case DRM_PANFROST_PARAM_NR_CORE_GROUPS:         v = g->nr_core_groups; break;
    case DRM_PANFROST_PARAM_THREAD_TLS_ALLOC:       v = g->thread_tls_alloc; break;
    case DRM_PANFROST_PARAM_AFBC_FEATURES:          v = g->afbc_features; break;
    default:
        if (p->param >= DRM_PANFROST_PARAM_TEXTURE_FEATURES0 && p->param <= DRM_PANFROST_PARAM_TEXTURE_FEATURES3) {
            v = g->texture_features[p->param - DRM_PANFROST_PARAM_TEXTURE_FEATURES0];
            break;
        }
        if (p->param >= DRM_PANFROST_PARAM_JS_FEATURES0 && p->param <= DRM_PANFROST_PARAM_JS_FEATURES15) {
            v = g->js_features[p->param - DRM_PANFROST_PARAM_JS_FEATURES0];
            break;
        }
        return -EINVAL;
    }
    p->value = v;
    return 0;
}

static int submit_locked(const struct drm_panfrost_submit *s)
{
    uint32_t in[3] = { (uint32_t)s->jc, (uint32_t)(s->jc >> 32), s->requirements };
    uint64_t st = 0xEEEEu;
    uint32_t n = 1;
    int kr = IOConnectCallMethod(mali_iokit_conn, EXY_SEL_SUBMIT, 0, 0, in, sizeof(in), &st, &n, 0, 0);
    g_jobs++;
    if (kr != 0 || st != 0) {
        if (g_job_errs++ < 16)
            klogf("[pan] submit jc %llx req %x -> kr %x status %llx\n", (unsigned long long)s->jc,
                  s->requirements, kr, (unsigned long long)st);
        /* Mesa treats a failed submit as fatal for the batch only; report EIO */
        return kr != 0 ? -EIO : 0;
    }
    return 0;
}

int drmIoctl(int fd, unsigned long request, void *arg)
{
    if (fd != EXY_FAKE_DRM_FD) {
        errno = EBADF;
        return -1;
    }
    int r = 0;
    pthread_mutex_lock(&drm_mtx);
    switch (request) {
    case DRM_IOCTL_PANFROST_GET_PARAM:
        r = get_param_locked((struct drm_panfrost_get_param *)arg);
        break;
    case DRM_IOCTL_PANFROST_CREATE_BO: {
        struct drm_panfrost_create_bo *c = arg;
        if ((r = ensure_params_locked()) != 0)
            break;
        uint64_t va = 0;
        r = bo_create_locked(c->size, c->flags, &c->handle, &va);
        if (!r) {
            c->size = (c->size + 0xFFFu) & ~0xFFFu;
            c->offset = va;
            /* Linux panfrost hands out zeroed shmem; sub-allocated slice memory may be dirty. */
            uintptr_t base = ensure_slice_map_locked();
            if (base)
                memset((void *)(base + (uintptr_t)(va - mali_work_pa)), 0, c->size);
        }
        break;
    }
    case DRM_IOCTL_PANFROST_GET_BO_OFFSET: {
        struct drm_panfrost_get_bo_offset *o = arg;
        struct exy_bo *b = bo_get(o->handle);
        if (!b) { r = -ENOENT; break; }
        o->offset = b->imp ? (uint64_t)g_imps[b->imp - 1].gpu_va : (uint64_t)mali_work_pa + b->off;
        break;
    }
    case DRM_IOCTL_PANFROST_MMAP_BO: {
        struct drm_panfrost_mmap_bo *m = arg;
        struct exy_bo *b = bo_get(m->handle);
        if (!b) { r = -ENOENT; break; }
        m->offset = b->imp ? EXY_IMP_MMAP_BASE + ((uint64_t)(b->imp - 1) << 26) : EXY_MMAP_BASE + b->off;
        break;
    }
    case DRM_IOCTL_PANFROST_WAIT_BO:     /* submits are synchronous */
    case DRM_IOCTL_PANFROST_SYNC_BO:     /* write-combined mapping, nothing to sync */
    case DRM_IOCTL_PANFROST_SET_LABEL_BO:
    case DRM_IOCTL_PANFROST_JM_CTX_DESTROY:
        break;
    case DRM_IOCTL_PANFROST_MADVISE: {
        struct drm_panfrost_madvise *m = arg;
        m->retained = 1;
        break;
    }
    case DRM_IOCTL_PANFROST_JM_CTX_CREATE: {
        struct drm_panfrost_jm_ctx_create *c = arg;
        c->handle = 1;
        break;
    }
    case DRM_IOCTL_PANFROST_SUBMIT:
        r = submit_locked((const struct drm_panfrost_submit *)arg);
        break;
    case DRM_IOCTL_GEM_CLOSE: {
        struct drm_gem_close *g = arg;
        struct exy_bo *b = bo_get(g->handle);
        if (b) bo_free(b);
        break;
    }
    default:
        r = -ENOTTY;
        break;
    }
    pthread_mutex_unlock(&drm_mtx);
    if (r) {
        errno = -r;
        return -1;
    }
    return 0;
}

int drmCloseBufferHandle(int fd, uint32_t handle)
{
    (void)fd;
    pthread_mutex_lock(&drm_mtx);
    struct exy_bo *b = bo_get(handle);
    if (b)
        bo_free(b);
    pthread_mutex_unlock(&drm_mtx);
    return 0;
}

void *mmap(void *addr, size_t len, int prot, int flags, int fd, off_t offset)
{
    if (fd == EXY_FAKE_DRM_FD && (uint64_t)offset >= EXY_IMP_MMAP_BASE) {
        uint64_t o = (uint64_t)offset - EXY_IMP_MMAP_BASE;
        uint32_t i = (uint32_t)(o >> 26), within = (uint32_t)(o & 0x3FFFFFFu);
        if (i < MAX_IMPORTS && g_imps[i].handle && within + len <= g_imps[i].size)
            return (void *)(g_imps[i].cpu + within);
        errno = EINVAL;
        return MAP_FAILED;
    }
    if (fd == EXY_FAKE_DRM_FD) {
        pthread_mutex_lock(&drm_mtx);
        uintptr_t base = ensure_slice_map_locked();
        pthread_mutex_unlock(&drm_mtx);
        uint64_t o = (uint64_t)offset;
        if (!base || o < EXY_MMAP_BASE || o - EXY_MMAP_BASE + len > g_slice_mapped) {
            errno = EINVAL;
            return MAP_FAILED;
        }
        return (void *)(base + (size_t)(o - EXY_MMAP_BASE));
    }
    typedef void *(*mmap_fn)(void *, size_t, int, int, int, off_t);
    static mmap_fn real_mmap;
    if (!real_mmap)
        real_mmap = (mmap_fn)dlsym(RTLD_NEXT, "mmap");
    return real_mmap ? real_mmap(addr, len, prot, flags, fd, offset) : MAP_FAILED;
}

int munmap(void *addr, size_t len)
{
    uintptr_t p = (uintptr_t)addr;
    if (g_slice_va && p >= g_slice_va && p < g_slice_va + g_slice_mapped)
        return 0;
    for (uint32_t i = 0; i < MAX_IMPORTS; i++)   /* imported memory belongs to its IOSurface */
        if (g_imps[i].live && p >= g_imps[i].cpu && p < g_imps[i].cpu + g_imps[i].size)
            return 0;
    typedef int (*munmap_fn)(void *, size_t);
    static munmap_fn real_munmap;
    if (!real_munmap)
        real_munmap = (munmap_fn)dlsym(RTLD_NEXT, "munmap");
    return real_munmap ? real_munmap(addr, len) : -1;
}

/* ---- syncobjs: every submit has completed when the ioctl returns ---- */
int drmSyncobjCreate(int fd, uint32_t flags, uint32_t *handle) { (void)fd; (void)flags; if (handle) *handle = 1; return 0; }
int drmSyncobjDestroy(int fd, uint32_t handle) { (void)fd; (void)handle; return 0; }
int drmSyncobjWait(int fd, uint32_t *handles, unsigned num_handles, int64_t timeout_nsec, unsigned flags,
                   uint32_t *first_signaled)
{
    (void)fd; (void)handles; (void)num_handles; (void)timeout_nsec; (void)flags;
    if (first_signaled) *first_signaled = 0;
    return 0;
}
int drmSyncobjReset(int fd, const uint32_t *handles, uint32_t count) { (void)fd; (void)handles; (void)count; return 0; }
int drmSyncobjSignal(int fd, const uint32_t *handles, uint32_t count) { (void)fd; (void)handles; (void)count; return 0; }
int drmSyncobjTimelineWait(int fd, uint32_t *handles, uint64_t *points, unsigned num_handles, int64_t timeout_nsec,
                           unsigned flags, uint32_t *first_signaled)
{
    (void)fd; (void)handles; (void)points; (void)num_handles; (void)timeout_nsec; (void)flags;
    if (first_signaled) *first_signaled = 0;
    return 0;
}
int drmSyncobjTransfer(int fd, uint32_t dst, uint64_t dst_point, uint32_t src, uint64_t src_point, uint32_t flags)
{ (void)fd; (void)dst; (void)dst_point; (void)src; (void)src_point; (void)flags; return 0; }
int drmSyncobjImportSyncFile(int fd, uint32_t handle, int sync_file_fd) { (void)fd; (void)handle; (void)sync_file_fd; return 0; }
int drmSyncobjExportSyncFile(int fd, uint32_t handle, int *sync_file_fd)
{
    (void)fd; (void)handle;
    if (sync_file_fd) *sync_file_fd = -1;
    return 0;
}
int drmSyncobjHandleToFD(int fd, uint32_t handle, int *obj_fd) { (void)fd; (void)handle; if (obj_fd) *obj_fd = -1; return -ENOSYS; }
int drmSyncobjFDToHandle(int fd, int obj_fd, uint32_t *handle) { (void)fd; (void)obj_fd; if (handle) *handle = 0; return -ENOSYS; }
int drmPrimeHandleToFD(int fd, uint32_t handle, uint32_t flags, int *prime_fd)
{ (void)fd; (void)handle; (void)flags; if (prime_fd) *prime_fd = -1; return -ENOSYS; }
/* Token fd for [cpu, cpu+size) (page aligned, wired: IOSurface memory). The GPU mapping is
 * created by drmPrimeFDToHandle and dropped when the BO handle is closed. -1 on failure. */
int exy_import_fd(void *cpu, uint32_t size)
{
    if (!cpu || ((uintptr_t)cpu & 0xFFFu) || !size)
        return -1;
    size = (size + 0xFFFu) & ~0xFFFu;
    pthread_mutex_lock(&drm_mtx);
    int r = -1;
    for (uint32_t i = 0; i < MAX_IMPORTS; i++)
        if (!g_imps[i].live) {
            g_imps[i] = (struct exy_import){ .cpu = (uintptr_t)cpu, .size = size, .live = 1 };
            r = EXY_IMP_FD_BASE + (int)i;
            break;
        }
    pthread_mutex_unlock(&drm_mtx);
    return r;
}

/* Drop a token that never got imported (import failed / not used). */
void exy_import_fd_close(int tfd)
{
    uint32_t i = (uint32_t)(tfd - EXY_IMP_FD_BASE);
    if (tfd < EXY_IMP_FD_BASE || i >= MAX_IMPORTS)
        return;
    pthread_mutex_lock(&drm_mtx);
    if (g_imps[i].live && !g_imps[i].handle)
        memset(&g_imps[i], 0, sizeof(g_imps[i]));
    pthread_mutex_unlock(&drm_mtx);
}

static void imp_release_locked(int i)
{
    struct exy_import *im = &g_imps[i];
    if (im->gpu_va) {
        uint64_t in[1] = { im->gpu_va };
        uint32_t n = 0;
        (void)IOConnectCallScalarMethod(mali_iokit_conn, EXY_SEL_RELEASE, in, 1, 0, &n);
    }
    memset(im, 0, sizeof(*im));
}

int drmPrimeFDToHandle(int fd, int prime_fd, uint32_t *handle)
{
    (void)fd;
    uint32_t i = (uint32_t)(prime_fd - EXY_IMP_FD_BASE);
    if (prime_fd < EXY_IMP_FD_BASE || i >= MAX_IMPORTS)
        return -EINVAL;
    pthread_mutex_lock(&drm_mtx);
    struct exy_import *im = &g_imps[i];
    int r = -EINVAL;
    if (im->live && im->handle) {           /* same token imported twice: same BO */
        *handle = im->handle;
        r = 0;
    } else if (im->live) {
        /* IOSurface pages are wired but only enter this task's pmap on first touch:
         * fault every page in so the kernel's pmap_find_phys sees them */
        for (uint32_t o = 0; o < im->size; o += 0x1000u)
            (void)((volatile const uint8_t *)im->cpu)[o];
        uint64_t in[2] = { im->cpu, im->size }, out[1] = { 0 };
        uint32_t n = 1;
        int kr = IOConnectCallScalarMethod(mali_iokit_conn, EXY_SEL_IMPORT, in, 2, out, &n);
        if (kr != 0 || !out[0]) {
            static unsigned nerr;
            if (nerr++ < 8)
                klogf("[pan] import %lx+%x failed kr=%x\n", (unsigned long)im->cpu, im->size, kr);
            r = -ENOMEM;
        } else {
            im->gpu_va = (uint32_t)out[0];
            for (unsigned tries = 0; tries < MAX_BOS; tries++) {
                uint32_t h = g_handle_gen++;
                if (!h || (h % MAX_BOS) == 0)
                    continue;
                struct exy_bo *b = &g_bos[h % MAX_BOS];
                if (b->handle)
                    continue;
                b->handle = h;
                b->size = im->size;
                b->flags = PANFROST_BO_NOEXEC;
                b->imp = (int)i + 1;
                im->handle = h;
                *handle = h;
                r = 0;
                break;
            }
            if (r)
                imp_release_locked((int)i);
        }
    }
    pthread_mutex_unlock(&drm_mtx);
    return r;
}

off_t lseek(int fd, off_t off, int whence)
{
    uint32_t i = (uint32_t)(fd - EXY_IMP_FD_BASE);
    if (fd >= EXY_IMP_FD_BASE && i < MAX_IMPORTS) {
        if (!g_imps[i].live) { errno = EBADF; return -1; }
        return whence == SEEK_END ? (off_t)g_imps[i].size + off : off;
    }
    typedef off_t (*lseek_fn)(int, off_t, int);
    static lseek_fn real_lseek;
    if (!real_lseek)
        real_lseek = (lseek_fn)dlsym(RTLD_NEXT, "lseek");
    return real_lseek ? real_lseek(fd, off, whence) : -1;
}

uint32_t exy_drm_job_count(void) { return g_jobs; }

/* ---- iOS 9 libc gaps (clock_gettime is iOS 10+, open_memstream iOS 11+) ---- */
int clock_gettime(clockid_t clk_id, struct timespec *tp)
{
    if (!tp) {
        errno = EINVAL;
        return -1;
    }
    if (clk_id != CLOCK_REALTIME) {
        uint64_t ticks = mach_absolute_time();          /* 24 MHz timebase */
        tp->tv_sec = (time_t)(ticks / 24000000ULL);
        tp->tv_nsec = (long)(((ticks % 24000000ULL) * 1000ULL) / 24ULL);
        return 0;
    }
    struct timeval tv;
    if (gettimeofday(&tv, NULL) != 0)
        return -1;
    tp->tv_sec = tv.tv_sec;
    tp->tv_nsec = tv.tv_usec * 1000L;
    return 0;
}

FILE *open_memstream(char **bufp, size_t *sizep)
{
    (void)bufp; (void)sizep;
    errno = ENOSYS;
    return NULL;
}

/* Mach-O has no NT_GNU_BUILD_ID; Mesa's disk cache is disabled, but util still references these. */
static const uint8_t exy_build_id[20] = { 'e', 'x', 'y', 'p', 'a', 'n', 'f', 'r', 'o', 's',
                                          't', 'i', 'o', 's', '9', 't', '6', '2', '8', 0 };
const void *build_id_find_nhdr_for_addr(const void *a) { (void)a; return exy_build_id; }
unsigned build_id_length(const void *note) { return note ? sizeof(exy_build_id) : 0; }
const uint8_t *build_id_data(const void *note) { return (const uint8_t *)note; }

void util_streaming_load_memcpy(void *dst, void *src, size_t len) { memcpy(dst, src, len); }

/* Zig/Clang libc++ inline namespace -> iOS 9 libc++.1 (__1). */
extern size_t _ZNSt3__112__next_primeEm(size_t n);
extern void   _ZNSt3__15mutex4lockEv(void *m);
extern void   _ZNSt3__15mutex6unlockEv(void *m);
extern void   _ZNSt3__15mutexD1Ev(void *m);
size_t _ZNSt21_LIBCPP_ABI_NAMESPACE12__next_primeEm(size_t n) { return _ZNSt3__112__next_primeEm(n); }
void   _ZNSt21_LIBCPP_ABI_NAMESPACE5mutex4lockEv(void *m)      { _ZNSt3__15mutex4lockEv(m); }
void   _ZNSt21_LIBCPP_ABI_NAMESPACE5mutex6unlockEv(void *m)    { _ZNSt3__15mutex6unlockEv(m); }
void   _ZNSt21_LIBCPP_ABI_NAMESPACE5mutexD1Ev(void *m)         { _ZNSt3__15mutexD1Ev(m); }

/* ---- symbols m0xnu's gles_mesa.c expects from its Lima backend ---- */
int g_mali_bench_en;
uint32_t lima_stat_jobs, lima_stat_reloads, lima_stat_reload_skips;
void mali_wait_idle(void) {}                       /* submits are synchronous */
void mali_wait_seq(uint32_t target_seq) { (void)target_seq; }
uint32_t mali_get_last_enq_seq(void) { return g_jobs; }
void mali_zero_wc(void *dst, size_t n) { memset(dst, 0, n); }

/* ---- mesa-rt (exynos-woa) hooks referenced by the Panfrost driver ---- */
void malikm_tlog(const char *fmt, ...)
{
    char b[192];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(b, sizeof(b) - 2, fmt, ap);
    va_end(ap);
    strcat(b, "\n");
    exy_drm_klog(b);
}
void umd_section_ns(const char *name, long long ns) { (void)name; (void)ns; }
/* renderonly is never set up (no KMS device); kept only to satisfy pan_resource.c references. */
void *renderonly_create_gpu_import_for_resource(void *rsc, void *ro, void *out_handle)
{ (void)rsc; (void)ro; (void)out_handle; return NULL; }
void renderonly_scanout_destroy(void *scanout, void *ro) { (void)scanout; (void)ro; }

extern const char *getprogname(void);
extern int getpid(void);
__attribute__((constructor))
static void exy_gl_loaded(void)
{
    klogf("[gl] bundle loaded pid=%d %s\n", getpid(), getprogname());
}
