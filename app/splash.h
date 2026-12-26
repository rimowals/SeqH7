/*
 * splash.h - the picture shown at start, with the version.
 */
#ifndef SPLASH_H
#define SPLASH_H

#include <stdint.h>

#define SPLASH_BG 0x0084u           /* RGB565, the background of the picture */

/* splash_data.c, made by tools/splash2c.c: 800 x 480 pixels as runs, line after line.
 * A byte is level << 4 | n: n + 1 pixels of this level (0 = background, 15 = white);
 * n = 15: 16 pixels and as many more as the next byte says. */
extern const uint8_t  splash_data[];
extern const uint32_t splash_bytes;

/* Fills the whole frame buffer. */
void splash_draw(uint16_t *fb);

#endif /* SPLASH_H */
