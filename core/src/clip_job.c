/*
 * clip_job.c - see clip_job.h.
 */
#include "clip_job.h"
#include <string.h>

static bool is_note(const seq_event_t *e) { return (e->status & 0xF0u) == 0x90u && e->d2 != 0u; }

static bool meant(const clip_job_t *j, const seq_event_t *e)
{
    if (e->tick < j->from || e->tick >= j->to) return false;
    return j->note < 0 || (is_note(e) && e->d1 == j->note);
}

/* ---- sorting by tick, events of one tick keep their order ---- */

static void reverse(seq_event_t *a, uint32_t n)
{
    for (uint32_t i = 0; i < n / 2u; i++) {
        seq_event_t t = a[i];
        a[i] = a[n - 1u - i];
        a[n - 1u - i] = t;
    }
}

/* the first of n sorted ones that is later than `tick`, or not earlier */
static uint32_t bound(const seq_event_t *a, uint32_t n, uint32_t tick, bool later)
{
    uint32_t lo = 0u;
    while (n > 0u) {
        uint32_t half = n / 2u;
        if (a[lo + half].tick < tick || (later && a[lo + half].tick == tick)) { lo += half + 1u; n -= half + 1u; }
        else n = half;
    }
    return lo;
}

/* [0, m) and [m, n) are sorted; in place, because there is no memory for a copy */
static void merge(seq_event_t *a, uint32_t m, uint32_t n)
{
    while (m > 0u && m < n && a[m - 1u].tick > a[m].tick) {
        uint32_t i, k, last = 0u;               /* last: 1 = the end of the first half is in its place already */
        if (m >= n - m) { i = m / 2u; k = bound(a + m, n - m, a[i].tick, false); }
        else            { k = (n - m) / 2u; i = bound(a, m, a[m + k].tick, true); k++; last = 1u; }
        /* a[i, m) and a[m, m + k) change places */
        reverse(a + i, m - i);
        reverse(a + m, k);
        reverse(a + i, m - i + k);
        uint32_t mid = i + k;
        merge(a, i, mid - last);                /* always smaller than [0, n), or it would never end */
        a += mid;
        n -= mid;
        m -= i;
    }
}

static void sort(seq_event_t *a, uint32_t n)
{
    for (uint32_t w = 1u; w < n; w *= 2u) {
        for (uint32_t i = 0u; i + w < n; i += 2u * w) merge(a + i, w, n - i < 2u * w ? n - i : 2u * w);
    }
}

/* sorted, no longer than the pattern, one note of a pitch at one tick (the louder one) */
static uint32_t tidy(seq_event_t *a, uint32_t n, uint32_t length)
{
    sort(a, n);
    uint32_t to = 0u;
    for (uint32_t i = 0; i < n; i++) {
        seq_event_t e = a[i];
        bool twice = false;
        if (is_note(&e)) {
            if (e.gate > length) e.gate = length;
            if (e.gate == 0u) e.gate = 1u;
            for (uint32_t k = to; k > 0u && a[k - 1u].tick == e.tick; k--) {
                if (!is_note(&a[k - 1u]) || a[k - 1u].d1 != e.d1) continue;
                if (e.d2 > a[k - 1u].d2) a[k - 1u] = e;
                twice = true;
                break;
            }
        }
        if (!twice) a[to++] = e;
    }
    return to;
}

/* ---- the jobs ---- */

static uint8_t velocity(int32_t v) { return (uint8_t)(v < 1 ? 1 : v > 127 ? 127 : v); }

static int32_t chance(uint32_t *seed, int32_t most)         /* -most ... most */
{
    uint32_t x = *seed ? *seed : 1u;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *seed = x;
    return (int32_t)((x >> 8) % (uint32_t)(2 * most + 1)) - most;
}

static bool same(const seq_event_t *a, const seq_event_t *b)
{
    return a->tick == b->tick && a->gate == b->gate && a->status == b->status && a->d1 == b->d1 && a->d2 == b->d2;
}

static void change(const clip_job_t *j, seq_event_t *e, uint32_t length, uint32_t *seed, uint32_t *left)
{
    int32_t v;
    uint32_t range = j->to - j->from;
    if (j->kind == JOB_SHIFT) {
        int64_t at = ((int64_t)(e->tick - j->from) + j->value) % (int64_t)range;
        e->tick = j->from + (uint32_t)(at < 0 ? at + range : at);
        return;
    }
    if (!is_note(e)) return;
    switch (j->kind) {
    case JOB_QUANTIZE: {
        uint32_t grid = (uint32_t)j->value, to = (e->tick + grid / 2u) / grid * grid;
        int64_t at = (int64_t)e->tick + ((int64_t)to - (int64_t)e->tick) * j->strength / 100;
        e->tick = (uint32_t)at % length;                    /* the end of the pattern is its beginning */
        break;
    }
    case JOB_HUMANIZE: {
        int64_t at = (int64_t)e->tick + chance(seed, j->value);
        e->tick = at < 0 ? 0u : at >= (int64_t)length ? length - 1u : (uint32_t)at;
        e->d2 = velocity(e->d2 + chance(seed, j->strength));
        break;
    }
    case JOB_TRANSPOSE:
        v = e->d1 + j->value;
        if (v < 0 || v > 127) (*left)++;
        else                  e->d1 = (uint8_t)v;
        break;
    case JOB_VELOCITY:
        e->d2 = velocity(e->d2 * j->strength / 100 + j->value);
        break;
    case JOB_GATE:
        e->gate = (uint32_t)((uint64_t)(j->value ? (uint32_t)j->value : e->gate) * (uint32_t)j->strength / 100u);
        break;
    case JOB_CRESCENDO:
        v = j->value + (int32_t)((int64_t)(j->strength - j->value) * (e->tick - j->from) / range);
        e->d2 = velocity((e->d2 * v + 50) / 100);
        break;
    default: break;
    }
}

uint32_t clip_job_notes(const clip_job_t *j, const seq_clip_t *c)
{
    uint32_t n = 0u;
    for (uint32_t i = 0; c && i < c->count; i++) if (is_note(&c->events[i]) && meant(j, &c->events[i])) n++;
    return n;
}

uint32_t clip_job_room(const clip_job_t *j, const seq_clip_t *c)
{
    uint32_t n = 0u;
    if (j->kind != JOB_COPY) return c->count;
    for (uint32_t i = 0; i < c->count; i++) if (meant(j, &c->events[i])) n++;
    return c->count + n * (uint32_t)j->value;
}

job_result_t clip_job_run(const clip_job_t *j, const seq_clip_t *c, seq_event_t *out)
{
    job_result_t r = { 0u, c->length, 0u, 0u };
    uint32_t n = 0u, seed = j->seed * 2654435761u + 1u;
    uint32_t to = j->to < c->length ? j->to : c->length, range = j->from < to ? to - j->from : 0u;
    clip_job_t job = *j;
    job.to = to;
    if (j->kind == JOB_INSERT) range = j->to - j->from;
    if (range == 0u) {
        memcpy(out, c->events, c->count * sizeof *out);
        r.count = c->count;
        return r;
    }
    uint32_t end = j->target + range * (uint32_t)(j->kind == JOB_COPY ? j->value : 0);
    for (uint32_t i = 0; i < c->count; i++) {
        seq_event_t e = c->events[i];
        bool in = meant(&job, &e);
        switch (j->kind) {
        case JOB_INSERT:
            if (e.tick >= j->from) { e.tick += range; r.changed++; }
            break;
        case JOB_DELETE:
            if (e.tick >= j->from) r.changed++;
            if (e.tick >= j->from && e.tick < to) continue;
            if (e.tick >= to) e.tick -= range;
            break;
        case JOB_CLEAR:
            if (in && (j->value == 0 || (j->value == 1) == is_note(&e))) { r.changed++; continue; }
            break;
        case JOB_COPY:
            if (e.tick >= j->target && e.tick < end && (j->note < 0 || (is_note(&e) && e.d1 == j->note))) { r.changed++; continue; }
            break;
        default:
            if (in) {
                change(&job, &e, c->length, &seed, &r.left);
                if (!same(&e, &c->events[i])) r.changed++;
            }
            break;
        }
        out[n++] = e;
    }
    if (j->kind == JOB_INSERT) r.length += range;
    if (j->kind == JOB_DELETE) r.length -= range;
    if (j->kind == JOB_COPY) {
        for (int32_t k = 0; k < j->value; k++) {
            for (uint32_t i = 0; i < c->count; i++) {
                if (!meant(&job, &c->events[i])) continue;
                out[n] = c->events[i];
                out[n++].tick = c->events[i].tick - j->from + j->target + (uint32_t)k * range;
                r.changed++;
            }
        }
        if (end > r.length) r.length = end;
    }
    r.count = tidy(out, n, r.length);
    return r;
}

job_result_t clip_job_merge(const clip_job_t *j, const seq_clip_t *c, const seq_clip_t *into, seq_event_t *out)
{
    job_result_t r = { 0u, into ? into->length : c->length, 0u, 0u };
    uint32_t n = into ? into->count : 0u;
    if (n) memcpy(out, into->events, n * sizeof *out);
    for (uint32_t i = 0; i < c->count; i++) {
        if (!is_note(&c->events[i]) || !meant(j, &c->events[i]) || c->events[i].tick >= r.length) continue;
        out[n++] = c->events[i];
        r.changed++;
    }
    r.count = tidy(out, n, r.length);
    return r;
}
