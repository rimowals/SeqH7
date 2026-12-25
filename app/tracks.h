/*
 * tracks.h - SONG / TRACKS (track view): the parts over the bars of the chain, 8 parts of
 * the bank at once. It only shows them; a range of bars chosen here goes to JOB.
 */
#ifndef TRACKS_H
#define TRACKS_H

#include "ui.h"
#include "sections.h"                           /* value_source_t */

typedef enum {
    TRACKS_P_PART = 0, TRACKS_P_BAR, TRACKS_P_FROM, TRACKS_P_TO, TRACKS_P_STEP, TRACKS_P_PATTERN, TRACKS_P_MUTE, TRACKS_P_VIEW
} tracks_param_t;

void tracks_reset(void);                        /* another song */
void tracks_edited(void);                       /* another version of it */
void tracks_model(ui_model_t *m);
void tracks_open(void);                         /* the bar of the step chosen in CHAIN */

void tracks_move(int parts, int bars, bool mark);   /* mark: the range grows, else it is one bar */
void tracks_end(int dir);
void tracks_page(int dir);                      /* what fits on the screen; after the last page the first one */
void tracks_part(int row);                      /* 0..7 in the bank */
bool tracks_tap(int row, int x);                /* choose, the second time: true = open the pattern */
void tracks_mark(int row, int x);               /* a finger held on a bar begins a range */
void tracks_mark_drag(int x);
void tracks_mark_end(void);
bool tracks_marking(void);

bool tracks_open_pattern(void);                 /* the pattern of the chosen part and bar; false: none */
bool tracks_job(void);                          /* JOB with the range of its bars; false, with a message: not possible */

void tracks_param(int param);
void tracks_next_param(int dir);
void tracks_change(int param, int steps, value_source_t from);      /* param -1: the chosen one */
int  tracks_choices(int param);
void tracks_choice(int param, int i, ui_menu_item_t *item);
void tracks_choose(int param, int i);
const char *tracks_choice_title(int param);

#endif /* TRACKS_H */
