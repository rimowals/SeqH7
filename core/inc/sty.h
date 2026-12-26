/*
 * sty.h - a Yamaha style (.sty, SFF1 and SFF2) as a project.
 *
 * A style is a MIDI file of one track with a marker before each section, and after it the
 * CASM block: for each group of sections and each of its channels the rule that says how the
 * notes follow the chord. smf_read() reads the first, sty_read() the second.
 *   part     a channel of the style; several that play on the same one are variants for some chords
 *   section  Main, Intro, Ending; Fill In as fills, those of the same letter before Main
 *   INIT     what the bar before the first section sets
 *   rules    seq_rule_t; where a section has another one than most, in rules[]
 * Left out: effects and voices of SysEx, One Touch Setting, Multi Pads, stroke rules of guitars.
 *
 * Portable C, no files: the caller reads the bytes.
 */
#ifndef STY_H
#define STY_H

#include "smf.h"

#define STY_SECTIONS 40u

typedef enum { STY_MAIN = 0, STY_INTRO, STY_ENDING, STY_FILL } sty_kind_t;

typedef struct {
    char     name[SMF_NAME_BYTES];
    uint8_t  kind;
    uint32_t from, to;                  /* ticks */
} sty_section_t;

typedef struct {
    bool       there;
    uint8_t    dest;                    /* channel 0..15 */
    char       name[9];
    seq_rule_t rule;
} sty_cell_t;

/* A voice of the right hand in a One Touch set (chunk OTSc). */
typedef struct {
    bool    there, on;
    int8_t  octave;
    uint8_t program, msb, lsb;
    uint8_t volume, pan, reverb, chorus;                /* 255 = not set */
} sty_voice_t;

typedef struct {
    uint8_t       format;               /* 1, 2: SFF1, SFF2; 0 = it does not say */
    bool          casm;                 /* it has rules; otherwise the usual ones */
    uint8_t       section_count;
    sty_section_t section[STY_SECTIONS];                /* Main, Intro, Ending, Fill In */
    sty_cell_t    cell[STY_SECTIONS][16];               /* by the channel in the file */
    sty_voice_t   ots[PROJECT_SETS][SEQ_HANDS];         /* Right 1, 2, 3; the Left voice is left out, there is no split point for it */
} sty_t;

typedef enum { STY_GM = 0, STY_YAMAHA, STY_NO_SOUNDS } sty_sounds_t;
typedef struct {
    uint32_t take;                      /* bit per smf_t.part */
    uint8_t  sounds;                    /* STY_GM: programs without the banks of Yamaha, all drums on channel 10 */
    uint8_t  port;
} sty_options_t;

/* The name of a part is what it plays: "Bass", "Chord 1"... */
smf_err_t sty_read(const uint8_t *file, size_t n, smf_t *s, sty_t *y);
/* One Touch: a part without patterns for each different voice, on a channel of its own as long as there is one, then
 * on that of a voice of another set (its sound has to be sent before it plays); set->sets play them and set->hands begins
 * with the first set. */
smf_err_t sty_build(smf_t *s, const sty_t *y, const sty_options_t *o, project_pool_t *pool, project_settings_t *set);

#endif /* STY_H */
