/*
 * harms.h - PARTS / HARMONY: how the patterns of each part follow the chord (harmony.h).
 *
 * A part has one rule for all sections; a section can have another one for it. SECTION tells
 * which of them is shown and changed: "all" = that of the part, or the section chosen on SECTIONS.
 * The part is that of PARTS (parts_model()).
 */
#ifndef HARMS_H
#define HARMS_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "ui.h"
#include "sections.h"
#include "seq_model.h"

typedef enum { HARMS_P_SECTION = 0, HARMS_P_RULE, HARMS_P_ROOT, HARMS_P_LOW, HARMS_P_HIGH, HARMS_P_HELD, HARMS_P_SOURCE, HARMS_P_CHORDS, HARMS_PARAMS } harms_param_t;
extern const char *const harms_param_name[HARMS_PARAMS];

void harms_reset(void);                                 /* another song */
void harms_first_param(void);
int  harms_param_now(void);
int  harms_section(void);                               /* -1 = all */
const seq_rule_t *harms_rule(uint8_t part);             /* the one shown */
void harms_value(int param, uint8_t part, char *b, size_t n);
void harms_text(uint8_t part, char *b, size_t n);       /* what is not usual in the rule */
void harms_where(uint8_t part, char *b, size_t n);      /* whose rule it is */
int  harms_on(char *b, size_t n);                       /* the sections shown follow the chord: 0 none, 1 some, 2 all */
bool harms_picks(void);                                 /* as in hands.h */
void harms_picked(int key);
void harms_param(int param);
void harms_next_param(int dir);
void harms_change(int param, int steps, value_source_t from);       /* param -1: the chosen one */
int  harms_choices(int param);
void harms_choice(int param, int i, ui_menu_item_t *item);
void harms_choose(int param, int i);
const char *harms_choice_title(int param);
void harms_switch(void);                                /* harmony of the sections shown on, off */
void harms_usual(void);                                 /* a usual rule for every part that has none */
void harms_clear(void);                                 /* as the part, or off */

#endif /* HARMS_H */
