/*
 * touch.h - follows fingers on the screen and turns them into taps, holds and
 * drags on the zones of ui.c (UX design, 6.4). What they do is in app.c.
 */
#ifndef TOUCH_H
#define TOUCH_H

#include <stdint.h>
#include <stdbool.h>
#include "board.h"
#include "ui.h"

#define TOUCH_HOLD_MS   600u
#define TOUCH_DRAG_STEP 8           /* pixels per step of a value */
#define TOUCH_SWIPE     48          /* pixels that turn a page */

typedef enum {
    TOUCH_DOWN,         /* a finger came down                                         */
    TOUCH_UP,           /* it went up, wherever it was; after TAP, also after a used event */
    TOUCH_TAP,          /* it went up on the same zone, before TOUCH_HOLD_MS          */
    TOUCH_HOLD,         /* it has stayed on the zone for TOUCH_HOLD_MS                */
    TOUCH_SWIPE_X,      /* it went TOUCH_SWIPE pixels: steps +1 left, -1 right         */
    TOUCH_SWIPE_Y,      /* the same up (+1) or down (-1)                              */
    TOUCH_MOVE,         /* it moved at all; a used one gives only moves from now on  */
    TOUCH_DRAG          /* it moved: steps > 0 up or right, < 0 down or left          */
} touch_event_t;

/* Returns true when the event had an effect. After a used DOWN, HOLD or SWIPE the
 * finger gives nothing more until it goes up, after a used DRAG only drags. */
typedef bool (*touch_handler_t)(touch_event_t e, ui_target_t target, int arg, int steps);

/* All fingers on the screen now (n <= BOARD_TOUCH_MAX). Call every main loop pass. */
void touch_update(const board_touch_t *t, int n, uint32_t now_ms, touch_handler_t handler);

/* Where the finger is, for the handler. */
void touch_point(int *x, int *y);

/* Forget the fingers: nothing is tapped when they go up. */
void touch_reset(void);

#endif /* TOUCH_H */
