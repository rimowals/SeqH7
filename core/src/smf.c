/*
 * smf.c - see smf.h.
 */
#include "smf.h"
#include <stdio.h>
#include <string.h>

#define RESETS    8u            /* events added to a part at the beginning, at most */
#define ROOM      (PROJECT_MAX_EVENTS - RESETS * SEQ_MAX_PARTS)
#define NO_SLOT   0xFFu
#define TAIL      (SEQ_PPQN / 4u)       /* the last note may ring so long into a new bar */

const char *smf_err_text(smf_err_t e)
{
    switch (e) {
    case SMF_OK:         return "OK";
    case SMF_NOT_MIDI:   return "not a MIDI file";
    case SMF_FORMAT_2:   return "format 2 is not supported";
    case SMF_NO_NOTES:   return "no notes in it";
    case SMF_TOO_BIG:    return "too many notes and controllers";
    case SMF_NO_PARTS:   return "no part is chosen";
    case SMF_SECTIONS:   return "too many sections, choose longer ones";
    case SMF_NO_MARKERS: return "no markers in this file";
    case SMF_NO_STYLE:   return "no style: Main, Intro and Ending are missing";
    }
    return "?";
}

/* ---- reading --------------------------------------------------------------------- */

typedef struct { const uint8_t *p, *end; } in_t;

static uint32_t be(const uint8_t *p, int n)
{
    uint32_t v = 0u;
    while (n-- > 0) v = v << 8 | *p++;
    return v;
}

static bool varlen(in_t *in, uint32_t *v)
{
    *v = 0u;
    for (int i = 0; i < 4; i++) {
        if (in->p >= in->end) return false;
        uint8_t b = *in->p++;
        *v = *v << 7 | (b & 0x7Fu);
        if ((b & 0x80u) == 0u) return true;
    }
    return false;
}

/* Text of the file: UTF-8 stays, bytes of another code page and control characters do not. */
static void copy_text(char *dst, size_t size, const uint8_t *src, uint32_t len)
{
    size_t n = 0u;
    for (uint32_t i = 0; i < len && src[i] != 0u;) {
        uint32_t more = src[i] < 0x80u ? 0u : src[i] >= 0xC2u && src[i] < 0xE0u ? 1u : (src[i] & 0xF0u) == 0xE0u ? 2u : (src[i] & 0xF8u) == 0xF0u ? 3u : 9u;
        bool good = more != 9u && i + more < len;
        for (uint32_t k = 1u; good && k <= more; k++) good = (src[i + k] & 0xC0u) == 0x80u;
        if (!good) more = 0u;
        if (n + more + 1u >= size) break;
        for (uint32_t k = 0u; k <= more; k++) {
            uint8_t c = src[i + k];
            dst[n++] = good ? (char)(c < 0x20u || c == 0x7Fu ? ' ' : c) : '?';
        }
        i += more + 1u;
        if (n == 1u && dst[0] == ' ') n = 0u;
    }
    while (n > 0u && dst[n - 1u] == ' ') n--;
    dst[n] = 0;
}

static uint32_t to_ticks(uint64_t t, uint32_t div)
{
    uint64_t v;
    if ((div & 0x8000u) != 0u) {                        /* frames per second and parts of a frame: 120 BPM */
        uint32_t fps = 256u - (div >> 8), sub = div & 0xFFu;
        uint32_t per_s = (fps == 29u ? 30u : fps) * (sub ? sub : 1u);
        v = (t * 2u * SEQ_PPQN + per_s / 2u) / per_s;
    } else {
        v = (t * SEQ_PPQN + div / 2u) / div;
    }
    return v > 0x7FFFFFFFu ? 0x7FFFFFFFu : (uint32_t)v;
}

static uint8_t get_slot(smf_t *s, uint16_t track, uint8_t port, uint8_t ch, uint8_t map[16])
{
    if (map[ch] != NO_SLOT) return map[ch];
    uint8_t i = 0u;
    if (s->slot_count < SMF_MAX_SLOTS) {
        i = s->slot_count++;
        smf_slot_t *k = &s->slot[i];
        memset(k, 0, sizeof *k);
        k->track = track;
        k->port = port;
        k->channel = ch;
    } else {
        while (i < s->slot_count - 1u && s->slot[i].channel != ch) i++;
    }
    map[ch] = i;
    return i;
}

static void add_tempo(smf_t *s, uint32_t tick, uint32_t us)
{
    if (us == 0u) return;
    uint16_t i = s->tempo_count;
    while (i > 0u && s->tempo[i - 1u].tick > tick) i--;
    if (i > 0u && s->tempo[i - 1u].tick == tick) { s->tempo[i - 1u].us = us; return; }
    if (s->tempo_count == SMF_MAX_TEMPOS) return;
    memmove(&s->tempo[i + 1u], &s->tempo[i], (size_t)(s->tempo_count - i) * sizeof s->tempo[0]);
    s->tempo[i].tick = tick;
    s->tempo[i].us = us;
    s->tempo_count++;
}

static void add_marker(smf_t *s, uint32_t tick, const uint8_t *text, uint32_t len)
{
    uint8_t i = s->marker_count;
    if (i == SMF_MAX_MARKERS) return;
    while (i > 0u && s->marker[i - 1u].tick > tick) i--;
    memmove(&s->marker[i + 1u], &s->marker[i], (size_t)(s->marker_count - i) * sizeof s->marker[0]);
    s->marker[i].tick = tick;
    copy_text(s->marker[i].name, SMF_NAME_BYTES, text, len);
    s->marker_count++;
}

static void end_note(smf_t *s, uint8_t ch, uint8_t key, uint32_t tick)
{
    uint32_t i = s->held[ch][key];
    if (i == 0u) return;
    smf_event_t *e = &s->ev[i - 1u];
    e->gate = tick > e->tick ? tick - e->tick : 1u;
    s->held[ch][key] = 0u;
}

typedef struct { uint32_t tick; uint8_t num, den; } meter_t;

static smf_err_t read_track(smf_t *s, in_t in, uint16_t track, uint32_t div, meter_t *meter)
{
    uint64_t t = 0u;
    uint32_t tick = 0u, len;
    uint8_t running = 0u, port = 0u, map[16], first = s->slot_count;
    char name[SMF_NAME_BYTES] = "", instrument[SMF_NAME_BYTES] = "";
    memset(map, NO_SLOT, sizeof map);
    memset(s->held, 0, sizeof s->held);
    for (;;) {
        uint32_t d;
        if (in.p >= in.end) break;                      /* no end of track: common, all of it is there */
        if (!varlen(&in, &d) || in.p >= in.end) { s->cut = true; break; }
        t += d;
        tick = to_ticks(t, div);
        uint8_t st = *in.p;
        if ((st & 0x80u) != 0u) in.p++; else st = running;
        if (st == 0xFFu) {
            if (in.p >= in.end) { s->cut = true; break; }
            uint8_t type = *in.p++;
            if (!varlen(&in, &len) || len > (uint32_t)(in.end - in.p)) { s->cut = true; break; }
            const uint8_t *b = in.p;
            in.p += len;
            if (type == 0x2Fu) break;
            if (type == 0x03u && name[0] == 0)       copy_text(name, sizeof name, b, len);
            if (type == 0x04u && instrument[0] == 0) copy_text(instrument, sizeof instrument, b, len);
            if (type == 0x06u)                       add_marker(s, tick, b, len);
            if (type == 0x51u && len >= 3u && (div & 0x8000u) == 0u) add_tempo(s, tick, be(b, 3));
            if (type == 0x58u && len >= 2u) {
                uint8_t den = b[1] <= 7u ? (uint8_t)(1u << b[1]) : 0u;
                if (meter->num == 0u || tick < meter->tick) {
                    if (meter->num != 0u && (meter->num != b[0] || meter->den != den)) s->meter_changes = true;
                    meter->tick = tick;
                    meter->num = b[0];
                    meter->den = den;
                } else if (meter->num != b[0] || meter->den != den) {
                    if (tick == meter->tick) { meter->num = b[0]; meter->den = den; }
                    else                     s->meter_changes = true;
                }
            }
            if (type == 0x21u && len >= 1u && b[0] != port) {
                port = b[0];
                memset(map, NO_SLOT, sizeof map);
            }
            continue;
        }
        if (st == 0xF0u || st == 0xF7u) {
            if (!varlen(&in, &len) || len > (uint32_t)(in.end - in.p)) { s->cut = true; break; }
            in.p += len;
            continue;
        }
        if (st < 0x80u || st > 0xF0u) { s->cut = true; break; }         /* no running status, or not for files */
        running = st;
        uint8_t hi = st & 0xF0u, ch = st & 0x0Fu, d1, d2 = 0u;
        int need = hi == 0xC0u || hi == 0xD0u ? 1 : 2;
        if (in.end - in.p < need) { s->cut = true; break; }
        d1 = in.p[0] & 0x7Fu;
        if (need == 2) d2 = in.p[1] & 0x7Fu;
        in.p += need;
        if (hi == 0x80u || (hi == 0x90u && d2 == 0u)) { end_note(s, ch, d1, tick); continue; }
        if (hi == 0xB0u && d1 >= 120u) continue;        /* all notes off and the like: the engine ends its notes */
        if (s->count >= ROOM) return SMF_TOO_BIG;
        uint8_t k = get_slot(s, track, port, ch, map);
        smf_event_t *e = &s->ev[s->count++];
        e->tick = tick;
        e->gate = 0u;
        e->part = k;
        e->status = hi;
        e->d1 = d1;
        e->d2 = d2;
        if (hi == 0x90u) {
            end_note(s, ch, d1, tick);                  /* struck again */
            s->held[ch][d1] = s->count;
            s->slot[k].notes++;
        }
    }
    for (uint8_t c = 0; c < 16u; c++) for (uint8_t k = 0; k < 128u; k++) end_note(s, c, k, tick);

    if (tick > s->end) s->end = tick;

    /* the name of the track is the one of its part when it is the only one */
    int with_notes = 0;
    for (uint8_t i = first; i < s->slot_count; i++) with_notes += s->slot[i].notes != 0u;
    if (with_notes == 1) {
        for (uint8_t i = first; i < s->slot_count; i++) memcpy(s->slot[i].name, name[0] ? name : instrument, SMF_NAME_BYTES);
    }
    return SMF_OK;
}

/* ---- parts ----------------------------------------------------------------------- */

static void make_parts(smf_t *s)
{
    uint8_t order[SMF_MAX_SLOTS];
    int n = 0, playing = 0;
    for (int i = 0; i < s->slot_count; i++) {
        s->slot[i].part = SEQ_NONE;
        if (s->slot[i].notes == 0u) continue;
        playing++;
        int k = n++;
        while (k > 0) {
            const smf_slot_t *a = &s->slot[order[k - 1]], *b = &s->slot[i];
            if (a->track < b->track || (a->track == b->track && a->channel <= b->channel)) break;
            order[k] = order[k - 1];
            k--;
        }
        order[k] = (uint8_t)i;
    }
    bool by_channel = playing > (int)SEQ_MAX_PARTS;
    for (int i = 0; i < n; i++) {
        smf_slot_t *k = &s->slot[order[i]];
        uint8_t p = s->part_count;
        if (by_channel) for (uint8_t q = 0; q < s->part_count; q++) if (s->part[q].channel == k->channel) p = q;
        if (p == s->part_count) {
            s->part_count++;
            memset(&s->part[p], 0, sizeof s->part[p]);
            s->part[p].channel = k->channel;
            memcpy(s->part[p].name, k->name, SMF_NAME_BYTES);
        }
        s->part[p].notes += k->notes;
        k->part = p;
    }
    /* controllers in a track without notes go to the part on their channel */
    for (int i = 0; i < s->slot_count; i++) {
        for (uint8_t p = 0; p < s->part_count && s->slot[i].part == SEQ_NONE; p++) {
            if (s->part[p].channel == s->slot[i].channel) s->slot[i].part = p;
        }
    }
}

/* By part, then tick; events at the same place stay in their order. */
static void sort_events(smf_t *s)
{
    uint32_t n = 0u;
    for (uint32_t i = 0; i < s->count; i++) {
        uint8_t p = s->slot[s->ev[i].part].part;
        if (p == SEQ_NONE) continue;
        s->ev[n] = s->ev[i];
        s->ev[n++].part = p;
    }
    s->count = n;
    smf_event_t *a = s->ev, *b = s->tmp;
    for (uint32_t w = 1u; w < n; w *= 2u) {
        for (uint32_t lo = 0u; lo < n; lo += 2u * w) {
            uint32_t mid = lo + w < n ? lo + w : n, hi = lo + 2u * w < n ? lo + 2u * w : n, i = lo, j = mid;
            for (uint32_t k = lo; k < hi; k++) {
                bool left = i < mid && (j >= hi || a[i].part < a[j].part || (a[i].part == a[j].part && a[i].tick <= a[j].tick));
                b[k] = left ? a[i++] : a[j++];
            }
        }
        smf_event_t *t = a; a = b; b = t;
    }
    if (a != s->ev) memcpy(s->ev, a, n * sizeof *a);
    uint32_t i = 0u;
    for (uint32_t p = 0; p <= SEQ_MAX_PARTS; p++) {
        while (i < n && s->ev[i].part < p) i++;
        s->from[p] = i;
    }
}

static uint32_t first_note(const smf_t *s, uint8_t part)
{
    uint32_t i = s->from[part];
    while (i < s->from[part + 1u] && s->ev[i].status != 0x90u) i++;
    return i;
}

/* Bank and program as they are after an event. */
typedef struct { uint8_t sound, msb, lsb, program; } sound_t;
static bool sound_event(const smf_event_t *e, sound_t *v)
{
    if (e->status == 0xC0u)                    { v->program = e->d1; v->sound |= SEQ_SOUND_PROGRAM; return true; }
    if (e->status == 0xB0u && e->d1 == 0u)     { v->msb = e->d2; v->sound |= SEQ_SOUND_MSB; return true; }
    if (e->status == 0xB0u && e->d1 == 32u)    { v->lsb = e->d2; v->sound |= SEQ_SOUND_LSB; return true; }
    return false;
}

static uint32_t bar_ticks(const smf_t *s) { return 4u * SEQ_PPQN / s->meter_den * s->meter_num; }

smf_err_t smf_read(const uint8_t *f, size_t n, smf_t *s)
{
    memset(s, 0, offsetof(smf_t, ev));
    s->count = 0u;
    s->tempo_count = 0u;
    s->marker_count = s->slot_count = 0u;
    if (n >= 20u && memcmp(f, "RIFF", 4) == 0 && memcmp(f + 8, "RMID", 4) == 0) { f += 20; n -= 20u; }
    if (n < 14u || memcmp(f, "MThd", 4) != 0 || be(f + 4, 4) < 6u || be(f + 4, 4) > n - 8u) return SMF_NOT_MIDI;
    uint32_t div = be(f + 12, 2);
    s->format = f[9];
    if (div == 0u || f[8] != 0u || s->format > 2u) return SMF_NOT_MIDI;
    if (s->format == 2u) return SMF_FORMAT_2;

    meter_t meter = { 0u, 0u, 0u };
    const uint8_t *p = f + 8 + be(f + 4, 4), *end = f + n;
    while (end - p >= 8) {
        uint32_t len = be(p + 4, 4);
        bool track = memcmp(p, "MTrk", 4) == 0;
        p += 8;
        if (len > (uint32_t)(end - p)) { len = (uint32_t)(end - p); s->cut = true; }
        if (track) {
            in_t in = { p, p + len };
            smf_err_t e = read_track(s, in, s->tracks++, div, &meter);
            if (e != SMF_OK) return e;
        }
        p += len;
    }
    s->meter_num = meter.num;
    s->meter_den = meter.den;
    if (meter.num == 0u) {
        s->meter_num = s->meter_den = 4u;
    } else if (meter.num > 16u || !(meter.den == 2u || meter.den == 4u || meter.den == 8u || meter.den == 16u)) {
        s->meter_num = s->meter_den = 4u;
        s->meter_changes = true;
    }

    make_parts(s);
    if (s->part_count == 0u) return SMF_NO_NOTES;
    sort_events(s);
    uint32_t last = 0u, bar = bar_ticks(s);
    for (uint32_t i = 0; i < s->count; i++) {
        const smf_event_t *e = &s->ev[i];
        if (e->status != 0x90u) continue;
        s->notes++;
        uint32_t stop = e->tick + e->gate, in_bar = e->tick / bar + 1u;
        uint32_t bars = stop > in_bar * bar + TAIL ? (stop - TAIL + bar - 1u) / bar : in_bar;
        if (bars > last) last = bars;
    }
    s->bars = last;
    for (uint8_t q = 0; q < s->part_count; q++) {
        sound_t v = { 0u, 0u, 0u, 0u };
        uint32_t to = first_note(s, q);
        for (uint32_t i = s->from[q]; i < to; i++) (void)sound_event(&s->ev[i], &v);
        if ((v.sound & SEQ_SOUND_PROGRAM) == 0u) continue;
        s->part[q].sound = v.sound;
        s->part[q].msb = v.msb;
        s->part[q].lsb = v.lsb;
        s->part[q].program = v.program;
    }
    return SMF_OK;
}

/* ---- the song ---------------------------------------------------------------------- */

static int make_blocks(smf_t *s, uint8_t split)
{
    int n = 0;
    if (split != SMF_MARKERS) {
        for (uint32_t b = 0; b < s->bars; b += split) {
            if (n == (int)SMF_MAX_BLOCKS) return -1;
            s->block[n].bar = (uint16_t)b;
            s->block[n++].bars = (uint8_t)(s->bars - b < split ? s->bars - b : split);
        }
        return n;
    }
    uint32_t bar = bar_ticks(s), at = 0u;
    for (int i = 0; i <= s->marker_count; i++) {
        uint32_t to = i < s->marker_count ? (s->marker[i].tick + bar / 2u) / bar : s->bars;
        if (to > s->bars) to = s->bars;
        while (at < to) {
            uint32_t k = to - at < SEQ_MAX_BARS ? to - at : SEQ_MAX_BARS;
            if (n == (int)SMF_MAX_BLOCKS) return -1;
            s->block[n].bar = (uint16_t)at;
            s->block[n++].bars = (uint8_t)k;
            at += k;
        }
    }
    return n;
}

static bool has_markers(const smf_t *s)
{
    uint32_t bar = bar_ticks(s);
    for (int i = 0; i < s->marker_count; i++) {
        uint32_t b = (s->marker[i].tick + bar / 2u) / bar;
        if (b > 0u && b < s->bars) return true;
    }
    return false;
}

/* The marker that rules at a bar, "" = none. */
static const char *marker_at(const smf_t *s, uint32_t at)
{
    const char *name = "";
    uint32_t bar = bar_ticks(s);
    for (int i = 0; i < s->marker_count && (s->marker[i].tick + bar / 2u) / bar <= at; i++) if (s->marker[i].name[0]) name = s->marker[i].name;
    return name;
}

static bool same_clip(const seq_clip_t *a, const seq_clip_t *b)
{
    if (a->count != b->count || a->length != b->length) return false;
    for (uint32_t i = 0; i < a->count; i++) {
        const seq_event_t *x = &a->events[i], *y = &b->events[i];
        if (x->tick != y->tick || x->gate != y->gate || x->status != y->status || x->d1 != y->d1 || x->d2 != y->d2) return false;
    }
    return true;
}

/* A name no section has yet: "Verse", "Verse 2". */
static void section_name(project_pool_t *pool, uint8_t k, const char *name, uint32_t bar)
{
    char *b = pool->section_name[k];
    if (name[0] == 0) { snprintf(b, PROJECT_NAME_BYTES, "Bar %u", (unsigned)(bar + 1u)); return; }
    snprintf(b, PROJECT_NAME_BYTES, "%s", name);
    for (unsigned n = 2u; n < 100u; n++) {
        bool taken = false;
        for (uint8_t i = 0; i < k; i++) if (strcmp(pool->section_name[i], b) == 0) taken = true;
        if (!taken) return;
        snprintf(b, PROJECT_NAME_BYTES, "%s %u", name, n);
    }
}

/* The controllers a part gets a value of at the beginning when it changes them later: the
 * end of the file, a fade-out, must not rule the next time it plays. */
static const struct { uint8_t status, cc, value; } reset[RESETS] = {
    { 0xB0u, 1u, 0u }, { 0xB0u, 7u, 100u }, { 0xB0u, 10u, 64u }, { 0xB0u, 11u, 127u },
    { 0xB0u, 64u, 0u }, { 0xB0u, 91u, 40u }, { 0xB0u, 93u, 0u }, { 0xE0u, 0u, 64u }
};
static uint8_t *init_value(seq_part_t *p, const smf_event_t *e)
{
    if (e->status != 0xB0u) return 0;
    return e->d1 == 7u ? &p->volume : e->d1 == 10u ? &p->pan : e->d1 == 91u ? &p->reverb : e->d1 == 93u ? &p->chorus : 0;
}

static bool is_reset(const smf_event_t *e, uint32_t r)
{
    return e->status == reset[r].status && (e->status == 0xE0u || e->d1 == reset[r].cc);
}

typedef struct { uint32_t at, end, first; uint8_t from, resets; } cursor_t;      /* first: note */

static void begin_part(smf_t *s, const smf_options_t *o, uint8_t from, seq_part_t *p, char *name, cursor_t *c)
{
    const smf_part_t *q = &s->part[from];
    memset(p, 0, sizeof *p);
    p->port = o->port;
    p->channel = q->channel;
    if (q->name[0])             snprintf(name, PROJECT_NAME_BYTES, "%s", q->name);
    else if (q->channel == 9u)  snprintf(name, PROJECT_NAME_BYTES, "Drums");
    else                        snprintf(name, PROJECT_NAME_BYTES, "Channel %u", q->channel + 1u);
    p->name = name;
    if (o->sounds) {
        p->sound = q->sound;
        p->msb = q->msb;
        p->lsb = q->lsb;
        p->program = q->program;
    }
    c->from = from;
    c->at = s->from[from];
    c->end = s->from[from + 1u];
    c->first = first_note(s, from);
    c->resets = 0u;
    for (uint32_t i = c->at; i < c->first; i++) {
        uint8_t *v = init_value(p, &s->ev[i]);
        if (v) *v = (uint8_t)(s->ev[i].d2 + 1u);
    }
    for (uint32_t r = 0; r < RESETS; r++) {
        uint32_t i = c->at;
        while (i < c->end && !is_reset(&s->ev[i], r)) i++;
        if (i < c->first && init_value(p, &s->ev[i])) {         /* it is in INIT; only when it changes later */
            for (i = c->first; i < c->end && !is_reset(&s->ev[i], r); i++) { }
        }
        if (i < c->end && i >= c->first) c->resets |= (uint8_t)(1u << r);
    }
}

/* The events of a part up to tick `to` as a clip at the end of the pool; false: none. */
static bool take_clip(smf_t *s, cursor_t *c, seq_part_t *p, uint32_t from, uint32_t to, project_pool_t *pool, uint32_t used, seq_clip_t *clip)
{
    seq_event_t *e = &pool->events[used];
    uint32_t n = 0u;
    if (from == 0u) {
        for (uint32_t r = 0; r < RESETS; r++) {
            if ((c->resets & 1u << r) == 0u) continue;
            smf_event_t k = { 0u, 0u, 0u, reset[r].status, reset[r].cc, reset[r].value };
            const uint8_t *v = init_value(p, &k);
            if (v && *v) k.d2 = (uint8_t)(*v - 1u);
            seq_event_t x = { 0u, 0u, k.status, k.d1, k.d2 };
            e[n++] = x;
        }
    }
    for (; c->at < c->end && s->ev[c->at].tick < to; c->at++) {
        const smf_event_t *k = &s->ev[c->at];
        sound_t v = { 0u, 0u, 0u, 0u };
        if (sound_event(k, &v)) continue;                       /* INIT or CONTROL */
        if (c->at < c->first && init_value(p, k)) continue;
        seq_event_t x = { k->tick - from, k->gate, k->status, k->d1, k->d2 };
        e[n++] = x;
    }
    clip->events = e;
    clip->count = (uint16_t)n;
    clip->length = to - from;
    return n > 0u;
}

static smf_err_t make_sections(smf_t *s, uint8_t split, cursor_t *cur, project_pool_t *pool, int *blocks)
{
    seq_song_t *g = &pool->song;
    uint32_t bar = bar_ticks(s), events = 0u, clips = 0u;
    int n = *blocks = make_blocks(s, split);
    if (n < 0) return SMF_SECTIONS;
    for (int b = 0; b < n; b++) {
        smf_block_t *k = &s->block[b];
        const char *name = split == SMF_MARKERS ? marker_at(s, k->bar) : "";
        seq_section_t sec;
        memset(&sec, 0, sizeof sec);
        sec.bars = k->bars;
        sec.fill = SEQ_NONE;
        uint32_t was_events = events, was_clips = clips;
        for (uint8_t p = 0; p < g->part_count; p++) {
            seq_clip_t clip;
            if (!take_clip(s, &cur[p], &g->parts[p], k->bar * bar, (k->bar + (uint32_t)k->bars) * bar, pool, events, &clip)) continue;
            for (uint8_t q = 0; q < g->section_count && sec.pattern[p] == NULL; q++) {
                const seq_clip_t *old = pool->sections[q].pattern[p];
                if (old && same_clip(old, &clip)) sec.pattern[p] = old;
            }
            if (sec.pattern[p]) continue;
            if (g->section_count == SEQ_MAX_SECTIONS) return SMF_SECTIONS;      /* the room for clips ends there too */
            pool->clips[clips] = clip;
            sec.pattern[p] = &pool->clips[clips++];
            events += clip.count;
        }
        uint8_t q = 0u;
        for (; q < g->section_count; q++) {
            const seq_section_t *old = &pool->sections[q];
            if (old->bars != sec.bars || memcmp(old->pattern, sec.pattern, sizeof sec.pattern) != 0) continue;
            if (split != SMF_MARKERS || strncmp(old->name, name, strlen(name)) == 0) break;
        }
        if (q == g->section_count) {
            if (q == SEQ_MAX_SECTIONS) return SMF_SECTIONS;
            section_name(pool, q, name, k->bar);
            sec.name = pool->section_name[q];
            pool->sections[q] = sec;
            g->section_count++;
        } else {
            events = was_events;
            clips = was_clips;
        }
        seq_step_t *last = g->chain_count ? &pool->chain[g->chain_count - 1u] : 0;
        if (last && last->section == q && last->repeats < SEQ_MAX_REPEATS) {
            last->repeats++;
        } else {
            if (g->chain_count == SEQ_MAX_STEPS) return SMF_SECTIONS;
            seq_step_t st = { q, 1u, 0u };
            pool->chain[g->chain_count++] = st;
        }
        k->step = (uint8_t)(g->chain_count - 1u);
        k->pass = pool->chain[k->step].repeats;
    }
    return SMF_OK;
}

static bool place_of(const smf_t *s, int blocks, uint32_t beat, seq_tempo_t *t)
{
    uint32_t bar = beat / s->meter_num;
    int lo = 0, hi = blocks - 1;
    if (bar >= s->bars) return false;
    while (lo < hi) {
        int mid = (lo + hi + 1) / 2;
        if (s->block[mid].bar <= bar) lo = mid; else hi = mid - 1;
    }
    t->step = s->block[lo].step;
    t->pass = s->block[lo].pass;
    t->bar = (uint8_t)(bar - s->block[lo].bar);
    t->beat = (uint8_t)(beat % s->meter_num);
    return true;
}

static uint16_t tempo_x100(uint32_t us)
{
    uint32_t v = us ? (6000000000ull + us / 2u) / us > 0xFFFFu ? 0xFFFFu : (uint32_t)((6000000000ull + us / 2u) / us) : 12000u;
    return (uint16_t)(v < SEQ_TEMPO_MIN_X100 ? SEQ_TEMPO_MIN_X100 : v > SEQ_TEMPO_MAX_X100 ? SEQ_TEMPO_MAX_X100 : v);
}

/* Changes come on beats: each beat gets its average, so it lasts as long as in the file.
 * When there are too many, small ones are left out. */
static uint16_t make_tempos(smf_t *s, int blocks, project_pool_t *pool)
{
    seq_song_t *g = &pool->song;
    uint32_t beat = 4u * SEQ_PPQN / s->meter_den, beats = s->bars * s->meter_num;
    uint16_t start = 12000u;
    for (uint32_t step = 1u; ; step *= 2u) {
        uint32_t us = 500000u, i = 0u, now = 0u;
        bool full = false;
        g->tempo_count = 0u;
        for (uint32_t b = 0; b < beats; b++) {
            uint64_t sum = 0u;
            uint32_t at = b * beat, to = at + beat;
            while (at < to) {
                while (i < s->tempo_count && s->tempo[i].tick <= at) us = s->tempo[i++].us;
                uint32_t next = i < s->tempo_count && s->tempo[i].tick < to ? s->tempo[i].tick : to;
                sum += (uint64_t)(next - at) * us;
                at = next;
            }
            uint32_t v = tempo_x100((uint32_t)((sum + beat / 2u) / beat));
            if (b == 0u) { start = (uint16_t)v; now = v; continue; }
            if ((v > now ? v - now : now - v) < step) continue;
            if (g->tempo_count == SEQ_MAX_TEMPOS) { full = true; break; }
            seq_tempo_t *t = &pool->tempos[g->tempo_count];
            if (!place_of(s, blocks, b, t)) break;
            t->tempo_x100 = (uint16_t)v;
            g->tempo_count++;
            now = v;
        }
        if (!full) return start;
    }
}

/* Sounds that change after the first note. */
static void make_inits(smf_t *s, int blocks, const cursor_t *cur, project_pool_t *pool)
{
    seq_song_t *g = &pool->song;
    uint32_t beat = 4u * SEQ_PPQN / s->meter_den;
    for (uint8_t p = 0; p < g->part_count; p++) {
        const smf_part_t *q = &s->part[cur[p].from];
        sound_t v = { q->sound, q->msb, q->lsb, q->program };
        for (uint32_t i = cur[p].first; i < cur[p].end; i++) {
            const smf_event_t *e = &s->ev[i];
            if (!sound_event(e, &v) || e->status != 0xC0u) continue;
            /* the next beat when no note comes before it, else the one before */
            uint32_t b = e->tick / beat, k = i + 1u;
            while (k < cur[p].end && s->ev[k].status != 0x90u) k++;
            if (e->tick % beat != 0u && (k == cur[p].end || s->ev[k].tick >= (b + 1u) * beat)) b++;
            seq_init_t c;
            seq_tempo_t t;
            if (!place_of(s, blocks, b, &t)) continue;
            memset(&c, 0, sizeof c);
            c.step = t.step;
            c.pass = t.pass;
            c.bar = t.bar;
            c.beat = t.beat;
            c.part = p;
            c.sound = v.sound;
            c.msb = v.msb;
            c.lsb = v.lsb;
            c.program = v.program;
            uint8_t at = g->init_count;
            while (at > 0u && seq_init_order(&pool->inits[at - 1u], &c) > 0) at--;
            if (at > 0u && seq_init_order(&pool->inits[at - 1u], &c) == 0) { pool->inits[at - 1u] = c; continue; }
            if (g->init_count == SEQ_MAX_INITS) { s->left_out = true; return; }
            memmove(&pool->inits[at + 1u], &pool->inits[at], (size_t)(g->init_count - at) * sizeof c);
            pool->inits[at] = c;
            g->init_count++;
        }
    }
}

static smf_err_t build(smf_t *s, const smf_options_t *o, uint8_t split, project_pool_t *pool, project_settings_t *set)
{
    cursor_t cur[SEQ_MAX_PARTS];
    seq_song_t *g = &pool->song;
    int blocks;
    memset(g, 0, sizeof *g);
    pool->instrument_count = 0u;
    pool->name[0] = 0;
    g->name = pool->name;
    g->sections = pool->sections;
    g->chain = pool->chain;
    g->tempos = pool->tempos;
    g->inits = pool->inits;
    g->chords = pool->chords;
    g->meter_num = s->meter_num;
    g->meter_den = s->meter_den;
    for (uint8_t p = 0; p < s->part_count; p++) {
        if ((o->take >> p & 1u) == 0u) continue;
        uint8_t k = g->part_count++;
        pool->plays_on[k] = SEQ_NONE;
        begin_part(s, o, p, &g->parts[k], pool->part_name[k], &cur[k]);
    }
    if (g->part_count == 0u) return SMF_NO_PARTS;
    smf_err_t e = make_sections(s, split, cur, pool, &blocks);
    if (e != SMF_OK) return e;
    s->split = split;
    s->left_out = false;
    set->tempo_x100 = make_tempos(s, blocks, pool);
    if (o->sounds) make_inits(s, blocks, cur, pool);
    return SMF_OK;
}

smf_err_t smf_build(smf_t *s, const smf_options_t *o, project_pool_t *pool, project_settings_t *set)
{
    if (o->split == SMF_MARKERS && !has_markers(s)) return SMF_NO_MARKERS;
    if (o->split != SMF_AUTO) return build(s, o, o->split > SEQ_MAX_BARS ? SEQ_MAX_BARS : o->split, pool, set);
    smf_err_t e = SMF_SECTIONS;
    if (has_markers(s)) e = build(s, o, SMF_MARKERS, pool, set);
    for (uint8_t n = 8u; e == SMF_SECTIONS && n <= SEQ_MAX_BARS; n *= 2u) e = build(s, o, n, pool, set);
    return e;
}
