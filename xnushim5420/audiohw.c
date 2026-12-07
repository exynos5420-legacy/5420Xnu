/* Audio hardware: WM5102 codec on SPI2 + Exynos I2S0 fed by IDMA from a contiguous DRAM ring. The UEFI cores
 * (~/exynos5/uefi/Exynos5420Pkg Drivers/SpiDxe/SpiCore.c, Audio/Wm5102Core.c, Audio/ExynosI2sCore.c, same as the
 * Windows exynosaudio driver) are built unchanged; this file is the board (chagall: LDOENA GPG0(1), /RESET GPG0(6),
 * SPI2 on GPB1(1-4), CS GPB1(2)) and the SPI2 clock/pin setup that UEFI's SpiDxe does at boot.
 * Ring: AUDIO_RING_PA (reserved RAM above XNU, below cpu1mon), mapped uncached; IDMA loops over it by itself and
 * its position is the hardware play clock (audio.c turns it into CoreAudio zero timestamps). */
#include <stdint.h>
#include "ExynosEnv.h"
#include "../uefi/Drivers/SpiDxe/SpiCore.c"
#include "../uefi/Drivers/Audio/Wm5102Core.c"
#include "../uefi/Drivers/Audio/ExynosI2sCore.c"

typedef uintptr_t (*ml_io_map_t)(uintptr_t pa, uint32_t size);
#define ml_io_map ((ml_io_map_t)0x800c0bf5)

#define AUDIO_RING_PA     0x59800000u
#define AUDIO_RING_BYTES  0x10000u           /* 16384 stereo 16-bit frames = 341 ms */
#define SPI2_PA           0x12D40000u
#define GPIO_LB_PA        0x14000000u        /* GPG0 at +0x080 */
#define GPIO_B_PA         0x14010000u        /* GPB1 at +0x080 */
#define CMU_TOP_PA        0x10020000u
#define GPG0              0x080u

static EXYNOS_SPI spi;
static WM5102 codec;
static EXYNOS_I2S i2s;
static uintptr_t gpio_lb;
volatile uint32_t *exy_audio_ring;
int exy_audio_hw_state;                       /* 0 untried, 1 ready, < 0 failed step */
uint32_t exy_audio_hw_dbg[8];                 /* id, rev, headphones, starts, last pos, spi timeouts */

static INTN codec_xfer(VOID *ctx, CONST UINT8 *tx, UINTN txl, UINT8 *rx, UINTN rxl)
{
    (void)ctx;
    return SpiCoreTransfer(&spi, tx, txl, rx, rxl);
}

static void gpio_out(uintptr_t bank, unsigned pin, int hi)
{
    MmioAndThenOr32(bank + 0x4u, ~(1u << pin), (hi ? 1u : 0u) << pin);
    MmioAndThenOr32(bank + 0x0u, ~(0xFu << (pin * 4u)), 1u << (pin * 4u));
    MmioAnd32(bank + 0x8u, ~(3u << (pin * 2u)));
}

int exy_audio_hw_init(void)
{
    if (exy_audio_hw_state)
        return exy_audio_hw_state > 0 ? 0 : exy_audio_hw_state;
    uintptr_t cmu = ml_io_map(CMU_TOP_PA, 0x1000), gpb = ml_io_map(GPIO_B_PA, 0x1000);
    gpio_lb = ml_io_map(GPIO_LB_PA, 0x1000);
    spi.Base = ml_io_map(SPI2_PA, 0x1000);
    i2s.I2s = ml_io_map(EXYNOS_I2S0_PHYS, 0x1000);
    i2s.Audss = ml_io_map(EXYNOS_AUDSS_PHYS, 0x1000);
    i2s.Gpz = ml_io_map(EXYNOS_GPZ_PHYS, 0x1000);
    i2s.Pmu = ml_io_map(EXYNOS_PMU_PHYS, 0x5000);   /* MAU_CONFIG at +0x40E0 */
    exy_audio_ring = (volatile uint32_t *)ml_io_map(AUDIO_RING_PA, AUDIO_RING_BYTES);
    if (!cmu || !gpb || !gpio_lb || !spi.Base || !i2s.I2s || !i2s.Audss || !i2s.Gpz || !i2s.Pmu || !exy_audio_ring)
        return exy_audio_hw_state = -1;
    /* SCLK_SPI2 = XXTI 24 MHz /1, pre-divider /2, unmasked, gate on (SpiDxe) */
    MmioAndThenOr32(cmu + 0x254u, ~(7u << 28), 0u);
    MmioAndThenOr32(cmu + 0x55Cu, ~(0xFu << 28), 0u);
    MmioAndThenOr32(cmu + 0x568u, ~(0xFFu << 24), 1u << 24);
    MmioOr32(cmu + 0x354u, 1u << 28);
    MmioOr32(cmu + 0x950u, 1u << 18);
    for (unsigned pin = 1; pin <= 4; pin++) {
        if (pin == 2) continue;                                   /* chip select: GPIO, SpiCore drives it */
        MmioAndThenOr32(gpb + 0x80u + 0x0u, ~(0xFu << (pin * 4u)), 5u << (pin * 4u));
        MmioAndThenOr32(gpb + 0x80u + 0x8u, ~(3u << (pin * 2u)), 3u << (pin * 2u));
        MmioAndThenOr32(gpb + 0x80u + 0xCu, ~(3u << (pin * 2u)), 3u << (pin * 2u));
    }
    spi.CsBank = gpb + 0x80u;
    spi.CsPin = 2;
    SpiCoreInit(&spi);
    /* codec in reset, LDO on, audio block + MCLK1 up, out of reset */
    gpio_out(gpio_lb + GPG0, 6, 0);
    gpio_out(gpio_lb + GPG0, 1, 1);
    EnvSleepMs(5);
    if (ExynosI2sPowerUp(&i2s) != 0)
        return exy_audio_hw_state = -2;
    EnvSleepMs(2);
    gpio_out(gpio_lb + GPG0, 6, 1);
    EnvSleepMs(10);
    codec.Xfer = codec_xfer;
    codec.Context = 0;
    if (Wm5102Init(&codec) != 0) {
        exy_audio_hw_dbg[0] = codec.Id; exy_audio_hw_dbg[5] = spi.Timeouts;
        return exy_audio_hw_state = -3;
    }
    Wm5102JackInit(&codec);
    codec.Headphones = Wm5102JackPresent(&codec);
    exy_audio_hw_dbg[0] = codec.Id; exy_audio_hw_dbg[1] = codec.Rev; exy_audio_hw_dbg[2] = codec.Headphones;
    for (uint32_t i = 0; i < AUDIO_RING_BYTES / 4u; i++) exy_audio_ring[i] = 0;
    return exy_audio_hw_state = 1, 0;
}

/* 0..100 (CoreAudio scalar, -57..0 dB) -> DAC volume, 0x80 = 0 dB, 0.5 dB steps */
static uint8_t dac_vol(uint32_t v)
{
    if (v > 100u) v = 100u;
    return (uint8_t)(0x80u - ((100u - v) * 114u) / 100u);
}

int exy_audio_hw_start(uint32_t vol)
{
    if (exy_audio_hw_init() != 0) return -1;
    for (uint32_t i = 0; i < AUDIO_RING_BYTES / 4u; i++) exy_audio_ring[i] = 0;
    codec.Headphones = Wm5102JackPresent(&codec);
    ExynosI2sConfigure(&i2s);
    if (Wm5102StartPlayback(&codec, dac_vol(vol)) != 0) return -2;
    ExynosI2sStart(&i2s, AUDIO_RING_PA, AUDIO_RING_BYTES, AUDIO_RING_BYTES / 4u, FALSE);
    exy_audio_hw_dbg[3]++;
    return 0;
}

void exy_audio_hw_stop(void)
{
    if (exy_audio_hw_state <= 0) return;
    ExynosI2sStop(&i2s);
    Wm5102StopPlayback(&codec);
}

uint32_t exy_audio_hw_pos(void)                 /* byte offset IDMA reads next */
{
    if (exy_audio_hw_state <= 0) return 0;
    return exy_audio_hw_dbg[4] = ExynosI2sPosition(&i2s);
}

void exy_audio_hw_volume(uint32_t vol, int mute)
{
    if (exy_audio_hw_state <= 0) return;
    Wm5102SetVolume(&codec, dac_vol(vol), mute || !vol);
}
