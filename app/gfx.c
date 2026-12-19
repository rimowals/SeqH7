/*
 * gfx.c - see gfx.h.
 */
#include "gfx.h"
#include "board.h"
#include "ui_font.h"
#include <stddef.h>

static uint16_t *fb;
static int       cx0, cy0, cx1, cy1;
static uint32_t  hash;
static uint32_t  pixels;

void gfx_begin(uint16_t *buf, int x, int y, int w, int h)
{
    fb = buf;
    cx0 = x < 0 ? 0 : x;
    cy0 = y < 0 ? 0 : y;
    cx1 = x + w > (int)BOARD_FB_W ? (int)BOARD_FB_W : x + w;
    cy1 = y + h > (int)BOARD_FB_H ? (int)BOARD_FB_H : y + h;
    hash = 2166136261u;
}

uint32_t gfx_hash(void) { return hash; }

uint32_t gfx_pixels(void)
{
    uint32_t n = pixels;
    pixels = 0u;
    return n;
}

static void mix(uint32_t v)                /* FNV-1a, a word at a time */
{
    hash = (hash ^ v) * 16777619u;
    hash ^= hash >> 15;
}

void gfx_rect(int x, int y, int w, int h, uint16_t c)
{
    int x1 = x + w, y1 = y + h;
    if (x < cx0) x = cx0;
    if (y < cy0) y = cy0;
    if (x1 > cx1) x1 = cx1;
    if (y1 > cy1) y1 = cy1;
    if (x >= x1 || y >= y1) return;
    if (fb == NULL) {
        mix(((uint32_t)x << 16) | (uint32_t)y);
        mix(((uint32_t)x1 << 16) | (uint32_t)y1);
        mix(c);
        return;
    }
    pixels += (uint32_t)((x1 - x) * (y1 - y));
    for (int j = y; j < y1; j++) {
        uint16_t *p = fb + (uint32_t)j * BOARD_FB_W + (uint32_t)x;
        for (int n = x1 - x; n > 0; n--) *p++ = c;
    }
}

void gfx_frame(int x, int y, int w, int h, int l, uint16_t c)
{
    gfx_rect(x, y, w, l, c);
    gfx_rect(x, y + h - l, w, l, c);
    gfx_rect(x, y + l, l, h - 2 * l, c);
    gfx_rect(x + w - l, y + l, l, h - 2 * l, c);
}

void gfx_play(int x, int y, int size, uint16_t c)
{
    for (int j = 0; j < size; j++) {
        int d = 2 * j + 1 <= size ? 2 * j + 1 : 2 * (size - j) - 1;
        gfx_rect(x, y + j, d, 1, c);
    }
}

/* Next code point; a broken sequence gives '?'. */
static uint32_t next_cp(const char **s)
{
    const uint8_t *p = (const uint8_t *)*s;
    uint32_t c = *p++;
    int more = 0;
    if (c >= 0xF0u)      { c &= 0x07u; more = 3; }
    else if (c >= 0xE0u) { c &= 0x0Fu; more = 2; }
    else if (c >= 0xC0u) { c &= 0x1Fu; more = 1; }
    else if (c >= 0x80u) { c = '?'; }
    while (more-- > 0) {
        if ((*p & 0xC0u) != 0x80u) { c = '?'; break; }
        c = (c << 6) | (*p++ & 0x3Fu);
    }
    *s = (const char *)p;
    return c;
}

static uint32_t glyph_index(uint32_t cp)
{
    if (cp >= 0x20u && cp <= 0x7Eu) return cp - 0x20u;
    for (uint32_t i = 95u; i < UI_FONT_GLYPHS; i++) {
        if (ui_font_cp[i] == cp) return i;
    }
    return '?' - 0x20u;
}

int gfx_len(const char *s)
{
    int n = 0;
    while (*s) {
        (void)next_cp(&s);
        n++;
    }
    return n;
}

static void glyph(int x, int y, int w, int h, const uint8_t *bits, uint16_t c)
{
    int stride = (w + 7) / 8;
    int i0 = x < cx0 ? cx0 - x : 0, i1 = x + w > cx1 ? cx1 - x : w;
    int j0 = y < cy0 ? cy0 - y : 0, j1 = y + h > cy1 ? cy1 - y : h;
    for (int j = j0; j < j1; j++) {
        const uint8_t *r = bits + j * stride;
        uint32_t v = (uint32_t)r[0] << 24;
        if (stride > 1) v |= (uint32_t)r[1] << 16;
        if (stride > 2) v |= (uint32_t)r[2] << 8;
        uint16_t *p = fb + (uint32_t)(y + j) * BOARD_FB_W + x;
        for (int i = i0; i < i1; i++) {
            if (((v << i) & 0x80000000u) != 0u) p[i] = c;
        }
    }
    if (i1 > i0 && j1 > j0) pixels += (uint32_t)((i1 - i0) * (j1 - j0));
}

void gfx_text(int x, int y, int size, uint16_t c, gfx_align_t a, int max_chars, const char *s)
{
    const uint8_t *font = size == 16 ? ui_font_16 : size == 24 ? ui_font_24 : size == 32 ? ui_font_32 : ui_font_48;
    int w = size / 2;
    int bytes = (w + 7) / 8 * size;
    int n = gfx_len(s);
    if (max_chars > 0 && n > max_chars) n = max_chars;
    if (a == GFX_CENTER)     x -= n * w / 2;
    else if (a == GFX_RIGHT) x -= n * w;

    for (; n > 0; n--, x += w) {
        uint32_t g = glyph_index(next_cp(&s));
        if (g == 0u || x >= cx1 || x + w <= cx0 || y >= cy1 || y + size <= cy0) continue;
        if (fb == NULL) {
            mix(((uint32_t)x << 16) ^ (uint32_t)(y & 0xFFFF));
            mix((g << 16) | c);
            mix((uint32_t)size);
        } else {
            glyph(x, y, w, size, font + g * (uint32_t)bytes, c);
        }
    }
}
