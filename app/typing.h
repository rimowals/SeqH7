/*
 * typing.h - a name typed on the screen, the encoder or a USB keyboard. It lies
 * over any screen until it is done or cancelled.
 */
#ifndef TYPING_H
#define TYPING_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#define TYPING_COLUMNS 10
#define TYPING_KEYS    45           /* 4 rows of 10 characters, then SHIFT, SPACE, ERASE, CANCEL, OK */

void typing_open(const char *title, const char *text, size_t bytes, void (*done)(const char *text));     /* bytes: room with the zero */
void typing_cancel(void);
bool typing_on(void);
const char *typing_title(void);
const char *typing_text(void);
bool typing_fresh(void);            /* the first character replaces the old name */
void typing_label(int key, char b[8]);
bool typing_shift(void);

void typing_tap(int key);           /* 0..TYPING_KEYS-1 */
void typing_hid(uint8_t usage, uint8_t modifiers);     /* a key of the USB keyboard */

#endif /* TYPING_H */
