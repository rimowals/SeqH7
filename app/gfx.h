/*
 * gfx.h - rectangles and text on an RGB565 frame buffer.
 *
 * The same drawing calls work in two modes:
 *   draw: pixels inside the clip rectangle are written,
 *   hash: nothing is written; a hash of everything that would be visible
 *         inside the clip rectangle is computed instead.
 * The screen code compares hashes to find the rectangles that changed, so a
 * drawing function never has to say what it depends on.
 */
#ifndef GFX_H
#define GFX_H

#include <stdint.h>
#include <stdbool.h>

/* Colours of the interface; every colour has one meaning (UX design, 3.1). */
#define C_GREEN   0x268Cu   /* plays now                     */
#define C_AMBER   0xFD80u   /* waits, comes next             */
#define C_VIOLET  0xBB5Fu   /* fill                          */
#define C_RED     0xFA08u   /* recording, error              */
#define C_CYAN    0x265Fu   /* focus, choice, controller bank */
#define C_WHITE   0xFFFFu   /* text, open screen, current bar */
#define C_DATA    0xCEBBu   /* notes, data, level            */
#define C_DIM     0xA576u   /* labels, state "off"           */
#define C_EMPTY   0x6BAFu   /* empty places                  */
#define C_LINE    0x4A8Bu   /* frames                        */
#define C_PANEL2  0x2987u   /* button                        */
#define C_PANEL1  0x1905u   /* field                         */
#define C_BG      0x0862u
#define C_BLACK   0x0000u

typedef enum { GFX_LEFT = 0, GFX_CENTER, GFX_RIGHT } gfx_align_t;

/* Start drawing into fb, or hashing when fb is NULL. */
void     gfx_begin(uint16_t *fb, int clip_x, int clip_y, int clip_w, int clip_h);
uint32_t gfx_hash(void);

void gfx_rect(int x, int y, int w, int h, uint16_t c);
void gfx_frame(int x, int y, int w, int h, int line, uint16_t c);
void gfx_play(int x, int y, int size, uint16_t c);          /* triangle pointing right */

/* size: 16, 24, 32 or 48 (cells 8x16, 12x24, 16x32, 24x48). (x, y) is the top
 * of the text and its left edge, centre or right edge. At most max_chars
 * characters are drawn (0 = all). */
void gfx_text(int x, int y, int size, uint16_t c, gfx_align_t a, int max_chars, const char *utf8);

int      gfx_len(const char *utf8);       /* characters in a UTF-8 string */

/* Pixels written since the last call (for measurements and tests). */
uint32_t gfx_pixels(void);

#endif /* GFX_H */
