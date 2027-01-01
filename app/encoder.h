/*
 * encoder.h - the whole screen with one encoder and its button.
 *
 * A frame goes over the same zones that take a touch (ui.h). It has levels:
 *   areas -> (rows, when an area has many places) -> places -> the value of a field
 * Turn: the next one, or the value. Press: one level deeper, a place does what a touch
 * does. Hold: one level back, from the areas like BACK. The notes, the list of events and
 * TRACKS have a cursor of their own: there it moves. A touch hides the frame, but
 * the next turn goes on from there: it changes the value or goes to the next place.
 */
#ifndef ENCODER_H
#define ENCODER_H

#include "ui.h"

#define ENCODER_HOLD_MS 600u

void encoder_reset(void);                       /* hidden, as after power-up */
void encoder_hide(bool keep);                   /* the screen was touched; keep: a turn goes on with the value */
void encoder_touched(ui_target_t target, int arg);      /* a finger was here: the encoder goes on from this place */
void encoder_poll(uint32_t now, int detents, bool pressed);     /* every main loop pass, raw input of board.h */
void encoder_model(ui_model_t *m);              /* the frame and what the encoder does now */

/* What it needs from the screens, in app.c. */
void encoder_do_tap(ui_target_t target, int arg);
void encoder_do_key(int row, bool down);
void encoder_do_value(ui_target_t target, int arg, int steps);
void encoder_do_back(void);
bool encoder_do_page(ui_target_t target, int dir);      /* the next page of these places; false: there is none */
bool encoder_do_moved(ui_target_t target, int arg);      /* the frame is here now; false: nothing is here */
int  encoder_do_selected(ui_target_t target);           /* the place that is chosen, -1 = not known */
void encoder_do_cursor(ui_target_t target, int axis, int steps);        /* axis 0, then 1 */
bool encoder_do_cursor_press(ui_target_t target, int axis);     /* true: go on with axis 1, else 0 */
int  encoder_do_modal(void);                    /* over the screen: 0 nothing, 1 the menu, 2 a question */
void encoder_do_menu(int steps, bool press);

#endif /* ENCODER_H */
