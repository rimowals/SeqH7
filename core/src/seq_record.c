/*
 * seq_record.c - see seq_record.h.
 */
#include "seq_record.h"
#include "song_edit.h"
#include <string.h>

#define EARLY (SEQ_PPQN / 4u)       /* this long before the start still counts as the first note */

typedef struct {
    seq_event_t e;
    int32_t     at;                 /* when it would sound, ticks since start */
} taken_t;

typedef struct { taken_t take[REC_MAX_EVENTS]; } memory_t;

static memory_t   *mem;
static rec_setup_t set;
static uint32_t    count, notes;    /* take[] is sorted by tick */
static bool        full;
static uint32_t    made_new, made_gone;     /* what the last rec_clip() had */
static struct { bool on; uint8_t velocity; int32_t at, sounds; uint32_t tick; } held[128];

size_t   rec_memory_size(void)   { return (sizeof(memory_t) + 31u) & ~(size_t)31u; }
void     rec_init(void *memory)  { mem = memory; count = 0u; }
bool     rec_full(void)          { return full; }
uint32_t rec_notes(void)         { return notes; }

bool rec_begin(const rec_setup_t *s)
{
    if (mem == NULL || s->length == 0u) return false;
    set = *s;
    count = notes = made_new = made_gone = 0u;
    full = false;
    memset(held, 0, sizeof held);
    return true;
}

/* the same note, controller or bend: one of them at one place is enough */
static bool same_kind(const seq_event_t *a, const seq_event_t *b)
{
    uint8_t hi = a->status & 0xF0u;
    return hi == (b->status & 0xF0u) && (hi == 0xD0u || hi == 0xE0u || a->d1 == b->d1);
}

static void add(const seq_event_t *e, int32_t at)
{
    uint32_t i = count;
    while (i > 0u && mem->take[i - 1u].e.tick > e->tick) i--;
    for (uint32_t k = i; k > 0u && mem->take[k - 1u].e.tick == e->tick; k--) {
        if (!same_kind(&mem->take[k - 1u].e, e)) continue;
        mem->take[k - 1u].e = *e;
        mem->take[k - 1u].at = at;
        made_new = UINT32_MAX;              /* changed, though there are not more of them */
        return;
    }
    if (count >= REC_MAX_EVENTS) {
        full = true;
        return;
    }
    memmove(&mem->take[i + 1u], &mem->take[i], (count - i) * sizeof mem->take[0]);
    mem->take[i].e = *e;
    mem->take[i].at = at;
    count++;
}

/* PUNCH: what comes at this place of the pattern is not taken */
static bool outside(uint32_t tick) { return set.punch_to != 0u && (tick < set.punch_from || tick >= set.punch_to); }

static void end_key(uint8_t key, int32_t now)
{
    if (!held[key].on) return;
    held[key].on = false;
    int32_t gate = now - held[key].at;
    if (gate < 1) gate = 1;
    if ((uint32_t)gate > set.length) gate = (int32_t)set.length;
    if (set.punch_to != 0u && held[key].tick + (uint32_t)gate > set.punch_to) gate = (int32_t)(set.punch_to - held[key].tick);   /* ends at PUNCH OUT */
    seq_event_t e = { held[key].tick, (uint32_t)gate, 0x90u, key, held[key].velocity };
    add(&e, held[key].sounds);
}

void rec_event(const seq_captured_t *c)
{
    if (mem == NULL || set.length == 0u) return;
    uint8_t hi = c->status & 0xF0u, key = c->d1 & 0x7Fu;
    if (hi == 0x80u || hi == 0x90u) end_key(key, c->at);
    if (hi == 0x80u) return;

    int32_t at = c->at;
    uint32_t tick = c->section_pos % set.length;
    if (at < 0) {
        if (hi != 0x90u || at < -(int32_t)EARLY || outside(0u)) return;
        tick = 0u;
        at = 0;
    }
    if (hi == 0x90u && set.punch_to != 0u && tick < set.punch_from && tick + EARLY >= set.punch_from) {
        at += (int32_t)(set.punch_from - tick);             /* just before PUNCH IN: on it, like the first note */
        tick = set.punch_from;
    }
    if (outside(tick)) return;
    if (hi != 0x90u) {
        seq_event_t e = { tick, 0u, hi, c->d1, c->d2 };
        add(&e, at);
        return;
    }
    held[key].at = at;
    if (set.quantize != 0u) {
        uint32_t end = set.section_len != 0u && set.section_len < set.length ? set.section_len : set.length;
        uint32_t to = (tick + set.quantize / 2u) / set.quantize * set.quantize;
        if (set.punch_to != 0u && to >= set.punch_to) to = tick / set.quantize * set.quantize;     /* stays before PUNCH OUT */
        at += (int32_t)to - (int32_t)tick;
        tick = to >= end ? 0u : to;
    }
    held[key].on = true;
    held[key].tick = tick;
    held[key].sounds = at;
    held[key].velocity = set.velocity ? set.velocity : c->d2;
    notes++;
}

void rec_release(int32_t now)
{
    for (uint8_t k = 0; k < 128u; k++) end_key(k, now);
}

/* Is there a new event of this kind at this place? `i` = the first taken one at or after it. */
static bool replaced(const seq_event_t *old, uint32_t i, int32_t now)
{
    for (; i < count && mem->take[i].e.tick == old->tick; i++) {
        if (mem->take[i].at < now && same_kind(&mem->take[i].e, old)) return true;
    }
    return false;
}

const seq_clip_t *rec_clip(int32_t now, bool *failed)
{
    *failed = false;
    if (mem == NULL) return NULL;
    uint32_t old = set.base != NULL ? set.base->count : 0u, fresh = 0u, gone = 0u;
    for (uint32_t i = 0; i < count; i++) if (mem->take[i].at < now) fresh++;
    if (set.replace) {
        for (uint32_t i = 0; i < old; i++) if (seq_engine_record_passed(set.base->events[i].tick)) gone++;
    }
    if (fresh == made_new && gone == made_gone) return NULL;

    *failed = true;
    /* some more room: a tick may come between counting and copying */
    seq_event_t *out = edit_clip_space(old + fresh);
    if (out == NULL) return NULL;
    uint32_t n = 0u, b = 0u, t = 0u;
    while (b < old || t < count) {
        const seq_event_t *e = b < old ? &set.base->events[b] : NULL;
        if (e != NULL && (t >= count || e->tick <= mem->take[t].e.tick)) {
            b++;
            if (set.replace && seq_engine_record_passed(e->tick)) continue;
            if (!replaced(e, t, now)) out[n++] = *e;
        } else {
            if (mem->take[t].at < now) out[n++] = mem->take[t].e;
            t++;
        }
    }
    const seq_clip_t *c = edit_clip_done(n, set.length);
    if (c == NULL) return NULL;
    made_new = fresh;
    made_gone = gone;
    *failed = false;
    return c;
}
