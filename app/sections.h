/*
 * sections.h - the SECTIONS screen: a table of sections and parts, the layer
 * with all parts of one section, and the changes made there.
 */
#ifndef SECTIONS_H
#define SECTIONS_H

#include "ui.h"

typedef enum {
    SEC_NEW = 0, SEC_NEW_FILL, SEC_DUPLICATE, SEC_CLEAR, SEC_DELETE, SEC_START,
    SEC_COPY, SEC_CUT, SEC_PASTE, SEC_ERASE, SEC_OPEN, SEC_INSERT
} section_op_t;

extern const char *const sections_type_name[SEQ_TYPES];
void sections_reset(void);                      /* another song */
void sections_model(ui_model_t *m);
void sections_select(uint8_t section);
void sections_choose_pattern(uint8_t section, uint8_t part);
void sections_selected(uint8_t *section, uint8_t *part);
void sections_layer(bool on);                   /* the layer SECTION is shown, not the table */
void sections_do(section_op_t op);              /* with what is chosen */
void sections_undo(int dir);                    /* -1 undo, +1 redo */

void sections_move(int dx, int dy);             /* arrows */
int  sections_cell(void);                       /* the chosen one as sections_tap() counts: row * 9 + c */
int  sections_rows(void);                       /* on one page of the table */
void sections_page(int dir);                    /* a page of sections; in the layer: next section */
void sections_end(int dir);                     /* first (-1) or last (+1) row */
bool sections_enter(void);                      /* true: open the layer SECTION */

bool sections_open_pattern(void);               /* true once after a pattern was opened: show PATTERN */

/* Touch. c = 0..7: pattern, 8: name of the section. */
void sections_pick(int row, int c);             /* only choose */
bool sections_tap(int row, int c);              /* choose, the second time open; true: open the layer */
void sections_tap_part(int part);               /* in the layer */

void sections_param(int param);                 /* this field is changed from now on */
void sections_next_param(int dir);

/* Values to choose from a list (TYPE, FILL). Returns how many there are; 0,
 * with a message, when this field has no list now. */
int  sections_choices(int param);
void sections_choice(int param, int i, ui_menu_item_t *item);
void sections_choose(int param, int i);
const char *sections_choice_title(int param);
void sections_rename(void);                 /* type the name of the chosen section */
typedef enum { VALUE_KEY = 0, VALUE_KNOB, VALUE_DRAG } value_source_t;
void sections_change(int param, int steps, value_source_t from);    /* param -1: the chosen one */

#endif /* SECTIONS_H */
