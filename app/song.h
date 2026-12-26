/*
 * song.h - the SONG screen. Its view CHAIN: the order of the song, steps of a
 * section played 1..99 times, and the changes made there.
 */
#ifndef SONG_H
#define SONG_H

#include "ui.h"
#include "sections.h"

typedef enum {
    SONG_P_SECTION = 0, SONG_P_REPEAT, SONG_P_FILL, SONG_P_TRANSP, SONG_P_INIT, SONG_P_TEMPO, SONG_P_POSITION, SONG_P_AT_END
} song_param_t;

void song_reset(void);                          /* another song */
void song_model(ui_model_t *m);

void song_move(int dx, int dy);                 /* arrows: step, row of 8 */
void song_page(int dir);                        /* 40 steps */
void song_end(int dir);                         /* first (-1) or the free place after the last (+1) */
void song_tap(int tile);                        /* choose, the second time: the chain goes there */
int  song_selected(void);                       /* the chosen step; chain_count = the free place */
void song_select(int step);
/* Places in the chain, bars from 0 at its beginning; pass: 1.. repeat of the step, bar: in the section. */
typedef struct { int step, start, pass, bar; uint8_t section; } song_place_t;       /* start: the first bar of the step */
int  song_bars(void);
int  song_first_bar(int step);
bool song_place(int bar, song_place_t *p);      /* false: the chain is empty or ends before */
int  song_play_bar(void);                       /* the bar that plays, -1 = the chain does not */

void song_pick(int tile);                       /* only choose */

bool song_start(void);                          /* the chain from the chosen step; true: start playing */
void song_add(void);                            /* ADD: the section chosen in SECTIONS after the chosen step */
void song_insert(void);                         /* a copy of the chosen step before it */
void song_delete(void);
void song_shift(int dir);                       /* the chosen step one place earlier (-1) or later (+1) */
bool song_has_step(void);                       /* a step is chosen, not the free place */

/* The same chain as a bar of 8 steps under the table of SECTIONS. While a step is
 * chosen there (the focus), the fields, keys and the menu are those of the chain. */
bool song_bar_shown(void);
void song_bar_show(bool on);
bool song_bar_focus(void);
void song_bar_enter(void);
void song_bar_leave(void);
void song_bar_tap(int tile);                    /* choose, again: go there; +: append the chosen section */
bool song_bar_pick(int tile);                   /* only choose; false: no step there */
void song_bar_page(int dir);                    /* 8 steps */

void song_param(int param);
void song_next_param(int dir);
void song_change(int param, int steps, value_source_t from);    /* param -1: the chosen one */
int  song_choices(int param);
void song_choice(int param, int i, ui_menu_item_t *item);
void song_choose(int param, int i);
const char *song_choice_title(int param);

#endif /* SONG_H */
