/*
 * pattern.c - see pattern.h.
 */
#include "devices.h"
#include "hands.h"
#include "pattern.h"
#include "app_priv.h"
#include "song_edit.h"
#include "seq_engine.h"
#include "seq_record.h"
#include "clip_job.h"
#include "board.h"
#include <stdio.h>
#include <string.h>

#define JOIN_MS     1000u           /* turns of one knob within this time are one undo step */
#define LOOK_MS     3000u           /* after turning a page the view does not follow the music for so long */
#define LOOK_EDIT_MS 8000u          /* the same in ROLL, where notes are changed */
#define HEAR_MS     250u            /* a note that was chosen or made sounds so long */
#define BLINK_MS    250u
#define FLASH_MS    400u
#define KEY_VELOCITY 100u           /* keys on the screen */

/* what the 8 fields show */
typedef enum {
    F_MODE = 0, F_COUNT, F_QUANT, F_LENGTH, F_BAR, F_VIEW, F_VELOCITY, F_CLICK, F_PART, F_SECTION, F_LATER,
    F_NOTE, F_POSITION, F_GATE, F_STRENGTH, F_GRID, F_PAINT,
    F_VOICE, F_VOICE_NOTE, F_ACCENT, F_FADER,
    F_JOB, F_JOB_FROM, F_JOB_TO, F_JOB_PARTS, F_JOB_NOTES, F_JOB_VALUE, F_JOB_STRENGTH, F_JOB_TARGET, F_UNUSED,
    F_PLAY_QUANT, F_SWING,
    F_TYPE, F_EV_POS, F_EV_D1, F_EV_D2, F_EV_GATE, F_FILTER, F_STEP,
    F_PUNCH_IN, F_PUNCH_OUT
} field_t;
static const struct { field_t f; const char *label; } rows[5][8] = {
    {   { F_NOTE, "NOTE" }, { F_POSITION, "POSITION" }, { F_GATE, "LENGTH" }, { F_STRENGTH, "VELOCITY" },
        { F_PLAY_QUANT, "QUANTIZE" }, { F_GRID, "GRID" }, { F_BAR, "BAR" }, { F_VIEW, "VIEW" } },
    {   { F_MODE, "MODE" }, { F_COUNT, "COUNT-IN" }, { F_QUANT, "IN QUANT." }, { F_LENGTH, "LENGTH" },
        { F_PUNCH_IN, "PUNCH IN" }, { F_PUNCH_OUT, "PUNCH OUT" }, { F_VELOCITY, "VELOCITY" }, { F_CLICK, "CLICK" } },
    {   { F_VOICE, "DRUM" }, { F_VOICE_NOTE, "NOTE" }, { F_STRENGTH, "VELOCITY" }, { F_ACCENT, "ACCENT" },
        { F_PLAY_QUANT, "QUANTIZE" }, { F_GRID, "GRID" }, { F_BAR, "BAR" }, { F_SWING, "SWING" } },
    {   { F_JOB, "JOB" }, { F_JOB_FROM, "FROM" }, { F_JOB_TO, "TO" }, { F_JOB_PARTS, "PARTS" },
        { F_JOB_NOTES, "DRUMS" }, { F_JOB_VALUE, "VALUE" }, { F_JOB_STRENGTH, "STRENGTH" }, { F_JOB_TARGET, "TARGET" } },
    {   { F_TYPE, "TYPE" }, { F_EV_POS, "POSITION" }, { F_EV_D1, "NOTE" }, { F_EV_D2, "VELOCITY" },
        { F_EV_GATE, "LENGTH" }, { F_PLAY_QUANT, "QUANTIZE" }, { F_FILTER, "FILTER" }, { F_STEP, "STEP" } },
};

static const struct { const char *name; uint16_t ticks; } grids[] = {
    { "off", 0u }, { "1/4", SEQ_PPQN }, { "1/8", SEQ_PPQN / 2u }, { "1/8T", SEQ_PPQN / 3u },
    { "1/16", SEQ_PPQN / 4u }, { "1/16T", SEQ_PPQN / 6u }, { "1/32", SEQ_PPQN / 8u },
};
#define GRIDS (int)(sizeof grids / sizeof grids[0])
static const struct { const char *name; uint16_t ticks; } gates[] = {       /* lengths of a note; a dot = half longer */
    { "1/32", SEQ_PPQN / 8u }, { "1/16T", SEQ_PPQN / 6u }, { "1/16", SEQ_PPQN / 4u }, { "1/8T", SEQ_PPQN / 3u },
    { "1/16.", SEQ_PPQN * 3u / 8u }, { "1/8", SEQ_PPQN / 2u }, { "1/4T", SEQ_PPQN * 2u / 3u }, { "1/8.", SEQ_PPQN * 3u / 4u },
    { "1/4", SEQ_PPQN }, { "1/4.", SEQ_PPQN * 3u / 2u }, { "1/2", SEQ_PPQN * 2u }, { "1/2.", SEQ_PPQN * 3u },
    { "1/1", SEQ_PPQN * 4u }, { "2/1", SEQ_PPQN * 8u }, { "4/1", SEQ_PPQN * 16u },
};
#define GATES (int)(sizeof gates / sizeof gates[0])
static const char *const mode_name[3] = { "Overdub", "Replace", "Step" };
const char *const pattern_count_name[3] = { "off", "1 bar", "2 bars" };
const char *const pattern_click_name[3] = { "rec only", "always", "off" };
static const char *const view_name[4] = { "1/2 bar", "1 bar", "2 bars", "4 bars" };

/* settings */
static int  mode, count_in = 1, quant = 4, velocity, zoom = 3;
static int  new_bars = 4;                       /* length of a pattern that is not there yet */
static int  punch_in, punch_out = 1;            /* bars of the pattern REC takes, from 1; punch_in 0 = all of it */
static bool rec_click = true;

/* the view */
static int      view = UI_PV_ROLL, notes_view = UI_PV_ROLL;     /* RECORD keeps the notes as they were */
static int      column[5];                      /* the chosen field of each row */
static uint8_t  shown_section = SEQ_NONE, shown_part = SEQ_NONE;
static int      page, top = 71;                 /* top = the note of the upper row */
static uint32_t looked_at;                      /* a page was turned by hand */
static bool     looked;
static uint32_t serial;                         /* changes with the song */
static uint8_t  key_note[UI_ROLL_ROWS];

/* the cursor */
static uint32_t cur_tick;
static int      cur_note = 60, grid_sel = 4;    /* of grids[], never "off" */

/* JOB: bars from 0; last, bar -1 = the end of the pattern, the bar after the range; note -1 = all */
static struct { int kind, first, last, note, bar; bool all; uint8_t part; uint32_t seed; } job = { .last = -1, .note = -1, .bar = -1 };
static uint8_t  job_notes[128];
static int      job_flash;                     /* 1 done, 2 not done, for FLASH_MS */
static uint32_t job_flash_at;

/* STEPS */
static const uint8_t usual[10] = { 36, 38, 37, 42, 46, 50, 45, 49, 51, 39 };
static const char *const gm_drum[] = {          /* General MIDI, from note 35 */
    "Kick 2", "Kick", "Rim", "Snare", "Clap", "Snare 2", "Tom 6", "HH clos.", "Tom 5", "HH ped.", "Tom 2", "HH open",
    "Tom 4", "Tom 3", "Crash", "Tom 1", "Ride", "China", "Ride bell", "Tambour.", "Splash", "Cowbell", "Crash 2",
    "Vibrasl.", "Ride 2", "Bongo hi", "Bongo lo", "Conga mt", "Conga hi", "Conga lo", "Timb. hi", "Timb. lo",
    "Agogo hi", "Agogo lo", "Cabasa", "Maracas", "Whistle", "Whistl. 2", "Guiro", "Guiro 2", "Claves", "Block hi",
    "Block lo", "Cuica mt", "Cuica", "Tri. mute", "Triangle",
};
static uint8_t  voice[128];
static int      voices, voice_top;              /* how many, the one in the upper row */
static int      accent = 120;
static uint32_t new_gate = SEQ_PPQN / 4u;       /* the next note */
static int      new_velocity = KEY_VELOCITY;
static int      heard = -1;
static uint32_t heard_at;

/* LIST: the chosen event is found again by what it is (list_find); the rows begin at list_top */
enum { K_NOTE = 0, K_CC, K_PROGRAM, K_BEND, K_PRESSURE, K_POLY, KINDS };
static const char *const kind_name[KINDS] = { "note", "CC", "program", "P.bend", "pressure", "poly AT" };
static const uint8_t kind_status[KINDS] = { 0x90u, 0xB0u, 0xC0u, 0xE0u, 0xD0u, 0xA0u };
static const char *const filter_name[7] = { "all", "notes", "no notes", "CC", "program", "P.bend", "pressure" };
static const struct { const char *name; uint16_t ticks; } list_steps[] = {        /* 0 = a bar */
    { "1 tick", 1u }, { "10 ticks", 10u }, { "1/32", SEQ_PPQN / 8u }, { "1/16T", SEQ_PPQN / 6u },
    { "1/16", SEQ_PPQN / 4u }, { "1/8", SEQ_PPQN / 2u }, { "1/4", SEQ_PPQN }, { "1 bar", 0u },
};
#define LIST_STEPS (int)(sizeof list_steps / sizeof list_steps[0])
static int         list_filter, list_step = 4, list_top, list_kind;    /* list_kind: what INSERT makes in an empty list */
static seq_event_t list_ev = { 0u, SEQ_PPQN / 4u, 0x90u, 60u, KEY_VELOCITY };

/* the last change: a knob that turns on changes what it began with, in one undo step */
static struct {
    int field;
    const seq_clip_t *source, *made;
    const seq_song_t *version;
    uint32_t at;
    int index;                                  /* the note in `source`, and as it is now */
    seq_event_t event, first;                   /* first: as it was in `source` */
} last = { .field = -1 };
static struct { int field, sum; value_source_t from; } turn;

/* recording */
static struct {
    enum { REC_OFF = 0, REC_ARMED, REC_ON, REC_STEP } state;     /* STEP: keys go at the cursor, also when stopped */
    uint8_t  section, part;
    const seq_clip_t *clip;                     /* what the song has there because of us */
    const seq_song_t *version;                  /* the last one we made: the next joins it */
    uint32_t beat;
    bool     own;                               /* app_edited() is called from here */
    bool     counted;                           /* the count-in has begun */
    bool     told;
    uint32_t held[4], step_tick;                /* STEP: the keys held now, where their chord goes */
    int      keys;
    unsigned notes;
    bool     join;                              /* the next note of the chord joins its undo step */
} rec;

/* several notes chosen at once: by place and pitch, so they stay chosen through changes and UNDO */
#define MARKS_MAX 1024
typedef struct { uint32_t tick; uint8_t note; } mark_t;
static mark_t   marks[MARKS_MAX];               /* by tick, then note */
static int      n_marks;
static const seq_clip_t *marks_for;             /* the pattern they were checked against */
static struct { bool on; int x0, y0, x1, y1; } box;      /* a frame drawn with a finger */
static uint32_t marked_bits[65536u / 32u];      /* for the screen: bit per event */

/* ---- the pattern ------------------------------------------------------------ */

static void chosen(uint8_t *s, uint8_t *p) { sections_selected(s, p); }

static const seq_clip_t *clip_at(uint8_t s, uint8_t p)
{
    const seq_song_t *g = app_song();
    return s < g->section_count && p < g->part_count ? g->sections[s].pattern[p] : 0;
}

static const seq_clip_t *clip(void)
{
    uint8_t s, p;
    chosen(&s, &p);
    return clip_at(s, p);
}

static uint32_t bar(void) { return seq_song_bar_ticks(app_song()); }
static uint32_t length_of(const seq_clip_t *c) { return c ? c->length : (uint32_t)new_bars * bar(); }
static int bars_of(const seq_clip_t *c) { return (int)((length_of(c) + bar() - 1u) / bar()); }

/* PUNCH IN and OUT as they are for this pattern; false = off */
static bool punch_bars(const seq_clip_t *c, int *in, int *out)
{
    int n = bars_of(c);
    if (punch_in == 0) return false;
    *in = punch_in < n ? punch_in : n;
    *out = punch_out < *in ? *in : punch_out > n ? n : punch_out;
    return true;
}

/* the same in ticks: from, to; to 0 = off */
static void punch_ticks(const seq_clip_t *c, uint32_t *from, uint32_t *to)
{
    int in, out;
    *from = *to = 0u;
    if (!punch_bars(c, &in, &out)) return;
    *from = (uint32_t)(in - 1) * bar();
    *to = (uint32_t)out * bar() < length_of(c) ? (uint32_t)out * bar() : length_of(c);
}

static const char *punch_name(const seq_clip_t *c)          /* "", ", bar 2", ", bars 2 to 3" */
{
    static char b[24];
    int in, out;
    if (!punch_bars(c, &in, &out)) b[0] = 0;
    else if (in == out) snprintf(b, sizeof b, ", bar %d", in);
    else snprintf(b, sizeof b, ", bars %d to %d", in, out);
    return b;
}

static uint32_t grid(void) { return grids[grid_sel].ticks; }
static bool steps_on(void) { return notes_view == UI_PV_STEPS; }
static bool drums(uint8_t p) { return p < app_song()->part_count && app_song()->parts[p].channel == 9u; }

/* As many as make whole bars, or an even part of one: 16 in 4/4, 12 for triplets or 3/4. */
static int steps_shown(void)
{
    uint32_t in_bar = bar() / grid();
    if (bar() % grid() != 0u || in_bar == 0u) return UI_STEPS;
    if (in_bar <= UI_STEPS) return (int)(UI_STEPS / in_bar * in_bar);
    for (uint32_t k = 2u; k <= in_bar; k++) if (in_bar % k == 0u && in_bar / k <= UI_STEPS) return (int)(in_bar / k);
    return UI_STEPS;
}

static uint32_t span(void) { return steps_on() ? (uint32_t)steps_shown() * grid() : zoom == 0 ? bar() / 2u : bar() << (zoom - 1); }
static int pages(void) { return (int)((length_of(clip()) + span() - 1u) / span()); }

static const char *place(uint8_t s, uint8_t p)          /* "Bass in Verse" */
{
    static char t[2u * EDIT_NAME_BYTES + 8u];
    snprintf(t, sizeof t, "%s in %s", seq_part_name(app_song(), p), seq_section_name(app_song(), s));
    return t;
}

static void hear(int note, int v);
static void take_steps(void);
static void show_cursor(void);
static bool marks_on(void);
static void delete_marked(void);
static void set_marked(field_t f, int v);
static const seq_event_t *mark_ref(void);
static void follow_choice(void);
static void find_voices(void);
static const char *voice_name(int note);
static void clear_step(void);
static bool job_uses(field_t f);
static bool lists_on(void);
static void list_insert(void);
static void list_delete(void);

static bool is_note(const seq_event_t *e) { return (e->status & 0xF0u) == 0x90u && e->d2 != 0u; }

/* the rows with the most of the notes, or the usual ones */
static void find_notes(void)
{
    uint8_t s, p;
    const seq_clip_t *c = clip();
    chosen(&s, &p);
    uint32_t n[128] = { 0u };
    int low = 127, high = -1;
    for (uint32_t i = 0; c && i < c->count; i++) {
        const seq_event_t *e = &c->events[i];
        if (!is_note(e) || e->d1 > 127u) continue;
        n[e->d1]++;
        if (e->d1 < low) low = e->d1;
        if (e->d1 > high) high = e->d1;
    }
    if (high < 0) {
        top = drums(p) ? 47 : 71;
        return;
    }
    if (high - low < UI_ROLL_ROWS) {
        top = (high + low + UI_ROLL_ROWS) / 2;
    } else {
        uint32_t best = 0u;
        top = high;
        for (int t = low + UI_ROLL_ROWS - 1; t <= high; t++) {
            uint32_t sum = 0u;
            for (int r = 0; r < UI_ROLL_ROWS; r++) sum += n[t - r];
            if (sum > best) { best = sum; top = t; }
        }
    }
    if (top > 127) top = 127;
    if (top < UI_ROLL_ROWS - 1) top = UI_ROLL_ROWS - 1;
}

static void set_page(int i)
{
    int n = pages();
    page = i < 0 ? 0 : i >= n ? n - 1 : i;
}

void pattern_scroll(int notes)
{
    top += notes;
    if (top > 127) top = 127;
    if (top < UI_ROLL_ROWS - 1) top = UI_ROLL_ROWS - 1;
}

static void look(int i)
{
    set_page(i);
    looked = true;
    looked_at = board_millis();
}

void pattern_page(int dir) { look(page + dir); }
void pattern_end(int dir)  { look(dir < 0 ? 0 : pages() - 1); }

void pattern_next_part(int dir)
{
    uint8_t s, p;
    chosen(&s, &p);
    int n = app_song()->part_count, places = n < (int)SEQ_MAX_PARTS ? n + 1 : n;
    if (p > n) p = (uint8_t)n;
    sections_choose_pattern(s, (uint8_t)((p + places + dir) % places));
}

void pattern_key(int row, bool down)
{
    uint8_t s, p;
    if (row < 0 || row >= UI_ROLL_ROWS) return;
    if (down) {
        chosen(&s, &p);
        if (p >= app_song()->part_count) app_say("Part %u is empty", p + 1u);
        if (steps_on()) {
            follow_choice();
            find_voices();
            if (row >= UI_STEP_ROWS || voice_top + row >= voices) { key_note[row] = SEQ_NONE; return; }
            cur_note = voice[voice_top + row];
            look(page);
        }
        key_note[row] = (uint8_t)(steps_on() ? cur_note : top - row);
    }
    if (key_note[row] == SEQ_NONE) return;
    seq_engine_input(0u, down ? 0x90u : 0x80u, key_note[row], down ? KEY_VELOCITY : 0u);
}

/* ---- recording ---------------------------------------------------------------- */

size_t pattern_memory_size(void)   { return rec_memory_size(); }
void   pattern_init(void *memory)  { rec_init(memory); }
bool   pattern_armed(void)         { return rec.state != REC_OFF; }

/* A part after the last one, which is chosen then. */
static bool make_part(void)
{
    uint8_t s, p;
    chosen(&s, &p);
    p = edit_new_part();
    if (p == SEQ_NONE) { app_say("New part: %s", edit_error()); return false; }
    app_edited();
    sections_choose_pattern(s, p);
    const seq_part_t *part = &app_song()->parts[p];
    app_say("New: %s on %s, channel %u", seq_part_name(app_song(), p), devices_name(part->port), part->channel + 1u);
    return true;
}

static bool plays_here(const seq_status_t *st) { return st->running && st->section == rec.section; }

bool pattern_recording(void)
{
    seq_status_t st;
    seq_engine_status(&st);
    return rec.state == REC_ON && plays_here(&st);
}

static void off(void)
{
    rec.state = REC_OFF;
    rec.clip = 0;
    rec.version = 0;
    edit_keep_clip(2u, 0);
    seq_engine_record_off();
}

static bool arm(uint8_t s, uint8_t p)
{
    seq_captured_t old;
    if (p >= app_song()->part_count) { app_say("REC: select a part"); return false; }
    const seq_clip_t *c = clip_at(s, p);
    if (mode == 2) {                            /* STEP: no playing needed */
        seq_engine_record_off();
        while (seq_engine_captured(&old)) { }
        edit_keep_clip(2u, 0);
        memset(rec.held, 0, sizeof rec.held);
        rec.keys = 0;
        rec.notes = 0u;
        rec.state = REC_STEP;
        rec.section = s;
        rec.part = p;
        rec.clip = c;
        rec.version = 0;
        seq_engine_record_step(p);
        return true;
    }
    rec_setup_t set = { c, length_of(c), seq_section_ticks(app_song(), s), grids[quant].ticks, (uint8_t)velocity, mode == 1, 0u, 0u };
    punch_ticks(c, &set.punch_from, &set.punch_to);
    if (!rec_begin(&set)) { app_say("REC: no memory"); return false; }
    seq_engine_record_off();
    while (seq_engine_captured(&old)) { }
    edit_keep_clip(2u, c);
    rec.state = REC_ARMED;
    rec.section = s;
    rec.part = p;
    rec.clip = c;
    rec.version = 0;
    rec.counted = rec.told = false;
    seq_engine_record(s, p, set.length, set.replace, set.punch_from, set.punch_to);
    return true;
}

static void take_events(void)
{
    seq_captured_t c;
    while (seq_engine_captured(&c)) {
        rec_event(&c);
        if ((c.status & 0xF0u) != 0x90u) continue;          /* what is played stays in sight */
        if (steps_on()) { cur_note = c.d1; continue; }
        if (c.d1 > top)                          pattern_scroll(c.d1 - top);
        else if (c.d1 < top - UI_ROLL_ROWS + 1)  pattern_scroll(c.d1 - top + UI_ROLL_ROWS - 1);
    }
}

/* Puts what was played until `now` into the song. */
static void put(int32_t now)
{
    bool failed;
    const seq_clip_t *c = rec_clip(now, &failed);
    if (c != 0) {
        edit_join(rec.version != 0 && rec.version == app_song());       /* one recording = one undo step */
        if (edit_set_pattern(rec.section, rec.part, c, "record")) {
            rec.clip = c;
            rec.own = true;
            app_edited();
            rec.own = false;
            rec.version = app_song();
            return;
        }
        failed = true;
    }
    if ((failed || rec_full()) && !rec.told) {
        rec.told = true;
        app_say("REC: %s", failed ? edit_error() : "too many notes, end it and start again");
    }
}

void pattern_finish(void)
{
    if (rec.state != REC_ON) return;
    seq_status_t st;
    seq_engine_status(&st);
    take_events();
    rec_release((int32_t)st.position);
    put(INT32_MAX);
    unsigned long n = rec_notes();
    if (rec.version == 0 || rec.told) { if (!rec.told) app_say("REC off: nothing was played"); }
    else if (n == 0u) app_say("REC off: %s", place(rec.section, rec.part));
    else app_say("Recorded: %lu note%s, %s", n, n == 1u ? "" : "s", place(rec.section, rec.part));
    off();
}

void pattern_record(void)
{
    uint8_t s, p;
    seq_status_t st;
    if (rec.state == REC_ON)    { pattern_finish(); return; }
    if (rec.state == REC_ARMED) { off(); app_say("REC off"); return; }
    if (rec.state == REC_STEP) {
        unsigned n = rec.notes;
        off();
        app_say("STEP REC off: %u note%s", n, n == 1u ? "" : "s");
        return;
    }
    chosen(&s, &p);
    if (p >= app_song()->part_count && !make_part()) return;
    chosen(&s, &p);
    if (!arm(s, p)) return;
    if (rec.state == REC_STEP) {
        follow_choice();
        show_cursor();
        app_say("STEP REC: %s, each key goes at the cursor, then GRID moves it", place(s, p));
        return;
    }
    seq_engine_status(&st);
    if (st.running && st.section != s) {        /* it would wait for ever if that section loops */
        seq_engine_request_section(s);
        app_say("REC: %s%s, it plays at the next switch", place(s, p), punch_name(clip_at(s, p)));
    }
    else if (st.running)               app_say("REC: %s%s", place(s, p), punch_name(clip_at(s, p)));
    else if (count_in)                 app_say("REC: %s%s, PLAY counts in %s", place(s, p), punch_name(clip_at(s, p)), pattern_count_name[count_in]);
    else                               app_say("REC: %s%s, PLAY starts", place(s, p), punch_name(clip_at(s, p)));
}

bool pattern_start(void)
{
    if (rec.state == REC_OFF || rec.state == REC_STEP) return false;
    seq_engine_request_section(rec.section);
    seq_engine_request_start_after((uint8_t)count_in);
    app_say("REC: %s", place(rec.section, rec.part));
    return true;
}

void pattern_poll(uint8_t live_part)
{
    if (heard >= 0 && (uint32_t)(board_millis() - heard_at) >= HEAR_MS) hear(0, 0);
    uint8_t s, p;
    seq_status_t st;
    if (rec.state != REC_OFF) {
        chosen(&s, &p);
        if (s != rec.section || p != rec.part) {            /* another pattern was chosen: go on there */
            pattern_finish();
            off();
            seq_engine_status(&st);
            if (arm(s, p) && rec.state != REC_STEP && st.running && st.section != s) seq_engine_request_section(s);
        }
    }
    hands_play(rec.state != REC_OFF ? rec.part : live_part);
    if (rec.state == REC_OFF) return;
    if (rec.state == REC_STEP) { take_steps(); return; }

    take_events();
    seq_engine_status(&st);
    if (rec.state == REC_ARMED && plays_here(&st)) {
        rec.state = REC_ON;
        rec.beat = st.position / st.beat_len;
    }
    if (rec.state != REC_ON) return;
    if (!st.running) {
        pattern_finish();
    } else if (st.position / st.beat_len != rec.beat) {     /* new notes appear every beat */
        rec.beat = st.position / st.beat_len;
        put((int32_t)st.position);
    }
}

void pattern_edited(const uint8_t *map, const uint8_t *parts)
{
    serial++;
    if (rec.own || rec.state == REC_OFF) return;
    uint8_t s = map[rec.section], p = parts[rec.part];
    if (rec.state == REC_STEP) {                            /* goes on, also after UNDO */
        if (s == SEQ_NONE || p == SEQ_NONE) { off(); app_say("STEP REC off: the pattern is gone"); return; }
        if (p != rec.part) seq_engine_record_step(p);
        rec.section = s;
        rec.part = p;
        rec.clip = clip_at(s, p);
        return;
    }
    if (s != SEQ_NONE && p != SEQ_NONE && clip_at(s, p) == rec.clip) {
        rec.section = s;
        rec.part = p;
        sections_choose_pattern(s, p);
        return;
    }
    bool on = rec.state == REC_ON;                          /* it is another pattern now */
    off();
    if (on)                                         app_say("REC off: the pattern was changed");
    else if (s != SEQ_NONE && p != SEQ_NONE)        (void)arm(s, p);
}

void pattern_reset(void)
{
    off();
    serial++;
    shown_section = shown_part = SEQ_NONE;
    page = 0;
    last.source = last.made = 0;
    last.version = 0;
    heard = -1;
    new_gate = SEQ_PPQN / 4u;
    new_velocity = KEY_VELOCITY;
    last.field = turn.field = -1;
}

/* ---- the cursor and changes to single notes ------------------------------------- */

static void follow_choice(void)                 /* another pattern: the view and the cursor begin anew */
{
    uint8_t s, p;
    chosen(&s, &p);
    if (s == shown_section && p == shown_part) return;
    if (p != shown_part && p < app_song()->part_count && notes_view != UI_PV_LIST) {      /* drums are best in STEPS */
        notes_view = drums(p) ? UI_PV_STEPS : UI_PV_ROLL;
        if (pattern_edits()) view = notes_view;
    }
    shown_section = s;
    shown_part = p;
    job.first = 0;
    job.last = job.note = job.bar = -1;
    page = 0;
    looked = false;
    voice_top = 0;
    list_top = 0;
    list_ev.tick = 0u;
    list_ev.status = 0u;                        /* none: LIST chooses the first event */
    n_marks = 0;
    box.on = false;
    find_notes();
    cur_tick = 0u;
    cur_note = top - UI_ROLL_ROWS + 1;          /* C of the empty rows */
    const seq_clip_t *c = clip();
    for (uint32_t i = 0; c && i < c->count; i++) {
        const seq_event_t *e = &c->events[i];
        if (!is_note(e) || e->d1 > top || e->d1 <= top - UI_ROLL_ROWS) continue;
        cur_tick = e->tick;
        cur_note = e->d1;
        break;
    }
}

/* The cursor is a field of the grid: also after the grid or the pattern has changed. */
static uint32_t cell(void)
{
    uint32_t length = length_of(clip());
    if (cur_tick >= length) cur_tick = length - 1u;
    cur_tick = cur_tick / grid() * grid();
    return cur_tick;
}

static int under(void)                          /* the note that begins in the field of the cursor, -1 = none */
{
    const seq_clip_t *c = clip();
    uint32_t from = cell();
    for (uint32_t i = 0; c && i < c->count && c->events[i].tick < from + grid(); i++) {
        if (c->events[i].tick >= from && is_note(&c->events[i]) && c->events[i].d1 == cur_note) return (int)i;
    }
    return -1;
}

static void show_cursor(void)
{
    if (steps_on()) find_voices();
    if (cur_note > top)                         pattern_scroll(cur_note - top);
    else if (cur_note < top - UI_ROLL_ROWS + 1) pattern_scroll(cur_note - top + UI_ROLL_ROWS - 1);
    look((int)(cell() / span()));
}

static void hear(int note, int v)               /* only while stopped: the music plays it itself */
{
    if (heard >= 0) seq_engine_input(0u, 0x80u, (uint8_t)heard, 0u);
    heard = -1;
    if (v == 0 || seq_engine_running() || rec.state == REC_STEP) return;    /* STEP would take it as a key */
    heard = note;
    heard_at = board_millis();
    seq_engine_input(0u, 0x90u, (uint8_t)note, (uint8_t)v);
}

static const char *where(uint32_t tick)         /* "3.2.000" */
{
    static char t[24];
    seq_status_t st;
    seq_engine_status(&st);
    uint32_t in_bar = tick % bar();
    snprintf(t, sizeof t, "%lu.%lu.%03lu", (unsigned long)(tick / bar() + 1u), (unsigned long)(in_bar / st.beat_len + 1u),
             (unsigned long)(in_bar % st.beat_len));
    return t;
}

static bool may_edit(void)
{
    uint8_t s, p;
    if (rec.state == REC_ON)         { app_say("End recording first"); return false; }
    chosen(&s, &p);
    if (p >= app_song()->part_count) { app_say("Part %u is empty", p + 1u); return false; }
    return true;
}

/* Puts a pattern made with edit_clip_space() into the song. */
static bool keep(uint32_t events, uint32_t length, const char *what, bool join)
{
    uint8_t s, p;
    chosen(&s, &p);
    const seq_clip_t *made = edit_clip_done(events, length);
    if (made != 0) edit_join(join);
    if (made == 0 || !edit_set_pattern(s, p, made, what)) { app_say("PATTERN: %s", edit_error()); return false; }
    app_edited();
    last.made = made;
    last.version = app_song();
    last.at = board_millis();
    return true;
}

/* The pattern `from` without event `drop` (-1 = none) and with `add` (NULL = none). A note takes the
 * place of one that begins where it does and ends one that still sounds. `add` stays where `drop`
 * was when it has the same position; otherwise it comes after the events there, but before their
 * notes when it is not a note itself (a program change before the notes it is for). */
static bool change_note(const seq_clip_t *from, int drop, const seq_event_t *add, const char *what, bool join)
{
    uint32_t count = from ? from->count : 0u, n = 0u, length = length_of(from);
    bool put_in = add == 0, note = add && is_note(add), same = add && drop >= 0 && from->events[drop].tick == add->tick;
    seq_event_t *out = edit_clip_space(count + 1u);
    if (out == 0) { app_say("PATTERN: %s", edit_error()); return false; }
    for (uint32_t i = 0; i < count; i++) {
        seq_event_t e = from->events[i];
        if (!put_in && (same ? (int)i == drop : e.tick > add->tick || (e.tick == add->tick && !note && is_note(&e)))) {
            out[n++] = *add;
            put_in = true;
        }
        if ((int)i == drop) continue;
        if (note && is_note(&e) && e.d1 == add->d1) {
            if (e.tick == add->tick) continue;
            if (e.tick < add->tick && e.tick + e.gate > add->tick) e.gate = add->tick - e.tick;
        }
        out[n++] = e;
    }
    if (!put_in) out[n++] = *add;
    return keep(n, length, what, join);
}

void pattern_new_part(void)
{
    if (rec.state == REC_ON) app_say("End recording first");
    else                     (void)make_part();
}

void pattern_new(void)
{
    uint8_t s, p;
    if (rec.state == REC_ON) { app_say("End recording first"); return; }
    if (clip() != 0)         { app_say("There is a pattern here already"); return; }
    chosen(&s, &p);
    bool part = p >= app_song()->part_count;
    if (part && !make_part()) return;
    last.field = -1;
    if (edit_clip_space(0u) == 0) { app_say("PATTERN: %s", edit_error()); return; }
    if (!keep(0u, length_of(0), "new pattern", part)) return;          /* with the part: one undo step */
    chosen(&s, &p);
    app_say("New pattern: %s, %d bar%s, no notes yet", place(s, p), new_bars, new_bars == 1 ? "" : "s");
}

/* Enter or the second touch. */
static void insert_note(void)
{
    uint8_t s, p;
    chosen(&s, &p);
    bool part = p >= app_song()->part_count;
    if (part && (rec.state == REC_ON || !make_part())) return;
    uint32_t length = length_of(clip());
    seq_event_t e = { cell(), new_gate < length ? new_gate : length, 0x90u, (uint8_t)cur_note, (uint8_t)new_velocity };
    if (!may_edit()) return;
    last.field = -1;
    if (!change_note(clip(), -1, &e, "note in", part)) return;
    app_say("%s at %s", steps_on() ? voice_name(cur_note) : ui_note_name(cur_note), where(e.tick));
    hear(cur_note, new_velocity);
}

/* STEP: a key goes at the cursor with LENGTH; keys held together make a chord, one undo step */
static void step_note(uint8_t key, uint8_t v)
{
    uint32_t length = length_of(clip());
    seq_event_t e = { rec.step_tick, new_gate < length ? new_gate : length, 0x90u, key, (uint8_t)(velocity ? velocity : v) };
    cur_note = key;
    last.field = -1;
    rec.own = true;
    bool ok = change_note(clip(), -1, &e, "step", rec.join);
    rec.own = false;
    if (!ok) return;
    rec.join = true;
    rec.notes++;
    rec.clip = clip();
    app_say("%s at %s", steps_on() ? voice_name(key) : ui_note_name(key), where(e.tick));
    show_cursor();
}

/* all keys are up: the cursor goes one field of GRID on */
static void step_next(void)
{
    cur_tick = rec.step_tick + grid();
    if (cur_tick >= length_of(clip())) {
        cur_tick = 0u;
        app_say("STEP: the pattern ends, the cursor is back at 1.1.000");
    }
    show_cursor();
}

static void take_steps(void)
{
    seq_captured_t c;
    while (seq_engine_captured(&c)) {
        uint8_t hi = c.status & 0xF0u, key = c.d1 & 0x7Fu;
        uint32_t bit = 1ul << (key % 32u), *held = &rec.held[key / 32u];
        if (hi == 0x90u) {
            if ((*held & bit) != 0u) continue;
            if (rec.keys == 0) {                            /* a new chord */
                follow_choice();
                rec.step_tick = cell();
                rec.join = false;
            }
            *held |= bit;
            rec.keys++;
            step_note(key, c.d2);
        } else if (hi == 0x80u && (*held & bit) != 0u) {
            *held &= ~bit;
            if (--rec.keys == 0) step_next();
        }
    }
}

static void delete_note(void)
{
    int i = under();
    if (i < 0) { app_say("There is no note here"); return; }
    if (!may_edit()) return;
    uint32_t tick = clip()->events[i].tick;
    last.field = -1;
    if (change_note(clip(), i, 0, "note in", false)) app_say("Deleted: %s at %s", ui_note_name(cur_note), where(tick));
}

bool pattern_edits(void) { return view == UI_PV_ROLL || view == UI_PV_STEPS; }

void pattern_toggle(void)
{
    follow_choice();
    if (under() < 0)     insert_note();
    else if (steps_on()) clear_step();
    else                 delete_note();
    show_cursor();
}

void pattern_insert(void)
{
    follow_choice();
    if (lists_on())        { list_insert(); return; }
    if (under() >= 0) app_say("There is a note here"); else insert_note();
    show_cursor();
}

void pattern_delete(void)
{
    follow_choice();
    if (lists_on())        { list_delete(); return; }
    if (marks_on())        { delete_marked(); show_cursor(); return; }
    if (steps_on() && under() >= 0) clear_step(); else delete_note();
    show_cursor();
}

static void cursor_to(int64_t tick, int note)
{
    int64_t end = (int64_t)length_of(clip()) - 1;
    cur_tick = (uint32_t)(tick < 0 ? 0 : tick > end ? end : tick);
    cur_note = note < 0 ? 0 : note > 127 ? 127 : note;
    show_cursor();
}

void pattern_cursor(int steps, int bars, int notes)
{
    follow_choice();
    if (steps_on() && notes != 0) {             /* up and down: the voices as they are on the screen */
        pattern_voices(-notes);
        hear(cur_note, new_velocity);
        return;
    }
    cursor_to((int64_t)cell() + (int64_t)steps * grid() + (int64_t)bars * bar(), cur_note + notes);
}

void pattern_cursor_end(int dir)
{
    follow_choice();
    cursor_to(dir < 0 ? 0 : (int64_t)length_of(clip()), cur_note);
}

/* The first touch moves the cursor, the second one there makes or deletes a note. */
void pattern_tap(int x, int y)
{
    follow_choice();
    if (clip() == 0 && x >= UI_NEW_X && x < UI_NEW_X + UI_NEW_W && y >= UI_NEW_Y && y < UI_NEW_Y + UI_NEW_H) { pattern_new(); return; }
    if (!pattern_edits()) { app_say("Notes: choose ROLL to change them"); return; }
    const seq_clip_t *c = clip();
    int note = top - (y - UI_ROLL_Y) / UI_ROLL_H;
    int64_t at = (int64_t)page * span() + (int64_t)(x - UI_ROLL_X) * span() / UI_ROLL_WIDTH;
    int64_t tol = (int64_t)span() * 12 / UI_ROLL_WIDTH, best = INT64_MAX, half = grid() / 2u;
    int hit = -1;
    if (at >= (int64_t)length_of(c)) return;
    for (uint32_t i = 0; c && i < c->count; i++) {          /* a short note may be narrower than a finger */
        const seq_event_t *e = &c->events[i];
        int64_t away = at - (int64_t)e->tick;
        if (!is_note(e) || e->d1 != note || away < -tol || (away > tol && away >= (int64_t)e->gate)) continue;
        if (away < 0) away = -away;
        if (away < best) { best = away; hit = (int)i; }
    }
    bool had = marks_on();                  /* a tap ends the choice of several notes, and only moves the cursor */
    n_marks = 0;
    if (had) app_say("Selected: none");
    uint32_t was = cell();
    if (hit >= 0) {
        uint32_t to = c->events[hit].tick / grid() * grid();
        if (!had && note == cur_note && to == was) { delete_note(); look(page); return; }
        cur_tick = to;
        hear(note, c->events[hit].d2);
    } else {
        int64_t off = at - (int64_t)was - half;
        if (off < 0) off = -off;
        if (!had && note == cur_note && under() < 0 && off <= (half > tol ? half : tol)) { insert_note(); look(page); return; }
        cur_tick = (uint32_t)at;
    }
    cur_note = note;
    look(page);
}

/* A finger in the velocity strip: the nearest notes get the height of the finger, and
 * those it has passed since the last time what lies between. */
void pattern_paint(int x, int y, bool first)
{
    static int px, pv;
    follow_choice();
    if (!pattern_edits()) return;
    const seq_clip_t *c = clip();
    int v = (UI_LANE_Y + UI_LANE_H - 2 - y) * 127 / (UI_LANE_H - 4);
    if (x < UI_ROLL_X) x = UI_ROLL_X;
    if (x > UI_ROLL_X + UI_ROLL_WIDTH - 1) x = UI_ROLL_X + UI_ROLL_WIDTH - 1;
    v = v < 1 ? 1 : v > 127 ? 127 : v;
    bool join = !first && last.field == F_PAINT && last.made == c && last.version == app_song();
    if (first) { px = x; pv = v; }
    int from = px, from_v = pv, n_changed = 0;
    uint32_t begin = (uint32_t)page * span(), nearest = 0u;
    int near_x = 25;
    px = x;
    pv = v;
    if (c == 0 || !may_edit()) return;
#define NOTE_X(e) (UI_ROLL_X + (int)((uint64_t)((e)->tick - begin) * UI_ROLL_WIDTH / span()))
#define ON_PAGE(e) (is_note(e) && (e)->tick >= begin && (e)->tick < begin + span())
    for (uint32_t i = 0; i < c->count; i++) {
        const seq_event_t *e = &c->events[i];
        if (!ON_PAGE(e)) continue;
        int d = NOTE_X(e) - x;
        if (d < 0) d = -d;
        if (d < near_x) { near_x = d; nearest = e->tick; }
    }
    look(page);
    seq_event_t *out = edit_clip_space(c->count);
    if (out == 0) { app_say("PATTERN: %s", edit_error()); return; }
    for (uint32_t i = 0; i < c->count; i++) {
        seq_event_t e = c->events[i];
        if (ON_PAGE(&e)) {
            int at = NOTE_X(&e), to = -1;
            if (near_x < 25 && e.tick == nearest)                     to = v;
            else if ((at > from && at < x) || (at < from && at > x))  to = from_v + (v - from_v) * (at - from) / (x - from);
            if (to > 0 && to != e.d2) { e.d2 = (uint8_t)to; n_changed++; }
        }
        out[i] = e;
    }
#undef NOTE_X
#undef ON_PAGE
    if (n_changed != 0 && keep(c->count, c->length, "velocity in", join)) last.field = F_PAINT;
    if (near_x < 25) app_say("VELOCITY: %d", v);
}

/* ---- the fields of a note: they change it, or without one move the cursor and set the next note ---- */

static int gate_at_most(uint32_t ticks)
{
    int i = GATES - 1;
    while (i > 0 && gates[i].ticks > ticks) i--;
    return i;
}

static uint32_t gate_now(void)
{
    int i = under();
    return i < 0 ? new_gate : clip()->events[i].gate;
}

static void set_note(field_t f, int v)
{
    if (marks_on()) { set_marked(f, v); return; }
    const seq_clip_t *c = clip();
    /* turning on: always change what it began with, so a note that goes past others leaves them alone */
    bool on = last.field == (int)f && last.made == c && last.version == app_song() && (uint32_t)(board_millis() - last.at) < JOIN_MS
           && cell() == last.event.tick / grid() * grid() && cur_note == last.event.d1;
    int i = under();
    if (f == F_GATE) new_gate = gates[v].ticks;
    if (f == F_STRENGTH) new_velocity = v + 1;
    if (i < 0 && !on) {
        if (f == F_NOTE)     cursor_to(cell(), v);
        if (f == F_POSITION) cursor_to((int64_t)v * grid(), cur_note);
        return;
    }
    if (!may_edit()) return;
    if (!on) {
        last.source = c;
        last.index = i;
        last.event = c->events[i];
    }
    seq_event_t e = last.event;
    switch (f) {
    case F_NOTE:     e.d1 = (uint8_t)v; break;
    case F_POSITION: e.tick = (uint32_t)v * grid() + e.tick % grid(); break;
    case F_GATE:     e.gate = gates[v].ticks < length_of(c) ? gates[v].ticks : length_of(c); break;
    default:         e.d2 = (uint8_t)(v + 1); break;
    }
    if (e.tick >= length_of(c)) return;
    edit_keep_clip(1u, last.source);
    last.field = -1;
    if (!change_note(last.source, last.index, &e, "note in", on)) return;
    last.field = (int)f;
    last.event = e;
    cursor_to(e.tick, e.d1);
    if (f == F_NOTE || f == F_STRENGTH) hear(e.d1, e.d2);
}

/* ---- several notes: chosen with a frame or one by one; the fields and DELETE change them all ---- */

static int mark_cmp(uint32_t tick, uint8_t note, const mark_t *m) { return tick != m->tick ? (tick < m->tick ? -1 : 1) : note != m->note ? (note < m->note ? -1 : 1) : 0; }

static bool marked_in(const mark_t *list, int n, const seq_event_t *e)
{
    if (!is_note(e)) return false;
    int lo = 0, hi = n - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2, d = mark_cmp(e->tick, e->d1, &list[mid]);
        if (d == 0) return true;
        if (d < 0) hi = mid - 1; else lo = mid + 1;
    }
    return false;
}

static void sort_marks(mark_t *list, int n)
{
    for (int i = 1; i < n; i++) {
        mark_t m = list[i];
        int k = i;
        while (k > 0 && mark_cmp(m.tick, m.note, &list[k - 1]) < 0) { list[k] = list[k - 1]; k--; }
        list[k] = m;
    }
}

/* After a change by someone else (UNDO): notes that are not there any more are not chosen. */
static void check_marks(void)
{
    const seq_clip_t *c = clip();
    if (c == marks_for) return;
    marks_for = c;
    int n = 0;
    for (int i = 0; i < n_marks; i++) {
        bool there = false;
        for (uint32_t k = 0; c && k < c->count && c->events[k].tick <= marks[i].tick && !there; k++) {
            there = is_note(&c->events[k]) && c->events[k].tick == marks[i].tick && c->events[k].d1 == marks[i].note;
        }
        if (there) marks[n++] = marks[i];
    }
    n_marks = n;
}

bool pattern_selects(void) { return view == UI_PV_ROLL && !steps_on(); }
static bool marks_on(void) { check_marks(); return n_marks > 0 && pattern_selects(); }
int pattern_selected(void) { return marks_on() ? n_marks : 0; }

static const seq_event_t *mark_ref(void)        /* the first chosen note: the fields show it */
{
    const seq_clip_t *c = clip();
    for (uint32_t k = 0; c && n_marks > 0 && k < c->count; k++) {
        if (is_note(&c->events[k]) && c->events[k].tick == marks[0].tick && c->events[k].d1 == marks[0].note) return &c->events[k];
    }
    return 0;
}

static void say_marks(void)
{
    if (n_marks == 0) app_say("Selected: none");
    else app_say("Selected: %d note%s, the fields change %s", n_marks, n_marks == 1 ? "" : "s", n_marks == 1 ? "it" : "them all");
}

static void mark_add(const seq_event_t *e)
{
    if (n_marks >= MARKS_MAX || marked_in(marks, n_marks, e)) return;
    marks[n_marks].tick = e->tick;
    marks[n_marks].note = e->d1;
    n_marks++;
    sort_marks(marks, n_marks);
}

void pattern_select_all(void)
{
    follow_choice();
    if (!pattern_selects()) { app_say("Select: choose ROLL"); return; }
    const seq_clip_t *c = clip();
    n_marks = 0;
    marks_for = c;
    for (uint32_t k = 0; c && k < c->count; k++) if (is_note(&c->events[k])) mark_add(&c->events[k]);
    if (c && n_marks == MARKS_MAX) app_say("Selected: the first %d notes", MARKS_MAX);
    else say_marks();
}

void pattern_select_none(void)
{
    follow_choice();
    n_marks = 0;
    box.on = false;
    say_marks();
}

bool pattern_boxing(void) { return box.on; }

/* The finger has stayed on the notes: a frame begins there. */
bool pattern_select_hold(int x, int y)
{
    if (box.on) return true;
    follow_choice();
    if (!pattern_selects() || clip() == 0) return false;
    box.on = true;
    box.x0 = box.x1 = x;
    box.y0 = box.y1 = y;
    app_say("SELECT: drag a frame over the notes, or let go to choose this one");
    return true;
}

static void box_marks(void)
{
    const seq_clip_t *c = clip();
    int xa = box.x0 < box.x1 ? box.x0 : box.x1, xb = box.x0 < box.x1 ? box.x1 : box.x0;
    int ya = box.y0 < box.y1 ? box.y0 : box.y1, yb = box.y0 < box.y1 ? box.y1 : box.y0;
    if (xa < UI_ROLL_X) xa = UI_ROLL_X;
    if (xb > UI_ROLL_X + UI_ROLL_WIDTH) xb = UI_ROLL_X + UI_ROLL_WIDTH;
    int64_t from = (int64_t)page * span() + (int64_t)(xa - UI_ROLL_X) * span() / UI_ROLL_WIDTH;
    int64_t to = (int64_t)page * span() + (int64_t)(xb - UI_ROLL_X) * span() / UI_ROLL_WIDTH;
    int high = top - (ya - UI_ROLL_Y) / UI_ROLL_H, low = top - (yb - UI_ROLL_Y) / UI_ROLL_H;
    n_marks = 0;
    marks_for = c;
    for (uint32_t k = 0; c && k < c->count; k++) {
        const seq_event_t *e = &c->events[k];
        if (is_note(e) && e->d1 <= high && e->d1 >= low && (int64_t)e->tick <= to && (int64_t)(e->tick + e->gate) > from) mark_add(e);
    }
}

void pattern_select_drag(int x, int y)
{
    if (!box.on) return;
    box.x1 = x;
    box.y1 = y;
    box_marks();
    app_say("Selected: %d note%s", n_marks, n_marks == 1 ? "" : "s");
}

/* The finger is up. Not moved: the note under it is chosen or not any more; elsewhere none is. */
void pattern_select_end(bool moved)
{
    if (!box.on) return;
    box.on = false;
    if (moved) { say_marks(); return; }
    const seq_clip_t *c = clip();
    int note = top - (box.y0 - UI_ROLL_Y) / UI_ROLL_H;
    int64_t at = (int64_t)page * span() + (int64_t)(box.x0 - UI_ROLL_X) * span() / UI_ROLL_WIDTH;
    int64_t tol = (int64_t)span() * 12 / UI_ROLL_WIDTH;
    check_marks();
    for (uint32_t k = 0; c && k < c->count; k++) {
        const seq_event_t *e = &c->events[k];
        int64_t away = at - (int64_t)e->tick;
        if (!is_note(e) || e->d1 != note || away < -tol || (away > tol && away >= (int64_t)e->gate)) continue;
        if (marked_in(marks, n_marks, e)) {
            int i = 0;
            while (mark_cmp(e->tick, e->d1, &marks[i]) != 0) i++;
            memmove(&marks[i], &marks[i + 1], (size_t)(n_marks - i - 1) * sizeof marks[0]);
            n_marks--;
        } else {
            mark_add(e);
        }
        cur_tick = e->tick;
        cur_note = e->d1;
        say_marks();
        return;
    }
    n_marks = 0;
    say_marks();
}

static void delete_marked(void)
{
    const seq_clip_t *c = clip();
    if (!may_edit()) return;
    seq_event_t *out = edit_clip_space(c->count);
    if (out == 0) { app_say("PATTERN: %s", edit_error()); return; }
    uint32_t n = 0;
    for (uint32_t k = 0; k < c->count; k++) if (!marked_in(marks, n_marks, &c->events[k])) out[n++] = c->events[k];
    int gone = (int)(c->count - n);
    last.field = -1;
    if (!keep(n, c->length, "notes in", false)) return;
    n_marks = 0;
    app_say("Deleted: %d note%s", gone, gone == 1 ? "" : "s");
}

/* NOTE, POSITION and VELOCITY move all chosen notes by as much as the first one; LENGTH gives
 * them all the same. Turns in a row change what they began with, so they pass other notes by. */
static struct { const seq_clip_t *source; mark_t marks[MARKS_MAX]; int n, total; } moving;
static seq_event_t moved[MARKS_MAX];

static void set_marked(field_t f, int v)
{
    const seq_clip_t *c = clip();
    const seq_event_t *ref = mark_ref();
    if (ref == 0 || !may_edit()) return;
    bool on = last.field == (int)f && last.made == c && last.version == app_song() && (uint32_t)(board_millis() - last.at) < JOIN_MS
           && moving.source != 0;
    if (!on) {
        moving.source = c;
        memcpy(moving.marks, marks, (size_t)n_marks * sizeof marks[0]);
        moving.n = n_marks;
        moving.total = 0;
    }
    int d = f == F_NOTE ? v - ref->d1 : f == F_POSITION ? v - (int)(ref->tick / grid()) : f == F_STRENGTH ? v - (ref->d2 - 1) : 0;
    const seq_clip_t *src = moving.source;
    uint32_t length = src->length;
    int total = moving.total + d, k = 0;
    for (uint32_t i = 0; i < src->count; i++) {         /* the chosen ones as they will be */
        const seq_event_t *e = &src->events[i];
        if (!marked_in(moving.marks, moving.n, e)) continue;
        seq_event_t x = *e;
        int64_t t = (int64_t)x.tick + (int64_t)total * grid();
        switch (f) {
        case F_NOTE:
            if (x.d1 + total < 0 || x.d1 + total > 127) { app_say("NOTE: a note would go past the keys"); return; }
            x.d1 = (uint8_t)(x.d1 + total);
            break;
        case F_POSITION:
            if (t < 0 || t >= (int64_t)length) { app_say("POSITION: a note would go past the pattern"); return; }
            x.tick = (uint32_t)t;
            break;
        case F_GATE:     x.gate = gates[v].ticks < length ? gates[v].ticks : length; break;
        default:         x.d2 = (uint8_t)(x.d2 + total < 1 ? 1 : x.d2 + total > 127 ? 127 : x.d2 + total); break;
        }
        moved[k++] = x;
    }
    seq_event_t *out = edit_clip_space(src->count);
    if (out == 0) { app_say("PATTERN: %s", edit_error()); return; }
    uint32_t n = 0;
    int s = 0;
    for (uint32_t i = 0; i <= src->count; i++) {        /* the others with the chosen ones between them, by place */
        const seq_event_t *e = i < src->count ? &src->events[i] : 0;
        if (e && marked_in(moving.marks, moving.n, e)) continue;
        while (s < k && (e == 0 || moved[s].tick < e->tick)) out[n++] = moved[s++];
        if (e == 0) break;
        seq_event_t o = *e;
        bool drop = false;
        for (int j = 0; is_note(&o) && j < k; j++) {    /* a chosen note takes the place of another one, and ends it */
            if (moved[j].d1 != o.d1) continue;
            if (moved[j].tick == o.tick) { drop = true; break; }
            if (moved[j].tick > o.tick && moved[j].tick < o.tick + o.gate) o.gate = moved[j].tick - o.tick;
        }
        if (!drop) out[n++] = o;
    }
    last.field = -1;
    if (!keep(n, length, "notes in", on)) return;
    moving.total = total;
    last.field = (int)f;
    n_marks = 0;
    for (int j = 0; j < k; j++) { marks[n_marks].tick = moved[j].tick; marks[n_marks].note = moved[j].d1; n_marks++; }
    sort_marks(marks, n_marks);
    marks_for = clip();
    const seq_event_t *r = mark_ref();
    if (r) { cur_tick = r->tick; cur_note = r->d1; show_cursor(); }
    if (f == F_GATE) app_say("%d notes: LENGTH %s", k, gates[v].name);
    else app_say("%d notes: %s %+d", k, f == F_NOTE ? "NOTE" : f == F_POSITION ? "POSITION" : "VELOCITY", total);
}

/* ---- STEPS: 16 fields of the grid for one voice, below them 10 voices ------------ */

static int voice_of(int note)                   /* its place in the list */
{
    for (int i = 0; i < voices; i++) if (voice[i] == note) return i;
    return 0;
}

/* Drums: the usual ten, then what else is in the pattern. Other parts: every note, high to low. */
static void find_voices(void)
{
    uint8_t s, p;
    chosen(&s, &p);
    const seq_clip_t *c = clip();
    voices = 0;
    if (!drums(p)) {
        for (int i = 127; i >= 0; i--) voice[voices++] = (uint8_t)i;
    } else {
        bool used[128] = { false };
        for (uint32_t i = 0; c && i < c->count; i++) if (is_note(&c->events[i])) used[c->events[i].d1 & 127u] = true;
        used[cur_note] = true;
        for (unsigned i = 0; i < sizeof usual; i++) { voice[voices++] = usual[i]; used[usual[i]] = false; }
        for (int i = 0; i < 128; i++) if (used[i]) voice[voices++] = (uint8_t)i;
    }
    int at = voice_of(cur_note);                /* the cursor stays in sight */
    if (voice_top > at) voice_top = at;
    if (voice_top < at - UI_STEP_ROWS + 1) voice_top = at - UI_STEP_ROWS + 1;
    if (voice_top > voices - UI_STEP_ROWS) voice_top = voices - UI_STEP_ROWS;
    if (voice_top < 0) voice_top = 0;
}

const char *pattern_drum_name(int note)
{
    return note >= 35 && note < 35 + (int)(sizeof gm_drum / sizeof gm_drum[0]) ? gm_drum[note - 35] : 0;
}

static const char *voice_name(int note)         /* "Snare", on other parts and for other notes "D2" */
{
    static char names[128][6];
    uint8_t s, p;
    chosen(&s, &p);
    if (drums(p) && pattern_drum_name(note)) return pattern_drum_name(note);
    snprintf(names[note & 127], sizeof names[0], "%s", ui_note_name(note & 127));
    return names[note & 127];
}

static void choose_voice(int i)
{
    i = i < 0 ? 0 : i >= voices ? voices - 1 : i;
    cur_note = voice[i];
    find_voices();
    look(page);
}

void pattern_voices(int down)
{
    follow_choice();
    find_voices();
    choose_voice(voice_of(cur_note) + down);
}

static bool to_step(int i)
{
    follow_choice();
    uint32_t at = (uint32_t)page * span() + (uint32_t)i * grid();
    if (i >= steps_shown() || at >= length_of(clip())) { app_say("The pattern ends here: LENGTH is in RECORD"); return false; }
    cur_tick = at;
    look(page);
    return true;
}

/* every note of the voice that begins in the step */
static void clear_step(void)
{
    const seq_clip_t *c = clip();
    uint32_t from = cell(), n = 0u;
    if (!may_edit()) return;
    last.field = -1;
    seq_event_t *out = edit_clip_space(c->count);
    if (out == 0) { app_say("PATTERN: %s", edit_error()); return; }
    for (uint32_t i = 0; i < c->count; i++) {
        const seq_event_t *e = &c->events[i];
        if (is_note(e) && e->d1 == cur_note && e->tick >= from && e->tick < from + grid()) continue;
        out[n++] = *e;
    }
    if (keep(n, c->length, "step in", false)) app_say("Deleted: %s at %s", voice_name(cur_note), where(from));
}

void pattern_step(int i)
{
    if (!to_step(i)) return;
    if (under() >= 0) clear_step(); else insert_note();
}

void pattern_step_accent(int i)
{
    if (!to_step(i)) return;
    int k = under(), usual_velocity = new_velocity;
    if (k < 0) {
        new_velocity = accent;
        insert_note();
        new_velocity = usual_velocity;
        return;
    }
    if (!may_edit()) return;
    seq_event_t e = clip()->events[k];
    e.d2 = (uint8_t)(e.d2 == accent ? new_velocity : accent);
    last.field = -1;
    if (!change_note(clip(), k, &e, "step in", false)) return;
    app_say("%s: %s, velocity %u", e.d2 == accent ? "Accent" : "No accent", voice_name(cur_note), e.d2);
    hear(cur_note, e.d2);
}

bool pattern_step_drag(int i, int steps)
{
    follow_choice();
    uint32_t was = cur_tick, at = (uint32_t)page * span() + (uint32_t)i * grid();
    if (i >= steps_shown() || at >= length_of(clip())) return false;
    cur_tick = at;
    int k = under();
    if (k < 0) { cur_tick = was; return false; }
    int v = clip()->events[k].d2 - 1 + 4 * steps;
    int next = new_velocity;                    /* only this one: the next hits stay as they were */
    set_note(F_STRENGTH, v < 0 ? 0 : v > 126 ? 126 : v);
    new_velocity = next;
    look(page);
    return true;
}

/* the small fields: the first touch is the cursor, the second one changes the step */
void pattern_step_row(int r, int x)
{
    follow_choice();
    find_voices();
    if (voice_top + r >= voices) return;
    int i = (x - UI_STEP_X) / UI_STEP_W, note = voice[voice_top + r];
    uint32_t was = cell();
    bool same = note == cur_note;
    if (i < 0 || !to_step(i)) return;
    cur_note = note;
    if (!same || cell() != was) return;
    if (under() >= 0) clear_step(); else insert_note();
}

/* Faders 1..8: the velocity of 8 steps, in STEPS those of the cursor's line, in ROLL from the cursor on. */
void pattern_fader(int i, int v)
{
    follow_choice();
    if (lists_on()) return;                     /* no steps there */
    const seq_clip_t *c = clip();
    uint32_t from = cell(), n = 0u;
    if (steps_on()) from -= (from / grid() % (uint32_t)steps_shown()) % 8u * grid();
    from += (uint32_t)i * grid();
    if (v < 1) v = 1;
    for (uint32_t k = 0; c && k < c->count; k++) {
        const seq_event_t *e = &c->events[k];
        if (is_note(e) && e->d1 == cur_note && e->tick >= from && e->tick < from + grid() && e->d2 != v) n++;
    }
    if (n == 0u || !may_edit()) return;
    bool join = last.field == F_FADER && last.made == c && last.version == app_song() && (uint32_t)(board_millis() - last.at) < JOIN_MS;
    seq_event_t *out = edit_clip_space(c->count);
    if (out == 0) { app_say("PATTERN: %s", edit_error()); return; }
    memcpy(out, c->events, c->count * sizeof *out);
    for (uint32_t k = 0; k < c->count; k++) {
        if (is_note(&out[k]) && out[k].d1 == cur_note && out[k].tick >= from && out[k].tick < from + grid()) out[k].d2 = (uint8_t)v;
    }
    last.field = -1;
    if (!keep(c->count, c->length, "velocity in", join)) return;
    last.field = F_FADER;
    look(page);
    app_say("VELOCITY: %d, %s at %s", v, voice_name(cur_note), where(from));
}

/* ---- LIST: every event with its exact values ---------------------------------------- */

static bool lists_on(void) { return notes_view == UI_PV_LIST; }
bool pattern_lists(void) { return view == UI_PV_LIST; }

static int kind_of(const seq_event_t *e)        /* -1 = not shown: note-offs, system messages */
{
    for (int k = 0; k < KINDS; k++) if ((e->status & 0xF0u) == kind_status[k]) return k == K_NOTE && e->d2 == 0u ? -1 : k;
    return -1;
}

static bool listed(const seq_event_t *e)
{
    static const int8_t want[7] = { -1, K_NOTE, -2, K_CC, K_PROGRAM, K_BEND, K_PRESSURE };
    int k = kind_of(e), w = want[list_filter];
    if (k < 0) return false;
    if (w == -1) return true;
    if (w == -2) return k != K_NOTE;
    return k == w || (w == K_PRESSURE && k == K_POLY);
}

static int bend_of(const seq_event_t *e) { return (int)((e->d2 & 127u) << 7 | (e->d1 & 127u)) - 8192; }
static void set_bend(seq_event_t *e, int v)
{
    v = v < -8192 ? 0 : v > 8191 ? 16383 : v + 8192;
    e->d1 = (uint8_t)(v & 127);
    e->d2 = (uint8_t)(v >> 7);
}

static uint32_t list_step_ticks(void) { return list_steps[list_step].ticks ? list_steps[list_step].ticks : bar(); }

/* The chosen event; when it is not there any more (undo, FILTER), the nearest one, of the same kind
 * if there are more at one place. -1 = none. */
static int list_find(void)
{
    const seq_clip_t *c = clip();
    int best = -1;
    uint64_t away = UINT64_MAX;
    for (uint32_t i = 0; c && i < c->count; i++) {
        const seq_event_t *e = &c->events[i];
        if (!listed(e)) continue;
        if (e->tick == list_ev.tick && e->status == list_ev.status && e->d1 == list_ev.d1) return (int)i;
        uint64_t d = 2u * (uint64_t)(e->tick > list_ev.tick ? e->tick - list_ev.tick : list_ev.tick - e->tick) + (e->status != list_ev.status);
        if (d < away) { away = d; best = (int)i; }
    }
    return best;
}

static int list_total(void)
{
    const seq_clip_t *c = clip();
    int n = 0;
    for (uint32_t i = 0; c && i < c->count; i++) if (listed(&c->events[i])) n++;
    return n;
}

static int list_rank(int i)                     /* its row in the whole list */
{
    const seq_clip_t *c = clip();
    int n = 0;
    for (int k = 0; c && k < i; k++) if (listed(&c->events[k])) n++;
    return n;
}

static int list_nth(int row)                    /* the event of the row, -1 = none */
{
    const seq_clip_t *c = clip();
    for (uint32_t i = 0; c && i < c->count; i++) if (listed(&c->events[i]) && row-- == 0) return (int)i;
    return -1;
}

static void list_scroll_to(int row)             /* that row is in sight */
{
    if (row < list_top) list_top = row;
    if (row >= list_top + UI_LIST_ROWS) list_top = row - UI_LIST_ROWS + 1;
}

static void list_clamp(void)
{
    int most = list_total() - UI_LIST_ROWS;
    if (list_top > most) list_top = most;
    if (list_top < 0) list_top = 0;
}

/* The cursor of ROLL and STEPS goes with it: a note is the same one there. */
static void list_choose(int i, bool sound)
{
    const seq_event_t *e = &clip()->events[i];
    list_ev = *e;
    cur_tick = e->tick;
    if (kind_of(e) == K_NOTE || kind_of(e) == K_POLY) cur_note = e->d1 & 127u;
    list_scroll_to(list_rank(i));
    looked = true;
    looked_at = board_millis();
    if (sound && kind_of(e) == K_NOTE) hear(e->d1, e->d2);
}

/* the chosen event at the cursor of ROLL or STEPS */
static void list_from_cursor(void)
{
    const seq_clip_t *c = clip();
    int i = under(), next = -1;
    for (uint32_t k = 0; i < 0 && c && k < c->count; k++) {
        if (!listed(&c->events[k])) continue;
        if (c->events[k].tick >= cell()) { i = (int)k; break; }
        next = (int)k;
    }
    if (i < 0) i = next;
    if (i >= 0 && listed(&c->events[i])) list_choose(i, false);
}

void pattern_list_move(int by)
{
    follow_choice();
    int n = list_total(), i = list_find();
    if (n == 0 || i < 0) return;
    int r = list_rank(i) + by;
    list_choose(list_nth(r < 0 ? 0 : r >= n ? n - 1 : r), true);
}

/* A finger moves the rows, and the chosen event with them: it stays on its row of the screen. */
void pattern_list_drag(int by)
{
    follow_choice();
    int n = list_total(), i = list_find();
    if (n == 0 || i < 0) return;
    list_top += by;
    list_clamp();
    int r = list_rank(i) + by;
    list_choose(list_nth(r < 0 ? 0 : r >= n ? n - 1 : r), false);
}

void pattern_list_bar(int dir)                  /* the first event of the next or the last bar */
{
    follow_choice();
    const seq_clip_t *c = clip();
    int i = list_find();
    if (i < 0) return;
    int64_t b = (int64_t)(c->events[i].tick / bar()) + dir;
    uint32_t from = b < 0 ? 0u : (uint32_t)b * bar();
    for (uint32_t k = 0; k < c->count; k++) {
        if (!listed(&c->events[k]) || c->events[k].tick < from) continue;
        if (dir > 0 && (int)k <= i) continue;
        list_choose((int)k, true);
        return;
    }
}

void pattern_list_end(int dir)
{
    follow_choice();
    int n = list_total();
    if (n) list_choose(list_nth(dir < 0 ? 0 : n - 1), true);
}

/* A row: its event is chosen, and the field of the column that was touched (TYPE, POSITION, VALUE...). */
bool pattern_list_tap(int row, int text_column)
{
    static const int8_t field_of[6] = { 1, 0, 2, 3, 4, -1 };       /* list column -> field 0..7 */
    follow_choice();
    int i = list_nth(list_top + row);
    if (i < 0) return false;
    list_choose(i, true);
    if (text_column >= 0 && text_column < 6 && field_of[text_column] >= 0) pattern_param(field_of[text_column]);
    return true;
}

static seq_event_t new_event(int kind, uint32_t tick)
{
    seq_event_t e = { tick, 0u, kind_status[kind], 0u, 0u };
    switch (kind) {
    case K_NOTE:     e.gate = new_gate; e.d1 = (uint8_t)cur_note; e.d2 = (uint8_t)new_velocity; break;
    case K_CC:       e.d1 = 7u; e.d2 = 100u; break;
    case K_BEND:     set_bend(&e, 0); break;
    case K_PRESSURE: e.d1 = 64u; break;
    case K_POLY:     e.d1 = (uint8_t)cur_note; e.d2 = 64u; break;
    default:         break;
    }
    return e;
}

/* What TYPE makes of an event: the values that mean the same stay. */
static seq_event_t convert(const seq_event_t *from, int kind)
{
    int was = kind_of(from);
    bool two = was == K_NOTE || was == K_CC || was == K_POLY;               /* has a second value */
    uint8_t one = was == K_BEND ? 64u : from->d1 & 127u, other = two ? from->d2 & 127u : 64u;
    seq_event_t e = new_event(kind, from->tick);
    if (kind == was) return *from;
    switch (kind) {
    case K_NOTE:     if (was != K_BEND) e.d1 = one; if (two && other) e.d2 = other; break;
    case K_CC:       e.d1 = was == K_BEND ? 1u : one; e.d2 = other; break;
    case K_PROGRAM:  e.d1 = one; break;
    case K_PRESSURE: e.d1 = two ? other : one; break;
    case K_POLY:     if (was != K_BEND) e.d1 = one; e.d2 = two ? other : one; break;
    default:         break;
    }
    return e;
}

static const char *event_name(const seq_event_t *e)     /* "C3", "CC 7", "program 33" */
{
    static char t[24];
    switch (kind_of(e)) {
    case K_NOTE:    return voice_name(e->d1);
    case K_CC:      snprintf(t, sizeof t, "CC %u", e->d1); return t;
    case K_PROGRAM: snprintf(t, sizeof t, "program %u", e->d1 + 1u); return t;
    case K_POLY:    snprintf(t, sizeof t, "poly AT %s", ui_note_name(e->d1 & 127u)); return t;
    default:        return kind_name[kind_of(e) < 0 ? 0 : kind_of(e)];
    }
}

static void list_insert(void)                   /* a copy of the chosen event, STEP later */
{
    uint8_t s, p;
    chosen(&s, &p);
    bool part = p >= app_song()->part_count;
    if (part && (rec.state == REC_ON || !make_part())) return;
    const seq_clip_t *c = clip();
    uint32_t length = length_of(c);
    int i = list_find();
    seq_event_t e = i >= 0 ? c->events[i] : new_event(list_kind, cur_tick < length ? cur_tick : 0u);
    if (i >= 0 && e.tick + list_step_ticks() < length) e.tick += list_step_ticks();
    if (e.gate > length) e.gate = length;
    if (!may_edit()) return;
    last.field = -1;
    if (!change_note(c, -1, &e, "event in", part)) return;
    list_ev = e;
    if (list_find() >= 0) list_choose(list_find(), true);
    app_say("Inserted: %s at %s", event_name(&e), where(e.tick));
}

static void list_delete(void)
{
    int i = list_find();
    if (i < 0) { app_say("There is no event here"); return; }
    if (!may_edit()) return;
    const seq_clip_t *c = clip();
    seq_event_t e = c->events[i];
    int r = list_rank(i), next = list_nth(r + 1) >= 0 ? list_nth(r + 1) : list_nth(r - 1);
    last.field = -1;
    if (next >= 0) list_ev = c->events[next];
    if (!change_note(c, i, 0, "event in", false)) return;
    app_say("Deleted: %s at %s", event_name(&e), where(e.tick));
}

/* The fields of the chosen event. As in set_note(): turning on changes what it began with. */
static void set_event(field_t f, int v)
{
    const seq_clip_t *c = clip();
    int i = list_find();
    if (f == F_TYPE && i < 0) { list_kind = v; app_say("TYPE: INSERT makes a %s", kind_name[v]); return; }
    if (i < 0) return;
    const seq_event_t *now = &c->events[i];
    bool on = last.field == (int)f && last.made == c && last.version == app_song() && (uint32_t)(board_millis() - last.at) < JOIN_MS
           && memcmp(now, &last.event, sizeof *now) == 0;
    if (!may_edit()) return;
    if (!on) {
        last.source = c;
        last.index = i;
        last.event = last.first = *now;
    }
    uint32_t length = length_of(c), step = list_step_ticks();
    seq_event_t e = last.event;
    switch (f) {
    case F_TYPE:     e = convert(&last.first, v); e.tick = last.event.tick; break;
    case F_EV_POS:   e.tick = (uint32_t)v * step + e.tick % step; break;
    case F_EV_D1:    if (kind_of(&e) == K_BEND) set_bend(&e, v * 64 - 8192); else e.d1 = (uint8_t)v; break;
    case F_EV_D2:    e.d2 = (uint8_t)(kind_of(&e) == K_NOTE ? v + 1 : v); break;
    case F_EV_GATE:  e.gate = (uint32_t)v * step + e.gate % step; if (e.gate == 0u) e.gate = step; if (e.gate > length) e.gate = length; break;
    default:         break;
    }
    if (e.tick >= length) return;
    if (kind_of(&e) == K_NOTE) {
        if (e.gate == 0u) e.gate = new_gate < length ? new_gate : length;
    } else e.gate = 0u;
    edit_keep_clip(1u, last.source);
    last.field = -1;
    if (!change_note(last.source, last.index, &e, "event in", on)) return;
    last.field = (int)f;
    last.event = e;
    list_ev = e;
    if (list_find() >= 0) list_choose(list_find(), f == F_EV_D1 || f == F_EV_D2 || f == F_TYPE);
}

static int list_value(field_t f)
{
    const seq_clip_t *c = clip();
    int i = list_find();
    const seq_event_t *e = i >= 0 ? &c->events[i] : 0;
    switch (f) {
    case F_TYPE:    return e ? kind_of(e) : list_kind;
    case F_FILTER:  return list_filter;
    case F_STEP:    return list_step;
    default:        break;
    }
    if (e == 0) return 0;
    switch (f) {
    case F_EV_POS:  return (int)(e->tick / list_step_ticks());
    case F_EV_D1:   return kind_of(e) == K_BEND ? (bend_of(e) + 8192 + 32) / 64 : e->d1 & 127;
    case F_EV_D2:   return kind_of(e) == K_NOTE ? e->d2 - 1 : e->d2 & 127;
    case F_EV_GATE: return (int)(e->gate / list_step_ticks());
    default:        return 0;
    }
}

static int list_values(field_t f)
{
    int i = list_find();
    uint32_t length = length_of(clip()), step = list_step_ticks();
    switch (f) {
    case F_TYPE:    return KINDS;
    case F_FILTER:  return (int)(sizeof filter_name / sizeof filter_name[0]);
    case F_STEP:    return LIST_STEPS;
    case F_EV_POS:  return (int)((length + step - 1u) / step);
    case F_EV_D1:   return i >= 0 && kind_of(&clip()->events[i]) == K_BEND ? 257 : 128;
    case F_EV_D2:   return i >= 0 && kind_of(&clip()->events[i]) == K_NOTE ? 127 : 128;
    case F_EV_GATE: return (int)(length / step) + 1;
    default:        return 0;
    }
}

static bool list_uses(field_t f)
{
    if (f != F_EV_POS && f != F_EV_D1 && f != F_EV_D2 && f != F_EV_GATE) return true;
    int i = list_find();
    if (i < 0) return false;
    int k = kind_of(&clip()->events[i]);
    if (f == F_EV_D2)   return k == K_NOTE || k == K_CC || k == K_POLY;
    if (f == F_EV_GATE) return k == K_NOTE;
    return true;
}

static const char *list_label(field_t f)
{
    static const char *const one[KINDS] = { "NOTE", "CONTROL", "PROGRAM", "BEND", "VALUE", "NOTE" };
    int i = list_find(), k = i >= 0 ? kind_of(&clip()->events[i]) : K_NOTE;
    if (f == F_EV_D1) return one[k];
    if (f == F_EV_D2) return k == K_NOTE ? "VELOCITY" : "VALUE";
    return 0;
}

static const char *cc_name(int n)
{
    static const struct { uint8_t n; const char *name; } names[] = {
        { 0, "bank MSB" }, { 1, "modulation" }, { 2, "breath" }, { 4, "foot" }, { 5, "porta time" }, { 6, "data entry" },
        { 7, "volume" }, { 8, "balance" }, { 10, "pan" }, { 11, "expression" }, { 32, "bank LSB" }, { 64, "sustain" },
        { 65, "portamento" }, { 66, "sostenuto" }, { 67, "soft" }, { 71, "resonance" }, { 72, "release" },
        { 73, "attack" }, { 74, "cutoff" }, { 91, "reverb" }, { 93, "chorus" }, { 94, "variation" },
        { 98, "NRPN LSB" }, { 99, "NRPN MSB" }, { 100, "RPN LSB" }, { 101, "RPN MSB" }, { 120, "sound off" },
        { 121, "reset ctrl" }, { 123, "notes off" },
    };
    for (unsigned i = 0; i < sizeof names / sizeof names[0]; i++) if (names[i].n == n) return names[i].name;
    return "";
}

static void list_row(ui_list_row_t *r, const seq_event_t *e)
{
    uint8_t s, p;
    chosen(&s, &p);
    int k = kind_of(e);
    snprintf(r->where, sizeof r->where, "%s", where(e->tick));
    snprintf(r->velocity, sizeof r->velocity, "—");
    snprintf(r->length, sizeof r->length, "—");
    r->info[0] = '\0';
    switch (k) {
    case K_NOTE:
        snprintf(r->type, sizeof r->type, "note");
        snprintf(r->value, sizeof r->value, "%s", ui_note_name(e->d1 & 127u));
        snprintf(r->velocity, sizeof r->velocity, "%u", e->d2);
        snprintf(r->length, sizeof r->length, "%lu", (unsigned long)e->gate);
        if (drums(p)) snprintf(r->info, sizeof r->info, "%s", voice_name(e->d1 & 127u));
        break;
    case K_CC:
        snprintf(r->type, sizeof r->type, "CC %u", e->d1 & 127u);
        snprintf(r->value, sizeof r->value, "%u", e->d2 & 127u);
        snprintf(r->info, sizeof r->info, "%s", cc_name(e->d1 & 127u));
        break;
    case K_PROGRAM:
        snprintf(r->type, sizeof r->type, "program");
        snprintf(r->value, sizeof r->value, "%u", (e->d1 & 127u) + 1u);
        break;
    case K_BEND:
        snprintf(r->type, sizeof r->type, "P.bend");
        snprintf(r->value, sizeof r->value, "%+d", bend_of(e));
        break;
    case K_PRESSURE:
        snprintf(r->type, sizeof r->type, "pressure");
        snprintf(r->value, sizeof r->value, "%u", e->d1 & 127u);
        break;
    default:
        snprintf(r->type, sizeof r->type, "poly AT");
        snprintf(r->value, sizeof r->value, "%s", ui_note_name(e->d1 & 127u));
        snprintf(r->velocity, sizeof r->velocity, "%u", e->d2 & 127u);
        break;
    }
}

static void list_text(char *b, size_t n, field_t f)
{
    int i = list_find();
    const seq_event_t *e = i >= 0 ? &clip()->events[i] : 0;
    ui_list_row_t r;
    if (e) list_row(&r, e);
    switch (f) {
    case F_TYPE:    snprintf(b, n, "%s", kind_name[list_value(f)]); return;
    case F_FILTER:  snprintf(b, n, "%s", filter_name[list_filter]); return;
    case F_STEP:    snprintf(b, n, "%s", list_steps[list_step].name); return;
    default:        break;
    }
    if (e == 0) { snprintf(b, n, "—"); return; }
    switch (f) {
    case F_EV_POS:  snprintf(b, n, "%s", r.where); break;
    case F_EV_D1:   if (kind_of(e) == K_CC) snprintf(b, n, "%u", e->d1 & 127u); else snprintf(b, n, "%s", r.value); break;
    case F_EV_D2:   snprintf(b, n, "%s", kind_of(e) == K_CC ? r.value : r.velocity); break;
    case F_EV_GATE: snprintf(b, n, "%s", r.length); break;
    default:        snprintf(b, n, "—"); break;
    }
}

static void list_model(ui_model_t *m, bool here, uint32_t at)
{
    uint8_t s, p;
    const seq_clip_t *c = clip();
    chosen(&s, &p);
    m->pat_list = lists_on();
    m->pat_list_count = 0;
    m->pat_list_sel = m->pat_list_play = -1;
    m->pat_list_total = 0;
    m->pat_list_first = 0;
    m->pat_list_note = "";
    if (!m->pat_list) return;
    int total = list_total(), sel = list_find(), play = -1;
    if (sel >= 0) list_ev = c->events[sel];             /* the one after a deleted one is chosen now */
    for (uint32_t i = 0; here && c && i < c->count && c->events[i].tick <= at; i++) if (listed(&c->events[i])) play = (int)i;
    if (sel >= 0) list_scroll_to(list_rank(sel));      /* the chosen one is always in sight */
    list_clamp();
    m->pat_list_total = total;
    m->pat_list_first = list_top;
    for (uint32_t i = 0, row = 0; c && i < c->count && m->pat_list_count < UI_LIST_ROWS; i++) {
        if (!listed(&c->events[i]) || row++ < (uint32_t)list_top) continue;
        if ((int)i == sel)  m->pat_list_sel = m->pat_list_count;
        if ((int)i == play) m->pat_list_play = m->pat_list_count;
        list_row(&m->pat_list_rows[m->pat_list_count++], &c->events[i]);
    }
    if (total) return;
    if (p >= app_song()->part_count) m->pat_list_note = "This part is empty: INSERT makes it, with a note";
    else if (c == 0)                 m->pat_list_note = "No pattern here: INSERT makes one, or MENU, New pattern";
    else if (list_filter)            m->pat_list_note = "Nothing of this kind: FILTER shows the others";
    else                             m->pat_list_note = "No events yet: INSERT adds one of TYPE";
}

/* ---- JOB: the same change to a range of bars ------------------------------------- */

/* VALUE and STRENGTH mean something else in each job: label, range, what it begins with.
 * Percents go in steps of 5. NULL = not used. */
static struct {
    const char *value_label, *strength_label;
    int16_t     value_min, value_max, strength_min, strength_max;
    int16_t     value, strength;
    const char *help;
} jobs[JOB_COUNT] = {
    [JOB_QUANTIZE]  = { "VALUE", "STRENGTH", 1, 6, 0, 20, 4, 20, "moves the notes to the grid VALUE, with STRENGTH under 100% only a part of the way" },
    [JOB_HUMANIZE]  = { "TIMING", "VELOCITY", 0, 60, 0, 40, 10, 10, "moves each note by up to TIMING ticks and VELOCITY, each time in another way" },
    [JOB_TRANSPOSE] = { "VALUE", 0, -48, 48, 0, 0, 12, 0, "moves the notes by VALUE semitones; with PARTS: all it leaves the drums alone" },
    [JOB_VELOCITY]  = { "VALUE", "SCALE", -100, 100, 1, 40, 10, 20, "velocity x SCALE + VALUE" },
    [JOB_GATE]      = { "LENGTH", "SCALE", 0, GATES, 1, 40, 0, 16, "the length of the notes: LENGTH, or as it is, x SCALE" },
    [JOB_COPY]      = { "TIMES", 0, 1, 16, 0, 0, 1, 0, "puts a copy of the bars at TARGET, in place of what is there; the pattern may grow" },
    [JOB_INSERT]    = { 0, 0, 0, 0, 0, 0, 0, 0, "puts as many empty bars before FROM; the pattern grows" },
    [JOB_DELETE]    = { 0, 0, 0, 0, 0, 0, 0, 0, "takes the bars out; what comes after them moves forward, the pattern gets shorter" },
    [JOB_SHIFT]     = { "STEPS", "UNIT", -32, 32, 0, 5, 1, 2, "moves everything by STEPS of UNIT; what leaves the bars comes in on the other side" },
    [JOB_CLEAR]     = { "WHAT", 0, 0, 2, 0, 0, 0, 0, "empties the bars, the pattern stays as long as it is" },
    [JOB_CRESCENDO] = { "START", "END", 1, 40, 1, 40, 10, 22, "velocity x START at the beginning of the range, changing to x END at its end" },
    [JOB_EXTRACT]   = { "MODE", 0, 0, 1, 0, 0, 0, 0, "takes the notes into the pattern of the part TARGET, for example one drum" },
};
static const char *const unit_name[6] = { "1 tick", "1/32", "1/16", "1/8", "1/4", "1 bar" };
static const char *const clear_name[3] = { "everything", "notes", "controllers" };
static const char *const extract_name[2] = { "move", "copy" };

static uint32_t unit_ticks(int i)
{
    static const uint16_t t[5] = { 1u, SEQ_PPQN / 8u, SEQ_PPQN / 4u, SEQ_PPQN / 2u, SEQ_PPQN };
    return i < 5 ? t[i] : bar();
}

bool pattern_jobs(void) { return view == UI_PV_JOB; }

static bool for_all(void) { return job.all && job.kind != JOB_EXTRACT; }

static bool job_part(uint8_t part)              /* is this part changed? */
{
    uint8_t s, p;
    chosen(&s, &p);
    if (!for_all()) return part == p;
    return part < app_song()->part_count && !(job.kind == JOB_TRANSPOSE && drums(part));
}

static int job_bars(void)                       /* of the longest pattern */
{
    uint8_t s, p;
    int n = 1;
    chosen(&s, &p);
    for (uint8_t i = 0; i < app_song()->part_count; i++) {
        const seq_clip_t *c = clip_at(s, i);
        if (c && job_part(i) && bars_of(c) > n) n = bars_of(c);
    }
    return n;
}

static void job_check(void)                     /* the pattern may have become shorter */
{
    uint8_t s, p;
    int n = job_bars();
    chosen(&s, &p);
    if (job.last >= n || job.last < 0) job.last = n - 1;
    if (job.first > job.last) job.first = job.last;
    if (job.part >= app_song()->part_count || job.part == p) job.part = p == 0u ? 1u : 0u;
}

static int job_target(void)                     /* the bar COPY goes to */
{
    return job.bar >= 0 ? job.bar : job.last + 1 < (int)SEQ_MAX_BARS ? job.last + 1 : (int)SEQ_MAX_BARS - 1;
}

static int find_job_notes(void)                 /* for DRUMS: those in the pattern */
{
    bool used[128] = { false };
    const seq_clip_t *c = clip();
    int n = 0;
    for (uint32_t i = 0; c && i < c->count; i++) if (is_note(&c->events[i])) used[c->events[i].d1 & 127u] = true;
    if (job.note >= 0) used[job.note] = true;
    for (int i = 0; i < 128; i++) if (used[i]) job_notes[n++] = (uint8_t)i;
    return n;
}

static clip_job_t job_setup(void)
{
    int v = jobs[job.kind].value, g = jobs[job.kind].strength;
    clip_job_t j = { (job_kind_t)job.kind, (uint32_t)job.first * bar(), ((uint32_t)job.last + 1u) * bar(), job.note, v, 5 * g,
                     (uint32_t)job_target() * bar(), job.seed };
    switch (job.kind) {
    case JOB_QUANTIZE:  j.value = grids[v].ticks; break;
    case JOB_HUMANIZE:  j.strength = g; break;
    case JOB_GATE:      j.value = v ? gates[v - 1].ticks : 0; break;
    case JOB_SHIFT:     j.value = v * (int32_t)unit_ticks(g); break;
    case JOB_CRESCENDO: j.value = 5 * v; break;
    default:            break;
    }
    return j;
}

void pattern_job_range(int from, int to)
{
    pattern_view(UI_PV_JOB);
    job.first = from;
    job.last = to;
    job.all = false;
    job_check();
}

void pattern_job(int i)
{
    if (i < 0 || i >= JOB_COUNT) return;
    job.kind = i;
    job_check();
}

void pattern_job_move(int dx, int dy)
{
    int x = job.kind % 4 + dx, y = job.kind / 4 + dy;
    if (x >= 0 && x < 4 && y >= 0 && y < JOB_COUNT / 4) pattern_job(y * 4 + x);
}

static bool extract(const clip_job_t *j, const seq_clip_t *c, uint8_t s, job_result_t *r)
{
    const seq_clip_t *into = clip_at(s, job.part);
    if (job.part >= app_song()->part_count) { app_say("EXTRACT: there is no other part"); return false; }
    if (into && (j->to < c->length ? j->to : c->length) > into->length) {
        app_say("EXTRACT: the pattern of %s is shorter", seq_part_name(app_song(), job.part));
        return false;
    }
    seq_event_t *out = edit_clip_space(c->count + (into ? into->count : 0u));
    if (out == 0) { app_say("EXTRACT: %s", edit_error()); return false; }
    *r = clip_job_merge(j, c, into, out);
    const seq_clip_t *made = edit_clip_done(r->count, r->length);
    if (made == 0) { app_say("EXTRACT: %s", edit_error()); return false; }
    edit_batch(job.part, made);
    if (j->value) return true;                  /* copy */
    clip_job_t clear = *j;
    clear.kind = JOB_CLEAR;
    clear.value = 1;
    out = edit_clip_space(c->count);
    job_result_t rest = { 0u, c->length, 0u, 0u };
    if (out) rest = clip_job_run(&clear, c, out);
    made = out ? edit_clip_done(rest.count, rest.length) : 0;
    if (made == 0) { app_say("EXTRACT: %s", edit_error()); return false; }
    uint8_t p;
    chosen(&s, &p);
    edit_batch(p, made);
    return true;
}

static bool job_one(const clip_job_t *j, const seq_clip_t *c, uint8_t part, job_result_t *r)
{
    const char *name = ui_job_name[job.kind];
    uint32_t range = (j->to < c->length ? j->to : c->length) - j->from, longest = SEQ_MAX_BARS * bar();
    if ((job.kind == JOB_INSERT && c->length + (j->to - j->from) > longest)
        || (job.kind == JOB_COPY && j->target + range * (uint32_t)j->value > longest)) {
        app_say("%s: %s would be longer than %u bars", name, seq_part_name(app_song(), part), SEQ_MAX_BARS);
        return false;
    }
    if (job.kind == JOB_DELETE && range >= c->length) {
        app_say("DELETE: nothing would be left of %s, use CLEAR", seq_part_name(app_song(), part));
        return false;
    }
    seq_event_t *out = edit_clip_space(clip_job_room(j, c));
    if (out == 0) { app_say("%s: %s", name, edit_error()); return false; }
    *r = clip_job_run(j, c, out);
    if (r->changed == 0u && r->length == c->length) return true;
    const seq_clip_t *made = edit_clip_done(r->count, r->length);
    if (made == 0) { app_say("%s: %s", name, edit_error()); return false; }
    edit_batch(part, made);
    return true;
}

static bool job_execute(void)
{
    uint8_t s, p;
    uint32_t changed = 0u, left = 0u;
    bool any = false, there = false;
    const char *name = ui_job_name[job.kind];
    follow_choice();
    job_check();
    if (!may_edit()) return false;
    chosen(&s, &p);
    clip_job_t j = job_setup();
    edit_batch_begin();
    for (uint8_t i = 0; i < app_song()->part_count; i++) {
        const seq_clip_t *c = clip_at(s, i);
        job_result_t r = { 0u, 0u, 0u, 0u };
        if (c == 0 || !job_part(i)) continue;
        there = true;
        if (j.from >= c->length) continue;
        j.seed++;
        if (!(job.kind == JOB_EXTRACT ? extract(&j, c, s, &r) : job_one(&j, c, i, &r))) { edit_batch_begin(); return false; }
        if (r.changed != 0u || (job.kind != JOB_EXTRACT && r.length != c->length)) any = true;
        changed += r.changed;
        left += r.left;
    }
    if (!there) { app_say("%s: there is no pattern here", name); return false; }
    if (!any) {
        edit_batch_begin();
        if (left) app_say("%s: the notes would be too high or too low", name);
        else      app_say("%s: nothing to change there", name);
        return false;
    }
    char what[16];
    snprintf(what, sizeof what, "%s", name);
    if (!edit_batch_done(s, what, for_all() ? seq_section_name(app_song(), s) : place(s, p))) { app_say("%s: %s", name, edit_error()); return false; }
    last.field = -1;
    job.seed += 100u;
    app_edited();
    job_check();
    if (job.kind == JOB_INSERT || job.kind == JOB_DELETE) app_say("%s: %d bar%s, %s", name, (int)((j.to - j.from) / bar()), j.to - j.from > bar() ? "s" : "", for_all() ? "all parts" : place(s, p));
    else if (left)  app_say("%s: %lu changed, %lu would be too high or too low", name, (unsigned long)changed, (unsigned long)left);
    else            app_say("%s: %lu change%s, %s", name, (unsigned long)changed, changed == 1u ? "" : "s", for_all() ? "all parts" : place(s, p));
    return true;
}

void pattern_execute(void)          /* EXECUTE blinks: DONE, or NOT DONE */
{
    job_flash = job_execute() ? 1 : 2;
    job_flash_at = board_millis();
}

/* the fields */
static int job_values(field_t f)
{
    switch (f) {
    case F_JOB:          return JOB_COUNT;
    case F_JOB_FROM:
    case F_JOB_TO:       return job_bars();
    case F_JOB_PARTS:    return 2;
    case F_JOB_NOTES:    return find_job_notes() + 1;
    case F_JOB_VALUE:    return jobs[job.kind].value_max - jobs[job.kind].value_min + 1;
    case F_JOB_STRENGTH: return jobs[job.kind].strength_max - jobs[job.kind].strength_min + 1;
    case F_JOB_TARGET:   return job.kind == JOB_EXTRACT ? app_song()->part_count : (int)SEQ_MAX_BARS;
    default:             return 0;
    }
}

static int job_value(field_t f)
{
    job_check();
    switch (f) {
    case F_JOB:          return job.kind;
    case F_JOB_FROM:     return job.first;
    case F_JOB_TO:       return job.last;
    case F_JOB_PARTS:    return job.all;
    case F_JOB_NOTES: {
        int n = find_job_notes();
        for (int i = 0; i < n; i++) if (job_notes[i] == job.note) return i + 1;
        return 0;
    }
    case F_JOB_VALUE:    return jobs[job.kind].value - jobs[job.kind].value_min;
    case F_JOB_STRENGTH: return jobs[job.kind].strength - jobs[job.kind].strength_min;
    case F_JOB_TARGET:   return job.kind == JOB_EXTRACT ? job.part : job_target();
    default:             return 0;
    }
}

static void set_job_value(field_t f, int v)
{
    uint8_t s, p;
    chosen(&s, &p);
    switch (f) {
    case F_JOB:          pattern_job(v); break;
    case F_JOB_FROM:     job.first = v; if (job.last < v) job.last = v; break;
    case F_JOB_TO:       job.last = v; if (job.first > v) job.first = v; break;
    case F_JOB_PARTS:    job.all = v != 0; break;
    case F_JOB_NOTES:    (void)find_job_notes(); job.note = v ? job_notes[v - 1] : -1; break;
    case F_JOB_VALUE:    jobs[job.kind].value = (int16_t)(v + jobs[job.kind].value_min); break;
    case F_JOB_STRENGTH: jobs[job.kind].strength = (int16_t)(v + jobs[job.kind].strength_min); break;
    case F_JOB_TARGET:
        if (job.kind != JOB_EXTRACT) { job.bar = v; break; }
        if (v == p) v += v > job.part ? 1 : -1;             /* not to itself */
        if (v >= 0 && v < app_song()->part_count) job.part = (uint8_t)v;
        break;
    default: break;
    }
    job_check();
}

static const char *job_text(field_t f, int i)   /* value i of the field */
{
    static char t[SEQ_MAX_BARS + 64u][16];       /* numbers, also for a list */
    char *b = t[(unsigned)i % (sizeof t / sizeof t[0])];
    const size_t n = sizeof t[0];
    int v = i + jobs[job.kind].value_min, g = i + jobs[job.kind].strength_min;
    switch (f) {
    case F_JOB:       return ui_job_name[i];
    case F_JOB_PARTS: return i ? "all" : "this one";
    case F_JOB_NOTES: (void)find_job_notes(); return i ? voice_name(job_notes[i - 1]) : "all";
    case F_JOB_FROM:
    case F_JOB_TO:    snprintf(b, n, "%d", i + 1); return b;
    case F_JOB_TARGET:
        if (job.kind == JOB_EXTRACT) return seq_part_name(app_song(), (uint8_t)i);
        snprintf(b, n, "bar %d", i + 1);
        return b;
    case F_JOB_VALUE:
        switch (job.kind) {
        case JOB_QUANTIZE:  return grids[v].name;
        case JOB_GATE:      return v ? gates[v - 1].name : "as it is";
        case JOB_CLEAR:     return clear_name[v];
        case JOB_EXTRACT:   return extract_name[v];
        case JOB_HUMANIZE:  snprintf(b, n, "±%d t", v); return b;
        case JOB_COPY:      snprintf(b, n, "%dx", v); return b;
        case JOB_CRESCENDO: snprintf(b, n, "%d%%", 5 * v); return b;
        default:            snprintf(b, n, "%+d", v); return b;
        }
    case F_JOB_STRENGTH:
        if (job.kind == JOB_SHIFT)         return unit_name[g];
        if (job.kind == JOB_HUMANIZE)      snprintf(b, n, "±%d", g);
        else                               snprintf(b, n, "%d%%", 5 * g);
        return b;
    default: return "";
    }
}

static int job_choices(field_t f)               /* those that have a list */
{
    bool list = f == F_JOB || f == F_JOB_PARTS || f == F_JOB_NOTES
        || (f == F_JOB_TARGET && job.kind == JOB_EXTRACT) || (f == F_JOB_STRENGTH && job.kind == JOB_SHIFT)
        || (f == F_JOB_VALUE && (job.kind == JOB_QUANTIZE || job.kind == JOB_GATE || job.kind == JOB_CLEAR || job.kind == JOB_EXTRACT));
    return list ? job_values(f) : 0;
}

static bool job_uses(field_t f)
{
    switch (f) {
    case F_JOB_PARTS:    return job.kind != JOB_EXTRACT;
    case F_JOB_NOTES:    return job.kind != JOB_INSERT && job.kind != JOB_DELETE;
    case F_JOB_VALUE:    return jobs[job.kind].value_label != 0;
    case F_JOB_STRENGTH: return jobs[job.kind].strength_label != 0;
    case F_JOB_TARGET:   return job.kind == JOB_COPY || job.kind == JOB_EXTRACT;
    default:             return true;
    }
}

static const char *job_label(field_t f)
{
    uint8_t s, p;
    chosen(&s, &p);
    if (f == F_JOB_VALUE && jobs[job.kind].value_label)       return jobs[job.kind].value_label;
    if (f == F_JOB_STRENGTH && jobs[job.kind].strength_label) return jobs[job.kind].strength_label;
    if (f == F_JOB_NOTES && !drums(p))                        return "NOTES";
    return 0;
}

static void job_model(ui_model_t *m)
{
    static struct { uint32_t serial, notes, patterns; uint8_t s, p; clip_job_t j; bool all; } had, now;
    uint8_t s, p;
    m->job = -1;
    if (!pattern_jobs()) return;
    job_check();
    chosen(&s, &p);
    m->job = job.kind;
    if (job_flash && (uint32_t)(board_millis() - job_flash_at) >= FLASH_MS) job_flash = 0;
    m->job_flash = job_flash;
    m->job_help = jobs[job.kind].help;
    char *b = m->job_scope;
    size_t n = sizeof m->job_scope;
    int len = snprintf(b, n, "%.24s, bar%s %d", for_all() ? "all parts" : place(s, p), job.first == job.last ? "" : "s", job.first + 1);
    if (job.first != job.last && len > 0 && (size_t)len < n) (void)snprintf(b + len, n - (size_t)len, "–%d", job.last + 1);

    memset(&now, 0, sizeof now);
    now.serial = serial;
    now.s = s;
    now.p = p;
    now.j = job_setup();
    now.all = for_all();
    if (had.serial != now.serial || had.s != s || had.p != p || had.all != now.all || had.j.kind != now.j.kind
        || had.j.from != now.j.from || had.j.to != now.j.to || had.j.note != now.j.note) {
        for (uint8_t i = 0; i < app_song()->part_count; i++) {
            const seq_clip_t *c = clip_at(s, i);
            if (c == 0 || !job_part(i)) continue;
            now.patterns++;
            now.notes += clip_job_notes(&now.j, c);
        }
        had = now;
    }
    if (had.patterns == 0u)  snprintf(m->job_count, sizeof m->job_count, "there is no pattern here");
    else if (had.patterns > 1u) snprintf(m->job_count, sizeof m->job_count, "%lu notes in %lu patterns", (unsigned long)had.notes, (unsigned long)had.patterns);
    else                     snprintf(m->job_count, sizeof m->job_count, "%lu note%s in the range", (unsigned long)had.notes, had.notes == 1u ? "" : "s");
}

/* ---- values ---------------------------------------------------------------------- */

static int row(void) { return view == UI_PV_RECORD ? 1 : view == UI_PV_STEPS ? 2 : view == UI_PV_JOB ? 3 : view == UI_PV_LIST ? 4 : 0; }
static bool step_unused(field_t f) { return mode == 2 && (f == F_COUNT || f == F_QUANT || f == F_PUNCH_IN || f == F_PUNCH_OUT); }
static field_t field(int c) { field_t f = rows[row()][c].f; return job_uses(f) && list_uses(f) && !step_unused(f) && (f != F_PUNCH_OUT || punch_in) ? f : F_UNUSED; }
static bool of_list(field_t f) { return f >= F_TYPE && f <= F_STEP; }
static bool dead(field_t f) { return f == F_LATER || f == F_UNUSED; }

/* ---- PLAY FX of the part: QUANTIZE and SWING while playing, the notes stay as they are ---- */

static int play_quant(const seq_part_t *pt)
{
    for (int i = 1; i < GRIDS; i++) if (grids[i].ticks == pt->quantize) return i;
    return 0;
}

static void set_fx(field_t f, int v)
{
    static struct { field_t f; uint8_t part; uint32_t at; } fx_last;
    uint8_t s, p;
    chosen(&s, &p);
    if (p >= app_song()->part_count) { app_say("%s: select a part", f == F_SWING ? "SWING" : "QUANTIZE"); return; }
    seq_part_t pt = app_song()->parts[p];
    if (f == F_SWING) pt.swing = (uint8_t)(v ? 50 + v : 0);
    else              pt.quantize = grids[v].ticks;
    const char *name = seq_part_name(app_song(), p);
    if (memcmp(&pt, &app_song()->parts[p], sizeof pt) != 0) {
        uint32_t now = board_millis();
        edit_join(fx_last.f == f && fx_last.part == p && (uint32_t)(now - fx_last.at) < JOIN_MS);
        bool ok = edit_set_part(p, &pt, f == F_SWING ? "swing of" : "quantize of");
        edit_join(false);
        if (!ok) { app_say("%s: %s", f == F_SWING ? "SWING" : "QUANTIZE", edit_error()); return; }
        fx_last.f = f;
        fx_last.part = p;
        fx_last.at = now;
        app_edited();
    }
    if (f == F_SWING) {
        if (pt.swing) app_say("SWING: %d%% on %s, %s; the notes stay as they are", pt.swing, pt.quantize ? grids[play_quant(&pt)].name : "1/16", name);
        else          app_say("SWING: off, %s", name);
    } else if (pt.quantize) app_say("QUANTIZE: %s plays on %s; the notes stay as they are, JOB writes it", name, grids[v].name);
    else                    app_say("QUANTIZE: off, %s plays as recorded", name);
}
static bool of_job(field_t f) { return f >= F_JOB && f <= F_JOB_TARGET; }

static const char *label(int c)
{
    uint8_t s, p;
    chosen(&s, &p);
    if (field(c) == F_VOICE && !drums(p)) return "VOICE";
    field_t f = rows[row()][c].f;
    const char *t = of_job(f) ? job_label(f) : of_list(f) ? list_label(f) : 0;
    return t ? t : rows[row()][c].label;
}

void pattern_view(int v)
{
    if (v == UI_PV_REC) { pattern_record(); return; }
    follow_choice();
    uint32_t from = (uint32_t)page * span();
    bool was_list = lists_on();
    view = v;
    if (v == UI_PV_RECORD || v == UI_PV_JOB || v == notes_view) return;
    notes_view = v;
    if (v == UI_PV_LIST) { list_from_cursor(); return; }        /* the note of the cursor is chosen there */
    if (!was_list) set_page((int)(from / span()));
    show_cursor();                              /* it stays on the same note */
}

int pattern_click_mode(void)
{
    seq_click_t c;
    seq_engine_get_click(&c);
    return c.enabled ? 1 : rec_click ? 0 : 2;
}

void pattern_set_click_mode(int v)
{
    if (v != pattern_click_mode()) app_unsaved();
    rec_click = v == 0;
    seq_engine_set_record_click(rec_click);
    app_set_click(v == 1);
    app_say("CLICK: %s", v == 0 ? "only while recording" : pattern_click_name[v]);
}

int pattern_count_in(void) { return count_in; }

void pattern_set_count_in(int v)
{
    if (v != count_in) app_unsaved();
    count_in = v;
    app_say("COUNT-IN: %s", pattern_count_name[v]);
}

void pattern_get_click(project_settings_t *s)
{
    seq_engine_get_click(&s->click);
    s->count_in = (uint8_t)count_in;
    s->rec_click = rec_click;
    s->click_set = true;
}

void pattern_use_click(const project_settings_t *s)
{
    seq_engine_set_click(&s->click);
    count_in = s->count_in;
    rec_click = s->rec_click;
    seq_engine_set_record_click(rec_click);
}

static void set_length(int bars)
{
    uint8_t s, p;
    chosen(&s, &p);
    const seq_clip_t *c = clip_at(s, p);
    if (bars < 1) bars = 1;
    if (bars > (int)SEQ_MAX_BARS) bars = (int)SEQ_MAX_BARS;
    if (rec.state == REC_ON) { app_say("LENGTH: end recording first"); return; }
    if (c == 0) {
        new_bars = bars;
        app_say("A new pattern will have %d bar%s", bars, bars == 1 ? "" : "s");
        if (rec.state == REC_ARMED) (void)arm(s, p);
        return;
    }
    /* turning back brings the notes back: always cut the pattern it began with */
    if (last.field != F_LENGTH || last.made != c) last.source = c;
    const seq_clip_t *from = last.source;
    uint32_t length = (uint32_t)bars * bar(), n = 0u, lost = 0u;
    if (length != c->length) {
        while (n < from->count && from->events[n].tick < length) n++;
        for (uint32_t i = n; i < from->count; i++) if (is_note(&from->events[i])) lost++;
        edit_keep_clip(1u, from);
        seq_event_t *e = edit_clip_space(n);
        if (e != 0 && n != 0u) memcpy(e, from->events, n * sizeof *e);
        const seq_clip_t *made = e != 0 ? edit_clip_done(n, length) : 0;
        uint32_t now = board_millis();
        if (last.field == F_LENGTH && last.made == c && (uint32_t)(now - last.at) < JOIN_MS) edit_join(true);
        if (made == 0 || !edit_set_pattern(s, p, made, "length of")) { app_say("LENGTH: %s", edit_error()); return; }
        last.field = F_LENGTH;
        last.made = made;
        last.version = app_song();
        last.at = now;
        app_edited();
    }
    if (lost) app_say("%s: %d bar%s, %lu note%s cut off", place(s, p), bars, bars == 1 ? "" : "s", (unsigned long)lost, lost == 1u ? "" : "s");
    else      app_say("%s: %d bar%s", place(s, p), bars, bars == 1 ? "" : "s");
}

/* PUNCH IN: 0 = off, or a bar; PUNCH OUT: the last bar REC takes, from 0 */
static void set_punch(field_t f, int v)
{
    int in, out;
    if (rec.state == REC_ON) { app_say("PUNCH: end recording first"); return; }
    if (f == F_PUNCH_IN) {
        bool was = punch_bars(clip(), &in, &out);
        punch_in = v;
        if (v && (!was || out < v)) punch_out = v;          /* one bar to begin with */
        else if (v && was)          punch_out = out;
    } else {
        punch_out = v + 1 < punch_in ? punch_in : v + 1;
    }
    const char *bars = punch_name(clip());
    if (!punch_bars(clip(), &in, &out)) app_say("PUNCH: off, REC takes the whole pattern");
    else app_say("PUNCH: REC takes only %s, the rest stays as it is", bars + 2);
}

static int value(field_t f)
{
    uint8_t s, p;
    if (of_job(f)) return job_value(f);
    if (of_list(f)) return list_value(f);
    chosen(&s, &p);
    switch (f) {
    case F_MODE:     return mode;
    case F_COUNT:    return count_in;
    case F_QUANT:    return quant;
    case F_VELOCITY: return velocity;
    case F_CLICK:    return pattern_click_mode();
    case F_VIEW:     return zoom;
    case F_BAR:      return page;
    case F_LENGTH:   return bars_of(clip()) - 1;
    case F_PUNCH_IN: { int in, out; return punch_bars(clip(), &in, &out) ? in : 0; }
    case F_PUNCH_OUT: { int in, out; return punch_bars(clip(), &in, &out) ? out - 1 : 0; }
    case F_PART:     return p;
    case F_NOTE: case F_POSITION: case F_GATE: case F_STRENGTH:
        if (marks_on() && mark_ref()) {
            const seq_event_t *r = mark_ref();
            return f == F_NOTE ? r->d1 : f == F_POSITION ? (int)(r->tick / grid()) : f == F_GATE ? gate_at_most(r->gate) : r->d2 - 1;
        }
        if (f == F_NOTE) return cur_note;
        if (f == F_POSITION) return (int)(cell() / grid());
        if (f == F_GATE) return gate_at_most(gate_now());
        { int i = under(); return (i < 0 ? new_velocity : clip()->events[i].d2) - 1; }
    case F_GRID:     return grid_sel - 1;
    case F_PLAY_QUANT: return p < app_song()->part_count ? play_quant(&app_song()->parts[p]) : 0;
    case F_SWING:    return p < app_song()->part_count && app_song()->parts[p].swing > 50u ? app_song()->parts[p].swing - 50 : 0;
    case F_VOICE:    find_voices(); return voice_of(cur_note);
    case F_VOICE_NOTE: return cur_note;
    case F_ACCENT:   return accent - 1;
    case F_SECTION: {
        uint8_t order[SEQ_MAX_SECTIONS];
        seq_section_order(app_song(), order);
        int i = 0;
        while (i < app_song()->section_count - 1 && order[i] != s) i++;
        return i;
    }
    default:         return 0;
    }
}

static int values(field_t f)
{
    if (of_job(f)) return job_values(f);
    if (of_list(f)) return list_values(f);
    switch (f) {
    case F_MODE:     return 3;
    case F_COUNT:    return 3;
    case F_QUANT:    return GRIDS;
    case F_VELOCITY: return 128;
    case F_CLICK:    return 3;
    case F_VIEW:     return 4;
    case F_BAR:      return pages();
    case F_LENGTH:   return (int)SEQ_MAX_BARS;
    case F_PUNCH_IN: return bars_of(clip()) + 1;
    case F_PUNCH_OUT: return bars_of(clip());
    case F_PART:     return app_song()->part_count;
    case F_NOTE:     return 128;
    case F_POSITION: return (int)((length_of(clip()) + grid() - 1u) / grid());
    case F_GATE:     return GATES;
    case F_STRENGTH: case F_ACCENT: return 127;
    case F_VOICE:    find_voices(); return voices;
    case F_VOICE_NOTE: return 128;
    case F_GRID:     return GRIDS - 1;
    case F_PLAY_QUANT: return GRIDS;
    case F_SWING:    return 26;
    case F_SECTION:  return app_song()->section_count;
    default:         return 0;
    }
}

static void set_value(field_t f, int v)
{
    uint8_t s, p;
    int n = values(f);
    chosen(&s, &p);
    if (v < 0) v = 0;
    if (v >= n) v = n - 1;
    if (of_job(f)) { set_job_value(f, v); return; }
    switch (f) {
    case F_TYPE: case F_EV_POS: case F_EV_D1: case F_EV_D2: case F_EV_GATE:
        set_event(f, v);
        break;
    case F_FILTER:
        list_filter = v;
        if (list_find() >= 0) list_choose(list_find(), false);
        app_say(v ? "FILTER: only %s" : "FILTER: %s events", filter_name[v]);
        break;
    case F_STEP:     list_step = v; app_say("STEP: POSITION and LENGTH move by %s", list_steps[v].name); break;
    case F_MODE:
        mode = v;
        app_say(v == 2 ? "MODE: Step, REC puts each key at the cursor with LENGTH, then GRID moves it"
                : v ? "MODE: Replace, the old notes go away in the first pass" : "MODE: Overdub, new notes join the old ones");
        break;
    case F_COUNT:    pattern_set_count_in(v); break;
    case F_QUANT:    quant = v; app_say("INPUT QUANTIZE: %s", grids[v].name); break;
    case F_VELOCITY:
        velocity = v;
        if (v) app_say("VELOCITY: all notes get %d", v);
        else   app_say("VELOCITY: as played");
        break;
    case F_CLICK:
        pattern_set_click_mode(v);
        break;
    case F_VIEW: {
        if (steps_on()) { app_say("VIEW is for ROLL, in STEPS choose GRID"); break; }
        uint32_t from = (uint32_t)page * span();
        zoom = v;
        look((int)(from / span()));
        break;
    }
    case F_BAR:      look(v); break;
    case F_LENGTH:   set_length(v + 1); break;
    case F_PUNCH_IN: case F_PUNCH_OUT: set_punch(f, v); break;
    case F_PART:     sections_choose_pattern(s, (uint8_t)v); break;
    case F_NOTE: case F_POSITION: case F_GATE: case F_STRENGTH:
        set_note(f, v);
        break;
    case F_PLAY_QUANT: case F_SWING: set_fx(f, v); break;
    case F_GRID:
        grid_sel = v + 1;
        if (steps_on()) show_cursor();
        break;
    case F_VOICE:    choose_voice(v); hear(cur_note, new_velocity); break;
    case F_VOICE_NOTE:
        cur_note = v;
        find_voices();
        hear(cur_note, new_velocity);
        break;
    case F_ACCENT:   accent = v + 1; app_say("ACCENT: %d, hold a step to accent it", accent); break;
    case F_SECTION: {
        uint8_t order[SEQ_MAX_SECTIONS];
        seq_section_order(app_song(), order);
        sections_choose_pattern(order[v], p);
        break;
    }
    default: break;
    }
    /* for the recording that is ready to start; one that goes on keeps its values */
    if ((rec.state == REC_ARMED && (f == F_MODE || f == F_QUANT || f == F_VELOCITY || f == F_PUNCH_IN || f == F_PUNCH_OUT))
        || (rec.state == REC_STEP && f == F_MODE)) (void)arm(rec.section, rec.part);
}

void pattern_param(int c)
{
    if (field(c) == F_LATER) { app_say("%s: Coming soon", label(c)); return; }
    if (dead(field(c)) && pattern_lists()) {
        int i = list_find();
        if (i < 0) app_say("%s: there is no event, INSERT makes one", label(c));
        else       app_say("%s: a %s has none", label(c), kind_name[kind_of(&clip()->events[i])]);
        return;
    }
    if (dead(field(c)) && step_unused(rows[row()][c].f)) { app_say("%s: Step mode does not use it, GRID moves the cursor", label(c)); return; }
    if (dead(field(c)) && rows[row()][c].f == F_PUNCH_OUT) { app_say("PUNCH OUT: set PUNCH IN first, then REC takes only those bars"); return; }
    if (dead(field(c)))      { app_say("%s: not used by %s", label(c), ui_job_name[job.kind]); return; }
    column[row()] = c;
    if (pattern_lists() && c <= 4) app_say("%s: change it with + and −, knob %d, or drag the field", label(c), c + 1);
    else if (pattern_choices(c)) app_say("%s: hold to choose from a list, or drag up or down", label(c));
    else                    app_say("%s: drag up or down to change it", label(c));
}

void pattern_next_param(int dir)
{
    int c = column[row()];
    do c = (c + 8 + dir) % 8; while (dead(field(c)));
    column[row()] = c;
}

void pattern_change(int c, int steps, value_source_t from)
{
    if (c < 0) c = column[row()];
    field_t f = field(c);
    if (dead(f)) { pattern_param(c); return; }
    column[row()] = c;
    int n = values(f), div = from == VALUE_KEY || n > 16 ? 1 : from == VALUE_KNOB ? 4 : 3;      /* lists go slower */
    if (turn.field != (int)f || turn.from != from || (turn.sum > 0) != (steps > 0)) turn.sum = 0;
    turn.field = (int)f;
    turn.from = from;
    turn.sum += steps;
    int d = turn.sum / div;
    turn.sum -= d * div;
    if (d == 0) return;
    follow_choice();
    if (f == F_GATE && d < 0 && gates[value(f)].ticks < gate_now()) d++;        /* down from between two of the list */
    set_value(f, value(f) + d);
}

int pattern_choices(int c)
{
    field_t f = field(c);
    if (dead(f))   return 0;
    if (of_job(f)) return job_choices(f);
    if (of_list(f)) return f == F_TYPE || f == F_FILTER || f == F_STEP ? values(f) : 0;
    return f == F_SWING || f == F_NOTE || f == F_VOICE_NOTE || f == F_ACCENT || f == F_POSITION || f == F_STRENGTH || f == F_VELOCITY || f == F_LENGTH || f == F_BAR || f == F_PUNCH_IN || f == F_PUNCH_OUT ? 0 : values(f);
}

void pattern_choice(int c, int i, ui_menu_item_t *item)
{
    field_t f = field(c);
    memset(item, 0, sizeof *item);
    item->now = i == value(f);
    if (of_job(f)) { item->name = job_text(f, i); return; }
    switch (f) {
    case F_MODE:  item->name = mode_name[i]; break;
    case F_COUNT: item->name = pattern_count_name[i]; break;
    case F_QUANT: item->name = grids[i].name; break;
    case F_CLICK: item->name = pattern_click_name[i]; break;
    case F_VIEW:  item->name = view_name[i]; break;
    case F_GATE:  item->name = gates[i].name; item->now = gates[i].ticks == gate_now(); break;
    case F_VOICE: item->name = voice_name(voice[i]); break;
    case F_GRID:  item->name = grids[i + 1].name; break;
    case F_PLAY_QUANT: item->name = i ? grids[i].name : "off"; break;
    case F_PART:  item->name = seq_part_name(app_song(), (uint8_t)i); break;
    case F_TYPE:  item->name = kind_name[i]; break;
    case F_FILTER: item->name = filter_name[i]; break;
    case F_STEP:  item->name = list_steps[i].name; break;
    case F_SECTION: {
        uint8_t order[SEQ_MAX_SECTIONS];
        seq_section_order(app_song(), order);
        item->name = seq_section_name(app_song(), order[i]);
        break;
    }
    default: item->name = ""; break;
    }
}

void pattern_choose(int c, int i)
{
    column[row()] = c;
    follow_choice();
    set_value(field(c), i);
}

const char *pattern_choice_title(int c) { return label(c); }

/* ---- the screen --------------------------------------------------------------------- */

static void text(char *b, size_t n, field_t f)
{
    const seq_clip_t *c = clip();
    uint8_t s, p;
    if (of_job(f)) { snprintf(b, n, "%s", job_text(f, value(f))); return; }
    if (of_list(f)) { list_text(b, n, f); return; }
    chosen(&s, &p);
    switch (f) {
    case F_MODE:     snprintf(b, n, "%s", mode_name[mode]); break;
    case F_COUNT:    snprintf(b, n, "%s", pattern_count_name[count_in]); break;
    case F_QUANT:    snprintf(b, n, "%s", grids[quant].name); break;
    case F_VELOCITY: if (velocity) snprintf(b, n, "%d", velocity); else snprintf(b, n, "as played"); break;
    case F_CLICK:    snprintf(b, n, "%s", pattern_click_name[pattern_click_mode()]); break;
    case F_VIEW:     if (steps_on()) snprintf(b, n, "%d steps", steps_shown()); else snprintf(b, n, "%s", view_name[zoom]); break;
    case F_LENGTH:   snprintf(b, n, "%d bar", bars_of(c)); break;
    case F_PUNCH_IN: { int in, out; if (punch_bars(c, &in, &out)) snprintf(b, n, "bar %d", in); else snprintf(b, n, "off"); break; }
    case F_PUNCH_OUT: { int in, out; if (punch_bars(c, &in, &out)) snprintf(b, n, "bar %d", out); else snprintf(b, n, "—"); break; }
    case F_PART:     snprintf(b, n, "%s", p < app_song()->part_count ? seq_part_name(app_song(), p) : "—"); break;
    case F_SECTION:  snprintf(b, n, "%s", seq_section_name(app_song(), s)); break;
    case F_VOICE:    snprintf(b, n, "%s", voice_name(cur_note)); break;
    case F_ACCENT:   snprintf(b, n, "%d", accent); break;
    case F_VOICE_NOTE:
    case F_NOTE:     snprintf(b, n, "%s", ui_note_name(value(f))); break;
    case F_POSITION: {
        int i = under();
        const seq_event_t *r = marks_on() ? mark_ref() : 0;
        snprintf(b, n, "%s", where(r ? r->tick : i < 0 ? cell() : c->events[i].tick));
        break;
    }
    case F_GATE: {
        uint32_t g = marks_on() && mark_ref() ? mark_ref()->gate : gate_now();
        int i = gate_at_most(g);
        if (gates[i].ticks == g) snprintf(b, n, "%s", gates[i].name);
        else                     snprintf(b, n, "%lu t", (unsigned long)g);
        break;
    }
    case F_STRENGTH: snprintf(b, n, "%d", value(f) + 1); break;
    case F_GRID:     snprintf(b, n, "%s", grids[grid_sel].name); break;
    case F_PLAY_QUANT: snprintf(b, n, "%s", value(f) ? grids[value(f)].name : "off"); break;
    case F_SWING:    if (value(f)) snprintf(b, n, "%d%%", 50 + value(f)); else snprintf(b, n, "off"); break;
    case F_BAR: {
        int from = (int)((uint32_t)page * span() / bar()) + 1, n_bars = bars_of(c), to = (int)((((uint32_t)page + 1u) * span() + bar() - 1u) / bar());
        if (to > n_bars) to = n_bars;
        if (from == to) snprintf(b, n, "%d of %d", from, n_bars);
        else            snprintf(b, n, "%d–%d of %d", from, to, n_bars);
        break;
    }
    default:         snprintf(b, n, "—"); break;
    }
}

void pattern_model(ui_model_t *m)
{
    uint8_t s, p;
    seq_status_t st;
    chosen(&s, &p);
    seq_engine_status(&st);
    follow_choice();
    uint32_t now = board_millis(), length = length_of(clip());
    if (looked && (uint32_t)(now - looked_at) >= (pattern_edits() || pattern_lists() ? LOOK_EDIT_MS : LOOK_MS)) looked = false;
    uint32_t at = st.section_pos % length;
    bool here = st.running && st.section == s;
    if (here && !looked) page = (int)(at / span());
    set_page(page);

    m->pat_view = view;
    m->pat_clip = clip();
    m->pat_length = length;
    m->pat_span = span();
    m->pat_from = (uint32_t)page * span();
    m->pat_top = top;
    m->pat_serial = serial;
    m->pat_cell = here && at >= m->pat_from && at < m->pat_from + m->pat_span ? (int)((uint64_t)(at - m->pat_from) * UI_ROLL_COLUMNS / m->pat_span) : -1;
    m->pat_held = 0u;
    m->pat_steps = steps_on() ? steps_shown() : 0;
    if (steps_on()) {
        find_voices();
        m->pat_cell = m->pat_cell < 0 ? -1 : (int)((at - m->pat_from) / grid());
        m->pat_voices = voices - voice_top < UI_STEP_ROWS ? voices - voice_top : UI_STEP_ROWS;
        m->pat_voice_row = voice_of(cur_note) - voice_top;
        for (int r = 0; r < m->pat_voices; r++) {
            m->pat_voice[r] = voice[voice_top + r];
            m->pat_voice_name[r] = voice_name(m->pat_voice[r]);
            if (seq_engine_key_held(m->pat_voice[r])) m->pat_held |= 1u << r;
        }
    } else for (int r = 0; r < UI_ROLL_ROWS; r++) if (seq_engine_key_held((uint8_t)(top - r))) m->pat_held |= 1u << r;
    m->pat_cursor = (pattern_edits() || rec.state == REC_STEP) && p < app_song()->part_count;
    m->pat_cur_tick = cell();
    m->pat_cur_len = grid();
    m->pat_cur_note = cur_note;
    m->pat_sel = m->pat_cursor ? under() : -1;
    m->pat_column = column[row()];
    for (int i = 0; i < 8; i++) {
        m->pat_label[i] = label(i);
        text(m->pat_value[i], sizeof m->pat_value[i], field(i));
        m->pat_later[i] = dead(field(i));
    }
    job_model(m);
    list_model(m, here, at);
    punch_ticks(clip(), &m->pat_punch_from, &m->pat_punch_to);
    m->pat_selected = pattern_selected();
    m->pat_marked = m->pat_selected ? marked_bits : 0;
    if (m->pat_selected) {
        const seq_clip_t *mc = clip();
        for (uint32_t k = 0; mc && k < mc->count; k++) {
            uint32_t bit = 1ul << (k % 32u);
            if (marked_in(marks, n_marks, &mc->events[k])) marked_bits[k / 32u] |= bit; else marked_bits[k / 32u] &= ~bit;
        }
    }
    m->pat_box = box.on;
    m->pat_box_x0 = box.x0; m->pat_box_y0 = box.y0; m->pat_box_x1 = box.x1; m->pat_box_y1 = box.y1;
    m->rec = rec.state == REC_OFF ? 0 : rec.state == REC_STEP ? 3 : rec.state == REC_ON && here ? 2 : 1;
    m->rec_blink = (now / BLINK_MS & 1u) != 0u;
}
