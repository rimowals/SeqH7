/*
 * import.h - SYSTEM / FILES / IMPORT: MIDI files on the card (/seqh7/midi: .mid, .midi, .kar) or Yamaha styles
 * (/seqh7/ymstyle: .sty, .prs and others) and the screen that shows what is in one before it becomes a new project
 * (core/inc/smf.h, core/inc/sty.h).
 */
#ifndef IMPORT_H
#define IMPORT_H

#include "projects.h"
#include "ui.h"
#include "sections.h"                           /* value_source_t */

#define IMPORT_MAX 640

typedef enum {
    IMPORT_OUTPUT = 0, IMPORT_SPLIT, IMPORT_SOUNDS,                         /* these can be changed */
    IMPORT_TEMPO, IMPORT_METER, IMPORT_BARS, IMPORT_SECTIONS, IMPORT_NOTES, IMPORT_PARAMS
} import_param_t;
#define IMPORT_CHANGE 3                         /* so many of them */
extern const char *const import_param_name[IMPORT_PARAMS];

size_t import_memory_size(void);
void   import_init(void *memory);               /* NULL: no import */

/* The list: ".." in a folder of these, then folders and files, each sorted by name. Each of the
 * two kinds remembers its folder. */
int  import_list(bool styles);                  /* reads it again; -1 = card error */
int  import_count(void);
const storage_file_t *import_file(int i);
const char *import_folder(void);                /* "midi", "ymstyle/Ballads" */
int  import_enter(int i);                       /* as projects_enter() */
int  import_up(void);

/* Reads file i for the screen. NULL = it is there, otherwise what went wrong. `output`: the
 * instrument the parts will play on, until another one is chosen. */
const char *import_open(int i, uint8_t output);

/* ---- the screen ---- */
const char *import_name(void);                  /* of the file, without .mid */
bool import_is_style(void);
int  import_parts(void);
bool import_part(int part, bool *taken, const char **name, uint8_t *channel, uint32_t *notes);  /* false: there is none */
int  import_taken(void);
int  import_cursor(void);                       /* the part the arrows are on, -1 = not used */
void import_notes(char *line1, char *line2, size_t n, bool *error);     /* what to know about the file */
void import_value(int param, char *b, size_t n);
int  import_param_now(void);

void import_tap(int part);                      /* take it or leave it out */
void import_take(bool all);                     /* all or none */
void import_move(int dx, int dy);
void import_param(int param);
void import_next_param(int dir);
void import_change(int param, int steps, value_source_t from);      /* param -1: the chosen one */
int  import_choices(int param);                 /* 0: it only shows something */
void import_choice(int param, int i, ui_menu_item_t *item);
void import_choose(int param, int i);
const char *import_choice_title(int param);

const char *import_problem(void);               /* why there is no song now, NULL = there is one */
/* The song, in the memory of projects_load(): projects_use() when it is played. */
const seq_song_t *import_song(project_settings_t *set, const char **error);

#endif /* IMPORT_H */
