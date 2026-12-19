/*
 * seq_engine.c - playback engine.
 */
#include "seq_engine.h"
#include "seq_config.h"
#include "midi_out.h"
#include "seq_port.h"
#include <stddef.h>

#define CLOCK_DIV (SEQ_PPQN / 24u)

typedef struct {
    uint32_t due;       /* absolute tick */
    uint8_t  port;
    uint8_t  status;    /* 0x8n */
    uint8_t  note;
    uint8_t  part;      /* SEQ_NONE for the metronome */
    bool     active;
} pending_off_t;

static const seq_song_t *song;
static pending_off_t  offs[SEQ_MAX_PENDING_OFFS];
static bool           mute[SEQ_MAX_PARTS];
static uint16_t       ev_idx[SEQ_MAX_PARTS];   /* next event per part in its pattern */

/* requests from the main loop */
static volatile bool     req_start, req_stop, req_panic;
static volatile uint16_t tempo_x100 = 12000u;
/* req_section_val: a section index or one of these */
#define REQ_CANCEL 0xFEu
#define REQ_FILL   0xFDu
static volatile uint8_t  req_section_val;
static volatile uint32_t req_section_seq;      /* bumped after req_section_val is written */
static uint32_t          req_section_seen;
static volatile seq_switch_t switch_mode = SEQ_SWITCH_BAR;
static seq_click_t       click;
static volatile uint32_t click_seq;            /* bumped by seq_engine_set_click */
static uint32_t          click_seen;
static seq_click_t       click_new;

/* a changed song (seq_engine_change_song) */
static const seq_song_t *volatile new_song;
static volatile uint8_t  new_map[SEQ_MAX_SECTIONS];
static volatile uint8_t  new_parts[SEQ_MAX_PARTS];
static volatile bool     new_ready;
static volatile uint32_t new_seq, new_taken;   /* different while one waits */

/* control and program changes from the main loop; room for the INIT of 32 parts twice */
#define CC_QUEUE 512u
static volatile struct { uint8_t port, status, d1, d2; } cc_queue[CC_QUEUE];
static volatile uint16_t cc_head, cc_tail;

/* playback state (owned by the tick interrupt) */
static volatile bool     running;
static uint32_t          pos;                 /* ticks since start */
static volatile uint8_t  cur;                 /* section playing */
static volatile uint8_t  start_section;       /* used by the next start */
static volatile uint8_t  pending = SEQ_NONE;
static volatile bool     in_fill;
static volatile uint8_t  fill_target;
static volatile uint8_t  fill_from;           /* section before the fill */
static volatile uint32_t state_seq;           /* odd while a tick changes the state */
static volatile uint32_t sec_pos;
static uint32_t          sec_len, bar_len;

static uint64_t       period_q24;             /* tick length in us, 40.24 fixed point */
static uint64_t       frac_q24;               /* carried fraction (< 1 us) */
static uint16_t       period_tempo;
static bool           clock_out[SEQ_MIDI_PORTS];

/* ---- timing ------------------------------------------------------------- */

static void recompute_period(void)
{
    uint16_t t = tempo_x100;
    /* us per tick = 60e6 / (bpm * PPQN) = 6e9 / (bpm_x100 * PPQN).
     * 24 fractional bits: < 0.02 us drift per 10 minutes at 480 PPQN. */
    uint64_t num = (uint64_t)6000000000ull << 24;
    uint64_t den = (uint64_t)t * SEQ_PPQN;
    period_q24 = (num + den / 2u) / den;
    period_tempo = t;
}

static uint32_t next_period_us(void)
{
    if (period_tempo != tempo_x100) {
        recompute_period();
    }
    uint64_t acc = frac_q24 + period_q24;
    frac_q24 = acc & 0xFFFFFFu;
    return (uint32_t)(acc >> 24);
}

/* ---- note-offs ------------------------------------------------------------ */

static void send_note_off(pending_off_t *o)
{
    midi_out_put3(o->port, o->status, o->note, 0u);
    o->active = false;
}

static void flush_note_offs(void)
{
    for (uint16_t i = 0; i < SEQ_MAX_PENDING_OFFS; i++) {
        if (offs[i].active) send_note_off(&offs[i]);
    }
}

static void process_note_offs(void)
{
    for (uint16_t i = 0; i < SEQ_MAX_PENDING_OFFS; i++) {
        pending_off_t *o = &offs[i];
        if (o->active && (o->due <= pos || (o->part < SEQ_MAX_PARTS && mute[o->part]))) send_note_off(o);
    }
}

static void play_note(uint8_t part, uint8_t port, uint8_t ch, uint8_t note, uint8_t vel, uint32_t gate)
{
    uint8_t off_status = (uint8_t)(0x80u | ch);
    pending_off_t *slot = NULL;
    for (uint16_t i = 0; i < SEQ_MAX_PENDING_OFFS; i++) {
        pending_off_t *o = &offs[i];
        if (o->active && o->port == port && o->status == off_status && o->note == note) {
            send_note_off(o);               /* retrigger: never two note-ons in a row */
            slot = o;
            break;
        }
        if (!o->active && slot == NULL) slot = o;
    }
    if (slot == NULL) {
        return;                             /* table full: skip, never leave a hanging note */
    }
    if (!midi_out_put3(port, (uint8_t)(0x90u | ch), note, vel)) {
        return;
    }
    slot->due = pos + (gate ? gate : 1u);
    slot->port = port;
    slot->part = part;
    slot->status = off_status;
    slot->note = note;
    slot->active = true;
}

/* ---- sections --------------------------------------------------------------- */

static void enter_section(uint8_t s)
{
    cur = s;
    sec_pos = 0u;
    sec_len = seq_section_ticks(song, s);
    for (uint8_t p = 0; p < SEQ_MAX_PARTS; p++) ev_idx[p] = 0u;
}

/* Called when the requested section `t` becomes current. */
static void switch_to(uint8_t t)
{
    uint8_t f = song->sections[t].fill;
    if (f != SEQ_NONE) {
        in_fill = true;
        fill_target = t;
        fill_from = cur;
        enter_section(f);
    } else {
        in_fill = false;
        enter_section(t);
    }
}

static uint8_t moved(uint8_t s) { return s < SEQ_MAX_SECTIONS ? new_map[s] : SEQ_NONE; }

static void take_song(void)
{
    if (!new_ready) return;
    new_ready = false;
    new_taken = new_seq;
    const seq_section_t *was = &song->sections[cur];
    bool m[SEQ_MAX_PARTS] = { false };
    for (uint8_t p = 0; p < SEQ_MAX_PARTS; p++) if (new_parts[p] < SEQ_MAX_PARTS) m[new_parts[p]] = mute[p];
    for (uint8_t p = 0; p < SEQ_MAX_PARTS; p++) mute[p] = m[p];
    for (uint16_t i = 0; i < SEQ_MAX_PENDING_OFFS; i++) {
        pending_off_t *o = &offs[i];
        if (o->active && o->part < SEQ_MAX_PARTS) {
            o->part = new_parts[o->part];
            if (o->part >= SEQ_MAX_PARTS) send_note_off(o);     /* the part is gone */
        }
    }
    uint8_t now = moved(cur);
    song = new_song;
    if (now >= song->section_count) {          /* should not happen: see the header */
        now = 0u;
        in_fill = false;
        sec_pos = 0u;
    }
    cur = now;
    start_section = moved(start_section);
    if (start_section >= song->section_count) start_section = now;
    pending = moved(pending);
    if (in_fill) {
        fill_from = moved(fill_from);
        if (fill_from >= song->section_count) fill_from = now;
        fill_target = moved(fill_target);
        if (fill_target >= song->section_count) fill_target = fill_from;
    }
    sec_len = seq_section_ticks(song, cur);
    bool wrap = sec_pos >= sec_len;
    if (wrap) sec_pos = sec_pos % sec_len;
    for (uint8_t p = 0; p < SEQ_MAX_PARTS; p++) {
        if (wrap || was->pattern[p] != song->sections[cur].pattern[p]) ev_idx[p] = 0u;
    }
}

static void take_request(void)
{
    uint32_t seq = req_section_seq;
    if (seq == req_section_seen) return;
    req_section_seen = seq;
    uint8_t t = req_section_val;
    if (song == NULL) return;
    if (t == REQ_CANCEL) {
        if (in_fill) fill_target = fill_from;
        pending = SEQ_NONE;
        return;
    }
    if (t == REQ_FILL) {
        if (!in_fill && song->sections[cur].fill != SEQ_NONE) pending = cur;
        return;
    }
    if (t >= song->section_count) return;
    if (in_fill) {
        fill_target = t;                    /* FR-018: last request wins, fill keeps playing */
    } else {
        pending = t;
    }
}

static void section_boundary(void)
{
    if (in_fill || pending == SEQ_NONE) return;
    bool at = (switch_mode == SEQ_SWITCH_END) ? (sec_pos == 0u) : (sec_pos % bar_len == 0u);
    if (at) {
        uint8_t t = pending;
        pending = SEQ_NONE;
        switch_to(t);
    }
}

static void emit(const seq_part_t *part, uint8_t p, const seq_event_t *e)
{
    uint8_t hi = e->status & 0xF0u;
    if (hi < 0x80u || hi == 0xF0u) {
        return;                             /* system messages: later (SysEx needs a data pointer) */
    }
    uint8_t ch = part->channel;
    if (hi == 0x90u && e->d2 != 0u) {
        int note = e->d1 + part->transpose;
        if (!mute[p] && note >= 0 && note <= 127) play_note(p, part->port, ch, (uint8_t)note, e->d2, e->gate);
    } else if (hi == 0xC0u || hi == 0xD0u) {
        uint8_t m[2] = { (uint8_t)(hi | ch), e->d1 };
        midi_out_put(part->port, m, 2u);
    } else if (hi != 0x80u && hi != 0x90u) {
        midi_out_put3(part->port, (uint8_t)(hi | ch), e->d1, e->d2);
    }
    /* explicit note-offs in clips are ignored: the engine owns note lengths */
}

static void play_section(void)
{
    const seq_section_t *sec = &song->sections[cur];
    for (uint8_t p = 0; p < song->part_count; p++) {
        const seq_clip_t *c = sec->pattern[p];
        if (c == NULL || c->count == 0u) continue;
        uint32_t ppos = sec_pos % c->length;           /* FR-016: loop inside the section */
        if (ppos == 0u) ev_idx[p] = 0u;
        uint16_t i = ev_idx[p];
        while (i < c->count && c->events[i].tick < ppos) i++;
        while (i < c->count && c->events[i].tick == ppos) {
            emit(&song->parts[p], p, &c->events[i]);
            i++;
        }
        ev_idx[p] = i;
    }
}

/* ---- metronome --------------------------------------------------------------- */

static void play_click(void)
{
    if (click_seq != click_seen) {           /* settings changed from the main loop */
        click_seen = click_seq;
        click = click_new;
    }
    if (!click.enabled || click.outputs == 0u) return;
    uint32_t beat_len = (4u * SEQ_PPQN) / song->meter_den;
    /* Sections are whole bars and switch on bar lines, so bars line up
     * with the position since start. */
    if (pos % beat_len != 0u) return;
    bool accent = (pos % bar_len) == 0u;
    if ((click.outputs & SEQ_CLICK_OUT_AUDIO) != 0u) {
        seq_port_click(accent, click.audio_level > 127u ? 127u : click.audio_level);
    }
    if ((click.outputs & SEQ_CLICK_OUT_MIDI) != 0u && click.port < SEQ_MIDI_PORTS) {
        play_note(SEQ_NONE, click.port, (uint8_t)(click.channel & 0x0Fu),
                  accent ? click.note_accent : click.note_beat,
                  accent ? click.vel_accent : click.vel_beat, beat_len / 4u);
    }
}

/* ---- public ------------------------------------------------------------------ */

static void broadcast_realtime(uint8_t b)
{
    for (uint8_t p = 0; p < SEQ_MIDI_PORTS; p++) {
        if (clock_out[p]) midi_out_put1(p, b);
    }
}

void seq_engine_init(void)
{
    song = NULL;
    running = req_start = req_stop = req_panic = false;
    cc_head = cc_tail = 0u;
    pos = 0u;
    frac_q24 = 0u;
    switch_mode = SEQ_SWITCH_BAR;
    req_section_seen = req_section_seq;
    new_ready = false;
    new_taken = new_seq;
    pending = SEQ_NONE;
    in_fill = false;
    cur = start_section = 0u;
    for (uint16_t i = 0; i < SEQ_MAX_PENDING_OFFS; i++) offs[i].active = false;
    for (uint8_t p = 0; p < SEQ_MIDI_PORTS; p++) clock_out[p] = true;
    seq_engine_click_defaults(&click);
    click_new = click;
    click_seen = click_seq;
    recompute_period();
}

bool seq_engine_set_song(const seq_song_t *s)
{
    if (running || s == NULL || seq_song_validate(s, NULL) != SEQ_OK) {
        return false;
    }
    new_ready = false;
    new_taken = new_seq;
    song = s;
    bar_len = seq_song_bar_ticks(s);
    for (uint8_t p = 0; p < SEQ_MAX_PARTS; p++) {
        mute[p] = (p < s->part_count) ? s->parts[p].mute : false;
    }
    start_section = cur = 0u;
    sec_len = seq_section_ticks(s, 0u);
    sec_pos = 0u;
    pending = SEQ_NONE;
    in_fill = false;
    return true;
}

void seq_engine_change_song(const seq_song_t *s, const uint8_t *map, const uint8_t *parts)
{
    if (song == NULL) return;
    new_ready = false;
    while ((state_seq & 1u) != 0u) { }          /* only on a PC, where the tick is a thread */
    bool waiting = new_taken != new_seq;        /* the last one was not taken yet: add this change to it */
    for (uint8_t i = 0; i < SEQ_MAX_SECTIONS; i++) {
        uint8_t k = waiting ? new_map[i] : i;
        new_map[i] = k < SEQ_MAX_SECTIONS ? map[k] : SEQ_NONE;
    }
    for (uint8_t i = 0; i < SEQ_MAX_PARTS; i++) {
        uint8_t k = waiting ? new_parts[i] : i;
        new_parts[i] = parts != NULL && k < SEQ_MAX_PARTS ? parts[k] : k;
    }
    if (req_section_seq != req_section_seen && req_section_val < SEQ_MAX_SECTIONS) {
        req_section_val = map[req_section_val]; /* a request made before the change */
    }
    new_song = s;
    new_seq = new_seq + 1u;
    new_ready = true;
}

static bool send_later(uint8_t port, uint8_t status, uint8_t d1, uint8_t d2)
{
    uint16_t next = (uint16_t)((cc_head + 1u) % CC_QUEUE);
    if (next == cc_tail || port >= SEQ_MIDI_PORTS) return false;
    cc_queue[cc_head].port = port;
    cc_queue[cc_head].status = status;
    cc_queue[cc_head].d1 = d1 & 0x7Fu;
    cc_queue[cc_head].d2 = d2 & 0x7Fu;
    cc_head = next;
    return true;
}

bool seq_engine_send_cc(uint8_t port, uint8_t channel, uint8_t cc, uint8_t value)
{
    return send_later(port, (uint8_t)(0xB0u | (channel & 0x0Fu)), cc, value);
}

bool seq_engine_send_program(uint8_t port, uint8_t channel, uint8_t program)
{
    return send_later(port, (uint8_t)(0xC0u | (channel & 0x0Fu)), program, 0u);
}

static void send_waiting_cc(void)
{
    uint16_t i = cc_tail;
    if (i == cc_head || midi_out_pending(cc_queue[i].port) != 0u) return;
    uint8_t m[3] = { cc_queue[i].status, cc_queue[i].d1, cc_queue[i].d2 };
    midi_out_put(cc_queue[i].port, m, (m[0] & 0xF0u) == 0xC0u ? 2u : 3u);
    cc_tail = (uint16_t)((i + 1u) % CC_QUEUE);
}

void seq_engine_request_start(void) { if (song) req_start = true; }
void seq_engine_request_stop(void)  { req_stop = true; }

void seq_engine_set_tempo(uint16_t bpm_x100)
{
    if (bpm_x100 < SEQ_TEMPO_MIN_X100) bpm_x100 = SEQ_TEMPO_MIN_X100;
    if (bpm_x100 > SEQ_TEMPO_MAX_X100) bpm_x100 = SEQ_TEMPO_MAX_X100;
    tempo_x100 = bpm_x100;
}

void seq_engine_set_clock_out(uint8_t port, bool enable)
{
    if (port < SEQ_MIDI_PORTS) clock_out[port] = enable;
}

void seq_engine_request_section(uint8_t s)
{
    if (song == NULL || s >= song->section_count) return;
    if (!running) {
        start_section = s;
        cur = s;
        sec_len = seq_section_ticks(song, s);
        sec_pos = 0u;
        return;
    }
    req_section_val = s;
    req_section_seq = req_section_seq + 1u;
}

void seq_engine_cancel_request(void)
{
    if (!running) return;
    req_section_val = REQ_CANCEL;
    req_section_seq = req_section_seq + 1u;
}

void seq_engine_request_fill(void)
{
    if (!running) return;
    req_section_val = REQ_FILL;
    req_section_seq = req_section_seq + 1u;
}

void seq_engine_request_panic(void) { req_panic = true; }

void seq_engine_set_switch_mode(seq_switch_t m) { switch_mode = m; }
seq_switch_t seq_engine_switch_mode(void)        { return switch_mode; }

void seq_engine_click_defaults(seq_click_t *c)
{
    c->enabled = false;
    c->outputs = SEQ_CLICK_OUT_MIDI | SEQ_CLICK_OUT_AUDIO;
    c->audio_level = 100u;
    c->port = SEQ_PORT_OUT_A;
    c->channel = 9u;
    c->note_accent = 76u;
    c->note_beat = 77u;
    c->vel_accent = 127u;
    c->vel_beat = 90u;
}

void seq_engine_set_click(const seq_click_t *c)
{
    click_new = *c;
    click_seq = click_seq + 1u;
    if (!running) {                          /* apply at once while stopped */
        click = *c;
        click_seen = click_seq;
    }
}

void seq_engine_get_click(seq_click_t *c)
{
    *c = (click_seq != click_seen) ? click_new : click;
}

void seq_engine_set_mute(uint8_t p, bool m) { if (p < SEQ_MAX_PARTS) mute[p] = m; }
bool seq_engine_muted(uint8_t p)            { return p < SEQ_MAX_PARTS && mute[p]; }

static void panic(void)
{
    flush_note_offs();
    for (uint8_t p = 0; p < SEQ_MIDI_PORTS; p++) {
        for (uint8_t ch = 0; ch < 16u; ch++) midi_out_put3(p, (uint8_t)(0xB0u | ch), 123u, 0u);
    }
}

uint32_t seq_engine_tick(void)
{
    state_seq = state_seq + 1u;
    take_song();
    if (req_panic) {
        req_panic = false;
        panic();
    }
    if (req_stop) {
        req_stop = false;
        if (running) {
            running = false;
            flush_note_offs();
            broadcast_realtime(0xFCu);
            start_section = in_fill ? fill_target : cur;
            if (pending != SEQ_NONE) start_section = pending;
            pending = SEQ_NONE;
            in_fill = false;
            enter_section(start_section);
        }
    }
    if (req_start) {
        req_start = false;
        if (!running && song) {
            pos = 0u;
            req_section_seen = req_section_seq;   /* drop stale requests */
            pending = SEQ_NONE;
            in_fill = false;
            enter_section(start_section);
            broadcast_realtime(0xFAu);
            running = true;
        }
    }

    if (running) {
        process_note_offs();                 /* offs first: legato-safe */
        if ((pos % CLOCK_DIV) == 0u) {
            broadcast_realtime(0xF8u);
        }
        take_request();
        section_boundary();
        play_click();
        play_section();
        pos++;
        sec_pos = sec_pos + 1u;
        if (sec_pos >= sec_len) {
            if (in_fill) {                   /* fill played once: go to its target */
                in_fill = false;
                enter_section(fill_target);
            } else {
                sec_pos = 0u;
            }
        }
    }
    send_waiting_cc();                       /* after the notes of this tick */
    state_seq = state_seq + 1u;
    return next_period_us();
}

uint32_t seq_engine_period_us(void)
{
    return next_period_us();
}

bool     seq_engine_running(void)  { return running; }
uint32_t seq_engine_position(void) { return pos; }

void seq_engine_status(seq_status_t *st)
{
    uint32_t s;
    do {                                     /* retry when a tick came in between */
        s = state_seq;
        st->song        = song;
        st->running     = running;
        st->section     = cur;
        st->pending     = pending;
        st->in_fill     = in_fill;
        st->fill_target = fill_target;
        st->section_pos = sec_pos;
        st->section_len = sec_len;
        st->fill_from   = fill_from;
        st->position    = pos;
    } while ((s & 1u) != 0u || s != state_seq);
    st->bar_len     = bar_len;
    st->beat_len    = song ? (4u * SEQ_PPQN) / song->meter_den : SEQ_PPQN;
}

static bool change_info(const seq_status_t *st, uint8_t target, seq_change_t *c)
{
    if (!st->running || song == NULL || target >= song->section_count) return false;
    uint32_t wait;                           /* from the next tick (st->position) */
    c->target = target;
    c->fill = SEQ_NONE;
    if (st->in_fill) {
        wait = st->section_len - st->section_pos;
        c->target_pos = st->position + wait;
    } else {
        uint32_t grid = switch_mode == SEQ_SWITCH_END ? st->section_len : st->bar_len;
        wait = (grid - st->section_pos % grid) % grid;
        c->target_pos = st->position + wait;
        c->fill = song->sections[target].fill;
        if (c->fill != SEQ_NONE) c->target_pos += seq_section_ticks(song, c->fill);
    }
    c->change_pos = st->position + wait;
    c->ticks_left = wait + 1u;
    c->beats_left = (c->ticks_left + st->beat_len - 1u) / st->beat_len;
    return true;
}

bool seq_engine_change(seq_change_t *c)
{
    seq_status_t st;
    seq_engine_status(&st);
    if (st.in_fill) return change_info(&st, st.fill_target, c);
    return st.pending != SEQ_NONE && change_info(&st, st.pending, c);
}

bool seq_engine_preview(uint8_t section, seq_change_t *c)
{
    seq_status_t st;
    seq_engine_status(&st);
    return change_info(&st, section, c);
}
