/*
 * seq_record.h - turns what the engine captured (seq_engine_captured()) into
 * the notes of a pattern: lengths, input quantize, joining with what was there.
 * Main loop only. Portable C, no hardware.
 */
#ifndef SEQ_RECORD_H
#define SEQ_RECORD_H

#include <stddef.h>
#include "seq_engine.h"

#define REC_MAX_EVENTS 4096u        /* in one recording */

size_t   rec_memory_size(void);
void     rec_init(void *memory);    /* NULL: nothing can be recorded */

/* A new recording over `base`, NULL = no pattern yet. */
typedef struct {
    const seq_clip_t *base;
    uint32_t length;                /* of the pattern, ticks */
    uint32_t section_len;           /* of the section it plays in */
    uint16_t quantize;              /* ticks of the grid, 0 = off */
    uint8_t  velocity;              /* 0 = as played */
    bool     replace;               /* see seq_engine_record() */
    uint32_t punch_from, punch_to;  /* only what comes in this part of the pattern; punch_to 0 = all of it */
} rec_setup_t;
bool     rec_begin(const rec_setup_t *s);
void     rec_event(const seq_captured_t *c);
void     rec_release(int32_t now);          /* the end: keys still held end here */
bool     rec_full(void);
uint32_t rec_notes(void);                   /* played so far */

/* The pattern as it should be at `now` (ticks since start), made with
 * edit_clip_space(). Notes that quantize moved past `now` wait, or they would
 * sound twice. NULL when nothing changed since the last call, or when there is
 * no room (*failed, edit_error()). */
const seq_clip_t *rec_clip(int32_t now, bool *failed);

#endif /* SEQ_RECORD_H */
