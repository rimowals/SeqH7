/*
 * lcd_h7s78.c - minimal LTDC driver for the STM32H7S78-DK display.
 *
 * Register-level, so the Appli project needs no HAL LTDC/DMA2D modules.
 * Values follow ST's BSP (stm32h7s78_discovery_lcd.c, rk050hr18.h):
 *   pixel clock 25 MHz from PLL3R (HSI 64 MHz / 4 * 25 / 16),
 *   HSYNC 4, HBP 8, HFP 8, VSYNC 4, VBP 8, VFP 8, all syncs active low,
 *   LCD_DISP_EN = PE15, backlight LCD_BL_CTRL = PG15 (driven high = 100 %).
 * Frame buffers live in the PSRAM that Boot maps at 0x90000000 (XSPI1);
 * the MPU makes that region cacheable, so each frame is cleaned out of the
 * D-cache before LTDC reads it.
 */
#include "lcd_h7s78.h"
#include "main.h"

#define FB0   ((uint16_t *)0x90000000u)
#define FB1   ((uint16_t *)0x90200000u)      /* 2 MB apart, as LCD_LAYER_1_ADDRESS */
#define FB_BYTES (LCD_W * LCD_H * 2u)

#define HSYNC 4u
#define HBP   8u
#define HFP   8u
#define VSYNC 4u
#define VBP   8u
#define VFP   8u

static uint16_t *front = FB0;
static uint16_t *back  = FB1;

static void lcd_pins(void)
{
    GPIO_InitTypeDef g = { 0 };

    __HAL_RCC_GPIOA_CLK_ENABLE();
    __HAL_RCC_GPIOB_CLK_ENABLE();
    __HAL_RCC_GPIOE_CLK_ENABLE();
    __HAL_RCC_GPIOF_CLK_ENABLE();
    __HAL_RCC_GPIOG_CLK_ENABLE();

    g.Mode  = GPIO_MODE_AF_PP;
    g.Pull  = GPIO_NOPULL;
    g.Speed = GPIO_SPEED_FREQ_VERY_HIGH;

    g.Pin = GPIO_PIN_13 | GPIO_PIN_15;                    g.Alternate = GPIO_AF10_LTDC; HAL_GPIO_Init(GPIOB, &g);
    g.Pin = GPIO_PIN_3 | GPIO_PIN_4 | GPIO_PIN_10 | GPIO_PIN_11 | GPIO_PIN_12 | GPIO_PIN_14;
                                                          g.Alternate = GPIO_AF13_LTDC; HAL_GPIO_Init(GPIOB, &g);
    g.Pin = GPIO_PIN_0 | GPIO_PIN_1 | GPIO_PIN_8 | GPIO_PIN_11 | GPIO_PIN_12 | GPIO_PIN_15;
                                                          g.Alternate = GPIO_AF13_LTDC; HAL_GPIO_Init(GPIOA, &g);
    g.Pin = GPIO_PIN_6;                                   g.Alternate = GPIO_AF12_LTDC; HAL_GPIO_Init(GPIOA, &g);
    g.Pin = GPIO_PIN_9 | GPIO_PIN_10;                     g.Alternate = GPIO_AF14_LTDC; HAL_GPIO_Init(GPIOA, &g);
    g.Pin = GPIO_PIN_0 | GPIO_PIN_1 | GPIO_PIN_2 | GPIO_PIN_13 | GPIO_PIN_14;
                                                          g.Alternate = GPIO_AF13_LTDC; HAL_GPIO_Init(GPIOG, &g);
    g.Pin = GPIO_PIN_11;                                  g.Alternate = GPIO_AF11_LTDC; HAL_GPIO_Init(GPIOE, &g);
    g.Pin = GPIO_PIN_0;                                   g.Alternate = GPIO_AF11_LTDC; HAL_GPIO_Init(GPIOF, &g);
    g.Pin = GPIO_PIN_10 | GPIO_PIN_11;                    g.Alternate = GPIO_AF14_LTDC; HAL_GPIO_Init(GPIOF, &g);
    g.Pin = GPIO_PIN_7 | GPIO_PIN_9 | GPIO_PIN_15;        g.Alternate = GPIO_AF13_LTDC; HAL_GPIO_Init(GPIOF, &g);

    /* display enable (PE15) and backlight (PG15): plain outputs, low for now */
    g.Mode  = GPIO_MODE_OUTPUT_PP;
    g.Speed = GPIO_SPEED_FREQ_MEDIUM;
    g.Alternate = 0;
    HAL_GPIO_WritePin(GPIOE, GPIO_PIN_15, GPIO_PIN_RESET);
    HAL_GPIO_WritePin(GPIOG, GPIO_PIN_15, GPIO_PIN_RESET);
    g.Pin = GPIO_PIN_15;
    HAL_GPIO_Init(GPIOE, &g);
    HAL_GPIO_Init(GPIOG, &g);
}

static bool lcd_clock(void)
{
    RCC_OscInitTypeDef osc = { 0 };
    RCC_PeriphCLKInitTypeDef pclk = { 0 };

    osc.OscillatorType      = RCC_OSCILLATORTYPE_HSI;
    osc.HSIState            = RCC_HSI_ON;
    osc.HSIDiv              = RCC_HSI_DIV1;
    osc.HSICalibrationValue = RCC_HSICALIBRATION_DEFAULT;
    osc.PLL1.PLLState       = RCC_PLL_NONE;             /* leave the system clock alone */
    osc.PLL2.PLLState       = RCC_PLL_NONE;
    osc.PLL3.PLLState       = RCC_PLL_ON;
    osc.PLL3.PLLSource      = RCC_PLLSOURCE_HSI;
    osc.PLL3.PLLM = 4;  osc.PLL3.PLLN = 25;
    osc.PLL3.PLLP = 2;  osc.PLL3.PLLQ = 8;  osc.PLL3.PLLR = 16;   /* Q 50 MHz: I2S6 audio */
    osc.PLL3.PLLS = 1;  osc.PLL3.PLLT = 1;
    osc.PLL3.PLLFractional  = 0;
    if (HAL_RCC_OscConfig(&osc) != HAL_OK) {
        return false;
    }
    pclk.PeriphClockSelection = RCC_PERIPHCLK_LTDC;
    pclk.LtdcClockSelection   = RCC_LTDCCLKSOURCE_PLL3R;
    return HAL_RCCEx_PeriphCLKConfig(&pclk) == HAL_OK;
}

bool lcd_init(void)
{
    lcd_pins();
    if (!lcd_clock()) {
        return false;
    }

    __HAL_RCC_LTDC_CLK_ENABLE();
    __HAL_RCC_LTDC_FORCE_RESET();
    __HAL_RCC_LTDC_RELEASE_RESET();

    /* blank both buffers so no PSRAM garbage shows up */
    for (uint32_t i = 0; i < LCD_W * LCD_H; i++) {
        FB0[i] = 0;
        FB1[i] = 0;
    }
    SCB_CleanDCache_by_Addr((uint32_t *)FB0, (int32_t)FB_BYTES);
    SCB_CleanDCache_by_Addr((uint32_t *)FB1, (int32_t)FB_BYTES);

    /* timing, as BSP MX_LTDC_Init (values passed as ST does for this panel) */
    LTDC->GCR  &= ~(LTDC_GCR_HSPOL | LTDC_GCR_VSPOL | LTDC_GCR_DEPOL | LTDC_GCR_PCPOL);
    LTDC->SSCR  = (HSYNC << 16) | VSYNC;
    LTDC->BPCR  = ((HSYNC + HBP) << 16) | (VSYNC + VBP);
    LTDC->AWCR  = ((HSYNC + HBP + LCD_W) << 16) | (VSYNC + VBP + LCD_H);
    LTDC->TWCR  = ((HSYNC + HBP + LCD_W + HFP) << 16) | (VSYNC + VBP + LCD_H + VFP);
    LTDC->BCCR  = 0;                                    /* black background */

    /* layer 1: full screen, RGB565, opaque */
    uint32_t ahbp = (LTDC->BPCR & LTDC_BPCR_AHBP) >> 16;
    uint32_t avbp = LTDC->BPCR & LTDC_BPCR_AVBP;
    LTDC_Layer1->WHPCR  = ((LCD_W + ahbp) << 16) | (ahbp + 1u);
    LTDC_Layer1->WVPCR  = ((LCD_H + avbp) << 16) | (avbp + 1u);
    LTDC_Layer1->PFCR   = 2u;                           /* RGB565 */
    LTDC_Layer1->DCCR   = 0;
    LTDC_Layer1->CACR   = 255u;
    LTDC_Layer1->BFCR   = 0x600u | 0x7u;                /* PAxCA / 1-PAxCA */
    LTDC_Layer1->CFBAR  = (uint32_t)front;
    LTDC_Layer1->CFBLR  = ((LCD_W * 2u) << 16) | (LCD_W * 2u + 7u);
    LTDC_Layer1->CFBLNR = LCD_H;
    LTDC_Layer1->CR    |= LTDC_LxCR_LEN;
    LTDC->SRCR          = LTDC_SRCR_IMR;

    LTDC->GCR |= LTDC_GCR_LTDCEN;
    HAL_GPIO_WritePin(GPIOE, GPIO_PIN_15, GPIO_PIN_SET);   /* display on */
    HAL_GPIO_WritePin(GPIOG, GPIO_PIN_15, GPIO_PIN_SET);   /* backlight on */
    return true;
}

uint16_t *lcd_back_buffer(void)
{
    uint32_t t0 = HAL_GetTick();
    while ((LTDC->SRCR & LTDC_SRCR_VBR) != 0u && (HAL_GetTick() - t0) < 40u) {
        /* previous swap still waiting for vertical blanking */
    }
    return back;
}

void lcd_present(void)
{
    SCB_CleanDCache_by_Addr((uint32_t *)back, (int32_t)FB_BYTES);
    LTDC_Layer1->CFBAR = (uint32_t)back;
    LTDC->SRCR = LTDC_SRCR_VBR;                         /* switch at next vertical blanking */
    uint16_t *t = front;
    front = back;
    back = t;
}
