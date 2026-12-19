/*
 * i2c1.c - register level I2C1 master, see i2c1.h.
 */
#include "i2c1.h"
#include "main.h"

#define I2C_TIMEOUT_MS  5u

static bool inited;

static bool wait_flag(uint32_t flag)
{
    uint32_t t0 = HAL_GetTick();
    while ((I2C1->ISR & flag) == 0u) {
        if (I2C1->ISR & I2C_ISR_NACKF) {
            I2C1->ICR = I2C_ICR_NACKCF | I2C_ICR_STOPCF;
            return false;
        }
        if ((HAL_GetTick() - t0) > I2C_TIMEOUT_MS) {
            I2C1->CR1 &= ~I2C_CR1_PE;       /* give up the transfer, settings stay */
            (void)I2C1->CR1;
            (void)I2C1->CR1;
            (void)I2C1->CR1;
            I2C1->CR1 |= I2C_CR1_PE;
            return false;
        }
    }
    return true;
}

void i2c1_init(void)
{
    if (inited) {
        return;
    }
    GPIO_InitTypeDef g = {0};
    __HAL_RCC_GPIOB_CLK_ENABLE();
    g.Pin = GPIO_PIN_6 | GPIO_PIN_9;
    g.Mode = GPIO_MODE_AF_OD;
    g.Pull = GPIO_NOPULL;
    g.Speed = GPIO_SPEED_FREQ_LOW;
    g.Alternate = GPIO_AF4_I2C1;
    HAL_GPIO_Init(GPIOB, &g);

    __HAL_RCC_I2C1_I3C1_CONFIG(RCC_I2C1_I3C1CLKSOURCE_HSI);   /* 64 MHz, independent of bus clocks */
    __HAL_RCC_I2C1_CLK_ENABLE();
    I2C1->CR1 = 0;
    /* 100 kHz from 64 MHz: PRESC 15 -> 4 MHz tick, SCL low 5 us, high 4 us */
    I2C1->TIMINGR = (15u << I2C_TIMINGR_PRESC_Pos) | (19u << I2C_TIMINGR_SCLL_Pos) |
                    (15u << I2C_TIMINGR_SCLH_Pos) | (2u << I2C_TIMINGR_SDADEL_Pos) |
                    (4u << I2C_TIMINGR_SCLDEL_Pos);
    I2C1->CR1 = I2C_CR1_PE;
    inited = true;
}

bool i2c1_write(uint8_t addr7, const uint8_t *buf, uint32_t n)
{
    if (n == 0u || n > 255u) return false;
    I2C1->ICR = 0xFFFFFFFFu;
    I2C1->CR2 = ((uint32_t)addr7 << 1) | (n << I2C_CR2_NBYTES_Pos) | I2C_CR2_AUTOEND | I2C_CR2_START;
    for (uint32_t i = 0; i < n; i++) {
        if (!wait_flag(I2C_ISR_TXIS)) return false;
        I2C1->TXDR = buf[i];
    }
    if (!wait_flag(I2C_ISR_STOPF)) return false;
    I2C1->ICR = I2C_ICR_STOPCF;
    return true;
}

static bool read_after(uint8_t addr7, const uint8_t *reg, uint32_t reg_n, uint8_t *buf, uint32_t n)
{
    if (n == 0u || n > 255u) return false;
    I2C1->ICR = 0xFFFFFFFFu;
    I2C1->CR2 = ((uint32_t)addr7 << 1) | (reg_n << I2C_CR2_NBYTES_Pos) | I2C_CR2_START;
    for (uint32_t i = 0; i < reg_n; i++) {
        if (!wait_flag(I2C_ISR_TXIS)) return false;
        I2C1->TXDR = reg[i];
    }
    if (!wait_flag(I2C_ISR_TC)) return false;
    I2C1->CR2 = ((uint32_t)addr7 << 1) | I2C_CR2_RD_WRN | (n << I2C_CR2_NBYTES_Pos) |
                I2C_CR2_AUTOEND | I2C_CR2_START;
    for (uint32_t i = 0; i < n; i++) {
        if (!wait_flag(I2C_ISR_RXNE)) return false;
        buf[i] = (uint8_t)I2C1->RXDR;
    }
    if (!wait_flag(I2C_ISR_STOPF)) return false;
    I2C1->ICR = I2C_ICR_STOPCF;
    return true;
}

bool i2c1_read_reg(uint8_t addr7, uint8_t reg, uint8_t *buf, uint32_t n)
{
    return read_after(addr7, &reg, 1u, buf, n);
}

bool i2c1_read_reg16(uint8_t addr7, uint16_t reg, uint8_t *buf, uint32_t n)
{
    const uint8_t r[2] = { (uint8_t)(reg >> 8), (uint8_t)reg };
    return read_after(addr7, r, 2u, buf, n);
}
