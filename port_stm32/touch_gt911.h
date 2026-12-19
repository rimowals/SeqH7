/*
 * touch_gt911.h - capacitive touch panel of the STM32H7S78-DK: Goodix GT911
 * on I2C1 (address 0x5D), up to 5 fingers, 800x480.
 *
 * Polled from the main loop, no interrupt: the status is read every 10 ms
 * (~0.5 ms on the bus), coordinates (~1 ms per finger) only when there are new ones.
 */
#ifndef TOUCH_GT911_H
#define TOUCH_GT911_H

#include "board.h"

/* As board_touch(): fingers on the screen now, -1 while the controller does
 * not answer (it is looked for again every second). */
int gt911_touches(board_touch_t t[BOARD_TOUCH_MAX]);

#endif /* TOUCH_GT911_H */
