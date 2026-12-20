/*
 * pattern.c - see pattern.h.
 */
#include "pattern.h"
#include "app_priv.h"
#include "song_edit.h"
#include "seq_engine.h"
#include "seq_record.h"
#include "board.h"
#include <stdio.h>
#include <string.h>

#define JOIN_MS     1000u           /* turns of one knob within this time are one undo step */
#define LOOK_MS     3000u           /* after turning a page the view does not follow the music for so long */
#define BLINK_MS    250u
#define KEY_VELOCITY 100u           /* keys on the screen */

/* what the 8 fields show */
typedef enum {
    F_MODE = 0, F_COUNT, F_QUANT, F_LENGTH, F_BAR, F_VIEW, F_VELOCITY, F_CLICK, F_PART, F_SECTION, F_LATER
} field_t;
static const struct { field_t f; const char *label; } rows[2][8] = {
    {   { F_PART, "PART" }, { F_SECTION, "SECTION" }, { F_LATER, "NOTE" }, { F_LENGTH, "LENGTH" },
        { F_BAR, "BAR" }, { F_VIEW, "VIEW" }, { F_LATER, "VELOCITY" }, { F_LATER, "QUANTIZE" } },
    {   { F_MODE, "MODE" }, { F_COUNT, "COUNT-IN" }, { F_QUANT, "IN QUANT." }, { F_LENGTH, "LENGTH" },
        { F_BAR, "BAR" }, { F_VIEW, "VIEW" }, { F_VELOCITY, "VELOCITY" }, { F_CLICK, "CLICK" } },
};

static const struct { const char *name; uint16_t ticks; } grids[] = {
    { "off", 0u }, { "1/4", SEQ_PPQN }, { "1/8", SEQ_PPQN / 2u }, { "1/8T", SEQ_PPQN / 3u },
    { "1/16", SEQ_PPQN / 4u }, { "1/16T", SEQ_PPQN / 6u }, { "1/32", SEQ_PPQN / 8u },
};
#define GRIDS (int)(sizeof grids / sizeof grids[0])
static const char *const mode_name[2] = { "Overdub", "Replace" };
static const char *const count_name[3] = { "off", "1 bar", "2 bars" };
static const char *const click_name[3] = { "rec only", "always", "off" };
static const char *const view_name[4] = { "1/2 bar", "1 bar", "2 bars", "4 bars" };

/* settings */
static int  mode, count_in = 1, quant = 4, velocity, zoom = 3;
static int  new_bars = 4;                       /* length of a pattern that is not there yet */
static bool rec_click = true;

/* the view */
static int      view = UI_PV_RECORD, column[2] = { 4, 0 };      /* the chosen field of both rows */
static uint8_t  shown_section = SEQ_NONE, shown_part = SEQ_NONE;
static int      page, top = 71;                 /* top = the note of the upper row */
static uint32_t looked_at;                      /* a page was turned by hand */
static bool     looked;
static uint32_t serial;                         /* changes with the song */
static uint8_t  key_note[UI_ROLL_ROWS];

static struct { int field; const seq_clip_t *source, *made; uint32_t at; } last;    /* LENGTH */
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

static uint32_t span(void) { return zoom == 0 ? bar() / 2u : bar() << (zoom - 1); }
static int pages(void) { return (int)((length_of(clip()) + span() - 1u) / span()); }

static const char *place(uint8_t s, uint8_t p)          /* "Bass in Verse" */
{
    static char t[2u * EDIT_NAME_BYTES + 8u];
    snprintf(t, sizeof t, "%s in %s", seq_part_name(app_song(), p), seq_section_name(app_song(), s));
    return t;
}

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
        bool drums = p < app_song()->part_count && app_song()->parts[p].channel == 9u;
        top = drums ? 47 : 71;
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
    int n = app_song()->part_count;
    sections_choose_pattern(s, (uint8_t)(p >= n ? 0 : (p + n + dir) % n));
}

void pattern_key(int row, bool down)
{
    uint8_t s, p;
    if (row < 0 || row >= UI_ROLL_ROWS) return;
    if (down) {
        chosen(&s, &p);
        if (p >= app_song()->part_count) app_say("Part %u is empty", p + 1u);
        key_note[row] = (uint8_t)(top - row);
    }
    seq_engine_input(0u, down ? 0x90u : 0x80u, key_note[row], down ? KEY_VELOCITY : 0u);
}

/* ---- recording ---------------------------------------------------------------- */

size_t pattern_memory_size(void)   { return rec_memory_size(); }
void   pattern_init(void *memory)  { rec_init(memory); }
bool   pattern_armed(void)         { return rec.state != REC_OFF; }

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
    if (!arm(s, p)) return;
    seq_engine_status(&st);
    if (st.running && st.section != s) app_say("REC: waits for %s", seq_section_name(app_song(), s));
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
    uint8_t s, p;
    seq_status_t st;
    if (rec.state != REC_OFF) {
        chosen(&s, &p);
        if (s != rec.section || p != rec.part) {            /* another pattern was chosen: go on there */
            pattern_finish();
            off();
            (void)arm(s, p);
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
    last.field = turn.field = -1;
}

/* ---- values ---------------------------------------------------------------------- */

static int row(void) { return view == UI_PV_RECORD ? 1 : 0; }
static field_t field(int c) { return rows[row()][c].f; }

void pattern_view(int v)
{
    if (v == UI_PV_REC) { pattern_record(); return; }
    if (v != UI_PV_ROLL && v != UI_PV_RECORD) { app_say("%s: Coming soon", ui_pattern_view_name[v]); return; }
    view = v;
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
    if (last.made != c) last.source = c;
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
        last.at = now;
        app_edited();
    }
    if (lost) app_say("%s: %d bar%s, %lu note%s cut off", place(s, p), bars, bars == 1 ? "" : "s", (unsigned long)lost, lost == 1u ? "" : "s");
    else      app_say("%s: %d bar%s", place(s, p), bars, bars == 1 ? "" : "s");
}

static int value(field_t f)
{
    uint8_t s, p;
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
        uint32_t from = (uint32_t)page * span();
        zoom = v;
        look((int)(from / span()));
        break;
    }
    case F_BAR:      look(v); break;
    case F_LENGTH:   set_length(v + 1); break;
    case F_PART:     sections_choose_pattern(s, (uint8_t)v); break;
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
    if (field(c) == F_LATER) { app_say("%s: Coming soon", rows[row()][c].label); return; }
    column[row()] = c;
    if (pattern_choices(c)) app_say("%s: hold to choose from a list, or drag up or down", rows[row()][c].label);
    else                    app_say("%s: drag up or down to change it", rows[row()][c].label);
}

void pattern_next_param(int dir)
{
    int c = column[row()];
    do c = (c + 8 + dir) % 8; while (field(c) == F_LATER);
    column[row()] = c;
}

void pattern_change(int c, int steps, value_source_t from)
{
    if (c < 0) c = column[row()];
    field_t f = field(c);
    if (f == F_LATER) { pattern_param(c); return; }
    column[row()] = c;
    int n = values(f), div = from == VALUE_KEY || n > 16 ? 1 : from == VALUE_KNOB ? 4 : 3;      /* lists go slower */
    if (turn.field != (int)f || turn.from != from || (turn.sum > 0) != (steps > 0)) turn.sum = 0;
    turn.field = (int)f;
    turn.from = from;
    turn.sum += steps;
    int d = turn.sum / div;
    turn.sum -= d * div;
    if (d != 0) set_value(f, value(f) + d);
}

int pattern_choices(int c)
{
    field_t f = field(c);
    return f == F_VELOCITY || f == F_LENGTH || f == F_BAR || f == F_LATER ? 0 : values(f);
}

void pattern_choice(int c, int i, ui_menu_item_t *item)
{
    field_t f = field(c);
    memset(item, 0, sizeof *item);
    item->now = i == value(f);
    switch (f) {
    case F_MODE:  item->name = mode_name[i]; break;
    case F_COUNT: item->name = count_name[i]; break;
    case F_QUANT: item->name = grids[i].name; break;
    case F_CLICK: item->name = click_name[i]; break;
    case F_VIEW:  item->name = view_name[i]; break;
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
    set_value(field(c), i);
}

const char *pattern_choice_title(int c) { return rows[row()][c].label; }

/* ---- the screen --------------------------------------------------------------------- */

static void text(char *b, size_t n, field_t f)
{
    const seq_clip_t *c = clip();
    uint8_t s, p;
    chosen(&s, &p);
    switch (f) {
    case F_MODE:     snprintf(b, n, "%s", mode_name[mode]); break;
    case F_COUNT:    snprintf(b, n, "%s", count_name[count_in]); break;
    case F_QUANT:    snprintf(b, n, "%s", grids[quant].name); break;
    case F_VELOCITY: if (velocity) snprintf(b, n, "%d", velocity); else snprintf(b, n, "as played"); break;
    case F_CLICK:    snprintf(b, n, "%s", click_name[click_mode()]); break;
    case F_VIEW:     snprintf(b, n, "%s", view_name[zoom]); break;
    case F_LENGTH:   snprintf(b, n, "%d bar", bars_of(c)); break;
    case F_PART:     snprintf(b, n, "%s", p < app_song()->part_count ? seq_part_name(app_song(), p) : "—"); break;
    case F_SECTION:  snprintf(b, n, "%s", seq_section_name(app_song(), s)); break;
    case F_BAR: {
        int from = (int)((uint32_t)page * span() / bar()) + 1, n_bars = bars_of(c), to = from + (zoom ? (1 << (zoom - 1)) : 1) - 1;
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
    if (s != shown_section || p != shown_part) {
        shown_section = s;
        shown_part = p;
        page = 0;
        looked = false;
        find_notes();
    }
    uint32_t now = board_millis(), length = length_of(clip());
    if (looked && (uint32_t)(now - looked_at) >= LOOK_MS) looked = false;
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
    for (int r = 0; r < UI_ROLL_ROWS; r++) if (seq_engine_key_held((uint8_t)(top - r))) m->pat_held |= 1u << r;
    m->pat_column = column[row()];
    for (int i = 0; i < 8; i++) {
        m->pat_label[i] = rows[row()][i].label;
        text(m->pat_value[i], sizeof m->pat_value[i], field(i));
        m->pat_later[i] = field(i) == F_LATER;
    }
    m->rec = rec.state == REC_OFF ? 0 : rec.state == REC_ON && here ? 2 : 1;
    m->rec_blink = (now / BLINK_MS & 1u) != 0u;
}
