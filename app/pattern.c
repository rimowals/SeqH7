/*
 * pattern.c - see pattern.h.
 */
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
    F_PLAY_QUANT, F_SWING
} field_t;
static const struct { field_t f; const char *label; } rows[4][8] = {
    {   { F_NOTE, "NOTE" }, { F_POSITION, "POSITION" }, { F_GATE, "LENGTH" }, { F_STRENGTH, "VELOCITY" },
        { F_PLAY_QUANT, "QUANTIZE" }, { F_GRID, "GRID" }, { F_BAR, "BAR" }, { F_VIEW, "VIEW" } },
    {   { F_MODE, "MODE" }, { F_COUNT, "COUNT-IN" }, { F_QUANT, "IN QUANT." }, { F_LENGTH, "LENGTH" },
        { F_BAR, "BAR" }, { F_VIEW, "VIEW" }, { F_VELOCITY, "VELOCITY" }, { F_CLICK, "CLICK" } },
    {   { F_VOICE, "DRUM" }, { F_VOICE_NOTE, "NOTE" }, { F_STRENGTH, "VELOCITY" }, { F_ACCENT, "ACCENT" },
        { F_PLAY_QUANT, "QUANTIZE" }, { F_GRID, "GRID" }, { F_BAR, "BAR" }, { F_SWING, "SWING" } },
    {   { F_JOB, "JOB" }, { F_JOB_FROM, "FROM" }, { F_JOB_TO, "TO" }, { F_JOB_PARTS, "PARTS" },
        { F_JOB_NOTES, "DRUMS" }, { F_JOB_VALUE, "VALUE" }, { F_JOB_STRENGTH, "STRENGTH" }, { F_JOB_TARGET, "TARGET" } },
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
static const char *const mode_name[2] = { "Overdub", "Replace" };
static const char *const count_name[3] = { "off", "1 bar", "2 bars" };
static const char *const click_name[3] = { "rec only", "always", "off" };
static const char *const view_name[4] = { "1/2 bar", "1 bar", "2 bars", "4 bars" };

/* settings */
static int  mode, count_in = 1, quant = 4, velocity, zoom = 3;
static int  new_bars = 4;                       /* length of a pattern that is not there yet */
static bool rec_click = true;

/* the view */
static int      view = UI_PV_ROLL, notes_view = UI_PV_ROLL;     /* RECORD keeps the notes as they were */
static int      column[4];                      /* the chosen field of each row */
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

/* the last change: a knob that turns on changes what it began with, in one undo step */
static struct {
    int field;
    const seq_clip_t *source, *made;
    const seq_song_t *version;
    uint32_t at;
    int index;                                  /* the note in `source`, and as it is now */
    seq_event_t event;
} last = { .field = -1 };
static struct { int field, sum; value_source_t from; } turn;

/* recording */
static struct {
    enum { REC_OFF = 0, REC_ARMED, REC_ON } state;
    uint8_t  section, part;
    const seq_clip_t *clip;                     /* what the song has there because of us */
    const seq_song_t *version;                  /* the last one we made: the next joins it */
    uint32_t beat;
    bool     own;                               /* app_edited() is called from here */
    bool     counted;                           /* the count-in has begun */
    bool     told;
} rec;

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
static void follow_choice(void);
static void find_voices(void);
static const char *voice_name(int note);
static void clear_step(void);
static bool job_uses(field_t f);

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
    app_say("New: %s on OUT-%c, channel %u", seq_part_name(app_song(), p), 'A' + part->port, part->channel + 1u);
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
    rec_setup_t set = { c, length_of(c), seq_section_ticks(app_song(), s), grids[quant].ticks, (uint8_t)velocity, mode == 1 };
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
    seq_engine_record(s, p, set.length, set.replace);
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
    chosen(&s, &p);
    if (p >= app_song()->part_count && !make_part()) return;
    chosen(&s, &p);
    if (!arm(s, p)) return;
    seq_engine_status(&st);
    if (st.running && st.section != s) {        /* it would wait for ever if that section loops */
        seq_engine_request_section(s);
        app_say("REC: %s, it plays at the next switch", place(s, p));
    }
    else if (st.running)               app_say("REC: %s", place(s, p));
    else if (count_in)                 app_say("REC: %s, PLAY counts in %s", place(s, p), count_name[count_in]);
    else                               app_say("REC: %s, PLAY starts", place(s, p));
}

bool pattern_start(void)
{
    if (rec.state == REC_OFF) return false;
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
            if (arm(s, p) && st.running && st.section != s) seq_engine_request_section(s);
        }
    }
    seq_engine_live_part(rec.state != REC_OFF ? rec.part : live_part);
    if (rec.state == REC_OFF) return;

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
    if (p != shown_part && p < app_song()->part_count) {            /* drums are best in STEPS */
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
    if (v == 0 || seq_engine_running()) return;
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
 * place of one that begins where it does and ends one that still sounds. */
static bool change_note(const seq_clip_t *from, int drop, const seq_event_t *add, const char *what, bool join)
{
    uint32_t count = from ? from->count : 0u, n = 0u, length = length_of(from);
    bool put_in = add == 0;
    seq_event_t *out = edit_clip_space(count + 1u);
    if (out == 0) { app_say("PATTERN: %s", edit_error()); return false; }
    for (uint32_t i = 0; i < count; i++) {
        seq_event_t e = from->events[i];
        if ((int)i == drop) continue;
        if (!put_in && e.tick > add->tick) { out[n++] = *add; put_in = true; }
        if (add && is_note(&e) && e.d1 == add->d1) {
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
    if (under() >= 0) app_say("There is a note here"); else insert_note();
    show_cursor();
}

void pattern_delete(void)
{
    follow_choice();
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
    uint32_t was = cell();
    if (hit >= 0) {
        uint32_t to = c->events[hit].tick / grid() * grid();
        if (note == cur_note && to == was) { delete_note(); look(page); return; }
        cur_tick = to;
        hear(note, c->events[hit].d2);
    } else {
        int64_t off = at - (int64_t)was - half;
        if (off < 0) off = -off;
        if (note == cur_note && under() < 0 && off <= (half > tol ? half : tol)) { insert_note(); look(page); return; }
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

static const char *voice_name(int note)         /* "Snare", on other parts and for other notes "D2" */
{
    static char names[128][6];
    uint8_t s, p;
    chosen(&s, &p);
    if (drums(p) && note >= 35 && note < 35 + (int)(sizeof gm_drum / sizeof gm_drum[0])) return gm_drum[note - 35];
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

static int row(void) { return view == UI_PV_RECORD ? 1 : view == UI_PV_STEPS ? 2 : view == UI_PV_JOB ? 3 : 0; }
static field_t field(int c) { field_t f = rows[row()][c].f; return job_uses(f) ? f : F_UNUSED; }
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
    const char *t = of_job(f) ? job_label(f) : 0;
    return t ? t : rows[row()][c].label;
}

void pattern_view(int v)
{
    if (v == UI_PV_REC) { pattern_record(); return; }
    if (v == UI_PV_LIST) { app_say("%s: Coming soon", ui_pattern_view_name[v]); return; }
    follow_choice();
    uint32_t from = (uint32_t)page * span();
    view = v;
    if (v == UI_PV_RECORD || v == UI_PV_JOB || v == notes_view) return;
    notes_view = v;
    set_page((int)(from / span()));
    show_cursor();                              /* it stays on the same note */
}

static int click_mode(void)
{
    seq_click_t c;
    seq_engine_get_click(&c);
    return c.enabled ? 1 : rec_click ? 0 : 2;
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

static int value(field_t f)
{
    uint8_t s, p;
    if (of_job(f)) return job_value(f);
    chosen(&s, &p);
    switch (f) {
    case F_MODE:     return mode;
    case F_COUNT:    return count_in;
    case F_QUANT:    return quant;
    case F_VELOCITY: return velocity;
    case F_CLICK:    return click_mode();
    case F_VIEW:     return zoom;
    case F_BAR:      return page;
    case F_LENGTH:   return bars_of(clip()) - 1;
    case F_PART:     return p;
    case F_NOTE:     return cur_note;
    case F_POSITION: return (int)(cell() / grid());
    case F_GATE:     return gate_at_most(gate_now());
    case F_STRENGTH: { int i = under(); return (i < 0 ? new_velocity : clip()->events[i].d2) - 1; }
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
    switch (f) {
    case F_MODE:     return 2;
    case F_COUNT:    return 3;
    case F_QUANT:    return GRIDS;
    case F_VELOCITY: return 128;
    case F_CLICK:    return 3;
    case F_VIEW:     return 4;
    case F_BAR:      return pages();
    case F_LENGTH:   return (int)SEQ_MAX_BARS;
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
    case F_MODE:
        mode = v;
        app_say(v ? "MODE: Replace, the old notes go away in the first pass" : "MODE: Overdub, new notes join the old ones");
        break;
    case F_COUNT:    count_in = v; app_say("COUNT-IN: %s", count_name[v]); break;
    case F_QUANT:    quant = v; app_say("INPUT QUANTIZE: %s", grids[v].name); break;
    case F_VELOCITY:
        velocity = v;
        if (v) app_say("VELOCITY: all notes get %d", v);
        else   app_say("VELOCITY: as played");
        break;
    case F_CLICK:
        rec_click = v == 0;
        seq_engine_set_record_click(rec_click);
        app_set_click(v == 1);
        app_say("CLICK: %s", v == 0 ? "only while recording" : click_name[v]);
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
    if (rec.state == REC_ARMED && (f == F_MODE || f == F_QUANT || f == F_VELOCITY)) (void)arm(rec.section, rec.part);
}

void pattern_param(int c)
{
    if (field(c) == F_LATER) { app_say("%s: Coming soon", label(c)); return; }
    if (dead(field(c)))      { app_say("%s: not used by %s", label(c), ui_job_name[job.kind]); return; }
    column[row()] = c;
    if (pattern_choices(c)) app_say("%s: hold to choose from a list, or drag up or down", label(c));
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
    return f == F_SWING || f == F_NOTE || f == F_VOICE_NOTE || f == F_ACCENT || f == F_POSITION || f == F_STRENGTH || f == F_VELOCITY || f == F_LENGTH || f == F_BAR ? 0 : values(f);
}

void pattern_choice(int c, int i, ui_menu_item_t *item)
{
    field_t f = field(c);
    memset(item, 0, sizeof *item);
    item->now = i == value(f);
    if (of_job(f)) { item->name = job_text(f, i); return; }
    switch (f) {
    case F_MODE:  item->name = mode_name[i]; break;
    case F_COUNT: item->name = count_name[i]; break;
    case F_QUANT: item->name = grids[i].name; break;
    case F_CLICK: item->name = click_name[i]; break;
    case F_VIEW:  item->name = view_name[i]; break;
    case F_GATE:  item->name = gates[i].name; item->now = gates[i].ticks == gate_now(); break;
    case F_VOICE: item->name = voice_name(voice[i]); break;
    case F_GRID:  item->name = grids[i + 1].name; break;
    case F_PLAY_QUANT: item->name = i ? grids[i].name : "off"; break;
    case F_PART:  item->name = seq_part_name(app_song(), (uint8_t)i); break;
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
    chosen(&s, &p);
    switch (f) {
    case F_MODE:     snprintf(b, n, "%s", mode_name[mode]); break;
    case F_COUNT:    snprintf(b, n, "%s", count_name[count_in]); break;
    case F_QUANT:    snprintf(b, n, "%s", grids[quant].name); break;
    case F_VELOCITY: if (velocity) snprintf(b, n, "%d", velocity); else snprintf(b, n, "as played"); break;
    case F_CLICK:    snprintf(b, n, "%s", click_name[click_mode()]); break;
    case F_VIEW:     if (steps_on()) snprintf(b, n, "%d steps", steps_shown()); else snprintf(b, n, "%s", view_name[zoom]); break;
    case F_LENGTH:   snprintf(b, n, "%d bar", bars_of(c)); break;
    case F_PART:     snprintf(b, n, "%s", p < app_song()->part_count ? seq_part_name(app_song(), p) : "—"); break;
    case F_SECTION:  snprintf(b, n, "%s", seq_section_name(app_song(), s)); break;
    case F_VOICE:    snprintf(b, n, "%s", voice_name(cur_note)); break;
    case F_ACCENT:   snprintf(b, n, "%d", accent); break;
    case F_VOICE_NOTE:
    case F_NOTE:     snprintf(b, n, "%s", ui_note_name(cur_note)); break;
    case F_POSITION: { int i = under(); snprintf(b, n, "%s", where(i < 0 ? cell() : c->events[i].tick)); break; }
    case F_GATE: {
        uint32_t g = gate_now();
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
    if (looked && (uint32_t)(now - looked_at) >= (pattern_edits() ? LOOK_EDIT_MS : LOOK_MS)) looked = false;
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
    m->pat_cursor = pattern_edits() && p < app_song()->part_count;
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
    m->rec = rec.state == REC_OFF ? 0 : rec.state == REC_ON && here ? 2 : 1;
    m->rec_blink = (now / BLINK_MS & 1u) != 0u;
}
