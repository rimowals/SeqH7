/*
 * project.h - a project (song + settings) as a file image in memory.
 *
 * File .sq7, little endian:
 *   "SEQH7PRJ"  u16 version  u16 0  u32 payload length  u32 CRC-32 of the payload
 *   payload = chunks: 4 characters, u32 length, data
 *     SONG  meter, tempo, switch mode, metronome, name
 *     PART  u16 count, records: port, channel, mute, name, then (missing in the first
 *           files) volume, pan, transpose as in seq_part_t;
 *           then (missing in older files) reverb, chorus, sound, msb, lsb, program,
 *           name of the list, name of the sound;
 *           then (missing in older files) u16 quantize, u8 swing;
 *           then (missing in older files) u8 number of its instrument in INST + 1, 0 = the port;
 *           then (missing in older files) u8 1 = its volume is locked
 *     CLIP  u16 count, records: u32 length, u16 events, 11 bytes per event
 *     SECT  u16 count, records: bars, fill, name, u8 parts, u16 clip per part (0xFFFF = none),
 *           u8 1 = a fill (missing in the first files), u8 kind, u8 next as in seq_section_t (missing in older files)
 *     CHAN  u16 steps, u8 1 = it loops, then u8 section and u8 repeats per step (missing in older files)
 *     TEMP  u16 tempo changes, each u8 step, u8 repeat, u8 bar, u8 beat, u16 tempo as in seq_tempo_t
 *           (missing in older files)
 *     INIT  u16 INIT changes, records: step, repeat, bar, beat, part, volume, pan, reverb, chorus,
 *           sound, msb, lsb, program, name of the list, name of the sound as in seq_init_t (missing in older files)
 *     INST  u16 instruments the parts play on, records: name, u8 1 = a physical output itself, u8 zones, each
 *           key and name of the output, u8 channel, low, high, transpose, sends as in route_zone_t
 *           (missing in older files). By name: the one of this name on the device comes first, this copy is
 *           for a device that has none. "port" of a part is 0 or 1 for older programs.
 *     HAND  u16 count, records: u8 part + 1 (0 = none), u8 1 = it plays, octave, low, high as in seq_hand_t (missing in older files)
 *     OTS1  u8 1 = a section brings its set, u16 count, the records of HAND for four hands of each One Touch set in turn
 *           (missing in older files)
 *     HARM  u16 parts, records: rule, high root, low, high, held, from root, from type, skip_hi, u16 skip_roots, u32 skip as
 *           in seq_rule_t; u16 rules of sections, records of the same kind; u16 sections, records: harmony, root and type of
 *           the source chord, u8 parts, u8 rule per part as in seq_section_t (missing in older files)
 *     CLIK  u8 instrument of the metronome in INST + 1 (0 = "port" of SONG), u8 bars of the count-in, u8 1 = it plays
 *           while recording also when it is off (missing in older files)
 *     CHRD  u16 chords of the chain, each u8 step, repeat, bar, beat, root, type, bass as in seq_chord_change_t
 *           (missing in older files)
 *   Every record starts with its u32 length; strings are u8 length + UTF-8.
 * A newer program may add chunks and fields at the end of records: they are
 * skipped here. It raises the version only when old programs must not read it.
 *
 * Portable C, no files: the caller reads and writes the bytes (app/projects.c).
 */
#ifndef PROJECT_H
#define PROJECT_H

#include <stddef.h>
#include "seq_model.h"
#include "seq_engine.h"
#include "midi_route.h"

#define PROJECT_VERSION     1u
#define PROJECT_MAX_EVENTS  65535u
#define PROJECT_MAX_CLIPS   (SEQ_MAX_SECTIONS * SEQ_MAX_PARTS)
#define PROJECT_NAME_BYTES  48u            /* with the terminating zero */
#define PROJECT_SETS        4u             /* One Touch sets of the right hand */
/* A buffer of this size holds any project. */
#define PROJECT_MAX_FILE    (11u * PROJECT_MAX_EVENTS + 10u * PROJECT_MAX_CLIPS + 65536u)

/* What is saved besides the song itself. */
typedef struct {
    uint16_t     tempo_x100;
    seq_switch_t switch_mode;
    seq_click_t  click;
    uint8_t      count_in;                          /* bars before recording, 0..2 */
    bool         rec_click;                         /* the metronome plays while recording also when it is off */
    bool         click_set;                         /* its synthesizer was chosen; false: an older file */
    seq_hand_t   hands[SEQ_HANDS];
    seq_hand_t   sets[PROJECT_SETS][SEQ_HANDS];     /* One Touch: remembered hands, no part at all = empty */
    bool         set_link;                          /* a section brings its set */
} project_settings_t;

/* An instrument with the outputs spelled out, so that it means the same on another device. */
#define PROJECT_KEY_BYTES 48u
typedef struct {
    route_instrument_t def;                 /* zone[].out says nothing here */
    bool               direct;              /* made for a physical output, not by the user */
    struct { char key[PROJECT_KEY_BYTES], name[ROUTE_NAME_BYTES]; } out[ROUTE_ZONES];
} project_instrument_t;

/* Who knows the instruments (app/devices.c): fills *i, false = there is none. Without it only 0 and 1 are saved. */
extern bool (*project_instrument)(uint8_t instrument, project_instrument_t *i);

/* Memory of one loaded project (~0.9 MB). song points into it. */
typedef struct {
    seq_song_t    song;
    seq_section_t sections[SEQ_MAX_SECTIONS];
    seq_clip_t    clips[PROJECT_MAX_CLIPS];
    seq_event_t   events[PROJECT_MAX_EVENTS];
    char          part_name[SEQ_MAX_PARTS][PROJECT_NAME_BYTES];
    char          section_name[SEQ_MAX_SECTIONS][PROJECT_NAME_BYTES];
    seq_step_t    chain[SEQ_MAX_STEPS];
    seq_tempo_t   tempos[SEQ_MAX_TEMPOS];
    seq_init_t    inits[SEQ_MAX_INITS];
    seq_rule_t    rules[SEQ_MAX_RULES];
    seq_chord_change_t chords[SEQ_MAX_CHORDS];
    char          name[PROJECT_NAME_BYTES];
    /* song.parts[].port is 0 or 1 until the caller finds these instruments on the device */
    project_instrument_t instruments[SEQ_MAX_PARTS + 1u];       /* and that of the metronome */
    uint8_t       instrument_count;
    uint8_t       plays_on[SEQ_MAX_PARTS];  /* index of instruments[] per part, SEQ_NONE = the port */
    uint8_t       click_on;                 /* the same for the metronome */
} project_pool_t;

typedef enum {
    PROJECT_OK = 0,
    PROJECT_NOT_A_PROJECT,      /* other file                              */
    PROJECT_TOO_NEW,            /* made by a newer version of the program  */
    PROJECT_DAMAGED,            /* cut short or changed                    */
    PROJECT_TOO_BIG             /* more than the limits above              */
} project_err_t;

/* Returns the number of bytes, 0 when the song does not fit in cap or breaks
 * the limits. The song may lie in flash or in a pool. */
size_t project_write(const seq_song_t *song, const project_settings_t *set, uint8_t *buf, size_t cap);

/* Builds the song in *pool. *set changes only on success; on error the pool
 * holds rubbish, so never read into the one that is playing. */
project_err_t project_read(const uint8_t *buf, size_t n, project_pool_t *pool, project_settings_t *set);

const char *project_err_text(project_err_t e);     /* for a message on the screen */

#endif /* PROJECT_H */
