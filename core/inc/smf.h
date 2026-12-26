/*
 * smf.h - a Standard MIDI File (.mid, format 0 or 1) as a project.
 *
 * smf_read() takes the file apart, smf_build() makes a song of it:
 *   part     every channel of every track that has notes (over 32: every channel)
 *   section  so many bars, or from marker to marker; the same music comes only once
 *   chain    the sections in the order of the file: the song plays as the file does
 *   INIT     bank, program, volume, pan, reverb and chorus set before the first note
 *   CONTROL  tempo changes (the average of every beat) and later changes of the sound
 * Other controllers stay in the patterns. SysEx, lyrics and the like are left out.
 * The song has one meter, the first of the file: after a change of meter the music is
 * right, but the bars are counted as before.
 *
 * Portable C, no files: the caller reads the bytes.
 */
#ifndef SMF_H
#define SMF_H

#include <stddef.h>
#include "project.h"

#define SMF_NAME_BYTES   24u
#define SMF_MAX_SLOTS    255u
#define SMF_MAX_TEMPOS   4096u
#define SMF_MAX_MARKERS  128u
#define SMF_MAX_BLOCKS   1024u

typedef enum {
    SMF_OK = 0,
    SMF_NOT_MIDI,
    SMF_FORMAT_2,               /* independent patterns */
    SMF_NO_NOTES,
    SMF_TOO_BIG,                /* more events than a project holds */
    SMF_NO_PARTS,               /* build: none is taken */
    SMF_SECTIONS,               /* build: over 64 sections or 128 steps, longer ones are needed */
    SMF_NO_MARKERS,             /* build: SMF_MARKERS and there are none */
    SMF_NO_STYLE                /* sty.h: no Main, Intro, Ending or Fill In */
} smf_err_t;

typedef struct {
    uint32_t tick, gate;        /* SEQ_PPQN */
    uint8_t  part;              /* while reading: the slot */
    uint8_t  status, d1, d2;
} smf_event_t;

typedef struct {
    char     name[SMF_NAME_BYTES];      /* of the track, "" = none */
    uint8_t  channel;
    uint32_t notes;
    uint8_t  sound, msb, lsb, program;  /* what it begins with, as in seq_part_t */
} smf_part_t;

typedef struct { uint32_t tick, us; } smf_tempo_t;                      /* us per quarter note */
typedef struct { uint32_t tick; char name[SMF_NAME_BYTES]; } smf_marker_t;
typedef struct { uint16_t track; uint8_t port, channel, part; uint32_t notes; char name[SMF_NAME_BYTES]; } smf_slot_t;
typedef struct { uint16_t bar; uint8_t bars, step, pass; } smf_block_t;

#define SMF_AUTO    0u          /* markers when there are any, else 8 bars, longer when that is too many */
#define SMF_MARKERS 1u          /* other values: so many bars */
typedef struct {
    uint32_t take;              /* bit per part */
    uint8_t  split;
    bool     sounds;            /* bank and program too */
    uint8_t  port;              /* the instrument all parts play on */
} smf_options_t;

/* About 1.8 MB. */
typedef struct {
    /* the file */
    uint8_t      format;
    uint16_t     tracks;
    uint8_t      meter_num, meter_den;
    bool         meter_changes;         /* or one that SeqH7 does not have */
    bool         cut;                   /* it ends in the middle of a track */
    uint32_t     notes, bars;
    uint32_t     end;                   /* tick where the longest track ends */
    smf_part_t   part[SEQ_MAX_PARTS];
    uint8_t      part_count;
    /* the song made last */
    uint8_t      split;                 /* what SMF_AUTO chose */
    bool         left_out;              /* more changes than CONTROL holds */
    /* work */
    smf_event_t  ev[PROJECT_MAX_EVENTS], tmp[PROJECT_MAX_EVENTS];
    uint32_t     count;
    uint32_t     from[SEQ_MAX_PARTS + 1u];      /* the events of a part: from[p]..from[p + 1] - 1 */
    smf_tempo_t  tempo[SMF_MAX_TEMPOS];
    uint16_t     tempo_count;
    smf_marker_t marker[SMF_MAX_MARKERS];
    uint8_t      marker_count;
    smf_slot_t   slot[SMF_MAX_SLOTS];
    uint8_t      slot_count;
    uint32_t     held[16][128];                 /* event + 1 of the note that sounds */
    smf_block_t  block[SMF_MAX_BLOCKS];
} smf_t;

smf_err_t smf_read(const uint8_t *file, size_t n, smf_t *s);

/* Makes the song in *pool, tempo into *set. Can be called again with other options.
 * Names of sounds are left empty; the caller names the project. */
smf_err_t smf_build(smf_t *s, const smf_options_t *o, project_pool_t *pool, project_settings_t *set);

const char *smf_err_text(smf_err_t e);          /* for a message on the screen */

#endif /* SMF_H */
