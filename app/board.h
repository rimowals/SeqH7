/*
 * board.h - what the application needs from the hardware.
 *
 * Implemented twice:
 *   port_stm32/  - real STM32H7S78-DK (HAL)
 *   sim/         - Windows simulator (window with LCD, LEDs, button)
 * Everything above this line (app/, core/) is shared, unchanged.
 */
#ifndef BOARD_H
#define BOARD_H

#include <stdint.h>
#include <stdbool.h>

#define BOARD_LED_COUNT  4u      /* LD1 green, LD2 orange, LD3 red, LD4 blue */
#define BOARD_FB_W       800u
#define BOARD_FB_H       480u

void      board_led(uint8_t idx, bool on);
bool      board_button(void);        /* raw USER button level, true = pressed */
uint32_t  board_millis(void);

/* The encoder: detents since the last call, > 0 = clockwise; *pressed: raw level of its button. */
int       board_encoder(bool *pressed);

/* What goes to MIDI output `port` (2..SEQ_MIDI_PORTS-1) goes to this port (cable, from 0) of the
 * device that devices_attach() announced under this number; -1 = to nobody. */
void      board_midi_out(uint8_t port, int device, uint8_t cable);

/* What the program runs on, for SYSTEM / INFO. */
typedef struct {
    const char *board, *cpu;
    uint16_t    cpu_mhz;            /* 0 = not known */
    int16_t     usb_devices;        /* without hubs, -1 = no USB host */
    uint16_t    usb_mv;             /* the 5 V of the USB socket, 0 = not measured */
} board_info_t;
void      board_info(board_info_t *info);

/* RGB565 frame buffer BOARD_FB_W x BOARD_FB_H to draw into, or NULL when there
 * is no display or the previous frame is not shown yet (try again later).
 * Every buffer keeps what was drawn into it: only changes are redrawn. */
uint16_t *board_fb(void);
void      board_fb_flush(void);       /* frame complete, show it */

/* n bytes of large memory (external RAM on the board), zeroed or not, the same
 * every time; NULL when there is not enough. Not for DMA. */
void     *board_memory(uint32_t n);

/* Touch panel: every finger on the screen now, in screen pixels. id stays the
 * same from the moment a finger comes down until it goes up. Returns how many
 * (0..BOARD_TOUCH_MAX), or -1 when there is no touch panel. */
#define BOARD_TOUCH_MAX  5u
typedef struct { uint8_t id; int16_t x, y; } board_touch_t;
int       board_touch(board_touch_t t[BOARD_TOUCH_MAX]);

#endif /* BOARD_H */
