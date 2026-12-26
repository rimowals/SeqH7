/*
 * harmony.h - chords and how the notes of a pattern follow them, as in arrangers.
 *
 * A pattern is recorded over the source chord of its section (mostly CMaj7). While
 * another chord is held, the rule of the part tells where each of its notes goes.
 * The chord types are in the order of the Yamaha style format and the rules can say what its
 * CASM block says, so a style can be imported as it is.
 *
 * Portable C without state: also called from the tick interrupt.
 */
#ifndef HARMONY_H
#define HARMONY_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

typedef enum {
    CHORD_MAJ = 0, CHORD_6, CHORD_MAJ7, CHORD_MAJ7_S11, CHORD_ADD9, CHORD_MAJ9, CHORD_69, CHORD_AUG,
    CHORD_MIN, CHORD_MIN6, CHORD_MIN7, CHORD_MIN7_B5, CHORD_MIN_ADD9, CHORD_MIN9, CHORD_MIN11, CHORD_MINMAJ7, CHORD_MINMAJ9,
    CHORD_DIM, CHORD_DIM7, CHORD_7, CHORD_7SUS4, CHORD_7_B5, CHORD_9, CHORD_7_S11, CHORD_13, CHORD_7_B9, CHORD_7_B13, CHORD_7_S9,
    CHORD_MAJ7_AUG, CHORD_7_AUG, CHORD_OCTAVE, CHORD_FIFTH, CHORD_SUS4, CHORD_SUS2,
    CHORD_TYPES
} chord_type_t;

#define CHORD_NO_BASS 0xFFu
typedef struct {
    uint8_t root;           /* 0 = C .. 11 = B */
    uint8_t type;           /* chord_type_t */
    uint8_t bass;           /* 0..11 when it is not the root (C/E), otherwise CHORD_NO_BASS */
} seq_chord_t;

#define CHORD_NAME_BYTES 16u
const char *chord_name(const seq_chord_t *c, char b[CHORD_NAME_BYTES]);      /* "Am7/G" */

/* ---- recognition ---- */

typedef enum {
    CHORD_FINGER_SINGLE = 0,    /* the highest key is the root; a black key to its left: minor, a white one: 7, both: m7 */
    CHORD_FINGERED,             /* all notes of the chord, in any inversion */
    CHORD_MULTI,                /* one of these two */
    CHORD_ON_BASS,              /* fingered, the lowest note is the bass */
    CHORD_FULL,                 /* the same over a whole keyboard: a melody above does not disturb */
    CHORD_METHODS
} chord_method_t;

typedef struct { uint32_t bit[4]; } chord_keys_t;      /* keys held, bit k % 32 of word k / 32 */

/* false: these keys are no chord (the last one stays). *c is written only on success. */
bool chord_find(chord_method_t method, const chord_keys_t *keys, seq_chord_t *c);

/* ---- rules ---- */

typedef enum {
    HARM_OFF = 0,       /* as recorded: drums */
    HARM_ROOT,          /* moved by the root only */
    HARM_MELODY,        /* moved by the root, each degree of the scale becomes that of the chord */
    HARM_CHORD,         /* the nearest notes of the chord, so the hand hardly moves */
    HARM_BASS,          /* as MELODY, and the root becomes the bass of C/E */
    HARM_MEL_MINOR,     /* moved by the root; over a minor chord the third goes down */
    HARM_HARM_MINOR,    /* the third and the sixth */
    HARM_NAT_MINOR,     /* the third, the sixth and the seventh */
    HARM_DORIAN,        /* the third and the seventh */
    HARM_ARPEGGIO,      /* moved by the root, the notes of the chord become those of the other one */
    HARM_RULES
} harm_rule_t;

typedef enum {          /* a note that sounds while the chord changes */
    HARM_HELD_AGAIN = 0,    /* ends and starts again as a note of the new chord */
    HARM_HELD_STOP,
    HARM_HELD_STAYS,        /* plays on as it is */
    HARM_HELDS
} harm_held_t;

typedef struct {
    uint8_t rule;       /* harm_rule_t */
    uint8_t high_root;  /* the highest root that goes up, 1..12 = C..B; those above it go down. 0 = F# */
    uint8_t low;        /* the notes stay between these two, moved by octaves */
    uint8_t high;       /* 0 = 127 */
    uint8_t held;       /* harm_held_t */
    uint8_t from_root;  /* a source chord of its own */
    uint8_t from_type;  /* chord_type_t + 1, 0 = that of the section */
    uint8_t skip_hi;    /* it is silent over some chords: bit per type, these are 32 and up */
    uint16_t skip_roots;        /* and over some roots: bit 0 = C */
    uint32_t skip;
} seq_rule_t;

bool harm_rule_ok(const seq_rule_t *r);
bool harm_rule_same(const seq_rule_t *a, const seq_rule_t *b);

/* Is it heard over this chord? */
bool harm_plays(const seq_rule_t *r, const seq_chord_t *c);

/* A note of the pattern over `from`, played over `to`. The result may be outside 0..127. */
int harm_note(const seq_rule_t *r, const seq_chord_t *from, const seq_chord_t *to, int note);

#endif /* HARMONY_H */
