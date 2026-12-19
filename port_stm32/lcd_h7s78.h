/*
 * lcd_h7s78.h - minimal LTDC driver for the STM32H7S78-DK 5" panel
 * (RK050HR18, 800x480, RGB565), double buffered in the external PSRAM.
 */
#ifndef LCD_H7S78_H
#define LCD_H7S78_H

#include <stdint.h>
#include <stdbool.h>

#define LCD_W  800u
#define LCD_H  480u

/* Clocks, pins, LTDC layer 1, display enable and backlight.
 * Returns false if the LTDC clock could not be configured. */
bool      lcd_init(void);

/* Buffer to draw the next frame into (not the one on screen), or NULL while the
 * previous frame still waits for vertical blanking (at most ~17 ms): try again
 * later, the main loop must not stand still. It holds the frame before last. */
uint16_t *lcd_back_buffer(void);

/* Frame complete: write it out of the D-cache and show it from the next
 * vertical blanking. */
void      lcd_present(void);

#endif /* LCD_H7S78_H */
