/*
 * audio_h7s78.c - metronome click through the WM8904 codec of the
 * STM32H7S78-DK (headphone jack).
 *
 *   I2S6 (SPI6 in I2S mode) master transmitter, Philips, 16 bit stereo:
 *     MCK PA3 (AF5), CK PA5, WS PA4, SDO PB5 (AF8)
 *   Kernel clock: PLL3Q = 400 MHz / 8 = 50 MHz (PLL3 is set up in lcd_init)
 *     MCLK = 50 MHz / 4 = 12.5 MHz = 256 x fs  ->  fs = 48.83 kHz
 *   WM8904 (I2C1, 0x1A) slave, SYSCLK = MCLK, 256 fs, "48 kHz" rate setting.
 *   No DMA: the SPI6 interrupt fills the FIFO (one L/R pair per request,
 *   ~49 k interrupts/s, a few instructions each).
 *
 * The click itself is a decaying sine, like in the Windows simulator:
 * 1760 Hz accent, 1100 Hz beat, ~6 ms decay, ~40 ms long.
 */
#include "audio_h7s78.h"
#include "main.h"
#include "i2c1.h"
#include "wm8904/wm8904.h"

#define FS_HZ          48828.125f
#define CLICK_SAMPLES  2000u              /* ~41 ms */
#define FIFO_PACKET    2u                 /* FTHLV: halfwords per TXP (one L/R pair) */

/* ---- click synth (runs in the SPI6 interrupt) ----------------------------- */

static int16_t        snd[2][CLICK_SAMPLES];     /* [0] beat, [1] accent, full scale */
static volatile uint8_t  req;                     /* 0 none, 1 beat, 2 accent */
static volatile uint8_t  req_level;
static const int16_t    *cur;                     /* playing sound or NULL */
static uint32_t          pos;
static int32_t           gain;                    /* 0..32767 */
static uint8_t           right;                   /* next halfword is the right channel */
static int16_t           sample;

/* Without libm: sine by the two-term recurrence y[n] = 2cos(w) y[n-1] - y[n-2],
 * exponential decay by a constant factor per sample. */
static float cos_taylor(float x)
{
    float x2 = x * x;
    return 1.0f - x2 / 2.0f + x2 * x2 / 24.0f - x2 * x2 * x2 / 720.0f;
}

static void render(void)
{
    const float decay = 0.996592f;                 /* exp(-1 / (0.006 s * fs)) */
    for (int k = 0; k < 2; k++) {
        float w = 6.2831853f * (k ? 1760.0f : 1100.0f) / FS_HZ;
        float c2 = 2.0f * cos_taylor(w);
        float y1 = 0.0f;                           /* sin(0)   */
        float y2 = -w + w * w * w / 6.0f;          /* sin(-w)  */
        float env = 30000.0f;
        for (uint32_t i = 0; i < CLICK_SAMPLES; i++) {
            snd[k][i] = (int16_t)(y1 * env);
            float y0 = c2 * y1 - y2;
            y2 = y1;
            y1 = y0;
            env *= decay;
        }
    }
}

void audio_click(bool accent, uint8_t level)
{
    req_level = level > 127u ? 127u : level;
    req = accent ? 2u : 1u;
}

static inline int16_t next_halfword(void)
{
    if (right) {                      /* same sample on both channels */
        right = 0;
        return sample;
    }
    right = 1;
    uint8_t r = req;
    if (r) {
        req = 0;
        cur = snd[r - 1u];
        pos = 0;
        gain = (int32_t)req_level * 258;          /* 127 -> 32766 */
    }
    if (cur) {
        sample = (int16_t)(((int32_t)cur[pos] * gain) >> 15);
        if (++pos >= CLICK_SAMPLES) cur = 0;
    } else {
        sample = 0;
    }
    return sample;
}

void SPI6_IRQHandler(void)
{
    volatile uint16_t *txdr = (volatile uint16_t *)&SPI6->TXDR;
    while (SPI6->SR & SPI_SR_TXP) {
        for (uint32_t i = 0; i < FIFO_PACKET; i++) {
            *txdr = (uint16_t)next_halfword();
        }
    }
    if (SPI6->SR & SPI_SR_UDR) {
        SPI6->IFCR = SPI_IFCR_UDRC;
    }
}

/* ---- I2S6 ----------------------------------------------------------------- */

static void i2s_start(void)
{
    GPIO_InitTypeDef g = {0};
    __HAL_RCC_GPIOA_CLK_ENABLE();
    __HAL_RCC_GPIOB_CLK_ENABLE();
    g.Mode = GPIO_MODE_AF_PP;
    g.Pull = GPIO_NOPULL;
    g.Speed = GPIO_SPEED_FREQ_HIGH;
    g.Pin = GPIO_PIN_3;               g.Alternate = GPIO_AF5_SPI6; HAL_GPIO_Init(GPIOA, &g);
    g.Pin = GPIO_PIN_4 | GPIO_PIN_5;  g.Alternate = GPIO_AF8_SPI6; HAL_GPIO_Init(GPIOA, &g);
    g.Pin = GPIO_PIN_5;               g.Alternate = GPIO_AF8_SPI6; HAL_GPIO_Init(GPIOB, &g);

    __HAL_RCC_PLL3CLKOUT_ENABLE(RCC_PLL_QCLK);
    MODIFY_REG(RCC->CCIPR4, RCC_CCIPR4_SPI6SEL, RCC_SPI6CLKSOURCE_PLL3Q);
    __HAL_RCC_SPI6_CLK_ENABLE();

    SPI6->CR1 = 0;
    SPI6->I2SCFGR = SPI_I2SCFGR_I2SMOD |
                    (2u << SPI_I2SCFGR_I2SCFG_Pos) |      /* master transmit  */
                    (0u << SPI_I2SCFGR_I2SSTD_Pos) |      /* Philips          */
                    (0u << SPI_I2SCFGR_DATLEN_Pos) |      /* 16 bit data      */
                    (2u << SPI_I2SCFGR_I2SDIV_Pos) |      /* /4 with ODD = 0  */
                    SPI_I2SCFGR_MCKOE;
    SPI6->CFG1 = (FIFO_PACKET - 1u) << SPI_CFG1_FTHLV_Pos;
    SPI6->CFG2 = SPI_CFG2_AFCNTR;                         /* keep driving the pins */
    SPI6->IER = SPI_IER_TXPIE;
    SPI6->CR1 = SPI_CR1_SPE;
    SPI6_IRQHandler();                                    /* prefill the FIFO */
    SPI6->CR1 = SPI_CR1_SPE | SPI_CR1_CSTART;

    HAL_NVIC_SetPriority(SPI6_IRQn, 2, 0);                /* below TIM2 / UART7 */
    HAL_NVIC_EnableIRQ(SPI6_IRQn);
}

/* ---- WM8904 bus glue for ST's component driver ---------------------------- */

#define WM8904_ADDR7  0x1Au                               /* 8-bit 0x34 */

static int32_t io_init(void)    { i2c1_init(); return 0; }
static int32_t io_deinit(void)  { return 0; }
static int32_t io_tick(void)    { return (int32_t)HAL_GetTick(); }

static int32_t io_write(uint16_t addr, uint16_t reg, uint8_t *data, uint16_t len)
{
    (void)addr;
    uint8_t b[3] = { (uint8_t)reg, data[0], len > 1u ? data[1] : 0u };
    return i2c1_write(WM8904_ADDR7, b, (uint32_t)len + 1u) ? 0 : -1;
}

static int32_t io_read(uint16_t addr, uint16_t reg, uint8_t *data, uint16_t len)
{
    (void)addr;
    return i2c1_read_reg(WM8904_ADDR7, (uint8_t)reg, data, len) ? 0 : -1;
}

static WM8904_Object_t codec;

bool audio_init(void)
{
    render();
    i2s_start();                      /* MCLK must run for the codec's DC servo */
    HAL_Delay(5);

    const WM8904_IO_t io = { io_init, io_deinit, (uint16_t)(WM8904_ADDR7 << 1), io_write, io_read, io_tick };
    if (WM8904_RegisterBusIO(&codec, &io) != WM8904_OK) {
        return false;
    }
    uint8_t id[2] = { 0, 0 };         /* register 0 reads 0x8904 (ST's ReadID does not return it) */
    if (!i2c1_read_reg(WM8904_ADDR7, 0x00u, id, 2u) || ((id[0] << 8) | id[1]) != 0x8904) {
        return false;
    }
    WM8904_Init_t init = {
        .InputDevice  = WM8904_IN_NONE,
        .OutputDevice = WM8904_OUT_HEADPHONE,
        .Frequency    = WM8904_FREQUENCY_48K,
        .Resolution   = WM8904_RESOLUTION_16B,
        .Volume       = 80u,
    };
    if (WM8904_Init(&codec, &init) != WM8904_OK) {
        return false;
    }
    if (WM8904_Play(&codec) != WM8904_OK) {
        return false;
    }
    audio_click(true, 100u);          /* one click at start-up: the output works */
    return true;
}
