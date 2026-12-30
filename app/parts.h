/*
 * parts.h - the PARTS screen: the instruments, their port, channel and values.
 */
#ifndef PARTS_H
#define PARTS_H

#include "ui.h"
#include "sections.h"                           /* value_source_t */

typedef enum { PART_NEW = 0, PART_DELETE, PART_SEND, PART_UNMUTE_ALL, PART_MUTE, PART_NO_SOUND, PART_RENAME, PART_LOCK, PART_SOLO } part_op_t;

void parts_reset(void);                         /* another song */
void parts_model(ui_model_t *m);
void parts_select(uint8_t part);
void parts_moved(const uint8_t *map, uint8_t old_count);    /* after undo: edit_part_map() */
void parts_do(part_op_t op);                    /* with the chosen part */
void parts_tap(int cell);                       /* 0..7 in the bank; the first free one makes a part */
void parts_move(int dx, int dy);
void parts_page(int dir);
void parts_end(int dir);

/* The INIT view: what the instrument plays with. */
void parts_view(bool init);                     /* this view opens: its fields can be changed */
void parts_next(int dir);                       /* the part before or after */
void parts_group(int cell);                     /* 0..17: show these sounds, or more groups */
void parts_new_lists(void);                     /* sounds.h has read them again */
void parts_sound_page(int dir);
void parts_tap_sound(int cell);                 /* 0..11: choose and send it, or the next page */
void parts_first_sound(int dir);                /* of the group before or after */

void parts_param(int param);                    /* this field is changed from now on */
void parts_next_param(int dir);
void parts_change(int param, int steps, value_source_t from);       /* param -1: the chosen one */

/* Lists of values, as in sections.h. */
int  parts_choices(int param);
void parts_choice(int param, int i, ui_menu_item_t *item);
void parts_choose(int param, int i);
const char *parts_choice_title(int param);

void parts_rename(void);                        /* types a name for the chosen one, typing.h */

#endif /* PARTS_H */
