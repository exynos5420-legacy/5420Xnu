/*
 * exytouchd: Galaxy Tab S 10.5 (chagallte) touch -> iOS HID bridge.
 * Polls the shim's sysctl "kern.exytouch" (fingers in 2560x1600 landscape panel pixels) and dispatches digitizer hand/finger events into backboardd, using a registered
 * IOHIDUserDevice (built-in, display-integrated multitouch) as the sender.
 * Event construction follows m0xnu's ExyTouchd.
 */
#include <stdint.h>
#include <stddef.h>

typedef uint32_t mach_port_t;
typedef uint32_t io_service_t;
typedef int32_t kern_return_t;
typedef const void *CFTypeRef;
typedef void *CFMutableDictionaryRef;

extern mach_port_t kIOMasterPortDefault;
extern uint64_t mach_absolute_time(void);
extern void *IOServiceMatching(const char *name);
extern io_service_t IOServiceGetMatchingService(mach_port_t master, void *matching);
extern kern_return_t IOObjectRelease(io_service_t obj);
extern kern_return_t IORegistryEntryGetRegistryEntryID(io_service_t entry, uint64_t *entryID);
extern void *IOHIDUserDeviceCreate(CFTypeRef allocator, CFTypeRef properties);
extern void *IOHIDEventSystemClientCreate(CFTypeRef allocator);
extern void *IOHIDEventSystemClientCreateWithType(CFTypeRef allocator, int type, CFTypeRef attrs);
extern int IOHIDUserDeviceHandleReport(void *dev, const uint8_t *report, long len);
extern void IOHIDEventSystemClientDispatchEvent(void *client, CFTypeRef event);
extern CFTypeRef IOHIDEventCreateDigitizerEvent(CFTypeRef alloc, uint64_t ts, uint32_t type, uint32_t index,
    uint32_t identity, uint32_t eventMask, uint32_t buttonMask, float x, float y, float z,
    float tipPressure, float barrelPressure, uint32_t range, uint32_t touch, uint32_t options);
extern CFTypeRef IOHIDEventCreateDigitizerFingerEvent(CFTypeRef alloc, uint64_t ts, uint32_t index,
    uint32_t identity, uint32_t eventMask, float x, float y, float z, float tipPressure, float twist,
    uint32_t range, uint32_t touch, uint32_t options);
extern CFTypeRef IOHIDEventCreateKeyboardEvent(CFTypeRef alloc, uint64_t ts, uint32_t usagePage,
    uint32_t usage, uint32_t down, uint32_t options);
extern void IOHIDEventAppendEvent(CFTypeRef parent, CFTypeRef child, uint32_t options);
extern void IOHIDEventSetIntegerValue(CFTypeRef event, uint32_t field, long value);
extern void IOHIDEventSetSenderID(CFTypeRef event, uint64_t senderID);

extern const CFTypeRef kCFBooleanTrue;
extern const void *kCFTypeDictionaryKeyCallBacks;
extern const void *kCFTypeDictionaryValueCallBacks;
extern CFMutableDictionaryRef CFDictionaryCreateMutable(CFTypeRef alloc, long cap, const void *kcb, const void *vcb);
extern void CFDictionarySetValue(CFMutableDictionaryRef dict, const void *k, const void *v);
extern CFTypeRef CFDataCreate(CFTypeRef alloc, const uint8_t *bytes, long len);
extern CFTypeRef CFStringCreateWithCString(CFTypeRef alloc, const char *cstr, uint32_t enc);
extern CFTypeRef CFNumberCreate(CFTypeRef alloc, long type, const void *val);
extern void CFRelease(CFTypeRef cf);

extern int open(const char *p, int flags, ...);
extern long write(int fd, const void *buf, size_t n);
extern int usleep(uint32_t us);
extern int snprintf(char *buf, size_t sz, const char *fmt, ...);
extern int fork(void);
extern int setsid(void);
extern void _exit(int);
extern int sysctlbyname(const char *name, void *oldp, size_t *oldlenp, void *newp, size_t newlen);

#define kCFStringEncodingUTF8 0x08000100u
#define kCFNumberSInt32Type   3L
#define NF                    5u
#define IOS_W                 2560.0f
#define IOS_H                 1600.0f

#define kIOHIDDigitizerTransducerTypeHand          3u
#define kIOHIDDigitizerEventRange                  (1u << 0)
#define kIOHIDDigitizerEventTouch                  (1u << 1)
#define kIOHIDDigitizerEventPosition               (1u << 2)
#define kIOHIDDigitizerEventIdentity               (1u << 5)
#define kIOHIDEventFieldDigitizerCollection        0x000b0016u
#define kIOHIDEventFieldDigitizerChildEventMask    0x000b0018u
#define kIOHIDEventFieldDigitizerIsDisplayIntegrated 0x000b0019u

struct exy_finger { uint8_t id, down; uint16_t x, y, pad; };
struct exy_touch_state { uint32_t seq, chip, buttons, count; struct exy_finger f[NF]; };

/* Multitouch digitizer, X 0..2559, Y 0..1599 */
#define FINGER_DESC \
    0x05, 0x0D, 0x09, 0x22, 0xA1, 0x02, \
    0x09, 0x42, 0x09, 0x32, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x02, 0x81, 0x02, \
    0x75, 0x06, 0x95, 0x01, 0x81, 0x03, \
    0x09, 0x51, 0x75, 0x08, 0x95, 0x01, 0x25, 0x7F, 0x81, 0x02, \
    0x05, 0x01, 0x09, 0x30, 0x15, 0x00, 0x26, 0xFF, 0x09, 0x75, 0x10, 0x95, 0x01, 0x81, 0x02, \
    0x09, 0x31, 0x26, 0x3F, 0x06, 0x81, 0x02, \
    0xC0
static const uint8_t kHidDesc[] = {
    0x05, 0x0D, 0x09, 0x04, 0xA1, 0x01, 0x85, 0x01,
    FINGER_DESC, FINGER_DESC, FINGER_DESC, FINGER_DESC, FINGER_DESC,
    0x05, 0x0D, 0x09, 0x54, 0x15, 0x00, 0x25, 0x05, 0x75, 0x08, 0x95, 0x01, 0x81, 0x02,
    0xC0,
    0x05, 0x0C, 0x09, 0x01, 0xA1, 0x01, 0x85, 0x02,
    0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x04,
    0x09, 0x40, 0x09, 0x30, 0x09, 0xE9, 0x09, 0xEA, 0x81, 0x02,
    0x75, 0x04, 0x95, 0x01, 0x81, 0x03,
    0xC0,
    0x05, 0x0D, 0x09, 0x0C, 0xA1, 0x01, 0x85, 0x03,
    0x06, 0x00, 0xFF, 0x09, 0x01, 0x15, 0x00, 0x26, 0xFF, 0x00, 0x75, 0x08, 0x95, 0x01, 0x81, 0x02,
    0xC0
};

extern int proc_listallpids(void *buf, int bufsize);
extern int proc_name(int pid, void *buf, uint32_t size);
static void dlog(const char *s);
extern void *SCDynamicStoreCreate(void *alloc, void *name, void *callout, void *ctx);
extern void *SCDynamicStoreCopyKeyList(void *store, void *pattern);
extern long CFArrayGetCount(void *a);
extern void *CFArrayGetValueAtIndex(void *a, long i);
extern unsigned char CFStringGetCString(void *s, char *buf, long size, unsigned int enc);
/* "[sc] key" lines: what configd published under State:/Network/Interface (Wi-Fi bring-up aid) */
struct ifaddrs_ { struct ifaddrs_ *next; char *name; unsigned int flags; struct { unsigned char len, family; } *addr; };
extern int getifaddrs(struct ifaddrs_ **out);
extern void freeifaddrs(struct ifaddrs_ *a);
extern int bootstrap_look_up(unsigned int bp, const char *name, unsigned int *sp);
extern unsigned int bootstrap_port;
extern uint32_t mach_task_self_;

extern int task_get_special_port(unsigned int task, int which, unsigned int *port);
static void log_bootstrap(void)
{
    unsigned int sp = 0, bp2 = 0;
    int r = bootstrap_look_up(bootstrap_port, "com.apple.iohideventsystem", &sp);
    unsigned int sp2 = 0;
    int r2 = bootstrap_look_up(bootstrap_port, "com.apple.SystemConfiguration.configd", &sp2);
    int r3 = task_get_special_port(mach_task_self_, 4 /* TASK_BOOTSTRAP_PORT */, &bp2);
    char b[120];
    snprintf(b, sizeof(b), "[bs] bp=0x%x/0x%x(%d) hid=%d/0x%x configd=%d/0x%x\n", bootstrap_port, bp2, r3, r, sp, r2, sp2);
    dlog(b);
}
extern int strcmp(const char *a, const char *b);
extern int task_for_pid(uint32_t self, int pid, uint32_t *task);
extern int task_set_special_port(uint32_t task, int which, uint32_t port);
/* keybagX boot tasks run without a bootstrap port: no mach service (backboardd's HID event system, configd)
 * is reachable. Take backboardd's (task_for_pid-allow) and make it ours. 1 = we have one now. */
static int adopt_bootstrap(void)
{
    if (bootstrap_port) return 1;
    static int pids[400];
    int n = proc_listallpids(pids, sizeof(pids));
    for (int i = 0; i < n && i < 400; i++) {
        char nm[32];
        if (proc_name(pids[i], nm, sizeof(nm)) <= 0) continue;
        if (strcmp(nm, "backboardd") && strcmp(nm, "SpringBoard")) continue;
        uint32_t task = 0, bp = 0;
        int r1 = task_for_pid(mach_task_self_, pids[i], &task);
        int r2 = r1 ? -1 : task_get_special_port(task, 4, &bp);
        char b[100];
        snprintf(b, sizeof(b), "[bs] %s pid %d: tfp %d gsp %d bp 0x%x\n", nm, pids[i], r1, r2, bp);
        dlog(b);
        if (bp) {
            task_set_special_port(mach_task_self_, 4, bp);
            bootstrap_port = bp;
            return 1;
        }
    }
    return 0;
}
static int hid_service_reachable(void)
{
    static int ok;
    if (!ok && bootstrap_port) {
        unsigned int sp = 0;
        ok = bootstrap_look_up(bootstrap_port, "com.apple.iohideventsystem", &sp) == 0 && sp != 0;
    }
    return ok;
}
static void log_ifs(void)
{
    struct ifaddrs_ *a = 0, *p;
    char b[120]; unsigned o = 0;
    if (getifaddrs(&a) != 0) { dlog("[if] getifaddrs failed\n"); return; }
    o = (unsigned)snprintf(b, sizeof(b), "[if]");
    for (p = a; p && o < 100u; p = p->next)
        if (p->addr && p->addr->family == 18 /* AF_LINK */)
            o += (unsigned)snprintf(b + o, sizeof(b) - o, " %s/%x", p->name, p->flags);
    snprintf(b + o, sizeof(b) - o, "\n");
    dlog(b);
    freeifaddrs(a);
}
static void log_sc_keys(void)
{
    void *name = CFStringCreateWithCString(0, "exytouchd", kCFStringEncodingUTF8);
    void *st = SCDynamicStoreCreate(0, name, 0, 0);
    void *pat = CFStringCreateWithCString(0, "State:/Network/Interface.*", kCFStringEncodingUTF8);
    void *keys = st ? SCDynamicStoreCopyKeyList(st, pat) : 0;
    char b[128];
    long n = keys ? CFArrayGetCount(keys) : -1;
    snprintf(b, sizeof(b), "[sc] store=%p keys=%ld\n", st, n);
    dlog(b);
    for (long i = 0; i < n && i < 30; i++) {
        char k[100];
        if (CFStringGetCString(CFArrayGetValueAtIndex(keys, i), k, sizeof(k), kCFStringEncodingUTF8)) {
            snprintf(b, sizeof(b), "[sc] %s\n", k);
            dlog(b);
        }
    }
    if (keys) CFRelease(keys);
    if (st) CFRelease(st);
    CFRelease(pat); CFRelease(name);
}
static void dlog(const char *s);
/* once a minute: "[ps] name name ..." lines into the kernel log (cpu1mon dump) */
static void log_procs(void)
{
    static int pids[400];
    int n = proc_listallpids(pids, sizeof(pids));
    char line[120]; unsigned o = 0;
    line[0] = 0;
    for (int i = 0; i < n && i < 400; i++) {
        char nm[32];
        if (proc_name(pids[i], nm, sizeof(nm)) <= 0) continue;
        unsigned l = 0; while (nm[l]) l++;
        if (o + l + 2 > 100u) { line[o++] = '\n'; line[o] = 0; dlog(line); o = 0; }
        if (!o) { const char *h = "[ps]"; while (*h) line[o++] = *h++; }
        line[o++] = ' ';
        for (unsigned k = 0; k < l; k++) line[o++] = nm[k];
        line[o] = 0;
    }
    if (o) { line[o++] = '\n'; line[o] = 0; dlog(line); }
}
static void dlog(const char *s)
{
    size_t n = 0;
    while (s[n]) n++;
    /* no /dev/console: nothing drains it here, writes block forever */
    char k[128];
    for (size_t i = 0; i < sizeof(k); i++) k[i] = i < n && i < sizeof(k) - 1 ? s[i] : 0;
    (void)sysctlbyname("kern.exylog", 0, 0, k, sizeof(k));
}

static void dset(CFMutableDictionaryRef d, const char *key, CFTypeRef v)
{
    CFTypeRef k = CFStringCreateWithCString(0, key, kCFStringEncodingUTF8);
    CFDictionarySetValue(d, k, v);
    CFRelease(k);
}
static void dset_i32(CFMutableDictionaryRef d, const char *key, int32_t v)
{
    CFTypeRef n = CFNumberCreate(0, kCFNumberSInt32Type, &v);
    dset(d, key, n);
    CFRelease(n);
}
static void dset_str(CFMutableDictionaryRef d, const char *key, const char *val)
{
    CFTypeRef v = CFStringCreateWithCString(0, val, kCFStringEncodingUTF8);
    dset(d, key, v);
    CFRelease(v);
}

static uint64_t g_sender = 0x8000000817319372ULL;

static void *create_hid_device(void)
{
    CFMutableDictionaryRef p = CFDictionaryCreateMutable(0, 0, &kCFTypeDictionaryKeyCallBacks,
                                                         &kCFTypeDictionaryValueCallBacks);
    CFTypeRef desc = CFDataCreate(0, kHidDesc, (long)sizeof(kHidDesc));
    dset(p, "ReportDescriptor", desc);
    CFRelease(desc);
    dset_str(p, "Product", "Exynos MultiTouch");
    dset_str(p, "Transport", "I2C");
    dset_i32(p, "VendorID", 0x05AC);
    dset_i32(p, "ProductID", 0x0201);
    dset_i32(p, "PrimaryUsagePage", 0x0D);
    dset_i32(p, "PrimaryUsage", 0x04);
    dset_i32(p, "ReportInterval", 16666);
    dset(p, "Built-In", kCFBooleanTrue);
    dset(p, "DisplayIntegrated", kCFBooleanTrue);
    void *dev = IOHIDUserDeviceCreate(0, p);
    CFRelease(p);
    return dev;
}

static void resolve_sender(void)
{
    uint64_t id = 0;
    io_service_t s = IOServiceGetMatchingService(kIOMasterPortDefault, IOServiceMatching("IOHIDEventDriver"));
    if (!s)
        s = IOServiceGetMatchingService(kIOMasterPortDefault, IOServiceMatching("IOHIDUserDevice"));
    if (s) {
        IORegistryEntryGetRegistryEntryID(s, &id);
        IOObjectRelease(s);
    }
    if (id)
        g_sender = id;
    char b[96];
    snprintf(b, sizeof(b), "[exytouchd] sender 0x%llx\n", (unsigned long long)g_sender);
    dlog(b);
}

static void dispatch_buttons(void *client, uint32_t prev, uint32_t cur)
{
    static const uint32_t usage[4] = { 0x40u, 0x30u, 0xE9u, 0xEAu };   /* Home, Power, Vol+, Vol- */
    uint32_t diff = prev ^ cur;
    if (!diff) return;
    uint64_t ts = mach_absolute_time();
    for (unsigned i = 0; i < 4; i++) {
        if (!(diff & (1u << i))) continue;
        CFTypeRef ev = IOHIDEventCreateKeyboardEvent(0, ts, 0x0Cu, usage[i], (cur >> i) & 1u, 0);
        if (ev) {
            IOHIDEventSetSenderID(ev, g_sender);
            IOHIDEventSystemClientDispatchEvent(client, ev);
            CFRelease(ev);
        }
    }
}

static void dispatch_touch(void *client, const struct exy_touch_state *pv, const struct exy_touch_state *cu)
{
    uint32_t any_down = 0, changed = 0, have = 0, hmask = 0;
    float hx = 0, hy = 0;
    for (unsigned i = 0; i < NF; i++) {
        const struct exy_finger *pf = &pv->f[i], *cf = &cu->f[i];
        if (cf->down) {
            if (!have) { hx = cf->x / IOS_W; hy = cf->y / IOS_H; have = 1; }
            any_down = 1;
        } else if (pf->down && !have) {
            hx = pf->x / IOS_W; hy = pf->y / IOS_H; have = 1;
        }
        if (cf->down != pf->down) {
            hmask |= kIOHIDDigitizerEventRange | kIOHIDDigitizerEventTouch |
                     (cf->down ? (kIOHIDDigitizerEventPosition | kIOHIDDigitizerEventIdentity) : 0u);
            changed = 1;
        } else if (cf->down && (cf->x != pf->x || cf->y != pf->y)) {
            hmask |= kIOHIDDigitizerEventPosition;
            changed = 1;
        }
    }
    if (!changed) return;
    uint64_t ts = mach_absolute_time();
    CFTypeRef hand = IOHIDEventCreateDigitizerEvent(0, ts, kIOHIDDigitizerTransducerTypeHand, 0, 0, hmask, 0,
                                                    hx, hy, 0, 0, 0, any_down, any_down, 0);
    if (!hand) return;
    IOHIDEventSetIntegerValue(hand, kIOHIDEventFieldDigitizerCollection, 1);
    IOHIDEventSetIntegerValue(hand, kIOHIDEventFieldDigitizerChildEventMask, (long)hmask);
    IOHIDEventSetIntegerValue(hand, kIOHIDEventFieldDigitizerIsDisplayIntegrated, 1);
    IOHIDEventSetSenderID(hand, g_sender);
    for (unsigned i = 0; i < NF; i++) {
        const struct exy_finger *pf = &pv->f[i], *cf = &cu->f[i];
        if (!cf->down && !pf->down) continue;
        uint32_t fm = (cf->down != pf->down)
            ? (kIOHIDDigitizerEventRange | kIOHIDDigitizerEventTouch |
               (cf->down ? (kIOHIDDigitizerEventPosition | kIOHIDDigitizerEventIdentity) : 0u))
            : kIOHIDDigitizerEventPosition;
        uint16_t x = cf->down ? cf->x : pf->x, y = cf->down ? cf->y : pf->y;
        uint32_t id = cf->id ? cf->id : (pf->id ? pf->id : i + 1u);
        CFTypeRef f = IOHIDEventCreateDigitizerFingerEvent(0, ts, id, id, fm, x / IOS_W, y / IOS_H, 0,
                                                           cf->down ? 1.0f : 0.0f, 0, cf->down, cf->down, 0);
        if (f) {
            IOHIDEventSetIntegerValue(f, kIOHIDEventFieldDigitizerIsDisplayIntegrated, 1);
            IOHIDEventSetSenderID(f, g_sender);
            IOHIDEventAppendEvent(hand, f, 0);
            CFRelease(f);
        }
    }
    IOHIDEventSystemClientDispatchEvent(client, hand);
    CFRelease(hand);
}


static int g_daemon;
static int hid_service_reachable(void);
/* "connected": the +8 server-port guess (m0xnu) or, for the daemon instance, backboardd's HID event system being
 * reachable through our bootstrap port (+8 is not the server port on this iOS) */
static uint32_t client_srv(void *c)
{
    if (!c) return 0u;
    uint32_t s = *(const uint32_t *)((const uint8_t *)c + 8);
    if (!s && g_daemon && hid_service_reachable()) s = 1u;
    return s;
}

static void *make_client(void)
{
    void *c = IOHIDEventSystemClientCreateWithType(0, 0 /* Admin */, 0);
    if (!client_srv(c)) {
        if (c) CFRelease(c);
        c = IOHIDEventSystemClientCreate(0);
    }
    return c;
}

/* Raw HID report through the IOHIDUserDevice (IOHIDEventDriver turns it into digitizer events). */
static void send_report(void *dev, const struct exy_touch_state *prev, const struct exy_touch_state *cur)
{
    /* fixed slots: HID transducer i = shim finger i, so a finger keeps its transducer while others lift */
    uint8_t r[32];
    for (unsigned i = 0; i < sizeof(r); i++) r[i] = 0;
    r[0] = 0x01;
    uint8_t n = 0;
    for (unsigned i = 0; i < NF; i++) {
        const struct exy_finger *cf = &cur->f[i], *pf = &prev->f[i];
        uint8_t *p = r + 1 + i * 6;
        uint16_t x = cf->down ? cf->x : pf->x, y = cf->down ? cf->y : pf->y;
        p[0] = cf->down ? 3u : 0u;
        p[1] = (uint8_t)(i + 1u);
        p[2] = (uint8_t)x; p[3] = (uint8_t)(x >> 8); p[4] = (uint8_t)y; p[5] = (uint8_t)(y >> 8);
        if (cf->down) n++;
    }
    r[31] = n;
    if (dev) IOHIDUserDeviceHandleReport(dev, r, sizeof(r));
}

#include "gputest.h"

/* g_daemon: running as /usr/libexec/ptpd (launchd system domain: has a bootstrap port) */
static void set_owner(uint32_t v)
{
    sysctlbyname("kern.exytouchmode", 0, 0, &v, sizeof(v));
}
int main(int argc, char **argv)
{
    {
        const char *a0 = argv[0]; unsigned l = 0;
        while (a0[l]) l++;
        g_daemon = l >= 4 && a0[l - 4] == 'p' && a0[l - 3] == 't' && a0[l - 2] == 'p' && a0[l - 1] == 'd';
    }
    /* --probe (LaunchDaemon com.exy.exyprobe): can a normal daemon reach backboardd's HID event system and
     * configd, unlike the keybagX boot task? Logs and exits after ~2 min. */
    if (argc > 1 && argv[1][0] == '-' && argv[1][2] == 'p') {
        char b[120];
        for (int i = 0; i < 12; i++) {
            void *c = IOHIDEventSystemClientCreateWithType(0, 0, 0);
            snprintf(b, sizeof(b), "[probe] %d client=%p srv=0x%x\n", i, c, client_srv(c));
            dlog(b);
            if (c) CFRelease(c);
            if (i == 2) log_sc_keys();
            usleep(10000000u);
        }
        return 0;
    }
    /* Run as launchd's "keybag" Boot task (/usr/libexec/keybagX --init): detach, let boot continue. */
    if (argc > 1 && argv[1][0] == '-' && argv[1][1] == '-' && argv[1][2] == 'i') {
        int pid = fork();
        if (pid != 0)
            _exit(pid > 0 ? 0 : 1);
        setsid();
        usleep(20000000u);                      /* let backboardd come up */
        /* gpu_selftest() dropped: its fixed job layout predates the GL bundle and faults the GPU */
    }
    {   /* kernel-side proof of life: logs "first kern.exytouch read" */
        struct exy_touch_state t; size_t l = sizeof(t);
        int r = sysctlbyname("kern.exytouch", &t, &l, 0, 0);
        char b0[64]; snprintf(b0, sizeof(b0), "[exytouchd] start r=%d len=%u\n", r, (unsigned)l);
        dlog(b0);
    }
    void *dev = create_hid_device();
    dlog("[exytouchd] hid device created\n");
    usleep(500000u);
    dlog("[exytouchd] creating client\n");
    void *client = make_client();
    {
        char b1[96]; snprintf(b1, sizeof(b1), "[exytouchd] client %p srv=0x%x\n", client, client_srv(client));
        dlog(b1);
    }
    resolve_sender();
    char b[128];
    snprintf(b, sizeof(b), "[exytouchd] dev=%p client=%p\n", dev, client);
    dlog(b);
    struct exy_touch_state prev, cur;
    for (unsigned i = 0; i < sizeof(prev); i++) ((uint8_t *)&prev)[i] = 0;
    uint32_t events = 0, errs = 0;
    uint32_t loops = 0, connected = client_srv(client) != 0;
    for (;;) {
        loops++;
        if ((loops % 3600u) == 600u) { log_procs(); log_ifs(); log_bootstrap(); }
        if ((loops % 600u) == 0u) {   /* ~10 s heartbeat */
            snprintf(b, sizeof(b), "[exytouchd] alive loop=%u srv=0x%x events=%u errs=%u\n", loops,
                     client_srv(client), events, errs);
            dlog(b);
        }
        if (!client_srv(client) && (loops % 60u) == 0u) {   /* ~1 s: backboardd not up yet -> retry */
            adopt_bootstrap();
            if (client) CFRelease(client);
            client = make_client();
            if (loops <= 600u || (loops % 3000u) == 0u) {
                snprintf(b, sizeof(b), "[exytouchd] retry loop=%u client=%p srv=0x%x\n", loops, client,
                         client_srv(client));
                dlog(b);
            }
            if (client_srv(client)) {
                snprintf(b, sizeof(b), "[exytouchd] connected loop=%u client=%p srv=0x%x daemon=%d\n", loops, client,
                         client_srv(client), g_daemon);
                dlog(b);
                if (g_daemon) set_owner(1u);
                resolve_sender();
                connected = 1;
            }
        }
        size_t len = sizeof(cur);
        if (sysctlbyname("kern.exytouch", &cur, &len, 0, 0) != 0 || len < 16u) {
            if (++errs == 1u || (errs % 600u) == 0u) {
                snprintf(b, sizeof(b), "[exytouchd] sysctl failed (%u)\n", errs);
                dlog(b);
            }
            usleep(100000u);
            continue;
        }
        /* keybagX instance: once the daemon instance owns touch (chip bit 16), only track state */
        if (!g_daemon && ((cur.chip >> 16) & 1u)) { prev = cur; usleep(16000u); continue; }
        if (g_daemon && !client_srv(client)) { prev = cur; usleep(16000u); continue; }
        if (cur.seq != prev.seq) {
            if (client_srv(client)) {
                dispatch_touch(client, &prev, &cur);
                dispatch_buttons(client, prev.buttons, cur.buttons);
            } else {
                send_report(dev, &prev, &cur);
                if (prev.buttons != cur.buttons && dev) {   /* report 2: Home, Power, Vol+, Vol- */
                    uint8_t kr[2] = { 0x02, (uint8_t)(cur.buttons & 0xFu) };
                    IOHIDUserDeviceHandleReport(dev, kr, sizeof(kr));
                }
            }
            if (events++ < 20u) {
                snprintf(b, sizeof(b), "[exytouchd] seq=%u n=%u f0=%u,%u,%u c=%u\n", cur.seq, cur.count,
                         cur.f[0].down, cur.f[0].x, cur.f[0].y, connected);
                dlog(b);
            }
            prev = cur;
        }
        usleep(16000u);
    }
    return 0;
}
