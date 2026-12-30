/*
 * seq_model.h - song data model (spec v0.2).
 *
 *   Part    (FR-012) instrument slot: port, channel, mute. Holds no music.
 *   Clip    (FR-013) MIDI material. In Pattern Mode a clip is a pattern.
 *   Section (FR-014) one pattern (or none) per part (FR-015), a length in
 *           bars (FR-022) and an optional fill-in section (FR-023).
 *   Song    parts + sections + meter.
 *
 * Channel handling: the channel nibble stored in a clip event is ignored;
 * the part's channel is used when sending (proposal P-03 in the spec), so a
 * clip can move between parts without editing.
 */
#ifndef SEQ_MODEL_H
#define SEQ_MODEL_H

#include <stdint.h>
#include <stdbool.h>
#include "seq_config.h"
#include "harmony.h"

#define SEQ_NONE 0xFFu      /* no section / no fill */
#define SEQ_MAX_TRANSPOSE 48
#define SEQ_LIST_BYTES  32u     /* with the terminating zero */
#define SEQ_SOUND_BYTES 24u
#define SEQ_SOUND_PROGRAM 1u
#define SEQ_SOUND_MSB     2u    /* CC 0 before the program change */
#define SEQ_SOUND_LSB     4u    /* CC 32 */

/* One event of a clip. For note-on (0x9n, velocity > 0) `gate` is the note
 * length in ticks; the engine sends the note-off itself. Other channel
 * messages ignore `gate`. System messages are skipped in this version. */
typedef struct {
    uint32_t tick;      /* position within the clip, [0, length) */
    uint32_t gate;
    uint8_t  status;
    uint8_t  d1;
    uint8_t  d2;
} seq_event_t;

typedef struct {
    const seq_event_t *events;   /* sorted by tick */
    uint16_t           count;
    uint32_t           length;   /* ticks; loops inside a section (FR-016) */
} seq_clip_t;

typedef struct {
    uint8_t port;       /* the instrument it plays on: 0..SEQ_INSTRUMENTS-1, see midi_route.h */
    uint8_t channel;    /* 0..15 */
    bool    mute;
    const char *name;   /* UTF-8, up to 12 characters on the display; may be NULL */
    int8_t  transpose;  /* semitones; notes that fall outside 0..127 are not played */
    /* INIT, how the instrument is set up. CC 7, 10, 91 and 93 as value + 1;
     * 0 = SeqH7 sends nothing, the instrument keeps its own */
    uint8_t volume;
    uint8_t pan;
    uint8_t reverb;
    uint8_t chorus;
    uint8_t sound;      /* what chooses the sound: SEQ_SOUND_*, 0 = nothing is sent */
    uint8_t msb, lsb, program;
    char    list[SEQ_LIST_BYTES];           /* the list it was chosen from, e.g. "GS" */
    char    sound_name[SEQ_SOUND_BYTES];    /* for the display, also without that list */
    /* PLAY FX, only while playing, the notes stay as they are */
    uint16_t quantize;  /* ticks of the grid the notes go to, 0 = as recorded */
    uint8_t  swing;     /* % of two grid steps (1/16 without QUANTIZE) where the second one plays; 0 or 50 = none, up to 75 */
    seq_rule_t harm;    /* how its patterns follow the chord; all 0 = they do not */
    bool    lock;       /* only `volume` sets the volume: CC 7 of patterns, INIT changes and keyboards is left out */
} seq_part_t;

typedef enum {
    SEQ_HARMONY_OFF = 0,    /* plays as recorded */
    SEQ_HARMONY_ON,         /* by the rules of the parts */
    SEQ_HARMONY_ROOT,       /* only moved by the root: it has chord changes of its own, as many intros and endings */
    SEQ_HARMONY_MODES
} seq_harmony_t;

#define SEQ_MAX_RULES 128u
typedef enum {
    SEQ_TYPE_SECTION = 0,       /* repeats until another one is chosen */
    SEQ_TYPE_INTRO,             /* plays once, then the chosen section or its `next`, without a fill */
    SEQ_TYPE_ENDING,            /* plays once, then the sequencer stops */
    SEQ_TYPE_FILL,
    SEQ_TYPES
} seq_type_t;

typedef struct {
    const char       *name;                     /* short, for the display */
    const seq_clip_t *pattern[SEQ_MAX_PARTS];   /* NULL = part silent here */
    uint8_t           bars;                     /* 1..64 */
    uint8_t           fill;                     /* section index or SEQ_NONE */
    bool              is_fill;                  /* a fill even when no section uses it now */
    uint8_t           kind;                     /* seq_type_t without FILL, that is is_fill. The chain knows none of them */
    uint8_t           next;                     /* only of an intro: the section after it, SEQ_NONE = seq_section_next() finds it */
    uint8_t           harmony;                  /* seq_harmony_t */
    uint8_t           chord_root;               /* the source chord: the patterns are written over it, 0..11 */
    uint8_t           chord_type;               /* chord_type_t + 1, 0 = Maj7 */
    uint8_t           rule[SEQ_MAX_PARTS];      /* another rule here: its number in rules[] + 1, 0 = that of the part */
} seq_section_t;

/* CHAIN: the order of the song, a section played `repeats` times (1..99) per step */
#define SEQ_MAX_STEPS   128u
#define SEQ_MAX_REPEATS 99u
typedef struct {
    uint8_t  section;   /* not a fill */
    uint8_t  repeats;
    uint16_t id;        /* of this step in all versions of an edited song (song_edit.c), not in the file; 0 = none */
} seq_step_t;

/* A tempo change. It belongs to a step of the chain and moves with it. The place is kept when the
 * step gets shorter: a change that is not reached does nothing until the step is longer again. */
#define SEQ_MAX_TEMPOS 128u
typedef struct {
    uint8_t  step;
    uint8_t  pass;      /* 1.. repeat of the step */
    uint8_t  bar;       /* of the section, from 0 */
    uint8_t  beat;      /* of the bar, from 0 */
    uint16_t tempo_x100;
} seq_tempo_t;

/* An INIT change: another sound, volume... of one part from a place like that of a tempo change.
 * The values are as in seq_part_t; 0 = this change leaves it as it is. */
#define SEQ_MAX_INITS 128u
typedef struct {
    uint8_t step, pass, bar, beat;
    uint8_t part;
    uint8_t volume, pan, reverb, chorus;
    uint8_t sound;
    uint8_t msb, lsb, program;
    char    list[SEQ_LIST_BYTES];
    char    sound_name[SEQ_SOUND_BYTES];
} seq_init_t;

/* A chord of the chain from a place like that of a tempo change until the next one. */
#define SEQ_MAX_CHORDS 512u
typedef struct {
    uint8_t step, pass, bar, beat;
    uint8_t root;       /* 0..11 */
    uint8_t type;       /* chord_type_t + 1, 0 = none: the patterns play as recorded */
    uint8_t bass;       /* 0..11 or CHORD_NO_BASS */
} seq_chord_change_t;

typedef struct {
    seq_part_t     parts[SEQ_MAX_PARTS];
    uint8_t        part_count;
    seq_section_t *sections;
    uint8_t        section_count;
    uint8_t        meter_num;   /* beats per bar, e.g. 4 */
    uint8_t        meter_den;   /* beat unit: 2, 4, 8 or 16 */
    const char    *name;        /* project name, UTF-8; may be NULL */
    const seq_step_t *chain;    /* may be NULL when chain_count is 0 */
    uint8_t        chain_count;
    bool           chain_loop;  /* after the last step the first one; false = it stops */
    const seq_tempo_t *tempos;  /* sorted by place, one per place; may be NULL when tempo_count is 0 */
    uint8_t        tempo_count;
    const seq_init_t *inits;    /* sorted by place, then part, one per place and part; may be NULL when init_count is 0 */
    uint8_t        init_count;
    const seq_rule_t *rules;    /* those the sections use; may be NULL when rule_count is 0 */
    uint8_t        rule_count;
    const seq_chord_change_t *chords;       /* sorted by place, one per place; may be NULL when chord_count is 0 */
    uint16_t       chord_count;
} seq_song_t;

typedef enum {
    SEQ_OK = 0,
    SEQ_ERR_PARTS,          /* part_count 0 or > 32, bad port, channel or value */
    SEQ_ERR_SECTIONS,       /* section_count 0 or too many */
    SEQ_ERR_METER,
    SEQ_ERR_BARS,           /* section length outside 1..64 */
    SEQ_ERR_FILL,           /* fill index invalid, points to itself, or a fill has its own fill */
    SEQ_ERR_CLIP,           /* clip length 0 or > 64 bars, unsorted, event outside length */
    SEQ_ERR_CHAIN,          /* too many steps, a step with no section, a fill or 0 repeats */
    SEQ_ERR_TEMPO,          /* too many changes, not sorted, a step or a value that is not there */
    SEQ_ERR_INIT,           /* the same, or a part that is not there */
    SEQ_ERR_HARMONY,        /* a section or a part with a value that is not there */
    SEQ_ERR_CHORDS          /* too many, not sorted, a step or a value that is not there */
} seq_err_t;

/* Ticks in one bar for the song's meter. */
uint32_t  seq_song_bar_ticks(const seq_song_t *s);

/* Length of a section in ticks. */
uint32_t  seq_section_ticks(const seq_song_t *s, uint8_t section);

/* The rule of a part in a section, and the chord its pattern there is written over. */
const seq_rule_t *seq_rule_of(const seq_song_t *s, const seq_section_t *sec, uint8_t part);
seq_chord_t seq_source_chord(const seq_section_t *sec, const seq_rule_t *r);

/* Names for the display; never NULL ("" when there is none). */
const char *seq_section_name(const seq_song_t *s, uint8_t section);
const char *seq_part_name(const seq_song_t *s, uint8_t part);

/* True when `section` is marked as a fill or some section uses it as one. */
bool      seq_section_is_fill(const seq_song_t *s, uint8_t section);
seq_type_t seq_section_type(const seq_song_t *s, uint8_t section);
/* What comes after an intro: the one that is set, or "Main B" for "Intro B" (the same last letter), or the
 * next section that is neither an intro, an ending nor a fill. */
uint8_t   seq_section_next(const seq_song_t *s, uint8_t intro);

/* Sections as the player sees them: slots 0, 1, 2... hold the sections that
 * are not fill-ins, in song order. Each returns SEQ_NONE when there is none. */
uint8_t   seq_slot_count(const seq_song_t *s);
uint8_t   seq_slot_section(const seq_song_t *s, uint8_t slot);
uint8_t   seq_section_slot(const seq_song_t *s, uint8_t section);

/* The order of a list of all sections: the slots, then the fills. */
void      seq_section_order(const seq_song_t *s, uint8_t order[SEQ_MAX_SECTIONS]);

/* < 0, 0, > 0: a is before b, at the same place, after it. */
int       seq_tempo_order(const seq_tempo_t *a, const seq_tempo_t *b);
/* The chain gets there: the step still has that repeat and that bar. */
bool      seq_tempo_reached(const seq_song_t *s, const seq_tempo_t *t);
/* The change that rules at the place of `at` (its tempo is ignored): the last one reached
 * there or before. NULL = none, the tempo of the project. */
const seq_tempo_t *seq_tempo_at(const seq_song_t *s, const seq_tempo_t *at);

seq_tempo_t seq_init_place(const seq_init_t *c);         /* without a tempo */
int       seq_init_order(const seq_init_t *a, const seq_init_t *b);
/* Puts what the INIT changes of `part` reached at `at` or before set into *values; the
 * rest stays. False: there is none. */
bool      seq_init_at(const seq_song_t *s, const seq_tempo_t *at, uint8_t part, seq_part_t *values);

seq_tempo_t seq_chord_place(const seq_chord_change_t *c);
int       seq_chord_order(const seq_chord_change_t *a, const seq_chord_change_t *b);
/* The one that rules at `at`, as seq_tempo_at(); NULL = none yet. */
const seq_chord_change_t *seq_chord_at(const seq_song_t *s, const seq_tempo_t *at);

/* Check the song against the spec rules. `where` (optional) gets the index
 * of the offending section or part. */
seq_err_t seq_song_validate(const seq_song_t *s, uint8_t *where);

const char *seq_err_name(seq_err_t e);

#endif /* SEQ_MODEL_H */
