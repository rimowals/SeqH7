/*
 * splash.c - see splash.h.
 */
#include "splash.h"
#include "board.h"
#include "gfx.h"
#include "version.h"

void splash_draw(uint16_t *fb)
{
    uint16_t color[16];
    for (uint32_t i = 0; i < 16u; i++) {
        uint32_t r = SPLASH_BG >> 11, g = SPLASH_BG >> 5 & 63u, b = SPLASH_BG & 31u;
        r += (31u - r) * i / 15u;
        g += (63u - g) * i / 15u;
        b += (31u - b) * i / 15u;
        color[i] = (uint16_t)(r << 11 | g << 5 | b);
    }
    uint32_t at = 0u;
    for (uint32_t i = 0; i < splash_bytes; i++) {
        uint16_t c = color[splash_data[i] >> 4];
        uint32_t n = (splash_data[i] & 15u) + 1u;
        if (n == 16u && i + 1u < splash_bytes) n += splash_data[++i];
        while (n-- > 0u && at < BOARD_FB_W * BOARD_FB_H) fb[at++] = c;
    }
    gfx_begin(fb, 0, 0, (int)BOARD_FB_W, (int)BOARD_FB_H);
    gfx_text((int)BOARD_FB_W / 2, 440, 24, C_WHITE, GFX_CENTER, 0, "version " SEQH7_VERSION);
}
