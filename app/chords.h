/*
 * chords.h - SONG / CHORDS: the chords the chain plays (seq_chord_change_t), as a chart of its bars.
 *
 * A chord rules from its place until the next one. They are set by hand, one after another from the
 * keyboard while the sequencer stands, or recorded while the chain plays.
 */
#ifndef CHORDS_H
#define CHORDS_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "ui.h"
#include "sections.h"
#include "seq_model.h"

#define CHORDS_IN_ROW 4                         /* bars */
#define CHORDS_CELLS  20                        /* on a page */

typedef enum { CHORDS_P_BAR = 0, CHORDS_P_BEAT, CHORDS_P_CHANGE, CHORDS_P_ROOT, CHORDS_P_TYPE, CHORDS_P_BASS, CHORDS_P_STEP, CHORDS_P_REC, CHORDS_PARAMS } chords_param_t;
extern const char *const chords_param_name[CHORDS_PARAMS];

typedef struct { int bar; uint8_t beat; const seq_chord_change_t *c; } chords_place_t;

void chords_reset(void);                        /* another song */
void chords_open(void);                         /* the bar of the step chosen in CHAIN */
void chords_poll(bool shown);                   /* every turn of the main loop: what was played for REC */
void chords_refresh(void);                      /* before drawing: the changes of the song now */

/* ---- what is shown ---- */
int  chords_count(void);                        /* changes that are reached */
const chords_place_t *chords_get(int i);
const char *chords_text(const seq_chord_change_t *c, char b[CHORD_NAME_BYTES]);     /* "Am7", "N.C." */
int  chords_first(void);                        /* bar of the first cell */
int  chords_bars(void);                         /* of the chain */
int  chords_play_bar(void);                     /* -1 = the chain does not play */
void chords_cursor(int *bar, int *beat);
void chords_value(int param, char *b, size_t n);
bool chords_recording(void);
bool chords_has(void);                          /* a change at the cursor */

/* ---- changes ---- */
void chords_move(int bars, int beats);
void chords_end(int dir);
bool chords_page(int dir);
void chords_next(int dir);
bool chords_pick(int cell, int x);              /* x of the finger, -1 = the encoder; false: no bar there */
bool chords_tap(int cell, int x);               /* true: the same place again, it has a chord: open its list */
bool chords_add(void);
void chords_delete(void);
void chords_everywhere(void);                   /* the chords of this pass wherever its section plays */
void chords_clear(void);
void chords_record(bool on);

void chords_param(int param);
int  chords_param_now(void);
void chords_next_param(int dir);
void chords_change(int param, int steps, value_source_t from);      /* param -1: the chosen one */
int  chords_choices(int param);
void chords_choice(int param, int i, ui_menu_item_t *item);
bool chords_choose(int param, int i);           /* true: another list follows, chords_param_now() */
const char *chords_choice_title(int param);

#endif /* CHORDS_H */
