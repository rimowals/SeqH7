/*
 * audio_h7s78.h - metronome click on the board's audio codec (WM8904,
 * headphone jack), FR-034 "device" output.
 */
#ifndef AUDIO_H7S78_H
#define AUDIO_H7S78_H

#include <stdbool.h>
#include <stdint.h>

/* Start I2S6 + the WM8904 headphone output. Call after lcd_init() (uses
 * PLL3Q, which lcd_init configures) and with I2C1 free. Returns false if the
 * codec did not answer; the click is then silently dropped. */
bool audio_init(void);

/* Trigger a click; may be called from an interrupt (sequencer tick).
 * level 0..127. */
void audio_click(bool accent, uint8_t level);

#endif /* AUDIO_H7S78_H */
