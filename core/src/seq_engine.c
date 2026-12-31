/*
 * seq_engine.c - playback engine.
 */
#include "seq_engine.h"
#include <string.h>
#include "seq_config.h"
#include "midi_out.h"
#include "midi_route.h"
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
    bool     follows;   /* the chord: it was `src` over `from` */
    uint8_t  src, vel;
    seq_rule_t  rule;
    seq_chord_t from;
    uint32_t born;
} pending_off_t;

static const seq_song_t *song;
static pending_off_t  offs[SEQ_MAX_PENDING_OFFS];
static bool           mute[SEQ_MAX_PARTS], solo[SEQ_MAX_PARTS];
static uint16_t       ev_idx[SEQ_MAX_PARTS];   /* next event per part in its pattern */
static uint16_t       note_idx[SEQ_MAX_PARTS]; /* with PLAY FX: the next note, ev_idx the next of the rest */

/* requests from the main loop */
static volatile bool     req_start, req_stop, req_panic;
static volatile uint16_t tempo_x100 = 12000u;
/* req_section_val: a section index or one of these */
#define REQ_CANCEL 0xFEu
#define REQ_FILL   0xFDu
#define REQ_CHAIN  0xFCu
static volatile uint16_t req_chain_id;         /* the step may move before the tick takes the request */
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

/* live input: one writer per queue, read by the tick */
#define IN_QUEUE 128u
static volatile struct { uint8_t device, status, d1, d2; } in_queue[SEQ_INPUTS][IN_QUEUE];
static volatile uint8_t  in_head[SEQ_INPUTS], in_tail[SEQ_INPUTS];
static volatile uint32_t in_count[SEQ_INPUTS];
static seq_hand_t        hands[SEQ_HANDS], hands_new[SEQ_HANDS];
static volatile bool     hands_ready;
static volatile bool     picking;                   /* the next key is an answer */
static volatile int16_t  picked = -1;
static volatile bool     req_release;

/* the chord: bit 24 = there is one, then root, type, bass */
static volatile uint32_t req_chord;
static uint32_t          chord_now;
static seq_chord_t       chord;
static uint32_t          chord_ruling;              /* that of the chain, 0 = none yet */
static bool              chord_fresh;               /* it has just started: the chord of the chain comes also when it is an old one */
static volatile bool     chord_rec;
static bool              chord_mine;                /* one was played since the start: the chain leaves its own out */
#define CHORD_QUEUE 8u
static volatile seq_chord_played_t chord_queue[CHORD_QUEUE];
static volatile uint8_t  chord_head, chord_tail;
#define CHORD_WORD(r, t, b) (1ul << 24 | (uint32_t)(r) << 16 | (uint32_t)(t) << 8 | ((b) < 12u ? (b) : CHORD_NO_BASS))

/* the keys that give it */
#define CHORD_ON_US   8000u             /* no key has moved for so long */
#define CHORD_OFF_US  40000u
#define CHORD_OPEN_US 32000u            /* two keys that make a fifth or an octave: so much longer, the third may come late */
#define CHORD_GROUP_US 100000u          /* keys pressed no further apart are one chord */
#define CHORD_BIND_US 300000u           /* so long after a key pressed those let go count */
#define CHORD_LATE_US (100000u + CHORD_ON_US)   /* found so long after a beat it still belongs to it */
static volatile uint32_t finger_set[SEQ_DEVICES];       /* bit 0 chords, 1 plays, then method, low, high; a byte each */
typedef struct {
    uint32_t     set;                   /* as it is used now */
    chord_keys_t keys, silent;          /* held in the range; those that were not played */
    chord_keys_t look, fresh;           /* the chord is looked for among these; those of the last one pressed */
    bool         found, open;           /* they made a chord; a fifth has waited for its third */
    uint32_t     wait, age;             /* us until the chord is looked for, 0 = not; since the last key pressed */
} fingers_t;
static fingers_t         fingers[SEQ_DEVICES];
static uint32_t          tick_us;       /* how long the last tick was */
typedef struct { volatile bool active; uint8_t port, status, note; } voice_t;
static voice_t           live[128][SEQ_HANDS];  /* what each key held plays */
static uint16_t          live_held;           /* how many */
enum { BEND = 0, WHEEL, PEDAL, PRESSURE, CONTROLS };
static uint32_t          moved_on[CONTROLS];  /* bit per part: it has got one that is not at rest */

/* recording */
#define PASS_STEP 30u                         /* ticks per bit */
#define PASS_BITS 32768u
static struct { uint8_t section, part; uint32_t length, from, to; bool on, replace, step; } rec, rec_new;
static volatile bool     rec_ready;           /* rec_new waits for the tick */
static volatile bool     rec_click;
static volatile uint8_t  req_test;            /* a click to try: 1 beat, 2 accent */
static uint32_t          test_left;           /* ticks until it ends */
static volatile uint32_t rec_passed[PASS_BITS / 32u];
static uint32_t          rec_cell;            /* the bit of the last tick */
static bool              rec_first, rec_silent;     /* the first pass over it; and it plays now */
#define CAP_QUEUE 256u
static volatile seq_captured_t cap_queue[CAP_QUEUE];
static volatile uint16_t cap_head, cap_tail;

/* playback state (owned by the tick interrupt) */
static volatile bool     running;
static uint32_t          pos;                 /* ticks since start; in a count-in it goes up to 0 */
static volatile uint8_t  start_bars;          /* count-in of the next start */
static volatile bool     counting;
static volatile uint8_t  cur;                 /* section playing */
static volatile uint8_t  start_section;       /* used by the next start */
static volatile uint8_t  pending = SEQ_NONE;
static volatile bool     in_fill;
static volatile uint8_t  fill_target;
static uint8_t           came_from = SEQ_NONE;      /* the section before an ending: it is the one to start with after it */
static volatile bool     chain_on, chain_started;    /* started: the section of chain_step plays */
static volatile uint8_t  chain_step, chain_pass;     /* pass: 1.. repeats of the step */
static volatile bool     chain_gone;          /* the playing step was deleted, chain_step comes next (may be the count) */
static uint16_t          chain_id;            /* of the playing step, also of a deleted one: undo brings it back */
static volatile uint8_t  fill_from;           /* section before the fill */
static volatile uint32_t state_seq;           /* odd while a tick changes the state */
static volatile uint32_t sec_pos;
static uint32_t          sec_len, bar_len;

static uint64_t       period_q24;             /* tick length in us, 40.24 fixed point */
static uint64_t       frac_q24;               /* carried fraction (< 1 us) */
static uint16_t       period_tempo;
static volatile uint16_t own_tempo;           /* in place of tempo_x100, 0 = none */
static volatile uint16_t req_bend;
static uint16_t       ruling;                 /* the value of the change that rules, 0 = none */
/* what the INIT changes of the chain set now, per part; 0 = nothing, the part's own value */
typedef struct { uint8_t volume, pan, reverb, chorus, sound, msb, lsb, program; } setup_t;
static setup_t        setup[SEQ_MAX_PARTS];
#define SETUP_VOLUME 1u
#define SETUP_PAN    2u
#define SETUP_REVERB 4u
#define SETUP_CHORUS 8u
#define SETUP_SOUND  16u
static uint8_t        setup_send[SEQ_MAX_PARTS];            /* still to be sent */
static volatile uint8_t mix[SEQ_MAX_PARTS][SEQ_MIX_COUNT];  /* see seq_engine_mix() */
static volatile uint8_t tempo_check;          /* look for the changes again: 1 the song changed, 2 another place */
static volatile bool  clock_out[SEQ_MIDI_PORTS];
static bool           clock_runs[SEQ_MIDI_PORTS];     /* it has got Start and no Stop yet */

/* ---- timing ------------------------------------------------------------- */

static uint16_t tempo_now(void)
{
    uint16_t own = own_tempo;
    return own != 0u ? own : tempo_x100;
}

static void recompute_period(void)
{
    uint16_t t = tempo_now();
    /* us per tick = 60e6 / (bpm * PPQN) = 6e9 / (bpm_x100 * PPQN).
     * 24 fractional bits: < 0.02 us drift per 10 minutes at 480 PPQN. */
    uint64_t num = (uint64_t)6000000000ull << 24;
    uint64_t den = (uint64_t)t * SEQ_PPQN;
    period_q24 = (num + den / 2u) / den;
    period_tempo = t;
}

static uint32_t next_period_us(void)
{
    if (period_tempo != tempo_now()) {
        recompute_period();
    }
    uint64_t acc = frac_q24 + period_q24;
    frac_q24 = acc & 0xFFFFFFu;
    return (uint32_t)(acc >> 24);
}

static uint8_t setup_changed(const setup_t *a, const setup_t *b)
{
    return (uint8_t)((a->volume != b->volume ? SETUP_VOLUME : 0u) | (a->pan != b->pan ? SETUP_PAN : 0u) |
                     (a->reverb != b->reverb ? SETUP_REVERB : 0u) | (a->chorus != b->chorus ? SETUP_CHORUS : 0u) |
                     (a->sound != b->sound || a->msb != b->msb || a->lsb != b->lsb || a->program != b->program ? SETUP_SOUND : 0u));
}

/* The INIT changes that rule at a place, all parts (NULL: outside the chain, none). What is
 * another than before is sent, and on_beat everything that the changes right there set. */
static void take_setup(const seq_tempo_t *at, bool on_beat)
{
    static const setup_t none = { 0u };
    static setup_t now[SEQ_MAX_PARTS];
    static bool any;                                        /* setup[] has something in it */
    uint8_t n = at != NULL ? song->init_count : 0u;
    if (n == 0u && !any) return;
    for (uint8_t p = 0; p < SEQ_MAX_PARTS; p++) now[p] = none;
    any = false;
    for (uint8_t i = 0; i < n; i++) {
        const seq_init_t *c = &song->inits[i];
        seq_tempo_t t = seq_init_place(c);
        int order = seq_tempo_order(&t, at);
        if (order > 0) break;
        if (!seq_tempo_reached(song, &t)) continue;
        setup_t *s = &now[c->part];
        any = true;
        if (c->volume) s->volume = c->volume;
        if (c->pan)    s->pan = c->pan;
        if (c->reverb) s->reverb = c->reverb;
        if (c->chorus) s->chorus = c->chorus;
        if (c->sound) { s->sound = c->sound; s->msb = c->msb; s->lsb = c->lsb; s->program = c->program; }
        if (order == 0 && on_beat) {
            const setup_t here = { c->volume, c->pan, c->reverb, c->chorus, c->sound, 0u, 0u, 0u };
            setup_send[c->part] |= setup_changed(&here, &none);
        }
    }
    for (uint8_t p = 0; p < SEQ_MAX_PARTS; p++) {
        setup_send[p] |= setup_changed(&now[p], &setup[p]);
        setup[p] = now[p];
    }
}

/* This went out to a channel: what do its parts have now? */
static void note_mix(uint8_t port, uint8_t channel, uint8_t cc, uint8_t value)
{
    int k = cc == 7u ? SEQ_MIX_VOLUME : cc == 10u ? SEQ_MIX_PAN : cc == 91u ? SEQ_MIX_REVERB : cc == 93u ? SEQ_MIX_CHORUS : -1;
    if (k < 0 || song == NULL) return;
    for (uint8_t p = 0; p < song->part_count; p++) {
        const seq_part_t *t = &song->parts[p];
        if (t->port != port || t->channel != channel) continue;
        uint8_t own = k == SEQ_MIX_VOLUME ? t->volume : k == SEQ_MIX_PAN ? t->pan : k == SEQ_MIX_REVERB ? t->reverb : t->chorus;
        mix[p][k] = own == value + 1u ? 0u : (uint8_t)(value + 1u);
    }
}

/* CC 7 of this channel is left out: a part there is locked. */
static bool locked(uint8_t port, uint8_t channel, uint8_t cc)
{
    if (cc != 7u || song == NULL) return false;
    for (uint8_t p = 0; p < song->part_count; p++) if (song->parts[p].lock && song->parts[p].port == port && song->parts[p].channel == channel) return true;
    return false;
}

static bool song_cc(const seq_part_t *part, uint8_t cc, uint8_t value)
{
    if (locked(part->port, part->channel, cc)) return true;
    if (!route_put3(part->port, (uint8_t)(0xB0u | part->channel), cc, value)) return false;
    note_mix(part->port, part->channel, cc, value);
    return true;
}

static bool setup_cc(const seq_part_t *part, uint8_t cc, uint8_t value, uint8_t own)
{
    if (value == 0u) value = own;
    return value == 0u || song_cc(part, cc, (uint8_t)(value - 1u));
}

/* Before the notes of the tick; what finds no room in the output waits for the next one. */
static void send_setup(void)
{
    for (uint8_t p = 0; p < SEQ_MAX_PARTS; p++) {
        unsigned f = setup_send[p];
        if (f == 0u) continue;
        if (song == NULL || p >= song->part_count) { setup_send[p] = 0u; continue; }
        const seq_part_t *part = &song->parts[p];
        const setup_t *s = &setup[p];
        if (route_pending(part->port) > SEQ_MIDI_TXBUF / 2u) continue;      /* room for the notes */
        if ((f & SETUP_SOUND) != 0u) {
            setup_t v = *s;
            if (v.sound == 0u) { v.sound = part->sound; v.msb = part->msb; v.lsb = part->lsb; v.program = part->program; }
            uint8_t cc = (uint8_t)(0xB0u | part->channel), m[8], n = 0u;
            if ((v.sound & SEQ_SOUND_MSB) != 0u) { m[n++] = cc; m[n++] = 0u;  m[n++] = v.msb; }
            if ((v.sound & SEQ_SOUND_LSB) != 0u) { m[n++] = cc; m[n++] = 32u; m[n++] = v.lsb; }
            m[n++] = (uint8_t)(0xC0u | part->channel);
            m[n++] = v.program;
            if (v.sound == 0u || route_put(part->port, m, n)) f &= ~SETUP_SOUND;
        }
        if ((f & SETUP_VOLUME) != 0u && setup_cc(part, 7u, s->volume, part->volume))  f &= ~SETUP_VOLUME;
        if ((f & SETUP_PAN) != 0u && setup_cc(part, 10u, s->pan, part->pan))          f &= ~SETUP_PAN;
        if ((f & SETUP_REVERB) != 0u && setup_cc(part, 91u, s->reverb, part->reverb)) f &= ~SETUP_REVERB;
        if ((f & SETUP_CHORUS) != 0u && setup_cc(part, 93u, s->chorus, part->chorus)) f &= ~SETUP_CHORUS;
        setup_send[p] = (uint8_t)f;
    }
}

static void forget_setup(void)
{
    static const setup_t none = { 0u };
    for (uint8_t p = 0; p < SEQ_MAX_PARTS; p++) {
        setup[p] = none;
        setup_send[p] = 0u;
        for (int k = 0; k < SEQ_MIX_COUNT; k++) mix[p][k] = 0u;
    }
}

/* the chord of the chain at a place; one that is played stays until the next change */
static void take_track_chord(const seq_tempo_t *at, bool again, bool on_beat)
{
    const seq_chord_change_t *c = song->chord_count != 0u ? seq_chord_at(song, at) : NULL;
    if (c == NULL) { chord_ruling = 0u; return; }
    uint32_t v = c->type == 0u ? 1u : CHORD_WORD(c->root, c->type - 1u, c->bass);
    seq_tempo_t t = seq_chord_place(c);
    bool here = on_beat && seq_tempo_order(&t, at) == 0;
    if ((again || here || v != chord_ruling) && !(chord_rec && chord_mine)) req_chord = v == 1u ? 0u : v;
    chord_ruling = v;
}

/* The tempo and the INIT changes at the place that plays next. A tempo set by hand stays until the chain gets to
 * a change or another one rules. */
static void take_changes(void)
{
    uint8_t check = tempo_check;
    tempo_check = 0u;
    if (chain_on && (chain_started || !running)) {
        uint32_t beat_len = (4u * SEQ_PPQN) / song->meter_den;
        if (in_fill || chain_gone) {                        /* goes on; after it look again */
            tempo_check = check;
        } else if (check != 0u || (running && sec_pos % beat_len == 0u)) {
            seq_tempo_t at = { chain_step, chain_pass, (uint8_t)(sec_pos / bar_len), (uint8_t)(sec_pos % bar_len / beat_len), 0u };
            const seq_tempo_t *t = seq_tempo_at(song, &at);
            uint16_t value = t != NULL ? t->tempo_x100 : 0u;
            bool here = t != NULL && sec_pos % beat_len == 0u && seq_tempo_order(t, &at) == 0 && running;
            if (check == 2u || here || value != ruling) own_tempo = value;
            ruling = value;
            take_setup(&at, running && sec_pos % beat_len == 0u);
            take_track_chord(&at, check == 2u || (running && chord_fresh), running && sec_pos % beat_len == 0u);
            if (running) chord_fresh = false;
        }
    } else if (!running && check == 2u) {
        own_tempo = ruling = 0u;
        chord_ruling = 0u;
        take_setup(NULL, false);
    }
    if (req_bend != 0u) {
        own_tempo = req_bend;
        req_bend = 0u;
    }
}

/* ---- note-offs ------------------------------------------------------------ */

static void send_note_off(pending_off_t *o)
{
    route_put3(o->port, o->status, o->note, 0u);
    o->active = false;
}

static void flush_note_offs(void)
{
    for (uint16_t i = 0; i < SEQ_MAX_PENDING_OFFS; i++) {
        if (offs[i].active) send_note_off(&offs[i]);
    }
}

bool seq_engine_any_solo(void)
{
    for (uint8_t p = 0; p < SEQ_MAX_PARTS; p++) if (solo[p]) return true;
    return false;
}

bool seq_engine_silent(uint8_t p) { return p < SEQ_MAX_PARTS && (seq_engine_any_solo() ? !solo[p] : mute[p]); }

static void process_note_offs(void)
{
    const bool *plays = seq_engine_any_solo() ? solo : NULL;
    for (uint16_t i = 0; i < SEQ_MAX_PENDING_OFFS; i++) {
        pending_off_t *o = &offs[i];
        if (o->active && ((int32_t)(pos - o->due) >= 0 || (o->part < SEQ_MAX_PARTS && (plays ? !plays[o->part] : mute[o->part])))) send_note_off(o);
    }
}

static void end_note(uint8_t port, uint8_t off_status, uint8_t note)
{
    for (uint16_t i = 0; i < SEQ_MAX_PENDING_OFFS; i++) {
        pending_off_t *o = &offs[i];
        if (o->active && o->port == port && o->status == off_status && o->note == note) send_note_off(o);
    }
}

static void release_voice(voice_t *v)
{
    if (!v->active) return;
    v->active = false;
    live_held--;
    route_put3(v->port, v->status, v->note, 0u);
}

static void release_key(uint8_t key)
{
    for (uint8_t i = 0; i < SEQ_HANDS; i++) release_voice(&live[key][i]);
}

static bool key_sounds(uint8_t key)
{
    for (uint8_t i = 0; i < SEQ_HANDS; i++) if (live[key][i].active) return true;
    return false;
}

/* NULL: it is not played */
static pending_off_t *play_note(uint8_t part, uint8_t port, uint8_t ch, uint8_t note, uint8_t vel, uint32_t gate)
{
    uint8_t off_status = (uint8_t)(0x80u | ch);
    pending_off_t *slot = NULL;
    for (uint16_t k = 0; live_held != 0u && k < 128u * SEQ_HANDS; k++) {     /* a key held plays this note: now it is the pattern's */
        voice_t *v = &live[k / SEQ_HANDS][k % SEQ_HANDS];
        if (v->active && v->port == port && v->status == off_status && v->note == note) release_voice(v);
    }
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
        return NULL;                        /* table full: skip, never leave a hanging note */
    }
    if (!route_put3(port, (uint8_t)(0x90u | ch), note, vel)) {
        return NULL;
    }
    slot->due = pos + (gate ? gate : 1u);
    slot->port = port;
    slot->part = part;
    slot->status = off_status;
    slot->note = note;
    slot->active = true;
    slot->follows = false;
    slot->born = pos;
    return slot;
}

/* ---- harmony ---------------------------------------------------------------- */

static bool in_harmony(void)
{
    return song->sections[cur].harmony != SEQ_HARMONY_OFF && !(rec.on && cur == rec.section);
}

/* A note that follows the chord. Two that became the same one are one. */
static void play_chord_note(uint8_t p, const seq_rule_t *rule, const seq_chord_t *from, const seq_chord_t *to, uint8_t src, uint8_t vel, uint32_t gate)
{
    const seq_part_t *part = &song->parts[p];
    int note = harm_note(rule, from, to, src) + part->transpose;
    uint8_t off_status = (uint8_t)(0x80u | part->channel);
    if (note < 0 || note > 127) return;
    for (uint16_t i = 0; i < SEQ_MAX_PENDING_OFFS; i++) {
        pending_off_t *o = &offs[i];
        if (!o->active || !o->follows || o->born != pos || o->port != part->port || o->status != off_status || o->note != note) continue;
        if ((int32_t)(pos + gate - o->due) > 0) o->due = pos + gate;
        return;
    }
    pending_off_t *o = play_note(p, part->port, part->channel, (uint8_t)note, vel, gate);
    if (o == NULL) return;
    o->follows = true;
    o->src = src;
    o->vel = vel;
    o->rule = *rule;
    o->from = *from;
}

/* Nobody plays exactly on the beat: ticks from the beat that a chord found now belongs to, 0 = on it; -1 = too
 * late, it waits for the next one. */
static int32_t chord_late(void)
{
    uint32_t beat_len = (4u * SEQ_PPQN) / song->meter_den, late = sec_pos % beat_len;
    return late <= beat_len / 4u && late * tick_us <= CHORD_LATE_US ? (int32_t)late : -1;
}

/* Another chord: what sounds goes with it. While it plays the change waits for a beat: it comes after the
 * note-offs of that tick and before its new notes. When it is a little late the notes of this beat start again. */
static void take_chord(void)
{
    static pending_off_t again[SEQ_MAX_PENDING_OFFS];
    uint32_t c = req_chord;
    uint16_t n = 0u;
    if (c == chord_now) return;
    int32_t late = running ? chord_late() : 0;
    if (late < 0) return;
    chord_now = c;
    if (c == 0u) return;                                        /* what sounds ends as it is */
    chord = (seq_chord_t){ (uint8_t)(c >> 16 & 0xFFu), (uint8_t)(c >> 8), (uint8_t)c };
    for (uint16_t i = 0; running && i < SEQ_MAX_PENDING_OFFS; i++) {
        pending_off_t *o = &offs[i];
        if (!o->active || !o->follows || o->part >= song->part_count) continue;
        if (!harm_plays(&o->rule, &chord)) { send_note_off(o); continue; }
        if (o->rule.rule == HARM_OFF) continue;
        if (late == 0 || pos - o->born > (uint32_t)late) {      /* held from before the beat */
            if (o->rule.held == HARM_HELD_STAYS) continue;
            if (o->rule.held == HARM_HELD_STOP) { send_note_off(o); continue; }
        }
        if (harm_note(&o->rule, &o->from, &chord, o->src) + song->parts[o->part].transpose == o->note) continue;
        if (o->due - pos < SEQ_PPQN / 16u) { send_note_off(o); continue; }      /* it is over anyway */
        again[n++] = *o;
        send_note_off(o);                                       /* all of them before the first new one */
    }
    for (uint16_t i = 0; i < n; i++) play_chord_note(again[i].part, &again[i].rule, &again[i].from, &chord, again[i].src, again[i].vel, again[i].due - pos);
}

/* ---- sections --------------------------------------------------------------- */

static void enter_section(uint8_t s)
{
    cur = s;
    sec_pos = 0u;
    sec_len = seq_section_ticks(song, s);
    for (uint8_t p = 0; p < SEQ_MAX_PARTS; p++) ev_idx[p] = note_idx[p] = 0u;
}

/* The section plays once and does not repeat: intro and ending. While it is recorded it repeats, and the
 * chain counts its own repeats. */
static bool plays_once(uint8_t kind)
{
    return !in_fill && song->sections[cur].kind == kind && !(rec.on && cur == rec.section);
}

/* Called when the requested section `t` becomes current. */
static void switch_to(uint8_t t)
{
    uint8_t f = song->sections[t].fill;
    if (song->sections[cur].kind == SEQ_TYPE_INTRO) f = SEQ_NONE;       /* an intro leads into it without a fill */
    if (song->sections[cur].kind != SEQ_TYPE_ENDING && !in_fill) came_from = cur;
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

static uint8_t find_step(const seq_song_t *s, uint16_t id)
{
    for (uint8_t i = 0; i < s->chain_count; i++) if (s->chain[i].id == id) return i;
    return SEQ_NONE;
}

static void chain_at(const seq_song_t *s, uint8_t step)
{
    chain_step = step;
    chain_id = s->chain[step].id;
    chain_pass = 1u;
    chain_gone = false;
}

/* `song` is the changed one: the chain stays with its step. `cur`, `pending` and the
 * others are already sections of the new song. */
static void follow_chain(const seq_song_t *old)
{
    if (!chain_on) return;
    bool waits = !running || !chain_started;                    /* the section of the step is still to come */
    uint8_t before = !chain_gone && chain_step < old->chain_count ? moved(old->chain[chain_step].section) : SEQ_NONE;
    uint8_t k = find_step(song, chain_id);
    if (k != SEQ_NONE) {
        chain_step = k;
        chain_gone = false;
    } else {
        uint8_t i = chain_gone ? chain_step : (uint8_t)(chain_step + 1u);
        for (; i < old->chain_count && k == SEQ_NONE; i++) k = find_step(song, old->chain[i].id);
        for (i = old->chain_count; i > 0u && k == SEQ_NONE; i--) {      /* nothing after it: what is added now is next */
            k = find_step(song, old->chain[i - 1u].id);
            if (k != SEQ_NONE) k = (uint8_t)(k + 1u);
        }
        chain_step = k != SEQ_NONE ? k : 0u;
        chain_gone = true;
    }
    if (waits && chain_gone) {
        if (chain_step < song->chain_count) {
            chain_at(song, chain_step);                         /* the next one instead */
        } else {
            chain_on = false;
            if (running && in_fill) fill_target = fill_from;
            else if (running)       pending = SEQ_NONE;
            return;
        }
    }
    if (song->chain_count == 0u) {
        chain_on = false;                                       /* the section plays on */
        return;
    }
    if (chain_gone) return;
    uint8_t s = song->chain[chain_step].section;
    if (s == before) return;
    if (!running) {
        cur = start_section = s;
        sec_pos = 0u;
    } else if (in_fill) {
        fill_target = s;
    } else if (waits) {
        pending = s;
    }
}

static void take_song(void)
{
    if (!new_ready) return;
    new_ready = false;
    new_taken = new_seq;
    const seq_song_t *old = song;
    const seq_section_t *was = &song->sections[cur];
    bool m[SEQ_MAX_PARTS] = { false }, alone[SEQ_MAX_PARTS] = { false };
    for (uint8_t p = 0; p < SEQ_MAX_PARTS; p++) if (new_parts[p] < SEQ_MAX_PARTS) { m[new_parts[p]] = mute[p]; alone[new_parts[p]] = solo[p]; }
    for (uint8_t p = 0; p < SEQ_MAX_PARTS; p++) { mute[p] = m[p]; solo[p] = alone[p]; }
    for (uint8_t k = 0; k < CONTROLS; k++) {
        uint32_t to = 0u;
        for (uint8_t p = 0; p < SEQ_MAX_PARTS; p++) if ((moved_on[k] >> p & 1u) != 0u && new_parts[p] < SEQ_MAX_PARTS) to |= 1ul << new_parts[p];
        moved_on[k] = to;
    }
    setup_t had[SEQ_MAX_PARTS] = { { 0u } };
    uint8_t waits[SEQ_MAX_PARTS] = { 0u }, mixed[SEQ_MAX_PARTS][SEQ_MIX_COUNT] = { { 0u } };
    for (uint8_t p = 0; p < SEQ_MAX_PARTS; p++) {
        if (new_parts[p] >= SEQ_MAX_PARTS) continue;
        had[new_parts[p]] = setup[p];
        waits[new_parts[p]] = setup_send[p];
        for (int k = 0; k < SEQ_MIX_COUNT; k++) mixed[new_parts[p]][k] = mix[p][k];
    }
    for (uint8_t p = 0; p < SEQ_MAX_PARTS; p++) {
        setup[p] = had[p];
        setup_send[p] = waits[p];
        for (int k = 0; k < SEQ_MIX_COUNT; k++) mix[p][k] = mixed[p][k];
    }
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
    rec.section = moved(rec.section);
    came_from = moved(came_from);
    if (rec.part < SEQ_MAX_PARTS) rec.part = new_parts[rec.part];
    start_section = moved(start_section);
    if (start_section >= song->section_count) start_section = now;
    pending = moved(pending);
    if (in_fill) {
        fill_from = moved(fill_from);
        if (fill_from >= song->section_count) fill_from = now;
        fill_target = moved(fill_target);
        if (fill_target >= song->section_count) fill_target = fill_from;
    }
    follow_chain(old);
    if (!chain_on && !running)  tempo_check = 2u;
    else if (tempo_check == 0u) tempo_check = 1u;
    sec_len = seq_section_ticks(song, cur);
    bool wrap = sec_pos >= sec_len;
    if (wrap) sec_pos = sec_pos % sec_len;
    for (uint8_t p = 0; p < SEQ_MAX_PARTS; p++) {
        if (wrap || was->pattern[p] != song->sections[cur].pattern[p]) ev_idx[p] = 0u;
        note_idx[p] = 0u;                      /* PLAY FX may have changed: it finds its place again */
    }
}

static void take_request(void)
{
    uint32_t seq = req_section_seq;
    if (seq == req_section_seen) return;
    req_section_seen = seq;
    uint8_t t = req_section_val;
    if (song == NULL) return;
    if (t == REQ_CHAIN) {
        uint8_t k = find_step(song, req_chain_id);
        if (k == SEQ_NONE) return;
        chain_on = true;
        chain_started = false;
        chain_at(song, k);
        t = song->chain[k].section;
        if (in_fill) fill_target = t; else pending = t;
        return;
    }
    if (t != REQ_CANCEL || !chain_started) chain_on = false;     /* the player takes over */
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
    if (in_fill || pending == SEQ_NONE || plays_once(SEQ_TYPE_INTRO)) return;      /* an intro plays to its end */
    bool at = (switch_mode == SEQ_SWITCH_END) ? (sec_pos == 0u) : (sec_pos % bar_len == 0u);
    if (at) {
        uint8_t t = pending;
        pending = SEQ_NONE;
        switch_to(t);
        if (chain_on && !chain_started) {
            chain_started = true;
            tempo_check = 2u;
        }
    }
}

static void emit(const seq_part_t *part, uint8_t p, const seq_event_t *e)
{
    uint8_t hi = e->status & 0xF0u;
    if (hi < 0x80u || hi == 0xF0u) {
        return;                             /* system messages: later (SysEx needs a data pointer) */
    }
    uint8_t ch = part->channel;
    if (hi == 0x90u && e->d2 != 0u && in_harmony()) {
        static const seq_chord_t c_major = { 0u, CHORD_MAJ, CHORD_NO_BASS };     /* before the first chord: who plays over this one */
        const seq_section_t *sec = &song->sections[cur];
        seq_rule_t rule = *seq_rule_of(song, sec, p);
        const seq_chord_t from = seq_source_chord(sec, &rule);
        if (sec->harmony == SEQ_HARMONY_ROOT && rule.rule != HARM_OFF) rule.rule = HARM_ROOT;
        if (!seq_engine_silent(p) && harm_plays(&rule, chord_now ? &chord : &c_major)) play_chord_note(p, &rule, &from, chord_now ? &chord : &from, e->d1, e->d2, e->gate);
    } else if (hi == 0x90u && e->d2 != 0u) {
        int note = e->d1 + part->transpose;
        if (!seq_engine_silent(p) && note >= 0 && note <= 127) play_note(p, part->port, ch, (uint8_t)note, e->d2, e->gate);
    } else if (hi == 0xC0u || hi == 0xD0u) {
        uint8_t m[2] = { (uint8_t)(hi | ch), e->d1 };
        route_put(part->port, m, 2u);
    } else if (hi == 0xB0u) {
        (void)song_cc(part, e->d1, e->d2);
    } else if (hi != 0x80u && hi != 0x90u) {
        route_put3(part->port, (uint8_t)(hi | ch), e->d1, e->d2);
    }
    /* explicit note-offs in clips are ignored: the engine owns note lengths */
}

/* ---- live input --------------------------------------------------------------- */

static bool plays_live(uint8_t i) { return hands[i].on && hands[i].part != 0u && song != NULL && hands[i].part <= song->part_count; }

static void live_key(uint8_t key, uint8_t velocity)
{
    for (uint8_t i = 0; i < SEQ_HANDS; i++) {
        if (!plays_live(i) || key < hands[i].low || key > hands[i].high) continue;
        const seq_part_t *part = &song->parts[hands[i].part - 1u];
        int note = key + part->transpose + 12 * hands[i].octave;
        uint8_t off_status = (uint8_t)(0x80u | part->channel);
        bool twice = false;                                     /* two hands on the same instrument and note */
        for (uint8_t k = 0; k < i; k++) {
            const voice_t *v = &live[key][k];
            if (v->active && v->port == part->port && v->status == off_status && v->note == note) twice = true;
        }
        if (twice || note < 0 || note > 127) continue;
        end_note(part->port, off_status, (uint8_t)note);        /* the pattern plays it now */
        if (!route_put3(part->port, (uint8_t)(0x90u | part->channel), (uint8_t)note, velocity)) continue;
        live[key][i].port = part->port;
        live[key][i].status = off_status;
        live[key][i].note = (uint8_t)note;
        live[key][i].active = true;
        live_held++;
    }
}

static void live_control(uint8_t hi, uint8_t d1, uint8_t d2)
{
    uint8_t k = hi == 0xE0u ? BEND : hi == 0xD0u ? PRESSURE : hi == 0xB0u && d1 == 1u ? WHEEL : hi == 0xB0u && d1 == 64u ? PEDAL : CONTROLS;
    bool rest = k == BEND ? d1 == 0u && d2 == 64u : k == PRESSURE ? d1 == 0u : k == PEDAL ? d2 < 64u : d2 == 0u;
    uint32_t to = 0u;
    for (uint8_t i = 0; i < SEQ_HANDS; i++) if (plays_live(i)) to |= 1ul << (hands[i].part - 1u);
    if (k < CONTROLS) {
        uint32_t now = to;
        to |= moved_on[k];
        moved_on[k] = rest ? 0u : moved_on[k] | now;
    }
    for (uint8_t p = 0; song != NULL && p < song->part_count; p++) {
        if ((to >> p & 1u) == 0u) continue;
        const seq_part_t *part = &song->parts[p];
        bool twice = false;
        for (uint8_t q = 0; q < p; q++) if ((to >> q & 1u) != 0u && song->parts[q].port == part->port && song->parts[q].channel == part->channel) twice = true;
        if (twice) continue;
        if (hi == 0xB0u) { (void)song_cc(part, d1, d2); continue; }
        uint8_t m[3] = { (uint8_t)(hi | part->channel), d1, d2 };
        route_put(part->port, m, hi == 0xD0u ? 2u : 3u);
    }
}

static void set_key(chord_keys_t *k, uint8_t key, bool on)
{
    uint32_t bit = 1ul << (key & 31u);
    k->bit[key >> 5] = on ? k->bit[key >> 5] | bit : k->bit[key >> 5] & ~bit;
}
static bool has_key(const chord_keys_t *k, uint8_t key) { return (k->bit[key >> 5] >> (key & 31u) & 1u) != 0u; }
static bool any_key(const chord_keys_t *k)              { return (k->bit[0] | k->bit[1] | k->bit[2] | k->bit[3]) != 0u; }

/* true: this key is only for the chord */
static bool chord_key(uint8_t device, uint8_t key, bool on)
{
    fingers_t *f = &fingers[device];
    if (on) {
        if ((f->set & 1u) == 0u || key < (f->set >> 16 & 0xFFu) || key > f->set >> 24) return false;
        if (!any_key(&f->keys) || f->age >= CHORD_GROUP_US) memset(&f->fresh, 0, sizeof f->fresh);
        set_key(&f->keys, key, true);
        set_key(&f->fresh, key, true);
        f->look = f->keys;
        f->wait = CHORD_ON_US;
        f->age = 0u;
        f->found = f->open = false;
        if ((f->set & 2u) == 0u) set_key(&f->silent, key, true);
        return (f->set & 2u) == 0u;
    }
    if (has_key(&f->keys, key)) {
        set_key(&f->keys, key, false);
        /* Fingers do not leave together either: a key of the chord just played still counts, or Gm would
         * become G5. The keys of the one before it go, and one hit by mistake that made no chord. */
        if (!has_key(&f->fresh, key) || (!f->found && f->wait == 0u)) {
            set_key(&f->look, key, false);
            if (f->age < CHORD_BIND_US) { f->wait = CHORD_OFF_US; f->open = true; }
        }
    }
    bool was = has_key(&f->silent, key);
    set_key(&f->silent, key, false);
    return was;
}

static void keep_chord(const seq_chord_t *c)
{
    uint8_t next = (uint8_t)((chord_head + 1u) % CHORD_QUEUE);
    if (next == chord_tail) return;
    volatile seq_chord_played_t *q = &chord_queue[chord_head];
    q->chord.root = c->root;
    q->chord.type = c->type;
    q->chord.bass = c->bass;
    q->chain = chain_on && !chain_gone && !in_fill && ((running && chain_started) || counting);
    q->step = chain_step;
    q->pass = chain_pass;
    int32_t late = running ? chord_late() : 0;
    q->pos = counting ? 0u : late > 0 ? sec_pos - (uint32_t)late : sec_pos;     /* the beat it is heard from */
    if (q->chain) chord_mine = true;
    chord_head = next;
}

static void look_for_chord(void)
{
    for (uint8_t d = 0; d < SEQ_DEVICES; d++) {
        fingers_t *f = &fingers[d];
        uint32_t s = finger_set[d];
        seq_chord_t c;
        if (s != f->set) {
            f->set = s;
            f->wait = 0u;
            memset(&f->keys, 0, sizeof f->keys);
        }
        if (f->age < CHORD_BIND_US) f->age += tick_us;
        if (f->wait == 0u) continue;
        if (f->wait > tick_us) { f->wait -= tick_us; continue; }
        f->wait = 0u;
        f->found = chord_find((chord_method_t)(s >> 8 & 0xFFu), &f->look, &c);
        if (f->found && !f->open && (c.type == CHORD_FIFTH || c.type == CHORD_OCTAVE)) {
            f->open = true;
            f->wait = CHORD_OPEN_US;
            continue;
        }
        if (f->found) {
            seq_engine_set_chord(&c);
            if (chord_rec) keep_chord(&c);
        }
    }
}

static void live_message(uint8_t device, uint8_t status, uint8_t d1, uint8_t d2)
{
    uint8_t hi = status & 0xF0u;
    bool on = hi == 0x90u && d2 != 0u, off = hi == 0x80u || (hi == 0x90u && d2 == 0u);

    if (off && chord_key(device, d1, false)) return;
    if (on || off) release_key(d1);
    if (on && picking && !rec.on) { picked = d1; return; }
    if (on && chord_key(device, d1, true)) return;
    if (on)        live_key(d1, d2);
    else if (!off) live_control(hi, d1, d2);

    if (!rec.on) return;
    if (!rec.step && !running && !counting) return;         /* step recording takes the keys also when it is stopped */
    if (!rec.step && !off && !counting && cur != rec.section) return;
    uint16_t next = (uint16_t)((cap_head + 1u) % CAP_QUEUE);
    if (next == cap_tail) return;
    cap_queue[cap_head].at = (int32_t)pos;
    cap_queue[cap_head].section_pos = counting ? 0u : sec_pos;
    cap_queue[cap_head].status = off ? 0x80u : hi;
    cap_queue[cap_head].d1 = d1;
    cap_queue[cap_head].d2 = d2;
    cap_head = next;
}

static void take_inputs(void)
{
    if (hands_ready) {
        for (uint8_t i = 0; i < SEQ_HANDS; i++) hands[i] = hands_new[i];
        hands_ready = false;
    }
    if (req_release) {
        req_release = false;
        for (uint8_t k = 0; k < 128u; k++) if (key_sounds(k)) live_message(SEQ_DEVICE_NONE, 0x80u, k, 0u);
        for (uint8_t d = 0; d < SEQ_DEVICES; d++) { memset(&fingers[d].keys, 0, sizeof fingers[d].keys); memset(&fingers[d].silent, 0, sizeof fingers[d].silent); fingers[d].wait = 0u; }
    }
    for (uint8_t s = 0; s < SEQ_INPUTS; s++) {
        for (uint8_t n = 0; n < 16u && in_tail[s] != in_head[s]; n++) {    /* a few per tick */
            uint8_t i = in_tail[s];
            live_message(in_queue[s][i].device, in_queue[s][i].status, in_queue[s][i].d1, in_queue[s][i].d2);
            in_tail[s] = (uint8_t)((i + 1u) % IN_QUEUE);
        }
    }
    look_for_chord();
}

static void take_record(void)
{
    if (!rec_ready) return;
    rec = rec_new;
    rec_cell = PASS_BITS;
    rec_first = rec_silent = false;
    for (uint32_t i = 0; i < PASS_BITS / 32u; i++) rec_passed[i] = 0u;
    rec_ready = false;
}

/* The place of the recorded pattern that plays now: was it here before? */
static void mark_pass(void)
{
    rec_silent = false;
    if (!rec.on || !rec.replace || cur != rec.section || rec.part >= song->part_count) return;
    const seq_clip_t *c = song->sections[cur].pattern[rec.part];
    uint32_t at = sec_pos % (c != NULL ? c->length : rec.length), cell = at / PASS_STEP;
    if (rec.to != 0u && (at < rec.from || at >= rec.to)) return;      /* PUNCH: the old notes play there */
    if (cell != rec_cell) {
        uint32_t bit = 1ul << (cell % 32u);
        rec_cell = cell;
        rec_first = cell < PASS_BITS && (rec_passed[cell / 32u] & bit) == 0u;
        if (rec_first) rec_passed[cell / 32u] = rec_passed[cell / 32u] | bit;
    }
    rec_silent = rec_first;
}

/* ---- PLAY FX ---------------------------------------------------------------- */

static bool has_fx(const seq_part_t *pt) { return pt->quantize != 0u || pt->swing > 50u; }
static bool is_note(const seq_event_t *e) { return (e->status & 0xF0u) == 0x90u && e->d2 != 0u; }

/* When a note of `tick` plays. Never earlier for a later note, so the notes stay in
 * order; `length` or later = at the beginning of the next pass. */
static uint32_t fx_tick(const seq_part_t *pt, uint32_t tick, uint32_t length)
{
    uint32_t g = pt->quantize;
    if (g != 0u) tick = (tick + g / 2u) / g * g;
    if (pt->swing > 50u) {
        uint32_t step = g != 0u ? g : SEQ_PPQN / 4u, pair = 2u * step, base = tick / pair * pair, x = tick - base;
        uint32_t mid = pair * pt->swing / 100u;
        if (base + pair <= length) {                        /* not in a half pair at the end */
            x = x < step ? x * mid / step : mid + (x - step) * (pair - mid) / step;
            tick = base + x;
        }
    }
    return tick;
}

/* the notes of a part with PLAY FX; ev_idx goes on with the rest */
static void play_fx(const seq_part_t *pt, uint8_t p, const seq_clip_t *c, uint32_t ppos)
{
    uint16_t i = ev_idx[p];
    while (i < c->count && c->events[i].tick < ppos) i++;
    while (i < c->count && c->events[i].tick == ppos) {
        if (!is_note(&c->events[i]) && (!rec_silent || p != rec.part)) emit(pt, p, &c->events[i]);
        i++;
    }
    ev_idx[p] = i;
    if (ppos == 0u) {
        note_idx[p] = 0u;
        for (uint16_t k = c->count; k > 0u && fx_tick(pt, c->events[k - 1u].tick, c->length) >= c->length; k--) {
            const seq_event_t *e = &c->events[k - 1u];          /* rounded to the end: the beginning of this pass */
            if (is_note(e) && (!rec_silent || p != rec.part)) emit(pt, p, e);
        }
    }
    i = note_idx[p];
    while (i < c->count && (!is_note(&c->events[i]) || fx_tick(pt, c->events[i].tick, c->length) < ppos)) i++;
    while (i < c->count) {
        const seq_event_t *e = &c->events[i];
        if (is_note(e)) {
            if (fx_tick(pt, e->tick, c->length) != ppos) break;
            if (!rec_silent || p != rec.part) emit(pt, p, e);
        }
        i++;
    }
    note_idx[p] = i;
}

static void play_section(void)
{
    const seq_section_t *sec = &song->sections[cur];
    mark_pass();
    for (uint8_t p = 0; p < song->part_count; p++) {
        const seq_clip_t *c = sec->pattern[p];
        if (c == NULL || c->count == 0u) continue;
        uint32_t ppos = sec_pos % c->length;           /* FR-016: loop inside the section */
        if (ppos == 0u) ev_idx[p] = 0u;
        if (has_fx(&song->parts[p])) { play_fx(&song->parts[p], p, c, ppos); continue; }
        uint16_t i = ev_idx[p];
        while (i < c->count && c->events[i].tick < ppos) i++;
        while (i < c->count && c->events[i].tick == ppos) {
            if (!rec_silent || p != rec.part) emit(&song->parts[p], p, &c->events[i]);
            i++;
        }
        ev_idx[p] = i;
    }
}

/* ---- metronome --------------------------------------------------------------- */

static void take_click(void)
{
    if (click_seq != click_seen) {           /* settings changed from the main loop */
        click_seen = click_seq;
        click = click_new;
    }
}

static void sound_click(bool accent, uint32_t gate)
{
    if ((click.outputs & SEQ_CLICK_OUT_AUDIO) != 0u) {
        seq_port_click(accent, click.audio_level > 127u ? 127u : click.audio_level);
    }
    if ((click.outputs & SEQ_CLICK_OUT_MIDI) != 0u && click.port < SEQ_INSTRUMENTS) {
        play_note(SEQ_NONE, click.port, (uint8_t)(click.channel & 0x0Fu),
                  accent ? click.note_accent : click.note_beat,
                  accent ? click.vel_accent : click.vel_beat, gate);
    }
}

/* while stopped: the music does not move, so its note is ended here */
static void test_click(void)
{
    uint8_t t = req_test;
    if (test_left != 0u && (t != 0u || --test_left == 0u)) flush_note_offs();
    if (t == 0u) return;
    req_test = 0u;
    take_click();
    test_left = SEQ_PPQN / 4u;
    sound_click(t == 2u, SEQ_PPQN / 4u);
}

static void play_click(void)
{
    take_click();
    bool on = click.enabled || counting || (rec_click && rec.on && cur == rec.section);
    if (!on || click.outputs == 0u) return;
    uint32_t beat_len = (4u * SEQ_PPQN) / song->meter_den;
    /* Sections are whole bars and switch on bar lines, so bars line up
     * with the position since start. */
    uint32_t at = counting ? pos + 16u * bar_len : pos;     /* pos is below zero */
    if (at % beat_len != 0u) return;
    bool accent = (at % bar_len) == 0u;
    sound_click(accent, beat_len / 4u);
}

/* ---- public ------------------------------------------------------------------ */

static void clock_start(void)
{
    for (uint8_t p = 0; p < SEQ_MIDI_PORTS; p++) {
        clock_runs[p] = clock_out[p] && midi_out_connected(p) && midi_out_put1(p, 0xFAu);
    }
}

static void clock_stop(void)
{
    for (uint8_t p = 0; p < SEQ_MIDI_PORTS; p++) {
        if (clock_out[p] || clock_runs[p]) (void)midi_out_put1(p, 0xFCu);
        clock_runs[p] = false;
    }
}

static void clock_beat(void)
{
    for (uint8_t p = 0; p < SEQ_MIDI_PORTS; p++) {
        if (!clock_out[p] || !midi_out_connected(p)) {      /* switched off, or unplugged */
            if (clock_runs[p]) (void)midi_out_put1(p, 0xFCu);
            clock_runs[p] = false;
            continue;
        }
        if (!clock_runs[p] && sec_pos % bar_len == 0u) clock_runs[p] = midi_out_put1(p, 0xFAu);     /* it joins at a bar */
        (void)midi_out_put1(p, 0xF8u);
    }
}

void seq_engine_init(void)
{
    song = NULL;
    running = req_start = req_stop = req_panic = counting = false;
    req_test = 0u;
    test_left = 0u;
    for (uint8_t s = 0; s < SEQ_INPUTS; s++) in_head[s] = in_tail[s] = 0u;
    for (uint16_t k = 0; k < 128u * SEQ_HANDS; k++) live[k / SEQ_HANDS][k % SEQ_HANDS].active = false;
    for (uint8_t k = 0; k < CONTROLS; k++) moved_on[k] = 0u;
    live_held = 0u;
    cap_head = cap_tail = 0u;
    req_release = rec_ready = rec.on = rec_silent = false;
    memset(hands, 0, sizeof hands);
    memset(hands_new, 0, sizeof hands_new);
    hands_ready = false;
    picking = false;
    picked = -1;
    req_chord = chord_now = chord_ruling = 0u;
    chord_rec = chord_mine = chord_fresh = false;
    chord_head = chord_tail = 0u;
    memset(fingers, 0, sizeof fingers);
    for (uint8_t d = 0; d < SEQ_DEVICES; d++) finger_set[d] = 0u;
    tick_us = 0u;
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
    chain_on = false;
    own_tempo = req_bend = ruling = 0u;
    tempo_check = 0u;
    forget_setup();
    for (uint16_t i = 0; i < SEQ_MAX_PENDING_OFFS; i++) offs[i].active = false;
    for (uint8_t p = 0; p < SEQ_MIDI_PORTS; p++) { clock_out[p] = true; clock_runs[p] = false; }
    seq_engine_click_defaults(&click);
    click_new = click;
    click_seen = click_seq;
    recompute_period();
}

bool seq_engine_set_song(const seq_song_t *s)
{
    if (running || counting || s == NULL || seq_song_validate(s, NULL) != SEQ_OK) {
        return false;
    }
    new_ready = false;
    new_taken = new_seq;
    song = s;
    bar_len = seq_song_bar_ticks(s);
    for (uint8_t p = 0; p < SEQ_MAX_PARTS; p++) {
        mute[p] = (p < s->part_count) ? s->parts[p].mute : false;
        solo[p] = false;
    }
    start_section = cur = 0u;
    sec_len = seq_section_ticks(s, 0u);
    sec_pos = 0u;
    pending = SEQ_NONE;
    in_fill = false;
    chain_on = false;
    own_tempo = req_bend = ruling = 0u;
    tempo_check = 0u;
    req_chord = chord_now = 0u;
    forget_setup();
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
    if (next == cc_tail || port >= SEQ_INSTRUMENTS) return false;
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
    if (i == cc_head || route_pending(cc_queue[i].port) != 0u) return;
    uint8_t m[3] = { cc_queue[i].status, cc_queue[i].d1, cc_queue[i].d2 };
    route_put(cc_queue[i].port, m, (m[0] & 0xF0u) == 0xC0u ? 2u : 3u);
    if ((m[0] & 0xF0u) == 0xB0u) note_mix(cc_queue[i].port, m[0] & 0x0Fu, m[1], m[2]);
    cc_tail = (uint16_t)((i + 1u) % CC_QUEUE);
}

void seq_engine_request_start_after(uint8_t bars)
{
    if (song == NULL) return;
    start_bars = bars > 4u ? 4u : bars;
    req_start = true;
}

void seq_engine_request_start(void) { seq_engine_request_start_after(0u); }
void seq_engine_request_stop(void)  { req_stop = true; }

void seq_engine_set_tempo(uint16_t bpm_x100)
{
    if (bpm_x100 < SEQ_TEMPO_MIN_X100) bpm_x100 = SEQ_TEMPO_MIN_X100;
    if (bpm_x100 > SEQ_TEMPO_MAX_X100) bpm_x100 = SEQ_TEMPO_MAX_X100;
    tempo_x100 = bpm_x100;
}

void seq_engine_bend_tempo(uint16_t bpm_x100)
{
    if (bpm_x100 < SEQ_TEMPO_MIN_X100) bpm_x100 = SEQ_TEMPO_MIN_X100;
    if (bpm_x100 > SEQ_TEMPO_MAX_X100) bpm_x100 = SEQ_TEMPO_MAX_X100;
    req_bend = bpm_x100;
}

void seq_engine_set_clock_out(uint8_t port, bool enable)
{
    if (port < SEQ_MIDI_PORTS) clock_out[port] = enable;
}

void seq_engine_request_section(uint8_t s)
{
    if (song == NULL || s >= song->section_count) return;
    if (!running) {
        chain_on = false;
        tempo_check = 2u;
        start_section = s;
        cur = s;
        sec_len = seq_section_ticks(song, s);
        sec_pos = 0u;
        return;
    }
    req_section_val = s;
    req_section_seq = req_section_seq + 1u;
}

void seq_engine_chain(uint8_t step)
{
    if (song == NULL) return;
    const seq_song_t *g = running && new_ready ? new_song : song;       /* the step is one of the newest version */
    if (step >= g->chain_count) return;
    if (!running) {
        uint8_t s = song->chain[step].section;
        start_section = s;
        cur = s;
        sec_len = seq_section_ticks(song, s);
        sec_pos = 0u;
        chain_at(song, step);
        chain_started = true;
        chain_on = true;
        tempo_check = 2u;
        return;
    }
    req_chain_id = g->chain[step].id;
    req_section_val = REQ_CHAIN;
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

void seq_engine_test_click(bool accent) { if (!running && !counting) req_test = accent ? 2u : 1u; }

void seq_engine_get_click(seq_click_t *c)
{
    *c = (click_seq != click_seen) ? click_new : click;
}

void seq_engine_set_mute(uint8_t p, bool m) { if (p < SEQ_MAX_PARTS) mute[p] = m; }
bool seq_engine_muted(uint8_t p)            { return p < SEQ_MAX_PARTS && mute[p]; }
void seq_engine_set_solo(uint8_t p, bool s) { if (p < SEQ_MAX_PARTS) solo[p] = s; }
bool seq_engine_solo(uint8_t p)             { return p < SEQ_MAX_PARTS && solo[p]; }

uint8_t seq_engine_mix(uint8_t p, seq_mix_t k)      { return p < SEQ_MAX_PARTS ? mix[p][k] : 0u; }
void    seq_engine_mix_own(uint8_t p, seq_mix_t k)  { if (p < SEQ_MAX_PARTS) mix[p][k] = 0u; }

void seq_engine_input(uint8_t source, uint8_t status, uint8_t d1, uint8_t d2) { seq_engine_input_of(source, SEQ_DEVICE_NONE, status, d1, d2); }

void seq_engine_chord_input(uint8_t device, const seq_chord_input_t *c)
{
    if (device >= SEQ_DEVICES || (c != NULL && (c->method >= CHORD_METHODS || c->low > c->high || c->high > 127u))) return;
    finger_set[device] = c == NULL || !c->chords ? 0u : 1u | (c->plays ? 2u : 0u) | (uint32_t)c->method << 8 | (uint32_t)c->low << 16 | (uint32_t)c->high << 24;
}

void seq_engine_input_of(uint8_t source, uint8_t device, uint8_t status, uint8_t d1, uint8_t d2)
{
    uint8_t hi = status & 0xF0u;
    if (source >= SEQ_INPUTS || hi < 0x80u || hi == 0xF0u || hi == 0xC0u || d1 > 127u || d2 > 127u) return;
    if (hi == 0xB0u && (d1 >= 120u || d1 == 0u || d1 == 32u)) return;   /* sounds are chosen in INIT */
    uint8_t h = in_head[source], next = (uint8_t)((h + 1u) % IN_QUEUE);
    if (next == in_tail[source]) return;
    in_queue[source][h].device = device < SEQ_DEVICES ? device : SEQ_DEVICE_NONE;
    in_queue[source][h].status = hi;
    in_queue[source][h].d1 = d1;
    in_queue[source][h].d2 = d2;
    in_head[source] = next;
    in_count[source] = in_count[source] + 1u;
}


void seq_engine_hands(const seq_hand_t h[SEQ_HANDS])
{
    bool same = true;
    for (uint8_t i = 0; i < SEQ_HANDS; i++) {
        if (h[i].part != hands_new[i].part || h[i].on != hands_new[i].on || h[i].octave != hands_new[i].octave ||
            h[i].low != hands_new[i].low || h[i].high != hands_new[i].high) same = false;
    }
    if (same) return;
    hands_ready = false;
    while ((state_seq & 1u) != 0u) { }          /* only on a PC, where the tick is a thread */
    for (uint8_t i = 0; i < SEQ_HANDS; i++) hands_new[i] = h[i];
    hands_ready = true;
}

void seq_engine_live_part(uint8_t part)
{
    seq_hand_t h[SEQ_HANDS] = { { 0u, false, 0, 0u, 0u } };
    if (part < SEQ_MAX_PARTS) h[0] = (seq_hand_t){ (uint8_t)(part + 1u), true, 0, 0u, 127u };
    seq_engine_hands(h);
}

void     seq_engine_release_input(void)        { req_release = true; }

void seq_engine_set_chord(const seq_chord_t *c)
{
    if (c != NULL && (c->root > 11u || c->type >= CHORD_TYPES)) return;
    req_chord = c == NULL ? 0u : CHORD_WORD(c->root, c->type, c->bass);
}

bool seq_engine_chord_waits(void) { return running && req_chord != chord_now; }

void seq_engine_record_chords(bool on) { chord_rec = on; }

bool seq_engine_chord_played(seq_chord_played_t *c)
{
    uint8_t i = chord_tail;
    if (i == chord_head) return false;
    const volatile seq_chord_played_t *q = &chord_queue[i];
    c->chord = (seq_chord_t){ q->chord.root, q->chord.type, q->chord.bass };
    c->chain = q->chain;
    c->step = q->step;
    c->pass = q->pass;
    c->pos = q->pos;
    chord_tail = (uint8_t)((i + 1u) % CHORD_QUEUE);
    return true;
}

bool seq_engine_chord(seq_chord_t *c)
{
    uint32_t v = req_chord;
    if (v == 0u) return false;
    *c = (seq_chord_t){ (uint8_t)(v >> 16 & 0xFFu), (uint8_t)(v >> 8), (uint8_t)v };
    return true;
}

void seq_engine_pick(bool on)
{
    if (on == picking) return;
    picking = on;
    picked = -1;
}

int seq_engine_picked(void)
{
    int key = picked;
    if (key >= 0) picked = -1;
    return key;
}

bool     seq_engine_key_held(uint8_t note)     { return note < 128u && key_sounds(note); }
uint32_t seq_engine_input_count(void)          { uint32_t n = 0u; for (uint8_t s = 0; s < SEQ_INPUTS; s++) n += in_count[s]; return n; }
void     seq_engine_set_record_click(bool on)  { rec_click = on; }

static void request_record(bool on, uint8_t section, uint8_t part, uint32_t length, bool replace, uint32_t from, uint32_t to, bool step)
{
    rec_ready = false;
    while ((state_seq & 1u) != 0u) { }          /* only on a PC, where the tick is a thread */
    rec_new.on = on;
    rec_new.section = section;
    rec_new.part = part;
    rec_new.length = length ? length : 1u;
    rec_new.replace = replace;
    rec_new.from = from;
    rec_new.to = to;
    rec_new.step = step;
    rec_ready = true;
}

void seq_engine_record(uint8_t section, uint8_t part, uint32_t length, bool replace, uint32_t from, uint32_t to)
{
    request_record(true, section, part, length, replace, from, to, false);
}

void seq_engine_record_off(void) { request_record(false, SEQ_NONE, SEQ_NONE, 1u, false, 0u, 0u, false); }
void seq_engine_record_step(uint8_t part) { request_record(true, SEQ_NONE, part, 1u, false, 0u, 0u, true); }

bool seq_engine_record_passed(uint32_t tick)
{
    uint32_t cell = tick / PASS_STEP;
    return !rec_ready && cell < PASS_BITS && (rec_passed[cell / 32u] & (1ul << (cell % 32u))) != 0u;
}

bool seq_engine_captured(seq_captured_t *c)
{
    uint16_t i = cap_tail;
    if (i == cap_head) return false;
    c->at = cap_queue[i].at;
    c->section_pos = cap_queue[i].section_pos;
    c->status = cap_queue[i].status;
    c->d1 = cap_queue[i].d1;
    c->d2 = cap_queue[i].d2;
    cap_tail = (uint16_t)((i + 1u) % CAP_QUEUE);
    return true;
}

static void stop_now(void)
{
    running = false;
    chain_on = false;
    tempo_check = 2u;
    flush_note_offs();
    clock_stop();
    start_section = in_fill ? fill_target : cur;
    if (song->sections[start_section].kind == SEQ_TYPE_ENDING && came_from < song->section_count) start_section = came_from;
    if (pending != SEQ_NONE) start_section = pending;
    pending = SEQ_NONE;
    in_fill = false;
    enter_section(start_section);
}

/* The section of the chain has played once more. */
static void chain_next(void)
{
    if (!chain_gone && chain_pass < song->chain[chain_step].repeats) {
        uint8_t s = song->chain[chain_step].section;
        chain_pass = (uint8_t)(chain_pass + 1u);
        if (s == cur) sec_pos = 0u;
        else          switch_to(s);         /* the step got another section */
        return;
    }
    uint8_t next = chain_gone ? chain_step : (uint8_t)(chain_step + 1u);
    if (next >= song->chain_count) {
        if (!song->chain_loop || song->chain_count == 0u) {
            sec_pos = 0u;
            stop_now();
            return;
        }
        next = 0u;
    }
    chain_at(song, next);
    switch_to(song->chain[next].section);
}

static void begin(void)
{
    pos = 0u;
    req_section_seen = req_section_seq;       /* drop stale requests */
    pending = SEQ_NONE;
    in_fill = false;
    came_from = SEQ_NONE;
    enter_section(start_section);
    clock_start();
    running = true;
}

/* The pedal goes up first: a synth may keep the notes it holds after "all notes off". 120 also ends what still rings. */
static void panic(void)
{
    static const uint8_t cc[3] = { 64u, 120u, 123u };
    flush_note_offs();
    for (uint8_t k = 0; k < 128u; k++) release_key(k);
    route_forget();
    for (uint8_t p = 0; p < SEQ_MIDI_PORTS; p++) {
        for (uint8_t ch = 0; ch < 16u; ch++) for (uint8_t i = 0; i < 3u; i++) midi_out_put3(p, (uint8_t)(0xB0u | ch), cc[i], 0u);
    }
    moved_on[PEDAL] = 0u;
}

uint32_t seq_engine_tick(void)
{
    state_seq = state_seq + 1u;
    if (route_waiting()) {                   /* the notes end where they were sent */
        flush_note_offs();
        for (uint8_t k = 0; k < 128u; k++) release_key(k);
        route_take();
    }
    take_song();
    take_record();
    if (req_panic) {
        req_panic = false;
        panic();
    }
    if (req_stop) {
        req_stop = false;
        if (counting) {
            counting = false;
            flush_note_offs();
            pos = 0u;
        }
        if (running) stop_now();
        chain_on = false;
        tempo_check = 2u;
    }
    if (tempo_check != 0u && !running) take_changes();       /* also for the count-in */
    if (req_start) {
        req_start = false;
        if (!running && !counting && song) {
            counting = start_bars != 0u;
            pos = 0u - start_bars * bar_len;
            if (!counting) begin();
        }
    }
    if (counting && pos == 0u) {
        counting = false;
        begin();
    }

    if (!running) {
        chord_fresh = true;
        if (!counting) chord_mine = false;
    }
    if (counting) {
        process_note_offs();
        play_click();
        take_inputs();
        pos++;
    } else if (!running) {
        test_click();
        take_inputs();
    }

    if (running) {
        process_note_offs();                 /* offs first: legato-safe */
        if ((pos % CLOCK_DIV) == 0u) {
            clock_beat();
        }
        take_request();
        section_boundary();
        take_changes();
        send_setup();
        play_click();
        take_inputs();
        take_chord();
        play_section();
        pos++;
        sec_pos = sec_pos + 1u;
        if (sec_pos >= sec_len) {
            if (in_fill) {                   /* fill played once: go to its target */
                in_fill = false;
                enter_section(fill_target);
                if (chain_on && !chain_started) {
                    chain_started = true;
                    tempo_check = 2u;
                }
            } else if (chain_on && chain_started && pending == SEQ_NONE) {
                chain_next();
            } else if (plays_once(SEQ_TYPE_INTRO)) {
                uint8_t t = pending != SEQ_NONE ? pending : seq_section_next(song, cur);
                pending = SEQ_NONE;
                switch_to(t);
                if (chain_on && !chain_started) {
                    chain_started = true;
                    tempo_check = 2u;
                }
            } else if (plays_once(SEQ_TYPE_ENDING) && pending == SEQ_NONE) {
                sec_pos = 0u;
                stop_now();
            } else {
                sec_pos = 0u;
            }
        }
    }
    if (!running) {                          /* stopped, or changed by hand */
        take_chord();
        take_changes();
        send_setup();
    }
    send_waiting_cc();                       /* after the notes of this tick */
    state_seq = state_seq + 1u;
    tick_us = next_period_us();
    return tick_us;
}

uint32_t seq_engine_period_us(void)
{
    return next_period_us();
}

bool     seq_engine_running(void)  { return running || counting; }
uint32_t seq_engine_position(void) { return counting ? 0u : pos; }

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
        st->position    = counting ? 0u : pos;
        st->count_in    = counting ? 0u - pos : 0u;
        st->chain       = chain_on;
        st->chain_step  = chain_gone ? SEQ_NONE : chain_step;
        st->chain_pass  = chain_on && !chain_gone ? chain_pass : 0u;
        if (st->chain_pass && st->chain_pass > song->chain[chain_step].repeats) st->chain_pass = song->chain[chain_step].repeats;
        st->tempo_x100  = tempo_now();
        st->tempo_own   = own_tempo != 0u;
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
    } else if (plays_once(SEQ_TYPE_INTRO)) {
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
    if (st.pending == SEQ_NONE && st.running && !st.chain && plays_once(SEQ_TYPE_INTRO)) return change_info(&st, seq_section_next(song, st.section), c);
    return st.pending != SEQ_NONE && change_info(&st, st.pending, c);
}

bool seq_engine_preview(uint8_t section, seq_change_t *c)
{
    seq_status_t st;
    seq_engine_status(&st);
    return change_info(&st, section, c);
}
