/*
 * sd_h7s78.c - see sd_h7s78.h. Pins and settings as in the board's BSP
 * (stm32h7s78_discovery_sd.c).
 *
 * Data goes by the SDMMC's own DMA through one buffer in AXI SRAM, so callers
 * may use any address and alignment, and the cache is looked after in one
 * place. The main loop waits for the end of a transfer; the tick and the MIDI
 * output have higher interrupt priorities and go on.
 *
 * Any error, or a card taken out, stops the driver: every later call fails at
 * once until sd_start().
 */
#include "sd_h7s78.h"
#include "stm32h7rsxx_hal.h"
#include "ff.h"
#include "diskio.h"
#include <string.h>

#define SECTOR      512u
#define BUF_SECTORS 32u
#define TIMEOUT_MS  1000u       /* the SD standard allows a card 250-500 ms per write */

static SD_HandleTypeDef hsd;
static volatile bool    done, error;
static bool             started;
static uint8_t          buf[BUF_SECTORS * SECTOR] __attribute__((aligned(32)));

bool sd_ok(void) { return started; }

bool sd_present(void)
{
    static bool ready;
    if (!ready) {                       /* port M: its supply is on since board_gpio_init() */
        GPIO_InitTypeDef g = { 0 };
        __HAL_RCC_GPIOM_CLK_ENABLE();
        g.Pin   = GPIO_PIN_14;
        g.Mode  = GPIO_MODE_INPUT;
        g.Pull  = GPIO_NOPULL;          /* pull-up on the board, the slot closes it to ground */
        HAL_GPIO_Init(GPIOM, &g);
        HAL_Delay(1);
        ready = true;
    }
    return HAL_GPIO_ReadPin(GPIOM, GPIO_PIN_14) == GPIO_PIN_RESET;
}

static bool hardware_init(void)
{
    RCC_PeriphCLKInitTypeDef clk = { 0 };
    GPIO_InitTypeDef g = { 0 };

    clk.PeriphClockSelection = RCC_PERIPHCLK_SDMMC12;
    clk.Sdmmc12ClockSelection = RCC_SDMMC12CLKSOURCE_PLL2S;     /* 200 MHz, set up by Boot */
    if (HAL_RCCEx_PeriphCLKConfig(&clk) != HAL_OK) return false;
    __HAL_RCC_SDMMC1_CLK_ENABLE();
    __HAL_RCC_GPIOC_CLK_ENABLE();
    __HAL_RCC_GPIOD_CLK_ENABLE();

    g.Mode      = GPIO_MODE_AF_PP;
    g.Pull      = GPIO_PULLUP;
    g.Speed     = GPIO_SPEED_FREQ_VERY_HIGH;
    g.Alternate = GPIO_AF12_SDMMC1;
    g.Pin       = GPIO_PIN_10;                                              /* D2 */
    HAL_GPIO_Init(GPIOC, &g);
    g.Alternate = GPIO_AF11_SDMMC1;
    g.Pin       = GPIO_PIN_8 | GPIO_PIN_9 | GPIO_PIN_11 | GPIO_PIN_12;      /* D0 D1 D3 CK */
    HAL_GPIO_Init(GPIOC, &g);
    g.Pin       = GPIO_PIN_2;                                               /* CMD */
    HAL_GPIO_Init(GPIOD, &g);

    HAL_NVIC_SetPriority(SDMMC1_IRQn, 7, 0);    /* below TIM2 / UART7 (0), SPI6 (2) and USB (5) */
    HAL_NVIC_EnableIRQ(SDMMC1_IRQn);
    return true;
}

void sd_stop(void)
{
    started = false;
    HAL_NVIC_DisableIRQ(SDMMC1_IRQn);
    __HAL_RCC_SDMMC1_FORCE_RESET();
    __HAL_RCC_SDMMC1_RELEASE_RESET();
    HAL_NVIC_ClearPendingIRQ(SDMMC1_IRQn);
}

bool sd_start(void)
{
    sd_stop();                          /* whatever was going on, start from reset */
    if (!sd_present() || !hardware_init()) return false;

    memset(&hsd, 0, sizeof hsd);        /* State = HAL_SD_STATE_RESET */
    hsd.Instance                 = SDMMC1;
    hsd.Init.ClockEdge           = SDMMC_CLOCK_EDGE_RISING;
    hsd.Init.ClockPowerSave      = SDMMC_CLOCK_POWER_SAVE_DISABLE;
    hsd.Init.BusWide             = SDMMC_BUS_WIDE_1B;
    hsd.Init.HardwareFlowControl = SDMMC_HARDWARE_FLOW_CONTROL_ENABLE;
    hsd.Init.ClockDiv            = SDMMC_NSPEED_CLK_DIV;        /* 25 MHz */
    if (HAL_SD_Init(&hsd) != HAL_OK || HAL_SD_ConfigWideBusOperation(&hsd, SDMMC_BUS_WIDE_4B) != HAL_OK) {
        sd_stop();
        return false;
    }
    /* 50 MHz when the card can do it; if not, it stays at 25 MHz */
    (void)HAL_SD_ConfigSpeedBusOperation(&hsd, SDMMC_SPEED_MODE_HIGH);
    hsd.ErrorCode = HAL_SD_ERROR_NONE;
    started = true;
    return true;
}

void SDMMC1_IRQHandler(void)                        { HAL_SD_IRQHandler(&hsd); }
void HAL_SD_TxCpltCallback(SD_HandleTypeDef *h)     { (void)h; done = true; }
void HAL_SD_RxCpltCallback(SD_HandleTypeDef *h)     { (void)h; done = true; }
void HAL_SD_ErrorCallback(SD_HandleTypeDef *h)      { (void)h; error = true; }

/* The card has stored everything and takes the next command. */
static bool wait_card(void)
{
    uint32_t t0 = HAL_GetTick();
    while (sd_present() && HAL_GetTick() - t0 < TIMEOUT_MS) {
        if (HAL_SD_GetCardState(&hsd) == HAL_SD_CARD_TRANSFER) return true;
    }
    return false;
}

static bool wait_transfer(void)
{
    uint32_t t0 = HAL_GetTick();
    while (!done && !error) {
        if (!sd_present() || HAL_GetTick() - t0 >= TIMEOUT_MS) return false;
    }
    return !error;
}

/* to == NULL: write from `from`. */
static bool transfer(uint8_t *to, const uint8_t *from, uint32_t sector, uint32_t count)
{
    if (!started) return false;
    while (count > 0u) {
        uint32_t n = count < BUF_SECTORS ? count : BUF_SECTORS;
        bool ok = wait_card();
        done = error = false;
        if (to) {
            SCB_InvalidateDCache_by_Addr(buf, (int32_t)(n * SECTOR));
            ok = ok && HAL_SD_ReadBlocks_DMA(&hsd, buf, sector, n) == HAL_OK && wait_transfer();
            if (ok) {
                SCB_InvalidateDCache_by_Addr(buf, (int32_t)(n * SECTOR));
                memcpy(to, buf, n * SECTOR);
                to += n * SECTOR;
            }
        } else {
            memcpy(buf, from, n * SECTOR);
            SCB_CleanDCache_by_Addr((uint32_t *)(void *)buf, (int32_t)(n * SECTOR));
            ok = ok && HAL_SD_WriteBlocks_DMA(&hsd, buf, sector, n) == HAL_OK && wait_transfer();
            from += n * SECTOR;
        }
        if (!ok) {
            sd_stop();
            return false;
        }
        sector += n;
        count -= n;
    }
    return true;
}

/* ---- diskio.h ------------------------------------------------------------------ */

DSTATUS disk_status(BYTE drive)     { return drive == 0u && started ? 0u : STA_NOINIT; }
DSTATUS disk_initialize(BYTE drive) { return disk_status(drive); }      /* sd_start() comes before f_mount() */

DRESULT disk_read(BYTE drive, BYTE *b, LBA_t sector, UINT count)
{
    return drive == 0u && transfer(b, 0, (uint32_t)sector, count) ? RES_OK : RES_ERROR;
}

DRESULT disk_write(BYTE drive, const BYTE *b, LBA_t sector, UINT count)
{
    return drive == 0u && transfer(0, b, (uint32_t)sector, count) ? RES_OK : RES_ERROR;
}

DRESULT disk_ioctl(BYTE drive, BYTE cmd, void *b)
{
    if (drive != 0u || !started) return RES_NOTRDY;
    switch (cmd) {
    case CTRL_SYNC:
        if (wait_card()) return RES_OK;
        sd_stop();
        return RES_ERROR;
    case GET_SECTOR_COUNT: *(LBA_t *)b = hsd.SdCard.LogBlockNbr; return RES_OK;
    case GET_SECTOR_SIZE:  *(WORD *)b = SECTOR; return RES_OK;
    case GET_BLOCK_SIZE:   *(DWORD *)b = 1u; return RES_OK;
    default:               return RES_PARERR;
    }
}
