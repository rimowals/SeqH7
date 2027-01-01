/*
 * ui.h - the screen: top bar, PLAY, controller bar / messages, tabs
 * (UX design, chapter 3). It only draws a copy of the state (ui_model_t).
 */
#ifndef UI_H
#define UI_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "seq_engine.h"
#include "projects.h"
#include "mapping.h"

#define UI_LEVEL_MAX 76u            /* part activity bar, pixels */
#define UI_PART_H 36                /* PLAY: a row of parts */
#define UI_PLAY_ITEMS 16            /* PLAY: sections and parts at once, two banks of each */
#define UI_MIX_TRACK 124            /* MIXER: way of a fader, pixels */

#define UI_FILE_ROWS 6              /* files on one page */
#define UI_SECTION_ROWS 5           /* sections on one page of the table */
#define UI_SECTION_ROWS_BAR 4       /* the same with the bar CHAIN under it */
#define UI_MENU_MAX 12

typedef enum { UI_SCREEN_PLAY = 0, UI_SCREEN_FILES, UI_SCREEN_SECTIONS, UI_SCREEN_SECTION, UI_SCREEN_PARTS, UI_SCREEN_INIT, UI_SCREEN_PATTERN, UI_SCREEN_SONG, UI_SCREEN_MAPPING, UI_SCREEN_TRACKS, UI_SCREEN_CONTROL, UI_SCREEN_DEVICES, UI_SCREEN_INFO, UI_SCREEN_IMPORT, UI_SCREEN_MIXER, UI_SCREEN_HANDS, UI_SCREEN_INPUTS, UI_SCREEN_HARMONY, UI_SCREEN_CHORDS, UI_SCREEN_METRONOME } ui_screen_t;

#define UI_CHAIN_TILES 40           /* SONG / CHAIN: 5 rows of 8 steps */

/* The fields over the table of sections. */
typedef enum {
    UI_P_NAME = 0, UI_P_LENGTH, UI_P_FILL, UI_P_HARMONY, UI_P_CHORD, UI_P_POSITION, UI_P_TYPE, UI_P_HOTKEY, UI_PARAMS
} ui_param_t;

/* The first 8 are the same row on PARTS, ui_init_row the one on INIT. */
typedef enum {
    UI_PP_NAME = 0, UI_PP_PORT, UI_PP_CHANNEL, UI_PP_VOLUME, UI_PP_PAN, UI_PP_TRANSP, UI_PP_MUTE, UI_PP_INPUT,
    UI_PP_REVERB, UI_PP_CHORUS, UI_PP_LIST, UI_PP_SOUND, UI_PP_COUNT
} ui_part_param_t;
extern const char *const ui_part_param_name[UI_PP_COUNT];
extern const uint8_t ui_init_row[UI_PARAMS];
const char *ui_pan_text(char *b, size_t n, int value);      /* 0..127 as L64, 0, R63; returns b */

/* PATTERN: a page of the notes is 16 fields wide and 12 notes high. */
#define UI_ROLL_COLUMNS 16
#define UI_ROLL_ROWS    12
#define UI_ROLL_X 64                /* the notes: columns of UI_ROLL_W, rows of UI_ROLL_H */
#define UI_ROLL_W 40
#define UI_ROLL_Y 132
#define UI_ROLL_H 16
#define UI_ROLL_WIDTH (UI_ROLL_W * UI_ROLL_COLUMNS)
#define UI_JOBS 12
extern const char *const ui_job_name[UI_JOBS];
#define UI_STEPS 16                 /* STEPS: two lines of 8 fields, then 10 voices */
#define UI_STEP_ROWS 10
#define UI_STEP_X 92                /* the small fields of the voices */
#define UI_STEP_W 38
#define UI_STEP_Y 234
#define UI_STEP_H 17
#define UI_NEW_X 264                /* the button in an empty field: + NEW PATTERN */
#define UI_NEW_Y 196
#define UI_NEW_W 240
#define UI_NEW_H 52
#define UI_LANE_Y 328               /* the velocity strip under them */
#define UI_LANE_H 74
const char *ui_note_name(int note); /* "C4", until the next call */
/* LIST: rows of one event each, text in columns */
#define UI_LIST_ROWS 11
#define UI_LIST_Y 136
#define UI_LIST_H 24
#define UI_LIST_W 612               /* then 4 buttons: page up, page down, −, + */
int ui_list_column(int x);          /* the column of text 0..5 under x */
typedef struct { char where[16], type[12], value[8], velocity[6], length[12], info[24]; } ui_list_row_t;

/* SONG / TRACKS: 8 parts over the bars of the chain */
#define UI_TRACK_ROWS  8
#define UI_TRACK_BARS  64           /* at most on the screen */
#define UI_TRACK_X     96
#define UI_TRACK_WIDTH 608
typedef struct { bool pattern, step; uint8_t hits; } ui_track_bar_t;     /* step: one begins here; hits: bit per quarter with a note */

/* SONG / CONTROL: the tracks over the same bars */
#define UI_CONTROL_ROWS 5
extern const char *const ui_control_name[UI_CONTROL_ROWS];
typedef struct { int bar; uint8_t beat; uint16_t tempo_x100; } ui_tempo_t;
typedef struct { int bar; uint8_t beat; const seq_init_t *c; } ui_init_t;
#define UI_CONTROL_TEMPO 0
#define UI_CONTROL_INIT  4

typedef enum { UI_PV_ROLL = 0, UI_PV_STEPS, UI_PV_LIST, UI_PV_JOB, UI_PV_RECORD, UI_PV_REC, UI_PV_COUNT } ui_pattern_view_t;
extern const char *const ui_pattern_view_name[UI_PV_COUNT];

typedef struct {
    const char *name;
    bool        off;                /* dimmed, says why when chosen */
    bool        now;                /* a list of values: the one set now */
    bool        red;
} ui_menu_item_t;

/* A question over the screen; title NULL = none. */
typedef struct {
    const char *title, *line1, *line2, *button;
    bool        destructive;        /* red, confirmed with Delete instead of Enter */
} ui_confirm_t;

/* the frame of the encoder, w 0 = none */
typedef struct { int x, y, w, h; bool active; } ui_focus_t;     /* active: turning changes what is in it */

typedef struct {
    ui_screen_t   screen;
    const char   *back_to;          /* the screen BACK leads to */
    ui_focus_t    focus;
    const char   *hint;             /* what the encoder does now, NULL = it is not used */
    ui_confirm_t  confirm;
    const ui_menu_item_t *menu;     /* commands or values over the screen, NULL = none */
    const char   *menu_title;       /* what the values are for, NULL = commands */
    int           menu_count, menu_sel;
    bool          typing;           /* a name is typed over the screen: typing.h */
    /* SECTIONS */
    uint8_t       sel_section, sel_part;
    bool          mix_solos;        /* MIXER: the MUTE buttons are SOLO */
    int           mix_param, mix_knobs;     /* MIXER: what + and - change, what the knobs do (UI_PP_...) */
    uint8_t       mix_volume[8], mix_value[8];  /* now, the second one is of the knobs; value + 1, 0 = nobody knows */
    uint8_t       mix_fader[8];     /* position + 1 of a fader that must pass the volume first, 0 = none */
    bool          on_name;          /* the name of the section is chosen, not a pattern */
    int           param;            /* the active field, ui_param_t */
    bool          can_undo;
    /* PARTS */
    uint8_t       part;             /* the chosen one, may be a free place */
    int           part_param;       /* ui_part_param_t */
    /* INIT: what is shown of the opened list of sounds.h */
    int           sound_group, sound_group_page, sound_page;
    int           sound;            /* the one the part has, -1 = none or from another list */
    /* PATTERN */
    int           pat_view;         /* ui_pattern_view_t */
    const seq_clip_t *pat_clip;     /* NULL = none yet */
    uint32_t      pat_serial;       /* another one = the song has changed */
    uint32_t      pat_length, pat_from, pat_span;       /* ticks; the page starts at pat_from */
    uint32_t      pat_punch_from, pat_punch_to;         /* ticks REC takes; to 0 = all of the pattern */
    int           pat_selected;     /* notes chosen at once in ROLL, 0 = none */
    const uint32_t *pat_marked;     /* bit per event of pat_clip: chosen */
    bool          midi;             /* FILES shows the MIDI files */
    const char   *folder;           /* the one FILES shows, "projects/Jazz" */
    bool          here;             /* the open project is in it */
    bool          styles;           /* and these are Yamaha styles */
    bool          both_shown;       /* IMPORT leads to the projects, not to the other files */
    uint32_t      memory_kb;        /* INFO: external memory in use, 0 = none */
    uint32_t      seconds;          /* since start */
    uint32_t      dropped;          /* MIDI bytes lost */
    bool          pat_box;          /* a frame is drawn with a finger, from x0 y0 to x1 y1 */
    int           pat_box_x0, pat_box_y0, pat_box_x1, pat_box_y1;
    int           pat_top;          /* note of the upper row */
    int           pat_cell;         /* 0..15: plays now, -1 = not on this page */
    uint32_t      pat_held;         /* bit per row: the key is held */
    int           pat_column;       /* the chosen field */
    int           job;              /* JOB: the chosen one, -1 = another view */
    const char   *job_help;
    int           job_flash;        /* EXECUTE just now: 1 done, 2 not done */
    char          job_scope[64], job_count[64];
    int           pat_steps;        /* STEPS: fields in use (each pat_cur_len long), 0 = ROLL */
    int           pat_voices, pat_voice_row;        /* rows in use, the one of the cursor */
    uint8_t       pat_voice[UI_STEP_ROWS];
    const char   *pat_voice_name[UI_STEP_ROWS];
    bool          pat_cursor;       /* there is one */
    uint32_t      pat_cur_tick, pat_cur_len;
    int           pat_cur_note;
    int           pat_sel;          /* the event under it, -1 = none */
    bool          pat_list;         /* LIST: the rows below in place of the notes */
    int           pat_list_count, pat_list_total, pat_list_first;  /* rows shown, in all, the first one shown */
    int           pat_list_sel, pat_list_play;      /* rows: chosen, the last one that played; -1 = none */
    const char   *pat_list_note;    /* when there are none */
    ui_list_row_t pat_list_rows[UI_LIST_ROWS];
    const char   *pat_label[8];
    char          pat_value[8][64];
    bool          pat_later[8];     /* not made yet */
    /* SONG / CHAIN */
    int           chain_first;      /* the step on the first tile */
    int           chain_sel;        /* the chosen one; song->chain_count = the free place */
    bool          chain_bar;        /* SECTIONS: 8 steps under the table */
    bool          on_bar;           /* chain_sel is chosen there: the row at the top is of the chain */
    int           bar_first;        /* the step on its first tile */
    /* SONG / TRACKS, bars from 0; the fields are those below */
    const ui_track_bar_t (*tracks)[UI_TRACK_BARS];      /* rows of the part bank, from track_first */
    int           track_first, track_bars, track_total; /* on the left, on the screen, in the chain */
    int           track_part, track_from, track_to;     /* chosen */
    int           track_play;       /* -1 = the chain does not play */
    /* SONG / CONTROL: track_first, _bars, _total, _play and the cursor at track_from */
    int           control_beat;
    bool          control_has;      /* a change at the cursor */
    const ui_tempo_t *tempos;       /* the changes in the order they play */
    int           tempo_changes;
    bool          chord_waits;      /* for the next beat */
    uint16_t      tempo_first;      /* before the first one */
    int           control_row;      /* UI_CONTROL_TEMPO or UI_CONTROL_INIT: chosen */
    int           control_part;     /* whose INIT changes */
    const ui_init_t *inits;         /* of all parts, in order */
    int           init_changes;
    int           song_param;
    const char   *song_label[8];
    char          song_value[8][64];
    bool          song_later[8];
    int           rec;              /* 1 armed, 2 recording, 3 step recording */
    bool          rec_blink;
    char          chord[16];        /* the one the patterns follow, "" = none */
    uint8_t       hands_pick;       /* 1, 2: a key of the MIDI keyboard sets this field, the frame blinks */
    const char   *project;          /* name of the open project */
    bool          saved;            /* it is a file on the card */
    bool          unsaved;          /* changed since it was saved or opened */
    storage_state_t card;
    uint32_t      free_mb;
    int           file;             /* chosen in the list of projects.h */
    const seq_song_t *song;
    seq_status_t  st;
    bool          has_change;       /* a section waits or a fill plays */
    seq_change_t  change;
    seq_switch_t  switch_mode;
    seq_click_t   click;
    uint16_t      tempo_x100;
    uint32_t      mute_mask;        /* silent now: muted, or others are on solo */
    uint32_t      own_mute, solo_mask;
    uint8_t       section_bank;     /* 0..7 */
    uint8_t       part_bank;        /* 0..3, the bank the controller and keys act on */
    uint8_t       level[SEQ_MAX_PARTS];  /* 0..UI_LEVEL_MAX */
    bool          touch;            /* there is a touch panel */
    bool          keyboard, controller, controller2, midi_in, audio_failed;
    const char   *message;          /* NULL or "" = show the controller bar */
    const char   *notice, *notice2; /* device notice in the NEXT field, or NULL */
} ui_model_t;

/* Redraw what changed since the last call. Cheap when nothing did. */
void ui_draw(const ui_model_t *m);

/* Forget what is on the screen: the next ui_draw() draws everything. */
void ui_invalidate(void);

/* Zones that react to a finger. */
typedef enum {
    UI_NONE = 0,
    UI_TRANSPORT, UI_POSITION, UI_TEMPO, UI_PROJECT, UI_SWITCH, UI_CLICK, UI_DEVICES,
    UI_NEXT, UI_FILL,
    UI_SECTION,                     /* arg: 0..7 in the bank shown */
    UI_SECTION_BANK,
    UI_PART,                        /* arg: part 0..31 */
    UI_PART_BANK,                   /* arg: bank 0..3 */
    UI_FILE,                        /* arg: row 0..5 of the page */
    UI_FILE_PAGE,
    UI_FILE_ACTION,                 /* arg: ui_file_action_t */
    UI_IMPORT_PART,                 /* arg: part of the MIDI file 0..31 */
    UI_IMPORT_OP,                   /* arg: 0 IMPORT, 1 all parts, 2 none, 3 back to the files */
    UI_VIEW,                        /* arg: 0..5, view of the SYSTEM tab */
    UI_MAP,                         /* arg: function 0..MAPPING_COUNT-1 */
    UI_MAP_ACTION,                  /* arg: 0 LEARN, 1 CLEAR, 2 CLEAR ALL */
    UI_INSTRUMENT,                  /* arg: row of the page, DEVICES_ROWS = + NEW */
    UI_INPUT,                       /* arg: row of the page, INPUTS_ROWS */
    UI_METRO_TEST,                  /* arg: 0 the accent, 1 another beat */
    UI_ZONE,                        /* arg: 0..ROUTE_ZONES-1 */
    UI_TYPE,                        /* arg: 0..TYPING_KEYS-1 */
    UI_CONFIRM,                     /* arg: 0 cancel, 1 do it */
    UI_PARAM,                       /* arg: 0..7, ui_param_t or ui_part_param_t or ui_init_row */
    UI_CORNER,                      /* field 9 of that row: next bank, or next section */
    UI_CELL,                        /* arg: row * 9 + column, column 8 = name of the section */
    UI_LAYER_PART,                  /* arg: part 0..31 */
    UI_SECTION_OP,                  /* arg: 0 START, 1 DUPLICATE, 2 CLEAR, 3 DELETE */
    UI_PART_CELL,                   /* arg: 0..7 in the bank */
    UI_PART_OP,                     /* arg: 0 NEW, 1 DELETE, 2 SEND, 3 UNMUTE ALL */
    UI_MIX,                         /* arg: 0..7 in the bank */
    UI_MIX_INIT,                    /* the same: its sound */
    UI_MIX_MUTE,                    /* the same */
    UI_MIX_LOCK,                    /* the same */
    UI_MIX_OP,                      /* arg: 0 parameter of the knobs, 1 MUTE or SOLO, 2 RESET */
    UI_HARM,                        /* PARTS / HARMONY, arg: 0..7 in the bank */
    UI_HARM_OP,                     /* arg: 0 harmony on, off, 1 USUAL */
    UI_HAND,                        /* PLAY: arg 0..3 = R1..R4, 4 = their screen */
    UI_ONE_TOUCH,                   /* PLAY: arg 0..3 = OTS 1..4 */
    UI_HAND_CARD,                   /* RIGHT HAND: arg 0..3 */
    UI_HAND_OP,                     /* arg: 0 PART, 1 on or off, 2 CLEAR */
    UI_PART_VIEW,                   /* arg: 0..3, view of the PARTS tab */
    UI_PATTERN_VIEW,                /* arg: ui_pattern_view_t */
    UI_KEY,                         /* arg: row 0..11 */
    UI_ROLL,                        /* arg: column 0..15 */
    UI_LANE,                        /* arg: column 0..15 */
    UI_JOB,                         /* arg: job_kind_t */
    UI_EXECUTE,
    UI_STEP,                        /* arg: 0..15 */
    UI_STEP_ROW,                    /* arg: 0..9 */
    UI_LIST_ROW,                    /* arg: 0..UI_LIST_ROWS-1 */
    UI_LIST_BUTTON,                 /* arg: 0 page up, 1 page down, 2 −, 3 + */
    UI_RULER,                       /* arg: column 0..15 */
    UI_SOUND_GROUP,                 /* arg: 0..17 */
    UI_SOUND,                       /* arg: 0..11 on the page, see UI_SOUND_ROWS */
    UI_INIT_OP,                     /* arg: 0 SEND, 1 NO SOUND */
    UI_CHAIN_STEP,                  /* arg: tile 0..UI_CHAIN_TILES-1 */
    UI_CHORD_BAR,                   /* SONG / CHORDS, arg: 0..19 on the page */
    UI_SONG_VIEW,                   /* arg: 0 CHAIN, 1 CONTROL, 2 TRACKS, 3 CHORDS */
    UI_SONG_OP,                     /* arg: 0 START, 1 ADD, JOB or DELETE */
    UI_TRACK,                       /* arg: row 0..7 */
    UI_CONTROL,                     /* arg: row 0..4 */
    UI_BAR_STEP,                    /* arg: tile 0..7 of the bar in SECTIONS */
    UI_BAR_PAGE,
    UI_MENU_ITEM,                   /* arg: index */
    UI_TAB                          /* arg: 0..5 screens, 6 UNDO, 7 MENU, 8 BACK, on PLAY MIXER */
} ui_target_t;

typedef enum {
    UI_OPEN = 0, UI_SAVE, UI_SAVE_AS, UI_NEW, UI_IMPORT, UI_EXPORT, UI_RENAME, UI_COPY, UI_DELETE, UI_FILE_ACTIONS
} ui_file_action_t;
extern const char *const ui_file_action_name[UI_FILE_ACTIONS];
extern const char *const ui_view_name[6];
extern const char *const ui_part_view_name[4];
extern const char *const ui_song_view_name[4];

/* The same with the groups of sounds. */
#define UI_GROUP_CELLS 18
#define UI_GROUP_ROWS(n) ((n) > UI_GROUP_CELLS ? UI_GROUP_CELLS - 1 : UI_GROUP_CELLS)

/* Sounds on a page of a group with n; the 12th place turns the page when there are more. */
#define UI_SOUND_CELLS 12
#define UI_SOUND_ROWS(n) ((n) > UI_SOUND_CELLS ? UI_SOUND_CELLS - 1 : UI_SOUND_CELLS)

/* The zone at a point of the screen; *arg is 0 when the zone has none. */
ui_target_t ui_hit(int x, int y, int *arg);

/* The zones of the screen drawn last, in order; false: there is no zone i. A place drawn
 * in several strips comes several times. */
typedef struct { ui_target_t target; int arg, x, y, w, h; } ui_place_t;
bool ui_place(int i, ui_place_t *p);
int  ui_layout(void);                           /* which one it is, other zones = another number */
bool ui_layout_modal(void);                     /* the menu or a question */

#endif /* UI_H */
