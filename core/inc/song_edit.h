/*
 * song_edit.h - changes to the song, with undo, also while it plays.
 *
 * Every change makes a new version of the song's structure (parts, sections,
 * which clip plays where) and leaves the old one untouched, so the engine can
 * play one version until the tick when it takes the next
 * (seq_engine_change_song()). Undo is going back to an older version.
 * Clips are shared between versions and never changed in place.
 *
 * After a function that returns success take edit_song() and edit_map().
 * Main loop only. Portable C, no hardware.
 */
#ifndef SONG_EDIT_H
#define SONG_EDIT_H

#include <stddef.h>
#include "seq_model.h"

#define EDIT_UNDO_STEPS 32u
#define EDIT_NAME_BYTES 48u

/* Memory for the versions, kept until the next call. */
size_t edit_memory_size(void);
void   edit_init(void *memory);             /* NULL: every change fails */

/* Starts with a song and an empty history. Returns the first version, or s
 * itself when there is no memory. The clips and names of s must stay. */
const seq_song_t *edit_load(const seq_song_t *s);

const seq_song_t *edit_song(void);          /* the version now */
/* Where the sections of the previous version are: [old index] = new index or
 * SEQ_NONE. SEQ_MAX_SECTIONS entries. */
const uint8_t    *edit_map(void);
const uint8_t    *edit_part_map(void);      /* the same for parts, SEQ_MAX_PARTS entries */
const char       *edit_error(void);         /* why the last change failed */

/* on: the next change becomes one undo step with the one before, for a knob
 * that goes through many values. */
void edit_join(bool on);

/* These return false, or SEQ_NONE for an index, when nothing was changed. */
bool    edit_set_bars(uint8_t section, uint8_t bars);
bool    edit_set_fill(uint8_t section, uint8_t fill);           /* SEQ_NONE = no fill */
bool    edit_set_type(uint8_t section, seq_type_t type);        /* an intro loses its fill */
bool    edit_set_is_fill(uint8_t section, bool fill);
bool    edit_set_next(uint8_t intro, uint8_t section);          /* what comes after it, SEQ_NONE = found by itself */
bool    edit_set_section_name(uint8_t section, const char *name);
bool    edit_move(uint8_t section, uint8_t to);                 /* to the place of section `to` */
uint8_t edit_new_section(uint8_t after);                        /* SEQ_NONE = after the last */
uint8_t edit_new_fill(uint8_t section);     /* and gives it to `section` if that has none */
uint8_t edit_duplicate(uint8_t section);
bool    edit_delete(uint8_t section);
bool    edit_clear(uint8_t section);                            /* all its patterns */
bool    edit_set_pattern(uint8_t section, uint8_t part, const seq_clip_t *clip, const char *what);
const seq_clip_t *edit_empty_clip(uint8_t bars);                /* a pattern without notes */

/* New patterns. edit_clip_space() gives room for up to `events` events (NULL =
 * no room), edit_clip_done() makes a pattern of those written there; put it into
 * the song before the next edit_clip_space(), which frees every pattern that is
 * in no version of the song. edit_keep_clip() keeps one that is not in the song:
 * slot 0 the clipboard, 1 a changed length, 2 recording. */
#define EDIT_CLIP_EVENTS 16384u             /* in one pattern */
#define EDIT_KEEP 3u
seq_event_t      *edit_clip_space(uint32_t events);
const seq_clip_t *edit_clip_done(uint32_t events, uint32_t length);
void              edit_keep_clip(uint8_t slot, const seq_clip_t *clip);

/* New patterns for several parts of a section in one step: edit_batch() for each
 * (edit_clip_space() leaves them alone), then edit_batch_done(). */
void edit_batch_begin(void);                /* forgets what was not used */
void edit_batch(uint8_t part, const seq_clip_t *clip);
bool edit_batch_done(uint8_t section, const char *what, const char *name);

/* The chain: steps of a section played 1..99 times; `at` = the place of the step, a new
 * one goes before it (chain_count = at the end). A step of a deleted section goes. */
bool    edit_chain_insert(uint8_t at, uint8_t section, uint8_t repeats);
bool    edit_chain_delete(uint8_t at);
bool    edit_chain_set(uint8_t at, uint8_t section, uint8_t repeats);
bool    edit_chain_move(uint8_t at, uint8_t to);
bool    edit_chain_loop(bool loop);

/* Tempo changes: a new one or another value of the one at this place. The other edits keep
 * them with their steps; the changes of a deleted step go. */
bool    edit_set_tempo(const seq_tempo_t *t);
bool    edit_delete_tempo(const seq_tempo_t *place);

/* INIT changes: the same, one per place and part; they go with a deleted part too. */
bool    edit_set_init(const seq_init_t *c);
bool    edit_delete_init(const seq_init_t *place);      /* its values are ignored */

/* Parts. `values` gives all but the name and the mute. */
bool    edit_set_part(uint8_t part, const seq_part_t *values, const char *what);
bool    edit_set_part_name(uint8_t part, const char *name);
uint8_t edit_new_part(void);                /* after the last, on a channel no part uses */
bool    edit_delete_part(uint8_t part);     /* with its patterns */

/* Harmony. SEQ_NONE = every section; ON leaves those alone that already follow in their way. */
bool    edit_set_harmony(uint8_t section, uint8_t harmony);     /* seq_harmony_t */
bool    edit_set_chord(uint8_t section, uint8_t root, uint8_t type);        /* the source chord; chord_type_t */
/* The rule of a part in one section (NULL = as the part), or with SEQ_NONE that of the part. */
bool    edit_set_rule(uint8_t section, uint8_t part, const seq_rule_t *r);
bool    edit_set_rules(const seq_rule_t *r);                    /* those of all parts in one step */

/* The chords of the chain, all of them in place of those that are there; sorted, one per place. */
bool    edit_set_chords(const seq_chord_change_t *c, uint16_t n, const char *what, const char *name);

/* dir -1 undo, +1 redo. edit_undo_map(): what edit_map() will be, or NULL when
 * there is nothing to undo. edit_undo(): the name of the step or NULL. */
const uint8_t *edit_undo_map(int dir);
const char    *edit_undo(int dir);

#endif /* SONG_EDIT_H */
