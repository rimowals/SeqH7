/*
 * hands.h - RIGHT HAND: up to four parts the MIDI keys play on at the same time, each with an
 * octave and a range of keys; buttons R1..R4 of PLAY switch them on and off. Without any part
 * chosen here the keys play on the part that is edited, as they do on PATTERN and PARTS.
 * One Touch: four sets remember all of R1..R4; with OTS LINK a section brings its own (Main A the first one...).
 * Saved with the project, not in the UNDO history (like mutes and the metronome).
 */
#ifndef HANDS_H
#define HANDS_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "seq_engine.h"
#include "project.h"
#include "sections.h"                           /* value_source_t */
#include "ui.h"

typedef enum { HANDS_P_HAND = 0, HANDS_P_PLAYS, HANDS_P_PART, HANDS_P_OCTAVE, HANDS_P_LOW, HANDS_P_HIGH, HANDS_P_SET, HANDS_P_LINK, HANDS_PARAMS } hands_param_t;
extern const char *const hands_param_name[HANDS_PARAMS];

void hands_set(const project_settings_t *s);            /* a project was opened; NULL = none are chosen */
void hands_get(project_settings_t *s);                  /* hands, sets, set_link */
void hands_moved(const uint8_t *map);                   /* the parts of the song have other numbers */
void hands_undone(void);                                /* after hands_moved(): a deleted part is back */
void hands_unsent(void);                                /* INIT of some part was sent: maybe over the sound of one that plays */
void hands_play(uint8_t part);                          /* every main loop pass: the keys play on them, or on this part */

const seq_hand_t *hands_at(int i);
bool hands_has(int i);                                  /* a part is chosen for it */
void hands_toggle(int i);

/* ---- One Touch ---- */
typedef enum { HANDS_SET_EMPTY = 0, HANDS_SET_READY, HANDS_SET_NOW, HANDS_SET_CHANGED } hands_set_state_t;
hands_set_state_t hands_set_state(int i);               /* CHANGED: it was the last one, R1..R4 are different since then */
void hands_set_text(int i, char *b, size_t n);          /* "Piano +1" */
void hands_recall(int i);
void hands_store(int i);                                /* R1..R4 without any part: empties it */
void hands_follow(const seq_status_t *st);              /* every main loop pass: OTS LINK */

/* ---- the screen ---- */
int  hands_selected(void);
int  hands_param_now(void);
void hands_value(int param, char *b, size_t n);
void hands_select(int i);
void hands_tap(int i);                                  /* chooses it; the chosen one: on, off */
void hands_clear(void);
bool hands_picks(void);                                 /* LOW KEY or HIGH KEY is chosen: a key of the MIDI keyboard sets it */
void hands_picked(int key);
void hands_param(int param);
void hands_first_param(void);                           /* the screen opens: PART */
void hands_next_param(int dir);
void hands_change(int param, int steps, value_source_t from);      /* param -1: the chosen one */
int  hands_choices(int param);
void hands_choice(int param, int i, ui_menu_item_t *item);
void hands_choose(int param, int i);
const char *hands_choice_title(int param);

#endif /* HANDS_H */
