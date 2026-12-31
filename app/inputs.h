/*
 * inputs.h - SYSTEM / INPUTS: the devices whose keys are heard (MIDI IN and USB) and which of them
 * give the chord the patterns follow: from which keys and how it is fingered (harmony.h).
 *
 * A device is recognised as in devices.h. The table is a file on the card, common to all projects;
 * a device that is away stays in it while its settings are not the usual ones.
 */
#ifndef INPUTS_H
#define INPUTS_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "devices.h"
#include "seq_engine.h"

#define INPUTS_ROWS 5               /* on a page */
#define INPUTS_MAX  16

typedef enum { INPUTS_P_INPUT = 0, INPUTS_P_CHORDS, INPUTS_P_METHOD, INPUTS_P_LOW, INPUTS_P_HIGH, INPUTS_P_KEYS, INPUTS_PARAMS } inputs_param_t;
extern const char *const inputs_param_name[INPUTS_PARAMS];

void inputs_init(void);                                 /* power-up: only MIDI IN */
void inputs_card(void);                                 /* a card is ready */
void inputs_task(uint32_t now, bool card);              /* saves changes */
void inputs_apply(void);                                /* after seq_engine_init() */
void inputs_attach(int device, const device_info_t *d); /* devices without a MIDI port that sends are ignored */
void inputs_detach(int device);

/* ---- the screen ---- */
int  inputs_count(void);
const char *inputs_name(int i);
bool inputs_there(int i);
const seq_chord_input_t *inputs_at(int i);
int  inputs_selected(void);
int  inputs_first(void);                                /* at the top of the page */
int  inputs_param_now(void);
void inputs_value(int param, char *b, size_t n);
const char *inputs_method_text(void);                   /* what to press on the chosen one */
void inputs_select(int i);
void inputs_tap(int i);                                 /* chooses it; the chosen one: CHORDS on, off */
void inputs_toggle(void);                               /* CHORDS of all of them off, then as they were */
bool inputs_page(int dir);
bool inputs_picks(void);                                /* as in hands.h */
void inputs_picked(int key);
void inputs_param(int param);
void inputs_first_param(void);
void inputs_next_param(int dir);
void inputs_change(int param, int steps, value_source_t from);      /* param -1: the chosen one */
int  inputs_choices(int param);
void inputs_choice(int param, int i, ui_menu_item_t *item);
void inputs_choose(int param, int i);
const char *inputs_choice_title(int param);

#endif /* INPUTS_H */
