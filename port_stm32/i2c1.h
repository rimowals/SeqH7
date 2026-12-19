/*
 * i2c1.h - I2C1 (PB6 SCL, PB9 SDA, 100 kHz) for the chips on the
 * STM32H7S78-DK: TCPP03 USB-C protection (0x34) and WM8904 audio codec (0x1A).
 * Register level, blocking, short timeouts; HAL I2C module is not used.
 */
#ifndef I2C1_H
#define I2C1_H

#include <stdbool.h>
#include <stdint.h>

void i2c1_init(void);                     /* safe to call more than once */

/* Write n bytes (register address included) to a 7-bit address. */
bool i2c1_write(uint8_t addr7, const uint8_t *buf, uint32_t n);

/* Write the register address (1 byte), then read n bytes. */
bool i2c1_read_reg(uint8_t addr7, uint8_t reg, uint8_t *buf, uint32_t n);

#endif /* I2C1_H */
