/* Wi-Fi: Broadcom BCM4354 (FullMAC) on dw_mmc1, the tab's UEFI/Windows cores built unchanged (DW-MMC host,
 * BcmSdio SDIO/backplane/firmware/SDPCM/BCDC, BcmWpa host WPA2-PSK). Board as exynoswlan (identical on chagall):
 * WLAN_EN GPY7(7), SDIO pins GPC1(0,1,3-6) function 2, sclk_dwmci1 from CPLL. Firmware + NVRAM: the boot image
 * blob at WIFI_PACK_PA ('WFW0', fw_len, nv_len, 0, fw, nv), copied there by the mkxnu trampoline.
 * Stage 1: bring-up in a kernel thread, MAC, scan; state in exy_wlan for cpu1mon. */
#include <stdint.h>
#include "MmcEnv.h"
#include "../uefi/Drivers/SdCardDxe/Dwmci.c"
#include "../uefi/Drivers/BcmWlan/BcmSdio.c"
#include "../uefi/Drivers/BcmWlan/BcmWpa.c"

typedef uintptr_t (*ml_io_map_t)(uintptr_t pa, uint32_t size);
#define ml_io_map        ((ml_io_map_t)0x800c0bf5)
#define iomem_with_phys  ((void *(*)(uint32_t, uint32_t, uint32_t))0x8035a161)
#define iomem_map_opt    ((void *(*)(void *, uint32_t))0x8035fc55)
#define iomap_get_va     ((uintptr_t (*)(void *))0x8035f955)
#define kthread_start    ((int (*)(void (*)(void *, int), void *, void **))0x80042c15)
#define mach_abs_time    ((uint64_t (*)(void))0x800cb655)
#define iosleep_ms       ((void (*)(uint32_t))0x80328fd1)

#define WIFI_PACK_PA     0x59900000u
#define WIFI_PACK_MAX    0x00100000u
#define WIFI_DMA_PA      0x59A00000u
#define WIFI_DMA_SIZE    0x00100000u
#define WIFI_STATE_PA    0x59B00000u
#define WIFI_STATE_SIZE  0x00010000u
#define MMC1_PA          0x12210000u
#define CMU_PAGE_PA      0x10020000u
#define GPIO_RT_PA       0x13400000u     /* GPY7 at +0x000 */
#define GPIO_T_PA        0x13410000u     /* GPC1 at +0x020 */

struct exy_wlan_state {
    uint32_t magic, stage, err, ciu_hz, chip, rev, frames, errors;
    uint8_t mac[6], pad[2];
    uint32_t polls, events, scan_n;
    char scan[16][36];                   /* "rssi ch ssid" for the first 16 BSSs */
} exy_wlan __attribute__((aligned(64)));

UINT8 exy_wifi_mac[6] __attribute__((aligned(4))) = { 0x02, 0x00, 0x54, 0x58, 0x45, 0x01 };
static uintptr_t dma_va;
static uint32_t dma_used;
VOID *exy_wlan_dma_alloc(UINTN pages)
{
    uint32_t n = (uint32_t)pages * 4096u;
    if (!dma_va || dma_used + n > WIFI_DMA_SIZE) return 0;
    void *p = (void *)(dma_va + dma_used);
    dma_used += n;
    return p;
}
UINT32 exy_wlan_dma_phys(const VOID *va) { return WIFI_DMA_PA + (uint32_t)((uintptr_t)va - dma_va); }
UINT64 exy_wlan_ticks(void) { return mach_abs_time(); }
void exy_wlan_stall(UINTN us)
{
    if (us >= 2000u) iosleep_ms((uint32_t)(us / 1000u));
    else exy_mali_udelay((uint32_t)us);
}

static BCM_SDIO *bcm;
static uintptr_t mmc, cmu, gpio_rt, gpio_t;

static void wlan_power(int on)
{
    MmioWrite32(gpio_rt + 0x4u, on ? (MmioRead32(gpio_rt + 0x4u) | (1u << 7)) : (MmioRead32(gpio_rt + 0x4u) & ~(1u << 7)));
    MmioWrite32(gpio_rt + 0x0u, (MmioRead32(gpio_rt + 0x0u) & ~(0xFu << 28)) | (1u << 28));
}

static void wlan_pins(void)
{
    for (uint32_t pin = 0; pin <= 6; pin++) {
        if (pin == 2) continue;                                   /* GPS_EN */
        MmioWrite32(gpio_t + 0x20u, (MmioRead32(gpio_t + 0x20u) & ~(0xFu << (pin * 4))) | (2u << (pin * 4)));
        MmioWrite32(gpio_t + 0x28u, (MmioRead32(gpio_t + 0x28u) & ~(3u << (pin * 2))) | (pin == 0 ? 0u : (3u << (pin * 2))));
        MmioWrite32(gpio_t + 0x2Cu, (MmioRead32(gpio_t + 0x2Cu) & ~(3u << (pin * 2))) | (1u << (pin * 2)));
    }
}

/* sclk_dwmci1 = CPLL / 1; CIU clock = that / 4 (CLKSEL) - as exynoswlan ClockInit */
static uint32_t wlan_clock(void)
{
    MmioWrite32(cmu + 0x944u, MmioRead32(cmu + 0x944u) | (1u << 13));
    MmioWrite32(cmu + 0x340u, MmioRead32(cmu + 0x340u) | (1u << 12));
    uint32_t con = MmioRead32(cmu + 0x120u);
    uint32_t m = (con >> 16) & 0x3FFu, p = (con >> 8) & 0x3Fu, s = con & 7u;
    if (!p) return 0;
    uint32_t cpll = (uint32_t)((24000000ull * m) / ((uint64_t)p << s));
    MmioWrite32(cmu + 0x244u, (MmioRead32(cmu + 0x244u) & ~(7u << 12)) | (1u << 12));
    MmioWrite32(cmu + 0x54Cu, MmioRead32(cmu + 0x54Cu) & ~(0x3FFu << 10));
    exy_mali_udelay(100);
    return cpll / 4u;
}

extern void exy_wifi_rx_eth(const uint8_t *eth, uint32_t len);
extern void exy_wifi_rx_event(const uint8_t *ev, uint32_t len);
extern void exy_wifi_keys_installed(void);
extern void exy_wifi_ready(const uint8_t mac[6]);

static void wlan_rx(VOID *ctx, UINT8 ch, UINT8 *p, UINT32 len)
{
    (void)ctx;
    if (ch == BCM_CHANNEL_EVENT) { exy_wlan.events++; exy_wifi_rx_event(p, len); }
    else if (ch == BCM_CHANNEL_DATA) exy_wifi_rx_eth(p, len);
}

/* ---- bus API for wifi.c (m0xnu's en0 / Apple80211 layer); one mutex around every BcmSdio call ---- */
#define bus_iolock_alloc ((void *(*)(void))0x8032969d)
#define bus_iolock_mach  ((void *(*)(void *))0x80329749)
#define bus_mtx_lock     ((void (*)(void *))0x800c2ae9)
#define bus_mtx_unlock   ((void (*)(void *))0x800c2b79)
static void *bus_mtx;
static void bus_lock(void) { if (bus_mtx) bus_mtx_lock(bus_mtx); }
static void bus_unlock(void) { if (bus_mtx) bus_mtx_unlock(bus_mtx); }
static uint8_t txbuf[1600];

int exy_wlan_ioctl(uint32_t cmd, int set, uint8_t *buf, uint32_t len, uint32_t *out_len, uint32_t *status)
{
    if (exy_wlan.stage < 5 || len > BCM_IOCTL_MAX) return -1;
    bus_lock();
    EFI_STATUS st = BcmIoctl(bcm, cmd, set ? TRUE : FALSE, buf, len, 2000);
    uint32_t ist = bcm->IoctlStatus;
    bus_unlock();
    if (status) *status = EFI_ERROR(st) ? (ist ? ist : 0xffffffffu) : 0u;
    if (out_len && *out_len > len) *out_len = len;
    return EFI_ERROR(st) && !ist ? -2 : 0;
}

int exy_wlan_tx(const uint8_t *eth, uint32_t len)
{
    if (exy_wlan.stage < 5 || len < 14u || len + 4u > sizeof(txbuf)) return -1;
    bus_lock();
    txbuf[0] = 0x20u; txbuf[1] = 0; txbuf[2] = 0; txbuf[3] = 0;       /* BDC v2 */
    CopyMem(txbuf + 4, eth, len);
    EFI_STATUS st = BcmSdioSend(bcm, BCM_CHANNEL_DATA, txbuf, len + 4u);
    bus_unlock();
    return EFI_ERROR(st) ? -2 : 0;
}

/* BcmJoin() with wifid's PMK (Apple80211 hands the kernel the PMK, not the passphrase); pmk NULL = open */
int exy_wlan_join(const uint8_t *ssid, uint32_t slen, const uint8_t *pmk)
{
    if (exy_wlan.stage < 5) return -1;
    UINT8 sb[36], ev[16];
    if (slen > 32u) slen = 32u;
    bus_lock();
    bcm->WpaActive = FALSE;
    ZeroMem(ev, sizeof(ev));
    BcmIovarGet(bcm, "event_msgs", ev, sizeof(ev));
    for (UINTN i = 0; i < ARRAY_SIZE(mEvents); i++) ev[mEvents[i] / 8] |= (UINT8)(1u << (mEvents[i] % 8));
    ev[69 / 8] |= (UINT8)(1u << (69 % 8));
    BcmIovarSet(bcm, "event_msgs", ev, sizeof(ev));
    BcmIovarSetInt(bcm, "bus:rxglom", 0);
    BcmIoctlSetInt(bcm, WLC_SET_INFRA, 1);
    BcmIoctlSetInt(bcm, WLC_SET_AUTH, 0);
    EFI_STATUS st = EFI_SUCCESS;
    if (pmk) {
        CHAR8 ss[33];
        CopyMem(ss, ssid, slen); ss[slen] = 0;
        st = BcmWpaSetup(bcm, ss, slen, "placeholder");          /* MAC, seed, state; PMK replaced below */
        if (!EFI_ERROR(st)) {
            CopyMem(bcm->WpaPmk, pmk, 32);
            BcmIoctlSetInt(bcm, WLC_SET_WSEC, AES_ENABLED | TKIP_ENABLED);
            BcmIoctlSetInt(bcm, WLC_SET_WPA_AUTH, WPA2_AUTH_PSK);
        }
    } else {
        BcmIoctlSetInt(bcm, WLC_SET_WSEC, 0);
        BcmIoctlSetInt(bcm, WLC_SET_WPA_AUTH, 0);
    }
    if (!EFI_ERROR(st)) {
        ZeroMem(sb, sizeof(sb));
        Put32Le(sb, slen);
        CopyMem(sb + 4, ssid, slen);
        st = BcmIoctl(bcm, WLC_SET_SSID, TRUE, sb, sizeof(sb), 1000);
    }
    bus_unlock();
    exy_mali_printf("WLAN: join (%s) %x\n", pmk ? "wpa2" : "open", (uint32_t)st);
    return EFI_ERROR(st) ? -2 : 0;
}

void exy_wlan_link_down(void) { bus_lock(); BcmWpaLinkDown(bcm); bus_unlock(); }

/* debug: plain BcmJoin with a passphrase (PBKDF2 in the core), as the UEFI WlanTest does */
int exy_wlan_join_pass(const char *ssid, const char *pass)
{
    if (exy_wlan.stage < 5) return -1;
    bus_lock();
    EFI_STATUS st = BcmJoin(bcm, ssid, (pass && pass[0]) ? pass : NULL);
    bus_unlock();
    exy_mali_printf("WLAN: test join '%s' -> %x\n", ssid, (uint32_t)st);
    return EFI_ERROR(st) ? -2 : 0;
}

static void wlan_thread(void *param, int wr)
{
    (void)param; (void)wr;
    const uint32_t *pack = (const uint32_t *)ml_io_map(WIFI_PACK_PA, WIFI_PACK_MAX);
    mmc = ml_io_map(MMC1_PA, 0x1000);
    cmu = ml_io_map(CMU_PAGE_PA, 0x1000);
    gpio_rt = ml_io_map(GPIO_RT_PA, 0x1000);
    gpio_t = ml_io_map(GPIO_T_PA, 0x1000);
    dma_va = ml_io_map(WIFI_DMA_PA, WIFI_DMA_SIZE);
    void *smd = iomem_with_phys(WIFI_STATE_PA, WIFI_STATE_SIZE, 3u);
    void *smap = smd ? iomem_map_opt(smd, 0u) : 0;            /* default cache: normal cached RAM */
    bcm = smap ? (BCM_SDIO *)iomap_get_va(smap) : 0;
    exy_wlan.stage = 1;
    { void *l = bus_iolock_alloc(); bus_mtx = l ? bus_iolock_mach(l) : 0; }
    if (!pack || !mmc || !cmu || !gpio_rt || !gpio_t || !dma_va || !bcm || pack[0] != 0x30574657u /* 'WFW0' */) {
        exy_wlan.err = 0x100u | (pack ? (pack[0] == 0x30574657u) : 2u);
        exy_mali_printf("WLAN: setup failed (pack %x)\n", pack ? pack[0] : 0u);
        return;
    }
    uint32_t fwlen = pack[1], nvlen = pack[2];
    const uint8_t *fw = (const uint8_t *)(pack + 4), *nv = fw + fwlen;
    ZeroMem(bcm, sizeof(*bcm));
    bcm->RxHandler = wlan_rx;
    exy_mali_printf("WLAN: fw %u bytes, nvram %u, state %u bytes\n", fwlen, nvlen, (uint32_t)sizeof(*bcm));

    wlan_power(0);
    iosleep_ms(50);
    wlan_pins();
    wlan_power(1);
    iosleep_ms(200);
    exy_wlan.ciu_hz = wlan_clock();
    exy_wlan.stage = 2;
    EFI_STATUS st = exy_wlan.ciu_hz ? BcmSdioAttach(bcm, (UINT32)mmc, exy_wlan.ciu_hz) : EFI_DEVICE_ERROR;
    if (!EFI_ERROR(st)) { exy_wlan.stage = 3; st = BcmSdioDownload(bcm, fw, fwlen, (const CHAR8 *)nv, nvlen); }
    if (!EFI_ERROR(st)) { exy_wlan.stage = 4; st = BcmSdioBusInit(bcm); }
    exy_wlan.chip = bcm->ChipId; exy_wlan.rev = bcm->ChipRev;
    if (EFI_ERROR(st)) {
        exy_wlan.err = (uint32_t)st;
        exy_mali_printf("WLAN: bring-up failed at stage %u: %x\n", exy_wlan.stage, (uint32_t)st);
        wlan_power(0);
        return;
    }
    exy_wlan.stage = 5;
    {   /* the MAC mkxnu5420.py put here (WIFI_MAC, = the DT's mac-address-wifi0); NVRAM has a placeholder */
        extern UINT8 exy_wifi_mac[6];
        BcmIovarSet(bcm, "cur_etheraddr", exy_wifi_mac, 6);
    }
    BcmIovarGet(bcm, "cur_etheraddr", exy_wlan.mac, 6);
    exy_mali_printf("WLAN: BCM%x rev %u up, MAC %02x:%02x:%02x:%02x:%02x:%02x\n", exy_wlan.chip, exy_wlan.rev,
                    exy_wlan.mac[0], exy_wlan.mac[1], exy_wlan.mac[2], exy_wlan.mac[3], exy_wlan.mac[4], exy_wlan.mac[5]);
    exy_wlan.magic = 0x4E414C57u;   /* 'WLAN' */
    BcmIoctlSetInt(bcm, WLC_UP, 0);
    {   /* events from the start: the BcmJoin set + ESCAN_RESULT (69) for the Apple80211 scans */
        UINT8 ev[16];
        ZeroMem(ev, sizeof(ev));
        BcmIovarGet(bcm, "event_msgs", ev, sizeof(ev));
        for (UINTN i = 0; i < ARRAY_SIZE(mEvents); i++) ev[mEvents[i] / 8] |= (UINT8)(1u << (mEvents[i] % 8));
        ev[69 / 8] |= (UINT8)(1u << (69 % 8));
        BcmIovarSet(bcm, "event_msgs", ev, sizeof(ev));
        BcmIovarSetInt(bcm, "bus:rxglom", 0);
    }
    exy_wifi_ready(exy_wlan.mac);
    for (;;) {
        exy_wlan.polls++;
        bus_lock();
        UINT32 n = BcmSdioPoll(bcm);
        BOOLEAN keys = BcmWpaService(bcm);
        exy_wlan.frames = bcm->Frames; exy_wlan.errors = bcm->Errors;
        bus_unlock();
        if (keys) exy_wifi_keys_installed();
        iosleep_ms(n ? 2 : 10);
    }
}

void exy_wlan_start(void)
{
    static int started;
    if (started) return;
    started = 1;
    void *th = 0;
    if (kthread_start(wlan_thread, 0, &th) != 0)
        exy_mali_printf("WLAN: thread start failed\n");
}
