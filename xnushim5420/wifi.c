/*
 * Wi-Fi for iOS: m0xnu's en0 (BSD ifnet) + IO80211Interface + Apple80211 ioctl layer (tools/xnushim/wifi.c,
 * Galaxy S3) on top of wlan.c (the tab's UEFI BCM4354 core: SDIO bus, firmware, BCDC, BcmWpa host WPA2-PSK).
 * Kept from m0xnu unchanged: event posting, IOKit registration, scan + scan results, Apple80211 get/set,
 * en0 attach/ioctl. Replaced: the SDHCI/BCM4334 bus code (-> exy_wlan_ioctl / exy_wlan_tx), the RX poll
 * (-> callbacks from wlan.c's bus thread) and the host 4-way handshake (-> exy_wlan_join + BcmWpa).
 * iPad kernel: only IO80211Controller::getMetaClass differs (0x80d44c09, work/kmeta.py); the rest is core kernel.
 */
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-variable"
#pragma GCC diagnostic ignored "-Wunused-but-set-variable"
#include <stdint.h>

uint32_t exy_drv_log[16] __attribute__((aligned(64)));

typedef uintptr_t (*ml_io_map_t)(uintptr_t pa, uint32_t size);
#define ml_io_map ((ml_io_map_t)0x800c0bf5)

/* XNU BSD networking KPIs (kernelcache.n94.macho, Thumb) */
#define k_ifnet_allocate      ((int (*)(const void *, void **))0x80141a89)
#define k_ifnet_attach        ((int (*)(void *, const void *))0x80127be5)
#define k_ifnet_input         ((int (*)(void *, void *, const void *))0x80125755)
#define k_ifnet_set_flags     ((int (*)(void *, uint16_t, uint16_t))0x801421b5)
#define k_ifnet_set_mtu       ((int (*)(void *, uint32_t))0x80142c95)
#define k_ifnet_set_addrlen   ((int (*)(void *, uint8_t))0x80142cbd)
#define k_ifnet_set_hdrlen    ((int (*)(void *, uint8_t))0x80142cd9)
#define k_ifnet_set_baudrate  ((int (*)(void *, uint64_t))0x80142d11)
#define k_ifnet_set_lladdr    ((int (*)(void *, const void *, uint32_t))0x80143e95)
#define k_ether_add_proto     ((int (*)(void *, uint32_t, const void *, uint32_t))0x8013050d)
#define k_ether_del_proto     ((int (*)(void *, uint32_t))0x80130499)
#define k_ether_demux         ((int (*)(void *, void *, char *, uint32_t *))0x801307a1)
#define k_ether_frameout      ((int (*)(void *, void **, const void *, const char *, const char *, uint32_t *, uint32_t *))0x80130a19)
#define k_ether_ioctl         ((int (*)(void *, uint32_t, void *))0x80130b4d)
#define k_ether_check_multi   ((int (*)(void *, const void *))0x80130b29)
#define k_mbuf_allocpacket    ((int (*)(int, uint32_t, unsigned int *, void **))0x802bb109)
#define k_mbuf_copydata       ((int (*)(void *, uint32_t, uint32_t, void *))0x802baaad)
#define k_mbuf_freem          ((void (*)(void *))0x802ba901)
#define k_mbuf_data           ((void *(*)(void *))0x802ba009)
#define k_mbuf_pkthdr_len     ((uint32_t (*)(void *))0x802bac1d)
#define k_mbuf_pkthdr_setlen  ((void (*)(void *, uint32_t))0x802bac21)
#define k_mbuf_pkthdr_setrcvif ((void (*)(void *, void *))0x802bac31)
#define k_mbuf_pkthdr_setheader ((void (*)(void *, void *))0x802bac3d)
#define k_mbuf_adj            ((void (*)(void *, int))0x802baa09)
#define k_mbuf_setlen         ((void (*)(void *, uint32_t))0x802bab4d)
#define k_bpf_attach          ((int (*)(void *, uint32_t, uint32_t, void *, void *))0x80117499)
#define k_iosleep             ((void (*)(uint32_t))0x80328fd1)
#define k_thread_start        ((int (*)(void (*)(void *, int), void *, void **))0x80042c15)
#define k_copyin              ((int (*)(uint32_t, void *, uint32_t))0x800c86b4)
#define k_copyout             ((int (*)(const void *, uint32_t, uint32_t))0x800c87a4)
#define k_kev_post_msg        ((int (*)(void *))0x80293531)
#define k_osmeta_alloc        ((void *(*)(const char *))0x8030656d)
#define k_osnum_u64           ((void *(*)(uint64_t, uint32_t))0x80316e25)
#define k_osstr_cstr          ((void *(*)(const char *))0x8031a9a1)
#define k_osdata_bytes        ((void *(*)(const void *, uint32_t))0x803097ed)
#define k_iosvc_init          ((int (*)(void *, void *))0x8033240d)
#define k_iosvc_attach        ((int (*)(void *, void *))0x803326dd)
#define k_iosvc_reg           ((void (*)(void *, uint32_t))0x80333001)
#define k_ioreg_set_prop      ((int (*)(void *, const char *, void *))0x8032e26d)
#define k_ioreg_set_bool      ((int (*)(void *, const char *, int))0x8032e2dd)
#define k_oskext_load         ((int (*)(const char *))0x8031f819)

extern uintptr_t mct;
extern uintptr_t gpio_l_va;
extern uintptr_t gpio_r_va;

#define SDHCI3_PA       0x12540000u
#define BCM4334_RAM_SZ  0x00080000u /* 512 KiB internal SRAM */
#define BCM4334_AI_CC   0x18000000u /* ChipCommon core */
#define BCM4334_AI_ARM  0x18003000u /* ARM Cortex-M3 core */
#define BCM4334_AI_WRAP 0x18103000u /* ARM CM3 AI wrapper */
#define BCM4334_SDIO_C  0x18002000u /* SDIO device core */
#define BCM4334_F1_WIN  0x1000au    /* SBSDIO_FUNC1_SBADDRLOW */
#define BCM4334_F1_CSR  0x1000eu    /* SBSDIO_FUNC1_CHIPCLKCSR */

/* SDIO CCCR registers (Function 0) */
#define CCCR_IOEx       0x02u
#define CCCR_IORx       0x03u
#define CCCR_IENx       0x04u
#define CCCR_BUSIF      0x07u
#define CCCR_SPEED      0x13u
#define FBR_BLKSIZE(f)  (((uint32_t)(f) * 0x100u) + 0x10u)

/* SDPCM channels */
#define SDPCM_CH_CTRL   0u
#define SDPCM_CH_EVENT  1u
#define SDPCM_CH_DATA   2u

/* Userspace <-> kernel WIFI_OP command IDs (selector 22) */
#define WIFI_OP_STATUS      0u
#define WIFI_OP_INIT        1u
#define WIFI_OP_FW_WRITE    2u
#define WIFI_OP_NVRAM_BOOT  3u
#define WIFI_OP_CDC_CMD     4u
#define WIFI_OP_NVRAM_WRITE 5u
struct exy_wifi_status {
    uint32_t probed;
    uint32_t fw_loaded;
    uint32_t f2_ready;
    uint32_t link_up;
    uint32_t chip_id;
    uint32_t ocr;
    uint32_t rca;
    uint32_t tx_pkts;
    uint32_t rx_pkts;
    uint32_t en0_attached;
    uint8_t  mac[6];
    uint8_t  pad[2];
};

struct exy_wifi_req {
    uint32_t op;
    uint32_t arg0; /* offset or ioctl cmd */
    uint32_t arg1; /* length or flags (bit 0 = set) */
    uint32_t arg2;
    uint8_t  data[1024];
};

struct exy_wifi_rsp {
    int32_t  err;
    uint32_t out_len;
    uint8_t  data[1024];
};

static uintptr_t w_sd3;
static struct exy_wifi_status w_st;
static uint32_t w_cur_win = 0xffffffffu;
static uint8_t  w_tx_seq;
static uint16_t w_cdc_id;
static void *w_en0;
static int w_rx_started;
static volatile int w_busy;
static volatile int w_state_busy;

static uint8_t w_tx_buf[2560] __attribute__((aligned(4)));
static uint8_t w_rx_buf[2560] __attribute__((aligned(4)));
static uint8_t w_cdc_pkt[2048] __attribute__((aligned(4)));
static uint8_t w_ctl_rsp[2048];
static uint8_t w_nvram_buf[2048];
static uint32_t w_nvram_len;
static volatile uint32_t w_ctl_rsp_len;
static volatile uint32_t w_ctl_status;
static volatile uint16_t w_ctl_wait_id;
static volatile int      w_ctl_got;
static void *w_parent_svc;
static void *w_iokit_ctl;
static void *w_iokit_if;
static uint32_t w_power = 1u;
static uint8_t  w_cur_ssid[32];
static uint32_t w_cur_ssid_len;
static uint8_t  w_cur_bssid[6];
static uint32_t w_cur_chan = 1u;
static int32_t  w_cur_rssi = -55;
static uint32_t w_auth_lower = 1u;
static uint32_t w_auth_upper = 1u;
static uint32_t w_assoc_result = 0u; /* APPLE80211_IOC_ASSOCIATE_RESULT: 1=success, 9=failed */

#define WIFI_MAX_APS 16u
struct wifi_ap_entry {
    uint8_t  bssid[6];
    uint8_t  ssid_len;
    uint8_t  channel;
    uint8_t  ssid[32];
    int16_t  rssi;
    int8_t   noise;
    uint8_t  pad;
    uint16_t cap;
    uint16_t beacon_int;
    uint16_t ie_len;
    uint8_t  ies[512];
};
static struct wifi_ap_entry w_aps[WIFI_MAX_APS];
static uint32_t w_ap_cnt;
static uint32_t w_ap_idx;
static volatile uint32_t w_scan_pending;
static volatile uint32_t w_assoc_pending;
static uint8_t  w_assoc_buf[512];
static uint32_t w_assoc_len;

/* Host-side IEEE 802.11i WPA2-PSK 4-way handshake state (BCM4334 6.10 lacks WLC_SUP) */
static volatile int      w_wpa_active;
static volatile int      w_wpa_done;
static volatile int      w_assoc_fail;
static int               w_wpa_m1_seen;
static int               w_wpa_replay_valid;
static uint8_t           w_wpa_anonce[32];
static uint8_t           w_wpa_replay[8];
static uint8_t           w_wpa_bssid[6];
static uint8_t           w_wpa_pmk[32];
static uint8_t           w_wpa_ptk[48];
static uint8_t           w_wpa_snonce[32];
static uint8_t           w_wpa_rsnie[32];
static uint32_t          w_wpa_rsnie_len;
static uint8_t           w_wpa_eapol_q[2][512];
static uint32_t          w_wpa_eapol_qlen[2];
static volatile uint32_t w_wpa_eapol_head;
static volatile uint32_t w_wpa_eapol_tail;
static uint32_t          w_wpa_nonce_ctr;

static inline uint32_t wrd(uintptr_t a) { return *(volatile uint32_t *)a; }
static inline void     wwr(uintptr_t a, uint32_t v) { *(volatile uint32_t *)a = v; }

static void w_udelay(uint32_t us)
{
    if (!mct) return;
    uint32_t t0 = *(volatile uint32_t *)(mct + 0x100u);
    while (*(volatile uint32_t *)(mct + 0x100u) - t0 < us * 24u)
        ;
}

static void w_lock(void)
{
    for (uint32_t spins = 0u; __sync_lock_test_and_set(&w_busy, 1); ) {
        if (spins < 25u) {
            spins++;
            w_udelay(20);
        } else {
            k_iosleep(1u);
        }
    }
}

static void w_unlock(void)
{
    __sync_lock_release(&w_busy);
}

static void w_state_lock(void)
{
    while (__sync_lock_test_and_set(&w_state_busy, 1))
        __asm__ volatile("yield" ::: "memory");
}

static void w_state_unlock(void)
{
    __sync_lock_release(&w_state_busy);
}

static void w_puts(const char *s)
{
    extern void exy_putc(char c);
    while (*s) exy_putc(*s++);
}

static void w_putx(uint32_t v)
{
    extern void exy_putc(char c);
    static const char h[] = "0123456789abcdef";
    for (int i = 28; i >= 0; i -= 4)
        exy_putc(h[(v >> i) & 0xfu]);
}

static void wifi_deliver_rx_eth(const uint8_t *eth, uint32_t len)
{
    if (!w_en0 || len < 14u || len > 1520u)
        return;
    void *m = 0;
    unsigned int maxseg = 1u;
    if (k_mbuf_allocpacket(1 /* MBUF_DONTWAIT */, len, &maxseg, &m) != 0 || !m)
        return;
    uint8_t *dst = (uint8_t *)k_mbuf_data(m);
    if (!dst) {
        k_mbuf_freem(m);
        return;
    }
    for (uint32_t i = 0; i < len; i++)
        dst[i] = eth[i];
    k_mbuf_setlen(m, len);
    k_mbuf_pkthdr_setlen(m, len);
    k_mbuf_pkthdr_setheader(m, dst);
    k_mbuf_adj(m, 14);
    k_mbuf_pkthdr_setrcvif(m, w_en0);
    if (k_ifnet_input(w_en0, m, 0) != 0)
        k_mbuf_freem(m);
    else
        w_st.rx_pkts++;
}


/* ---- bus primitives: wlan.c ---- */
extern int  exy_wlan_ioctl(uint32_t cmd, int set, uint8_t *buf, uint32_t len, uint32_t *out_len, uint32_t *status);
extern int  exy_wlan_tx(const uint8_t *eth, uint32_t len);
extern int  exy_wlan_join(const uint8_t *ssid, uint32_t slen, const uint8_t *pmk);
extern void exy_wlan_link_down(void);

static int bcm_cdc_cmd(uint32_t cmd, int is_set, uint8_t *buf, uint32_t len, uint32_t *out_len, uint32_t *out_status)
{
    if (!w_st.f2_ready) return -1;
    return exy_wlan_ioctl(cmd, is_set, buf, len, out_len, out_status);
}

/* Broadcom async event (wlan.c channel 1, starts at the ether header): eth(14) + bcmeth(10) + wl_event_msg_t */
static void wifi_escan_event(uint32_t status, const uint8_t *data, uint32_t dlen);
void exy_wifi_rx_event(const uint8_t *ev, uint32_t len)
{
    if (len < 48u || ev[12] != 0x88u || ev[13] != 0x6cu) return;
    uint16_t eflags = ((uint16_t)ev[26] << 8) | ev[27];
    uint32_t etype  = ((uint32_t)ev[28] << 24) | ((uint32_t)ev[29] << 16) | ((uint32_t)ev[30] << 8) | ev[31];
    uint32_t estatus = ((uint32_t)ev[32] << 24) | ((uint32_t)ev[33] << 16) | ((uint32_t)ev[34] << 8) | ev[35];
    if (etype == 69u /* WLC_E_ESCAN_RESULT */) {
        uint32_t dlen = ((uint32_t)ev[44] << 24) | ((uint32_t)ev[45] << 16) | ((uint32_t)ev[46] << 8) | ev[47];
        if (72u + dlen <= len) wifi_escan_event(estatus, ev + 72, dlen);
        return;
    }
    {   /* every non-scan event while bringing a link up: type, status, reason, flags */
        static uint32_t nlog;
        uint32_t reason = ((uint32_t)ev[36] << 24) | ((uint32_t)ev[37] << 16) | ((uint32_t)ev[38] << 8) | ev[39];
        uint32_t auth = ((uint32_t)ev[40] << 24) | ((uint32_t)ev[41] << 16) | ((uint32_t)ev[42] << 8) | ev[43];
        if (nlog++ < 200u) {
            w_puts("[WIFI-EV] t="); w_putx(etype); w_puts(" st="); w_putx(estatus); w_puts(" r="); w_putx(reason);
            w_puts(" auth="); w_putx(auth); w_puts(" f="); w_putx(eflags); w_puts("\n");
        }
    }
    if (etype == 16u /* WLC_E_LINK */) {
        if ((eflags & 1u) && w_cur_ssid_len > 0u && (!w_wpa_active || w_wpa_done)) w_st.link_up = 1u;
        else if (!(eflags & 1u)) { w_st.link_up = 0u; exy_wlan_link_down(); }
    } else if (etype == 0u /* WLC_E_SET_SSID */) {
        if (estatus == 0u && !w_wpa_active) w_st.link_up = 1u;
        else if (estatus != 0u) w_assoc_fail = 1;
    } else if (etype == 6u /* DEAUTH_IND */ || etype == 12u /* DISASSOC_IND */) {
        w_st.link_up = 0u;
    }
}

void exy_wifi_rx_eth(const uint8_t *eth, uint32_t len) { wifi_deliver_rx_eth(eth, len); }
void exy_wifi_keys_installed(void) { w_wpa_done = 1; }

static void w_os_rel(void *obj)
{
    if (!obj) return;
    void (*rel)(void *) = *(void (**)(void *))(*(uintptr_t *)obj + 0x14u);
    rel(obj);
}

static void w_set_u32(void *obj, const char *k, uint32_t v)
{
    void *n = k_osnum_u64((uint64_t)v, 32u);
    if (n) { k_ioreg_set_prop(obj, k, n); w_os_rel(n); }
}

static void w_set_str(void *obj, const char *k, const char *s)
{
    void *o = k_osstr_cstr(s);
    if (o) { k_ioreg_set_prop(obj, k, o); w_os_rel(o); }
}

void exy_wifi_set_parent(void *parent_service)
{
    w_parent_svc = parent_service;
}

static void wifi_post_80211_event(uint32_t code, const void *extra, uint32_t extra_len)
{
    struct {
        uint32_t vendor_code;
        uint32_t kev_class;
        uint32_t kev_subclass;
        uint32_t event_code;
        struct { uint32_t len; const void *ptr; } dv[5];
    } msg;
    for (uint32_t i = 0; i < sizeof(msg); i++) ((uint8_t *)&msg)[i] = 0u;
    static const char ifn[16] = "en0";
    msg.vendor_code  = 1u; /* KEV_VENDOR_APPLE */
    msg.kev_class    = 6u; /* KEV_IEEE80211_CLASS */
    msg.kev_subclass = 1u; /* KEV_IEEE80211_SUBCLASS */
    msg.event_code   = code;
    msg.dv[0].len    = 16u;
    msg.dv[0].ptr    = ifn;
    if (extra && extra_len) {
        msg.dv[1].len = extra_len;
        msg.dv[1].ptr = extra;
    }
    (void)k_kev_post_msg(&msg);
}

static uint32_t w_ionet_exp[16];
static uint32_t w_ctl_vtable[220];

static void wifi_register_iokit(void)
{
    if (w_iokit_if || !w_parent_svc)
        return;
    int krc = k_oskext_load("com.apple.iokit.IO80211Family");
    void *parent = w_parent_svc;
    void *ctl = k_osmeta_alloc("IOService");
    if (ctl) {
        if (k_iosvc_init(ctl, 0)) {
            /* Override getMetaClass (+0x1c) -> IO80211Controller::getMetaClass so
             * wifid's IOObjectConformsTo(parent, "IO80211Controller") succeeds
             * while keeping all other virtual methods safely on IOService. */
            const uint32_t *svt = *(const uint32_t **)ctl;
            for (uint32_t i = 0; i < 220u; i++) w_ctl_vtable[i] = svt[i];
            w_ctl_vtable[7] = 0x80d44c09u; /* IO80211Controller::getMetaClass (k94, work/kmeta.py) */
            *(uint32_t **)ctl = w_ctl_vtable;
            if (k_iosvc_attach(ctl, w_parent_svc)) {
                w_set_str(ctl, "IOModel", "BCM4354");
                w_set_str(ctl, "IOVendor", "Broadcom");
                {   /* configd InterfaceNamer takes the MAC from the interface's controller */
                    void *cmd = k_osdata_bytes(w_st.mac, 6u);
                    if (cmd) { k_ioreg_set_prop(ctl, "IOMACAddress", cmd); w_os_rel(cmd); }
                    k_ioreg_set_bool(ctl, "IOBuiltin", 1);
                }
                k_iosvc_reg(ctl, 0u);
                w_iokit_ctl = ctl;
                parent = ctl;
            } else {
                w_os_rel(ctl);
            }
        } else {
            w_os_rel(ctl);
        }
    }
    void *ifc = k_osmeta_alloc("IO80211Interface");
    int inited = 0, att = 0;
    if (ifc) {
        inited = k_iosvc_init(ifc, 0);
        if (inited) {
            /* Populate IONetworkInterface::_ifp (+0x54) and _reserved (+0x98) so
             * IONetworkInterface::serializeProperties() reads live en0 state safely. */
            w_ionet_exp[1] = 6u;       /* +0x04: if_type = IFT_ETHER */
            w_ionet_exp[2] = 1500u;    /* +0x08: mtu */
            w_ionet_exp[3] = 0x8843u;  /* +0x0c: flags */
            w_ionet_exp[5] = 6u;       /* +0x14: addrlen */
            w_ionet_exp[6] = 14u;      /* +0x18: hdrlen */
            *(void **)((uint8_t *)ifc + 0x54u) = w_en0;
            *(void **)((uint8_t *)ifc + 0x98u) = w_ionet_exp;

            w_set_str(ifc, "BSD Name", "en0");
            w_set_str(ifc, "IOInterfaceNamePrefix", "en");
            w_set_u32(ifc, "IOInterfaceUnit", 0u);
            w_set_u32(ifc, "IOInterfaceType", 6u);
            w_set_u32(ifc, "IOMediaAddressLength", 6u);
            w_set_u32(ifc, "IOMaxTransferUnit", 1500u);
            void *md = k_osdata_bytes(w_st.mac, 6u);
            if (md) { k_ioreg_set_prop(ifc, "IOMACAddress", md); w_os_rel(md); }
            k_ioreg_set_bool(ifc, "IOPrimaryInterface", 1);
            k_ioreg_set_bool(ifc, "IOBuiltin", 1);
            k_ioreg_set_bool(ifc, "IO80211InterfaceWiFiPrimary", 1);
            att = k_iosvc_attach(ifc, parent);
            if (att) {
                k_iosvc_reg(ifc, 0u);
                w_iokit_if = ifc;
            } else {
                w_os_rel(ifc);
            }
        } else {
            w_os_rel(ifc);
        }
    }
    w_puts("[WIFI-IOKIT] krc="); w_putx((uint32_t)krc);
    w_puts(" ctl="); w_putx((uint32_t)(uintptr_t)w_iokit_ctl);
    w_puts(" ifc="); w_putx((uint32_t)(uintptr_t)ifc);
    w_puts(" init="); w_putx((uint32_t)inited);
    w_puts(" att="); w_putx((uint32_t)att);
    w_puts("\n");
}

static void w_copy_ap(struct wifi_ap_entry *dst, const struct wifi_ap_entry *src);
static int wpa_bytes_eq(const uint8_t *a, const uint8_t *b, uint32_t n);
/* one bss_info (wl_bss_info, as m0xnu parsed it from WLC_SCAN_RESULTS) into w_aps, strongest per BSSID */
static void wifi_add_bss(const uint8_t *b, uint32_t avail)
{
    uint32_t blen = (uint32_t)b[4] | ((uint32_t)b[5] << 8) | ((uint32_t)b[6] << 16) | ((uint32_t)b[7] << 24);
    if (blen < 84u || blen > avail) return;
    struct wifi_ap_entry tmp, *ap = &tmp;
    for (uint32_t i = 0; i < sizeof(tmp); i++) ((uint8_t *)&tmp)[i] = 0u;
    for (int i = 0; i < 6; i++) ap->bssid[i] = b[8u + i];
    ap->beacon_int = (uint16_t)b[14] | ((uint16_t)b[15] << 8);
    ap->cap        = (uint16_t)b[16] | ((uint16_t)b[17] << 8);
    ap->ssid_len   = b[18] > 32u ? 32u : b[18];
    for (int i = 0; i < 32; i++) ap->ssid[i] = (i < ap->ssid_len) ? b[19u + i] : 0u;
    uint16_t chsp = (uint16_t)b[72] | ((uint16_t)b[73] << 8);
    ap->channel = (uint8_t)(chsp & 0xffu);
    if (ap->channel == 0u || ap->channel > 14u) ap->channel = 1u;     /* 2.4 GHz only for now */
    ap->rssi  = (int16_t)((uint16_t)b[78] | ((uint16_t)b[79] << 8));
    ap->noise = (int8_t)b[80];
    if (ap->noise == 0) ap->noise = -90;
    if (blen >= 124u) {
        uint16_t ieo = (uint16_t)b[116] | ((uint16_t)b[117] << 8);
        uint32_t iel = (uint32_t)b[120] | ((uint32_t)b[121] << 8) | ((uint32_t)b[122] << 16) | ((uint32_t)b[123] << 24);
        if (ieo >= 84u && ieo < blen && iel > 0u) {
            if (iel > blen - ieo) iel = blen - ieo;
            if (iel > sizeof(ap->ies)) iel = sizeof(ap->ies);
            uint32_t v = 0u;
            while (v + 2u <= iel) { uint32_t e = 2u + b[ieo + v + 1u]; if (e > iel - v) break; v += e; }
            for (uint32_t j = 0u; j < v; j++) ap->ies[j] = b[ieo + j];
            ap->ie_len = (uint16_t)v;
        }
    }
    if (!ap->ssid_len) return;                                         /* hidden networks: skip */
    w_state_lock();
    uint32_t k;
    for (k = 0; k < w_ap_cnt; k++)
        if (wpa_bytes_eq(w_aps[k].bssid, ap->bssid, 6u)) break;
    if (k < w_ap_cnt) { if (ap->rssi > w_aps[k].rssi) w_copy_ap(&w_aps[k], ap); }
    else if (w_ap_cnt < WIFI_MAX_APS) w_copy_ap(&w_aps[w_ap_cnt++], ap);
    w_state_unlock();
}

static volatile uint32_t w_escan_done = 1u;
static volatile uint32_t w_escan_running;
static int w_escan_done_or_idle(void) { return !w_escan_running || w_escan_done; }
/* WLC_E_ESCAN_RESULT (69): data = wl_escan_result {buflen, version, sync_id(2), bss_count(2), bss_info[]} */
static void wifi_escan_event(uint32_t status, const uint8_t *data, uint32_t dlen)
{
    if (dlen >= 12u + 84u) {
        uint32_t cnt = (uint32_t)data[10] | ((uint32_t)data[11] << 8);
        uint32_t pos = 12u;
        for (uint32_t k = 0; k < cnt && pos + 84u <= dlen; k++) {
            uint32_t blen = (uint32_t)data[pos + 4] | ((uint32_t)data[pos + 5] << 8);
            wifi_add_bss(data + pos, dlen - pos);
            if (blen < 84u) break;
            pos += (blen + 3u) & ~3u;
        }
    }
    if (status != 8u /* WLC_E_STATUS_PARTIAL */) w_escan_done = 1u;
}

static volatile uint32_t w_joining;   /* a join is running: no escan (off-channel radio -> auth NO_ACK) */
static uint32_t wifi_do_scan(int post_event)
{
    if (!w_st.f2_ready || !w_power)
        return 0u;
    if (w_joining) {
        if (post_event) wifi_post_80211_event(10u, 0, 0u);   /* keep the cached list, answer wifid anyway */
        return w_ap_cnt;
    }
    /* "escan" iovar: wl_escan_params {version 1, action 1 (start), sync_id} + wl_scan_params (m0xnu's layout) */
    uint8_t q[6 + 8 + 64 + 2 * 13 + 2];         /* name, escan hdr, scan params + 13 channels */
    for (unsigned i = 0; i < sizeof(q); i++) q[i] = 0u;
    q[0] = 'e'; q[1] = 's'; q[2] = 'c'; q[3] = 'a'; q[4] = 'n'; q[5] = 0;
    uint8_t *ep = q + 6, *sp = ep + 8;
    ep[0] = 1u; ep[4] = 1u; ep[6] = 0x34u; ep[7] = 0x12u;
    for (unsigned i = 36u; i < 42u; i++) sp[i] = 0xffu;               /* bssid any */
    sp[42] = 2u; sp[43] = 0u; sp[44] = 2u;                             /* any bss, active, nprobes 2 */
    sp[48] = 45u; sp[52] = 90u;                                        /* active / passive ms */
    for (unsigned i = 56u; i < 60u; i++) sp[i] = 0xffu;                /* home time default */
    sp[60] = 13u;                                                      /* ch 1..13 */
    for (unsigned c = 0u; c < 13u; c++) { sp[64u + c * 2u] = (uint8_t)(c + 1u); sp[65u + c * 2u] = 0x10u; }
    w_state_lock(); w_ap_cnt = 0u; w_ap_idx = 0u; w_state_unlock();
    w_escan_done = 0u;
    w_escan_running = 1u;
    uint32_t ql = sizeof(q), st = 0u;
    int rc = bcm_cdc_cmd(263u /* WLC_SET_VAR */, 1, q, sizeof(q), &ql, &st);
    for (int t = 0; rc == 0 && t < 600 && !w_escan_done; t++) k_iosleep(10u);   /* up to 6 s */
    w_escan_running = 0u;
    uint32_t found = w_ap_cnt;
    w_puts("[WIFI-SCAN] rc="); w_putx((uint32_t)rc); w_puts(" st="); w_putx(st);
    w_puts(" done="); w_putx(w_escan_done); w_puts(" aps="); w_putx(found);
    for (uint32_t k = 0u; k < found && k < 8u; k++) {
        extern void exy_putc(char);
        w_puts(" [");
        for (uint8_t j = 0u; j < w_aps[k].ssid_len; j++) {
            char c = (char)w_aps[k].ssid[j];
            exy_putc((c >= 0x20 && c < 0x7f) ? c : '?');
        }
        w_puts(" ch"); w_putx(w_aps[k].channel); w_puts(" rssi-"); w_putx((uint32_t)(-w_aps[k].rssi));
        w_puts(" cap"); w_putx(w_aps[k].cap);
        w_puts("]");
    }
    w_puts("\n");
    if (post_event)
        wifi_post_80211_event(10u /* APPLE80211_M_SCAN_DONE */, 0, 0u);
    return found;
}

static void wifi_post_dl_event(uint32_t code)
{
    struct {
        uint32_t if_family;
        uint32_t if_unit;
        char     if_name[16];
    } ned;
    for (uint32_t i = 0; i < sizeof(ned); i++) ((uint8_t *)&ned)[i] = 0u;
    ned.if_family = 2u; /* IFNET_FAMILY_ETHERNET */
    ned.if_unit   = 0u;
    ned.if_name[0] = 'e'; ned.if_name[1] = 'n';
    struct {
        uint32_t vendor_code;
        uint32_t kev_class;
        uint32_t kev_subclass;
        uint32_t event_code;
        struct { uint32_t len; const void *ptr; } dv[5];
    } msg;
    for (uint32_t i = 0; i < sizeof(msg); i++) ((uint8_t *)&msg)[i] = 0u;
    msg.vendor_code  = 1u; /* KEV_VENDOR_APPLE */
    msg.kev_class    = 1u; /* KEV_NETWORK_CLASS */
    msg.kev_subclass = 2u; /* KEV_DL_SUBCLASS */
    msg.event_code   = code; /* 13=KEV_DL_LINK_ON, 12=KEV_DL_LINK_OFF */
    msg.dv[0].len    = sizeof(ned);
    msg.dv[0].ptr    = &ned;
    (void)k_kev_post_msg(&msg);
}

static int wifi_fill_scan_result(uint32_t uptr, const struct wifi_ap_entry *ap)
{
    uint8_t sr[144];
    if (k_copyin(uptr, sr, 144u) != 0)
        return 14;
    uint16_t max_ie = (uint16_t)sr[0x8au] | ((uint16_t)sr[0x8bu] << 8);
    uint32_t ie_ptr = *(uint32_t *)(sr + 0x8cu);
    /* apple80211_scan_result as wifid's Apple80211 reads it (wifid 0x9f0c6..0x9f886) */
    int16_t noise = ap->noise ? ap->noise : -90;
    int16_t rssi = ap->rssi ? ap->rssi : -55;
    for (unsigned i = 0; i < 144u; i++) sr[i] = 0u;
    *(uint32_t *)(sr + 0x00u) = 1u;
    *(uint32_t *)(sr + 0x04u) = 1u;
    *(uint32_t *)(sr + 0x08u) = ap->channel ? ap->channel : 1u;
    *(uint32_t *)(sr + 0x0cu) = 0x0au; /* 2G|20MHz */
    *(int16_t  *)(sr + 0x10u) = 1;     /* nonzero: noise/snr below are valid */
    *(int16_t  *)(sr + 0x12u) = noise;
    *(int16_t  *)(sr + 0x14u) = (int16_t)(rssi - noise);
    *(int16_t  *)(sr + 0x16u) = rssi;
    *(uint16_t *)(sr + 0x18u) = ap->beacon_int ? ap->beacon_int : 100u;
    *(uint16_t *)(sr + 0x1au) = ap->cap;
    for (int i = 0; i < 6; i++) sr[0x1cu + i] = ap->bssid[i];
    sr[0x22u] = 4u;
    *(uint32_t *)(sr + 0x24u) = 1u;
    *(uint32_t *)(sr + 0x28u) = 11u;
    *(uint32_t *)(sr + 0x2cu) = 24u;
    *(uint32_t *)(sr + 0x30u) = 54u;
    sr[0x60u] = ap->ssid_len;
    for (int i = 0; i < 32; i++) sr[0x61u + i] = ap->ssid[i];
    /* Copy only core + WPA/RSN IEs so wifid's strict vendor/HT/VHT/Country IE parsers (0xa5348)
     * never reject an AP with -3900 and drop it from the scan result array. */
    uint8_t fie[512];
    uint16_t iel = 0u;
    uint16_t lim = ap->ie_len;
    if (lim > sizeof(fie)) lim = sizeof(fie);
    uint16_t pos = 0u;
    while (pos + 2u <= lim) {
        uint8_t id = ap->ies[pos];
        uint16_t elen = (uint16_t)(2u + ap->ies[pos + 1u]);
        if (pos + elen > lim) break;
        int keep = (id == 0u || id == 1u || id == 3u || id == 48u || id == 50u);
        if (id == 221u && elen >= 6u &&
            ap->ies[pos + 2u] == 0x00u && ap->ies[pos + 3u] == 0x50u &&
            ap->ies[pos + 4u] == 0xf2u && ap->ies[pos + 5u] == 0x01u)
            keep = 1; /* WPA1 OUI */
        if (keep && (uint32_t)iel + elen <= max_ie && (uint32_t)iel + elen <= sizeof(fie)) {
            for (uint16_t j = 0u; j < elen; j++) fie[iel + j] = ap->ies[pos + j];
            iel = (uint16_t)(iel + elen);
        }
        pos = (uint16_t)(pos + elen);
    }
    if (ie_ptr && iel) (void)k_copyout(fie, ie_ptr, iel);
    sr[0x8au] = (uint8_t)iel;
    sr[0x8bu] = (uint8_t)(iel >> 8);
    *(uint32_t *)(sr + 0x8cu) = ie_ptr;
    return k_copyout(sr, uptr, 144u);
}

static int wpa_mac_nonzero(const uint8_t a[6])
{
    return (a[0] | a[1] | a[2] | a[3] | a[4] | a[5]) != 0u;
}

static int wpa_bytes_eq(const uint8_t *a, const uint8_t *b, uint32_t n)
{
    uint8_t diff = 0u;
    for (uint32_t i = 0u; i < n; i++)
        diff |= (uint8_t)(a[i] ^ b[i]);
    return diff == 0u;
}


/* Apple80211 ASSOCIATE: ssid at +12/+16, bssid +48, auth +6/+8, key length +60, PMK +72 (m0xnu layout) */
static int wifi_do_associate(const uint8_t *ad, uint32_t ad_len)
{
    if (!w_st.f2_ready || ad_len < 56u)
        return 22;
    w_puts("[WIFI-ASSOC] req len="); w_putx(ad_len); w_puts(":");
    for (uint32_t i = 0; i < ad_len && i < 112u; i++) {
        if (!(i & 15u)) w_puts("\n  ");
        static const char hx[] = "0123456789abcdef";
        extern void exy_putc(char);
        exy_putc(hx[ad[i] >> 4]); exy_putc(hx[ad[i] & 15u]); exy_putc(' ');
    }
    w_puts("\n");
    uint16_t auth_lo = (uint16_t)ad[6] | ((uint16_t)ad[7] << 8);
    uint16_t auth_hi = (uint16_t)ad[8] | ((uint16_t)ad[9] << 8);
    uint32_t slen = (uint32_t)ad[12] | ((uint32_t)ad[13] << 8) | ((uint32_t)ad[14] << 16) | ((uint32_t)ad[15] << 24);
    if (slen > 32u) slen = 32u;
    w_cur_ssid_len = slen;
    for (uint32_t i = 0; i < 32u; i++) w_cur_ssid[i] = (i < slen) ? ad[16u + i] : 0u;
    for (uint32_t i = 0; i < 6u; i++) w_cur_bssid[i] = ad[48u + i];
    w_auth_lower = auth_lo;
    w_auth_upper = auth_hi;
    w_st.link_up = 0u;
    w_assoc_result = 0xffffu;
    w_wpa_done = 0;
    w_assoc_fail = 0;
    w_state_lock();
    for (uint32_t i = 0u; i < w_ap_cnt; i++)
        if (w_aps[i].ssid_len == slen && wpa_bytes_eq(w_aps[i].ssid, w_cur_ssid, slen)) {
            w_cur_chan = w_aps[i].channel; w_cur_rssi = w_aps[i].rssi; break;
        }
    w_state_unlock();
    const uint8_t *pmk = 0;
    uint32_t klen = 0u;
    if ((auth_hi & 0x81eu) && ad_len >= 104u) {
        klen = (uint32_t)ad[60] | ((uint32_t)ad[61] << 8) | ((uint32_t)ad[62] << 16) | ((uint32_t)ad[63] << 24);
        if (klen == 32u) pmk = ad + 72u;
    }
    w_wpa_active = pmk ? 1 : 0;
    int rc = -1, linked = 0;
    w_joining = 1u;
    while (!w_escan_done_or_idle()) k_iosleep(10u);
    for (int attempt = 0; attempt < 3 && !linked; attempt++) {     /* auth NO_ACK / timeouts are transient */
        w_assoc_fail = 0;
        rc = exy_wlan_join(w_cur_ssid, slen, pmk);
        for (int tries = 0; rc == 0 && tries < 800 && !w_assoc_fail; tries++) {      /* 8 s */
            if (w_wpa_active ? w_wpa_done : w_st.link_up) { linked = 1; break; }
            k_iosleep(10u);
        }
    }
    w_joining = 0u;
    if (linked) {
        uint8_t bss[6] = { 0 };
        uint32_t bl = 6u, bst = 0xffffffffu;
        if (bcm_cdc_cmd(23u /* WLC_GET_BSSID */, 0, bss, 6u, &bl, &bst) == 0 && bst == 0u && wpa_mac_nonzero(bss))
            for (int i = 0; i < 6; i++) w_cur_bssid[i] = bss[i];
    }
    w_puts("[WIFI-ASSOC] rc="); w_putx((uint32_t)rc);
    w_puts(" wpa="); w_putx((uint32_t)((w_wpa_active << 4) | w_wpa_done));
    w_puts(" link="); w_putx((uint32_t)linked);
    w_puts(" auth="); w_putx(((uint32_t)auth_hi << 16) | auth_lo);
    w_puts(" kl="); w_putx(klen); w_puts("\n");
    if (linked) {
        w_st.link_up = 1u;
        w_assoc_result = 1u;
        wifi_post_80211_event(9u /* ASSOC_DONE */, 0, 0u);
        wifi_post_80211_event(3u /* BSSID_CHANGED */, 0, 0u);
        wifi_post_80211_event(4u /* LINK_CHANGED */, 0, 0u);
        wifi_post_dl_event(13u /* KEV_DL_LINK_ON */);
        return 0;
    }
    w_wpa_active = 0;
    w_assoc_result = 9u;
    wifi_post_80211_event(9u, 0, 0u);
    return 5;
}

struct xnu_apple80211req {
    char     ifname[16];
    int32_t  req_type;
    int32_t  req_val;
    uint32_t req_len;
    uint32_t req_data;
};

static void w_copy_ap(struct wifi_ap_entry *dst, const struct wifi_ap_entry *src)
{
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    for (uint32_t i = 0u; i < (uint32_t)sizeof(*dst); i++)
        d[i] = s[i];
}

uint32_t exy_wifi_a80211[8];   /* gets, sets, last type, last set type, last rc, en0 ioctls, last en0 cmd */
static int wifi_handle_a80211_impl(struct xnu_apple80211req *req, int is_set);
static int wifi_handle_a80211(struct xnu_apple80211req *req, int is_set)
{
    exy_wifi_a80211[is_set ? 1 : 0]++;
    exy_wifi_a80211[is_set ? 3 : 2] = (uint32_t)req->req_type;
    int rc = wifi_handle_a80211_impl(req, is_set);
    exy_wifi_a80211[4] = (uint32_t)rc;
    if (exy_wifi_a80211[0] + exy_wifi_a80211[1] <= 60u) {
        w_puts("[A80211] "); w_puts(is_set ? "set " : "get "); w_putx((uint32_t)req->req_type);
        w_puts(" rc="); w_putx((uint32_t)rc); w_puts("\n");
    }
    return rc;
}
static int wifi_handle_a80211_impl(struct xnu_apple80211req *req, int is_set)
{
    int32_t t = req->req_type;
    int rc = 0;
    uint8_t tmp[512];
    for (unsigned i = 0; i < sizeof(tmp); i++) tmp[i] = 0u;

    if (!is_set) {
        switch (t) {
        case 1: /* APPLE80211_IOC_SSID */
            if (!w_st.link_up || !w_cur_ssid_len) { rc = 6 /* ENXIO */; break; }
            if (req->req_len > w_cur_ssid_len) req->req_len = w_cur_ssid_len;
            if (req->req_data && req->req_len) rc = k_copyout(w_cur_ssid, req->req_data, req->req_len);
            break;
        case 2: /* APPLE80211_IOC_AUTH_TYPE */
            *(uint32_t *)(tmp + 0) = 1u;
            *(uint32_t *)(tmp + 4) = w_auth_lower;
            *(uint32_t *)(tmp + 8) = w_auth_upper;
            if (req->req_data && req->req_len >= 12u) rc = k_copyout(tmp, req->req_data, 12u);
            break;
        case 4: /* APPLE80211_IOC_CHANNEL */
            *(uint32_t *)(tmp + 0) = 1u;
            *(uint32_t *)(tmp + 4) = 1u;
            *(uint32_t *)(tmp + 8) = w_cur_chan;
            *(uint32_t *)(tmp + 12) = 0x0au; /* 2G | 20MHz */
            if (req->req_data && req->req_len >= 16u) rc = k_copyout(tmp, req->req_data, 16u);
            break;
        case 5: /* APPLE80211_IOC_POWERSAVE */
        case 18: /* APPLE80211_IOC_INT_MIT */
        case 32: /* APPLE80211_IOC_TX_ANTENNA */
        case 37: /* APPLE80211_IOC_ANTENNA_DIVERSITY */
        case 50: /* APPLE80211_IOC_ASSOC_STATUS */
        case 54: /* APPLE80211_IOC_NUM_RADIOS / WOW */
            req->req_val = (t == 54) ? 1 : 0;
            break;
        case 6: /* APPLE80211_IOC_PROTMODE */
            *(uint32_t *)(tmp + 0) = 1u;
            if (req->req_data && req->req_len >= 12u) rc = k_copyout(tmp, req->req_data, 12u);
            break;
        case 7: /* APPLE80211_IOC_TXPOWER */
            *(uint32_t *)(tmp + 0) = 1u;
            *(uint32_t *)(tmp + 4) = 15u;
            *(uint32_t *)(tmp + 8) = 1u; /* dBm */
            if (req->req_data && req->req_len >= 12u) rc = k_copyout(tmp, req->req_data, 12u);
            break;
        case 8: /* APPLE80211_IOC_RATE */
            *(uint32_t *)(tmp + 0) = 1u;
            *(uint32_t *)(tmp + 4) = 1u;
            *(uint32_t *)(tmp + 8) = 54u;
            if (req->req_data && req->req_len >= 12u)
                rc = k_copyout(tmp, req->req_data, (req->req_len < 24u) ? req->req_len : 24u);
            break;
        case 9: /* APPLE80211_IOC_BSSID */
            if (!w_st.link_up) { rc = 57 /* ENOTCONN */; break; }
            if (req->req_data && req->req_len >= 6u) rc = k_copyout(w_cur_bssid, req->req_data, 6u);
            break;
        case 11: /* APPLE80211_IOC_SCAN_RESULT */
            if (!req->req_data || req->req_len < 144u) { rc = 22; break; }
            {
                struct wifi_ap_entry snap;
                int have = 0;
                w_state_lock();
                if (w_ap_idx < w_ap_cnt) {
                    w_copy_ap(&snap, &w_aps[w_ap_idx++]);
                    have = 1;
                }
                w_state_unlock();
                if (!have) {
                    rc = 5; /* EIO: exact end-of-scan-results sentinel checked by wifid */
                    break;
                }
                rc = wifi_fill_scan_result(req->req_data, &snap);
            }
            break;
        case 12: /* APPLE80211_IOC_CARD_CAPABILITIES: wifid 0x9b85e reads 8 raw cap bytes into ref+0x2c (no version hdr) */
            tmp[0] = 0x6fu; /* WEP|TKIP|AES|AES_CCM|IBSS|PMGT */
            tmp[1] = 0xe7u; /* TXPMGT|SHSLOT|SHPREAMBLE|WPA1|WPA2|WPA */
            tmp[2] = 0x0fu; /* BURST|WME|SHORT_GI */
            if (req->req_data && req->req_len)
                rc = k_copyout(tmp, req->req_data, (req->req_len < 224u) ? req->req_len : 224u);
            break;
        case 13: /* APPLE80211_IOC_STATE */
            req->req_val = w_st.link_up ? 4 : 0; /* 4=RUN, 0=INIT */
            break;
        case 14: /* APPLE80211_IOC_PHY_MODE */
            *(uint32_t *)(tmp + 0) = 1u;
            *(uint32_t *)(tmp + 4) = 0x1eu; /* A|B|G|N */
            *(uint32_t *)(tmp + 8) = 0x14u; /* G|N */
            if (req->req_data && req->req_len >= 12u) rc = k_copyout(tmp, req->req_data, 12u);
            break;
        case 15: /* APPLE80211_IOC_OP_MODE */
            req->req_val = 1; /* STA */
            break;
        case 16: /* APPLE80211_IOC_RSSI */
        case 17: /* APPLE80211_IOC_NOISE */
            *(uint32_t *)(tmp + 0) = 1u;
            *(uint32_t *)(tmp + 4) = 1u;
            *(uint32_t *)(tmp + 8) = 1u; /* dBm */
            *(int32_t  *)(tmp + 12) = (t == 16) ? w_cur_rssi : -90;
            *(int32_t  *)(tmp + 28) = (t == 16) ? w_cur_rssi : -90;
            if (req->req_data && req->req_len)
                rc = k_copyout(tmp, req->req_data, (req->req_len < 52u) ? req->req_len : 52u);
            break;
        case 19: /* APPLE80211_IOC_POWER */
            *(uint32_t *)(tmp + 0) = 1u;
            *(uint32_t *)(tmp + 4) = 1u;
            *(uint32_t *)(tmp + 8) = w_power;
            if (req->req_data && req->req_len)
                rc = k_copyout(tmp, req->req_data, (req->req_len < 24u) ? req->req_len : 24u);
            break;
        case 21: /* APPLE80211_IOC_ASSOCIATE_RESULT */
            req->req_val = (int32_t)w_assoc_result;
            break;
        case 27: /* APPLE80211_IOC_SUPPORTED_CHANNELS */
            *(uint32_t *)(tmp + 0) = 1u;
            *(uint32_t *)(tmp + 4) = 13u;
            for (uint32_t c = 0u; c < 13u; c++) {
                *(uint32_t *)(tmp + 8u + c * 12u + 0u) = 1u;
                *(uint32_t *)(tmp + 8u + c * 12u + 4u) = c + 1u;
                *(uint32_t *)(tmp + 8u + c * 12u + 8u) = 0x0au;
            }
            if (req->req_data && req->req_len)
                rc = k_copyout(tmp, req->req_data, (req->req_len < 164u) ? req->req_len : 164u);
            break;
        case 28: /* APPLE80211_IOC_LOCALE */
            req->req_val = 1; /* FCC */
            break;
        case 29: /* APPLE80211_IOC_DEAUTH */
            *(uint32_t *)(tmp + 0) = 1u; /* version */
            *(uint32_t *)(tmp + 4) = 0u; /* reason */
            if (req->req_data && req->req_len)
                rc = k_copyout(tmp, req->req_data, (req->req_len < 16u) ? req->req_len : 16u);
            break;
        case 39: /* APPLE80211_IOC_RATE_SET */
            *(uint32_t *)(tmp + 0) = 1u;
            *(uint32_t *)(tmp + 4) = 4u;
            *(uint32_t *)(tmp + 8) = 1u;  *(uint32_t *)(tmp + 12) = 11u;
            *(uint32_t *)(tmp + 16) = 24u; *(uint32_t *)(tmp + 20) = 54u;
            if (req->req_data && req->req_len)
                rc = k_copyout(tmp, req->req_data, (req->req_len < 68u) ? req->req_len : 68u);
            break;
        case 43: /* APPLE80211_IOC_DRIVER_VERSION */
        case 44: /* APPLE80211_IOC_HARDWARE_VERSION */
            {
                const char *vs = (t == 43) ? "ExyBCM4354 7.10" : "BCM4354A2 SDIO";
                uint32_t vl = 0u;
                while (vs[vl]) { tmp[8u + vl] = (uint8_t)vs[vl]; vl++; }
                *(uint32_t *)(tmp + 0) = 1u;
                *(uint32_t *)(tmp + 4) = vl;
                if (req->req_data && req->req_len)
                    rc = k_copyout(tmp, req->req_data, (req->req_len < 8u + vl + 1u) ? req->req_len : (8u + vl + 1u));
            }
            break;
        case 51: /* APPLE80211_IOC_COUNTRY_CODE */
            tmp[0] = 'K'; tmp[1] = 'R'; tmp[2] = 0u;
            if (req->req_data && req->req_len)
                rc = k_copyout(tmp, req->req_data, (req->req_len < 3u) ? req->req_len : 3u);
            break;
        case 57: /* APPLE80211_IOC_GUARD_INTERVAL */
            req->req_val = 0;
            break;
        case 103: /* APPLE80211_IOC_CURRENT_NETWORK (0x67, 144B scan_result) */
            if (!w_st.link_up || !w_cur_ssid_len) { rc = 57 /* ENOTCONN */; break; }
            if (!req->req_data || req->req_len < 144u) { rc = 22; break; }
            {
                struct wifi_ap_entry snap;
                int have = 0;
                int want_bssid = wpa_mac_nonzero(w_cur_bssid);
                w_state_lock();
                const struct wifi_ap_entry *hit = 0;
                for (uint32_t i = 0u; i < w_ap_cnt; i++) {
                    if (want_bssid && wpa_bytes_eq(w_aps[i].bssid, w_cur_bssid, 6u)) {
                        hit = &w_aps[i];
                        break;
                    }
                    if (!hit && w_aps[i].ssid_len == w_cur_ssid_len &&
                        wpa_bytes_eq(w_aps[i].ssid, w_cur_ssid, w_cur_ssid_len))
                        hit = &w_aps[i];
                }
                if (hit) {
                    w_copy_ap(&snap, hit);
                    have = 1;
                }
                w_state_unlock();
                if (have) {
                    rc = wifi_fill_scan_result(req->req_data, &snap);
                } else {
                    struct wifi_ap_entry cur;
                    for (uint32_t i = 0; i < sizeof(cur); i++) ((uint8_t *)&cur)[i] = 0u;
                    for (int i = 0; i < 6; i++) cur.bssid[i] = w_cur_bssid[i];
                    cur.ssid_len = (uint8_t)w_cur_ssid_len;
                    for (uint32_t i = 0; i < w_cur_ssid_len; i++) cur.ssid[i] = w_cur_ssid[i];
                    cur.channel = (uint8_t)w_cur_chan;
                    cur.rssi = (int16_t)w_cur_rssi;
                    cur.noise = -90;
                    cur.beacon_int = 100u;
                    cur.cap = 0x0411u;
                    rc = wifi_fill_scan_result(req->req_data, &cur);
                }
            }
            break;
        case 96: /* APPLE80211_IOC_VIRTUAL_IF_ROLE: must fail so wifid keeps en0 as primary! */
            rc = 45; /* EOPNOTSUPP */
            break;
        case 106: /* 0x6a: APPLE80211_IOC_RSSI_BOUNDS (ver, min, max, threshold) */
            if (req->req_data && req->req_len >= 16u) {
                int32_t rb[4];
                rb[0] = 1;
                rb[1] = -95;
                rb[2] = -35;
                rb[3] = -85;
                rc = k_copyout(rb, req->req_data, 16u);
            } else {
                rc = 22;
            }
            break;
        default:
            rc = 45; /* EOPNOTSUPP */
            break;
        }
    } else {
        switch (t) {
        case 19: /* APPLE80211_IOC_POWER */
            if (!req->req_data || req->req_len < 12u) {
                rc = 22; /* EINVAL */
            } else if (k_copyin(req->req_data, tmp, 12u) != 0) {
                rc = 14; /* EFAULT */
            } else {
                uint32_t np = *(uint32_t *)(tmp + 8);
                w_power = np ? 1u : 0u;
                uint8_t d4[4] = { 0 };
                uint32_t dl = 4u;
                (void)bcm_cdc_cmd(w_power ? 2u /* WLC_UP */ : 3u /* WLC_DOWN */, 1, d4, 0u, &dl, 0);
                if (!w_power && w_st.link_up) {
                    w_st.link_up = 0u;
                    w_cur_ssid_len = 0u;
                    wifi_post_80211_event(4u /* APPLE80211_M_LINK_CHANGED */, 0, 0u);
                    wifi_post_dl_event(12u /* KEV_DL_LINK_OFF */);
                }
                wifi_post_80211_event(1u /* APPLE80211_M_POWER_CHANGED */, 0, 0u);
            }
            break;
        case 10: /* APPLE80211_IOC_SCAN_REQ */
        case 86: /* APPLE80211_IOC_SCAN_REQ_MULTIPLE */
            /* Run scan asynchronously in wifi_rx_thread so ioctl returns before SCAN_DONE posts. */
            w_scan_pending = 1u;
            break;
        case 20: /* APPLE80211_IOC_ASSOCIATE */
            if (req->req_data && req->req_len >= 56u) {
                uint32_t cpy = (req->req_len < sizeof(w_assoc_buf)) ? req->req_len : sizeof(w_assoc_buf);
                if (k_copyin(req->req_data, tmp, cpy) == 0) {
                    w_state_lock();
                    for (uint32_t i = 0u; i < cpy; i++) w_assoc_buf[i] = tmp[i];
                    w_assoc_len = cpy;
                    w_assoc_result = 0xffffu; /* wifid 0xa9820 in-progress sentinel */
                    w_assoc_pending = 1u; /* run async in wifi_rx_thread after ioctl returns */
                    w_state_unlock();
                    rc = 0;
                } else {
                    rc = 14;
                }
            } else {
                rc = 22;
            }
            break;
        case 22: /* APPLE80211_IOC_DISASSOCIATE */
            {
                uint32_t was_up = w_st.link_up;
                uint8_t d4[4];
                d4[0] = 0u; d4[1] = 0u; d4[2] = 0u; d4[3] = 0u;
                uint32_t dl = 4u;
                (void)bcm_cdc_cmd(52u /* WLC_DISASSOC */, 1, d4, 0u, &dl, 0);
                w_st.link_up = 0u;
                w_assoc_result = 0u;
                w_wpa_active = 0;
                w_wpa_done = 0;
                w_wpa_m1_seen = 0;
                w_wpa_replay_valid = 0;
                w_cur_ssid_len = 0u;
                if (was_up) {
                    wifi_post_80211_event(4u /* APPLE80211_M_LINK_CHANGED */, 0, 0u);
                    wifi_post_dl_event(12u /* KEV_DL_LINK_OFF */);
                }
            }
            break;
        case 5: /* POWERSAVE */
        case 18: /* INT_MIT */
        case 51: /* COUNTRY_CODE */
            rc = 0;
            break;
        default:
            rc = 45; /* EOPNOTSUPP */
            break;
        }
    }
    return rc;
}

static int wifi_en0_output(void *ifp, void *m)
{
    (void)ifp;
    if (!m) return 0;
    uint32_t len = k_mbuf_pkthdr_len(m);
    if (!w_st.f2_ready || len < 14u || len > 1520u) { k_mbuf_freem(m); return 0; }
    uint8_t eth[1520];
    k_mbuf_copydata(m, 0u, len, eth);
    k_mbuf_freem(m);
    if (exy_wlan_tx(eth, len) == 0) w_st.tx_pkts++;
    return 0;
}

static int wifi_en0_ioctl(void *ifp, uint32_t cmd, void *data)
{
    exy_wifi_a80211[5]++; exy_wifi_a80211[6] = cmd;
    if (cmd == 0xc0286938u /* SIOCGIFMEDIA */ && data) {
        uint8_t *m = (uint8_t *)data;
        *(uint32_t *)(m + 0x10u) = 0x80u; /* IFM_IEEE80211 */
        *(uint32_t *)(m + 0x14u) = 0u;
        *(uint32_t *)(m + 0x18u) = 1u | (w_st.link_up ? 2u : 0u); /* IFM_AVALID | IFM_ACTIVE */
        *(uint32_t *)(m + 0x1cu) = 0x80u;
        uint32_t ucnt = *(uint32_t *)(m + 0x20u);
        uint32_t uptr = *(uint32_t *)(m + 0x24u);
        *(uint32_t *)(m + 0x20u) = 1u;
        if (ucnt >= 1u && uptr) {
            uint32_t mw = 0x80u;
            (void)k_copyout(&mw, uptr, 4u);
        }
        return 0;
    }
    if ((cmd == 0xc02069c9u /* SIOCGA80211 */ || cmd == 0x802069c8u /* SIOCSA80211 */) && data)
        return wifi_handle_a80211((struct xnu_apple80211req *)data, (cmd == 0x802069c8u) ? 1 : 0);
    return k_ether_ioctl(ifp, cmd, data);
}

static void wifi_en0_detach(void *ifp) { (void)ifp; }

/* cpu1mon test join (mon.py wifijoin SSID PASS): req 1 -> 2 linked / 3 failed */
static void wifi_post_80211_event(uint32_t code, const void *extra, uint32_t extra_len);
static void wifi_post_dl_event(uint32_t code);
struct { volatile uint32_t req; char ssid[36]; char pass[68]; } exy_wifi_testjoin __attribute__((aligned(4)));
extern int exy_wlan_join_pass(const char *ssid, const char *pass);
static void wifi_test_join(void)
{
    exy_wifi_testjoin.ssid[35] = 0; exy_wifi_testjoin.pass[67] = 0;
    uint32_t sl = 0; while (exy_wifi_testjoin.ssid[sl]) sl++;
    w_cur_ssid_len = sl > 32u ? 32u : sl;
    for (uint32_t i = 0; i < 32u; i++) w_cur_ssid[i] = i < w_cur_ssid_len ? (uint8_t)exy_wifi_testjoin.ssid[i] : 0u;
    w_st.link_up = 0u; w_wpa_done = 0; w_assoc_fail = 0;
    w_wpa_active = exy_wifi_testjoin.pass[0] ? 1 : 0;
    int rc = -1, linked = 0;
    w_joining = 1u;
    while (!w_escan_done_or_idle()) k_iosleep(10u);
    for (int attempt = 0; attempt < 3 && !linked; attempt++) {
        w_assoc_fail = 0;
        rc = exy_wlan_join_pass(exy_wifi_testjoin.ssid, exy_wifi_testjoin.pass);
        for (int t = 0; rc == 0 && t < 1000 && !w_assoc_fail; t++) {
            if (w_wpa_active ? w_wpa_done : w_st.link_up) { linked = 1; break; }
            k_iosleep(10u);
        }
    }
    w_joining = 0u;
    w_puts("[WIFI-TESTJOIN] rc="); w_putx((uint32_t)rc); w_puts(" linked="); w_putx((uint32_t)linked);
    w_puts(" fail="); w_putx((uint32_t)w_assoc_fail); w_puts(" wpa_done="); w_putx((uint32_t)w_wpa_done); w_puts("\n");
    if (linked) {   /* same notifications as a wifid-initiated join */
        uint8_t bss[6] = { 0 };
        uint32_t bl = 6u, bst = 0xffffffffu;
        if (bcm_cdc_cmd(23u /* WLC_GET_BSSID */, 0, bss, 6u, &bl, &bst) == 0 && bst == 0u)
            for (int i = 0; i < 6; i++) w_cur_bssid[i] = bss[i];
        w_st.link_up = 1u;
        w_assoc_result = 1u;
        wifi_post_80211_event(9u, 0, 0u);
        wifi_post_80211_event(3u, 0, 0u);
        wifi_post_80211_event(4u, 0, 0u);
        wifi_post_dl_event(13u /* KEV_DL_LINK_ON */);
    }
    exy_wifi_testjoin.req = linked ? 2u : 3u;
}

/* control thread: async scan / associate requests from the Apple80211 ioctls (the bus is wlan.c's) */
static void wifi_rx_thread(void *param, int wait_res)
{
    (void)param; (void)wait_res;
    for (;;) {
        if (w_assoc_pending) {
            uint8_t assoc_copy[512];
            uint32_t assoc_len = 0u;
            w_state_lock();
            if (w_assoc_pending) {
                w_assoc_pending = 0u;
                assoc_len = w_assoc_len;
                if (assoc_len > sizeof(assoc_copy)) assoc_len = sizeof(assoc_copy);
                for (uint32_t i = 0u; i < assoc_len; i++) assoc_copy[i] = w_assoc_buf[i];
            }
            w_state_unlock();
            if (assoc_len) {
                k_iosleep(30u);
                (void)wifi_do_associate(assoc_copy, assoc_len);
                continue;
            }
        }
        if (exy_wifi_testjoin.req == 1u) { wifi_test_join(); continue; }
        if (w_scan_pending) {
            w_scan_pending = 0u;
            k_iosleep(30u);
            (void)wifi_do_scan(1);
            continue;
        }
        k_iosleep(20u);
    }
}

/* Matches XNU struct ifnet_init_params (ARM32) */
struct xnu_ifnet_init_params {
    const void *uniqueid;
    uint32_t    uniqueid_len;
    const char *name;
    uint32_t    unit;
    uint32_t    family;
    uint32_t    type;
    void       *output;
    void       *demux;
    void       *add_proto;
    void       *del_proto;
    void       *check_multi;
    void       *framer;
    void       *softc;
    void       *ioctl;
    void       *set_bpf_tap;
    void       *detach;
    void       *event;
    const void *broadcast_addr;
    uint32_t    broadcast_len;
};

static void wifi_attach_en0(void)
{
    if (w_en0) return;
    static const uint8_t bcast[6] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };
    static const char uid[] = "exy-bcm4354-en0";
    struct xnu_ifnet_init_params p;
    for (uint32_t i = 0; i < sizeof(p); i++) ((uint8_t *)&p)[i] = 0u;
    p.uniqueid       = uid;
    p.uniqueid_len   = sizeof(uid) - 1u;
    p.name           = "en";
    p.unit           = 0u;
    p.family         = 2u;   /* IFNET_FAMILY_ETHERNET */
    p.type           = 6u;   /* IFT_ETHER */
    p.output         = (void *)wifi_en0_output;
    p.demux          = (void *)k_ether_demux;
    p.add_proto      = (void *)k_ether_add_proto;
    p.del_proto      = (void *)k_ether_del_proto;
    p.check_multi    = (void *)k_ether_check_multi;
    p.framer         = (void *)k_ether_frameout;
    p.softc          = &w_st;
    p.ioctl          = (void *)wifi_en0_ioctl;
    p.detach         = (void *)wifi_en0_detach;
    p.broadcast_len  = 6u;
    p.broadcast_addr = bcast;

    void *ifp = 0;
    int arc = k_ifnet_allocate(&p, &ifp);
    w_puts("[WIFI-EN0] alloc="); w_putx((uint32_t)arc);
    w_puts(" ifp="); w_putx((uint32_t)(uintptr_t)ifp);
    if (arc != 0 || !ifp) {
        w_puts("\n");
        return;
    }
    k_ifnet_set_mtu(ifp, 1500u);
    k_ifnet_set_addrlen(ifp, 6u);
    k_ifnet_set_hdrlen(ifp, 14u);
    k_ifnet_set_baudrate(ifp, 54000000ull);
    k_ifnet_set_flags(ifp, 0x8843u /* UP|BROADCAST|RUNNING|SIMPLEX|MULTICAST */, 0xffffu);

    /* Minimal sockaddr_dl for ifnet_attach (sdl_nlen=0, MAC at sdl_data[0..5]) */
    uint8_t sdl[20];
    for (int i = 0; i < 20; i++) sdl[i] = 0u;
    sdl[0] = 20u;  /* sdl_len */
    sdl[1] = 18u;  /* AF_LINK */
    sdl[4] = 6u;   /* IFT_ETHER */
    sdl[5] = 0u;   /* sdl_nlen = 0 (XNU fills if_xname) */
    sdl[6] = 6u;   /* sdl_alen = 6 */
    for (int i = 0; i < 6; i++) sdl[8 + i] = w_st.mac[i];

    int trc = k_ifnet_attach(ifp, sdl);
    w_puts(" att="); w_putx((uint32_t)trc);
    w_puts("\n");
    if (trc == 0) {
        w_en0 = ifp;
        w_st.en0_attached = 1u;
        (void)k_ifnet_set_lladdr(ifp, w_st.mac, 6u);
        (void)k_bpf_attach(ifp, 1u /* DLT_EN10MB */, 14u, 0, 0);
        if (!w_rx_started) {
            void *th = 0;
            if (k_thread_start(wifi_rx_thread, 0, &th) == 0)
                w_rx_started = 1;
        }
        /* IOKit registration (wifid's trigger) only once configd has en0 in State:/Network/Interface:
         * wifid checks the dynamic store right away and does not retry */
        k_iosleep(5000u);
        wifi_register_iokit();
    }
}


static void wifi_late_attach(void *p, int w)
{
    (void)p; (void)w;
    k_iosleep(60000u);
    wifi_attach_en0();
    for (;;) k_iosleep(3600000u);
}

/* wlan.c: firmware up */
void exy_wifi_ready(const uint8_t mac[6])
{
    for (int i = 0; i < 6; i++) w_st.mac[i] = mac[i];
    w_st.probed = w_st.fw_loaded = w_st.f2_ready = 1u;
    w_st.chip_id = 0x4354u;
    /* attach once userspace (configd, wifid) runs: they pick en0 up from the attach events, as with
     * m0xnu's late, userspace-triggered firmware load; an en0 present before launchd stays invisible */
    void *th = 0;
    if (k_thread_start(wifi_late_attach, 0, &th) != 0)
        wifi_attach_en0();
}
