/*
 * clip_job.h - changes to a range of a pattern: quantize, transpose, copy...
 * They read one pattern and write the events of a new one. Portable C, no
 * memory of their own, no hardware.
 */
#ifndef CLIP_JOB_H
#define CLIP_JOB_H

#include "seq_model.h"

typedef enum {
    JOB_QUANTIZE = 0,   /* value: ticks of the grid, strength: % of the way to it          */
    JOB_HUMANIZE,       /* value: up to so many ticks off, strength: so much velocity      */
    JOB_TRANSPOSE,      /* value: semitones                                                */
    JOB_VELOCITY,       /* velocity * strength % + value                                   */
    JOB_GATE,           /* value: the length in ticks, 0 = as it is; then * strength %     */
    JOB_COPY,           /* to `target`, `value` times in a row, in place of what is there  */
    JOB_INSERT,         /* empty time as long as the range, the rest moves back            */
    JOB_DELETE,         /* the range goes away, the rest moves forward                     */
    JOB_SHIFT,          /* value: ticks; what leaves the range comes in on the other side  */
    JOB_CLEAR,          /* value: 0 everything, 1 notes, 2 all but notes                   */
    JOB_CRESCENDO,      /* velocity * value % at the beginning ... strength % at the end   */
    JOB_EXTRACT,        /* notes go to another pattern: clip_job_merge(), then CLEAR here  */
    JOB_COUNT
} job_kind_t;

typedef struct {
    job_kind_t kind;
    uint32_t   from, to;        /* ticks, what begins in [from, to) is changed */
    int        note;            /* only this one, -1 = all and the controllers; not for INSERT and DELETE */
    int32_t    value, strength;
    uint32_t   target;
    uint32_t   seed;            /* HUMANIZE: another one, other values */
} clip_job_t;

typedef struct {
    uint32_t count, length;     /* the new pattern */
    uint32_t changed;           /* events that are different, moved, new or gone */
    uint32_t left;              /* TRANSPOSE: out of range, stayed as they were */
} job_result_t;

/* Events the result has at most. */
uint32_t     clip_job_room(const clip_job_t *j, const seq_clip_t *c);
/* `out` must not be the events of `c`. DELETE of the whole pattern gives length 0. */
job_result_t clip_job_run(const clip_job_t *j, const seq_clip_t *c, seq_event_t *out);
/* The notes of `c` that the job means, joined with those of `into` (NULL = empty,
 * as long as `c`). Needs room for the events of both. changed = how many came. */
job_result_t clip_job_merge(const clip_job_t *j, const seq_clip_t *c, const seq_clip_t *into, seq_event_t *out);
/* How many notes the job means. */
uint32_t     clip_job_notes(const clip_job_t *j, const seq_clip_t *c);

#endif /* CLIP_JOB_H */
