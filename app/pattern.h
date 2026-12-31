/*
 * pattern.h - the PATTERN screen: the notes of one pattern and recording into it.
 * The pattern is the one chosen in SECTIONS (a section and a part).
 */
#ifndef PATTERN_H
#define PATTERN_H

#include "project.h"
#include "ui.h"
#include "sections.h"                           /* value_source_t */

size_t pattern_memory_size(void);
void   pattern_init(void *memory);

/* The metronome, for its screen and the project */
extern const char *const pattern_click_name[3], *const pattern_count_name[3];
int  pattern_click_mode(void);                  /* 0 only while recording, 1 always, 2 off */
void pattern_set_click_mode(int mode);
int  pattern_count_in(void);                    /* bars */
void pattern_set_count_in(int bars);
void pattern_get_click(project_settings_t *s);  /* all of it */
void pattern_use_click(const project_settings_t *s);
const char *pattern_drum_name(int note);        /* General MIDI, 0 = none */

void pattern_reset(void);                       /* another song: recording ends, nothing is kept */
void pattern_model(ui_model_t *m);
void pattern_poll(uint8_t live_part);           /* every main loop pass; the part that is heard when nothing is armed, SEQ_NONE = those of hands.h */
void pattern_edited(const uint8_t *map, const uint8_t *parts);      /* every new version of the song */

/* Recording: off -> armed -> on (while the section plays) -> off. */
void pattern_record(void);                      /* arm, or end it */
void pattern_finish(void);                      /* keep what is recorded so far and end it */
bool pattern_armed(void);                       /* armed or recording */
bool pattern_recording(void);                   /* the section plays and the notes are taken */
bool pattern_start(void);                       /* PLAY while armed: true = it starts, after the count-in */

void pattern_view(int view);                    /* ui_pattern_view_t */
void pattern_next_part(int dir);                /* after the last part: a place for a new one */
void pattern_new(void);                         /* an empty pattern, and the part if there is none */
void pattern_new_part(void);
void pattern_scroll(int notes);                 /* > 0 = higher */
void pattern_page(int dir);                     /* what fits on the screen */
void pattern_end(int dir);

/* Notes, only in the view ROLL. The cursor is one field of GRID and one pitch. */
bool pattern_edits(void);                       /* the view has a cursor */
void pattern_cursor(int steps, int bars, int notes);
void pattern_cursor_end(int dir);
void pattern_toggle(void);                      /* a note there: delete it; none: make one */
void pattern_insert(void);
void pattern_delete(void);

/* The view JOB: what is done to a range of bars */
bool pattern_jobs(void);                        /* it is open */
void pattern_job_range(int first, int last);    /* open it with these bars, from 0 */
void pattern_job(int i);                        /* choose one of job_kind_t */
void pattern_job_move(int dx, int dy);
void pattern_execute(void);

/* The view LIST: every event of the pattern; INSERT and DELETE are pattern_insert() and pattern_delete() */
bool pattern_lists(void);                       /* it is open */
void pattern_list_move(int rows);               /* the chosen event: > 0 = later */
void pattern_list_bar(int dir);                 /* the first one of the next or the last bar */
void pattern_list_end(int dir);
void pattern_list_drag(int rows);               /* a finger: the rows and the chosen event, > 0 = later */
bool pattern_list_tap(int row, int column);     /* row 0..UI_LIST_ROWS-1, column 0..5 of the text, -1 = none; false = no event there */

/* The view STEPS */
void pattern_step(int i);                       /* 0..15: make or delete what the voice plays there */
void pattern_step_accent(int i);
bool pattern_step_drag(int i, int steps);       /* its velocity; false = nothing there */
void pattern_step_row(int row, int x);          /* a touch of the small fields */
void pattern_voices(int rows);                  /* > 0 = down */
void pattern_fader(int i, int value);           /* 0..7: the velocity of a step, also in ROLL */
void pattern_tap(int x, int y);                 /* a touch of the notes */

/* Several notes at once (ROLL): a finger held on the notes begins a frame, moved it chooses what is in
 * it, let go without moving it chooses the note under it or not. The fields and DELETE change them all. */
bool pattern_selects(void);                      /* ROLL shows the notes: they can be chosen */
int  pattern_selected(void);                     /* how many are chosen */
void pattern_select_all(void);
void pattern_select_none(void);
bool pattern_select_hold(int x, int y);
void pattern_select_drag(int x, int y);
void pattern_select_end(bool moved);
bool pattern_boxing(void);                       /* a frame is being drawn */
void pattern_paint(int x, int y, bool first);   /* a finger in the velocity strip */
void pattern_key(int row, bool down);           /* a key at the left edge */

void pattern_param(int column);                 /* 0..7: this field is changed from now on */
void pattern_next_param(int dir);
void pattern_change(int column, int steps, value_source_t from);    /* -1: the chosen one */

/* Lists of values, as in sections.h. */
int  pattern_choices(int column);
void pattern_choice(int column, int i, ui_menu_item_t *item);
void pattern_choose(int column, int i);
const char *pattern_choice_title(int column);

#endif /* PATTERN_H */
