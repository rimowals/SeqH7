/*
 * control.h - SONG / CONTROL: what the chain changes besides the sections, over its bars.
 * The track TEMPO: changes of the tempo (seq_tempo_t); INIT: another sound, volume... of a part
 * (seq_init_t); METER and SECTIONS are only shown.
 */
#ifndef CONTROL_H
#define CONTROL_H

#include "ui.h"
#include "sections.h"                           /* value_source_t */

typedef enum {
    CONTROL_P_TRACK = 0, CONTROL_P_BAR, CONTROL_P_BEAT, CONTROL_P_CHANGE, CONTROL_P_TEMPO, CONTROL_P_FINE, CONTROL_P_STEP, CONTROL_P_VIEW
} control_param_t;
/* the fields of the track INIT; what CONTROL_I_WHERE moves is a beat */
typedef enum {
    CONTROL_I_TRACK = 0, CONTROL_I_WHERE, CONTROL_I_PART, CONTROL_I_SOUND, CONTROL_I_VOLUME, CONTROL_I_PAN, CONTROL_I_REVERB, CONTROL_I_CHORUS
} control_init_param_t;

void control_reset(void);                       /* another song */
void control_model(ui_model_t *m);
void control_open(void);                        /* the bar of the step chosen in CHAIN */

void control_move(int bars, int beats);
void control_end(int dir);
void control_page(int dir);                     /* what fits on the screen; after the last page the first one */
void control_next(int dir);                     /* to the change before (-1) or after (+1) */
void control_tap(int row, int x);               /* choose, the second time: a change there */
bool control_pick(int row, int x);              /* only choose; false: nothing there */

bool control_has(void);                         /* there is a change at the cursor */
bool control_add(void);                         /* true also when there is one already */
void control_delete(void);
bool control_inits(void);                       /* the track INIT is chosen */
void control_track(bool inits);
void control_view_next(void);                   /* 16, 32, 64 bars */
void control_tempo(int delta_x100);             /* of the change at the cursor, a new one when there is none */

void control_param(int param);
int  control_param_now(void);
int  control_value_param(void);                 /* the field to turn right after control_add() */
void control_next_param(int dir);
void control_change(int param, int steps, value_source_t from);     /* param -1: the chosen one */
int  control_choices(int param);
void control_choice(int param, int i, ui_menu_item_t *item);
bool control_choose(int param, int i);           /* true: there is another list to choose from */
const char *control_choice_title(int param);

#endif /* CONTROL_H */
