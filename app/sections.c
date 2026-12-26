/*
 * sections.c - see sections.h.
 */
#include "sections.h"
#include "song.h"
#include "app_priv.h"
#include "song_edit.h"
#include "seq_engine.h"
#include "typing.h"
#include "board.h"
#include <stdio.h>
#include <string.h>

#define JOIN_MS      1000u          /* turns of one knob within this time are one undo step */
#define NEW_BARS     4u             /* length of a new pattern */

const char *const sections_type_name[SEQ_TYPES] = { "section", "intro", "ending", "fill" };

static uint8_t sel;                 /* section, index in the song */
static uint8_t sel_part;            /* 0..31 */
static bool    on_name;             /* the cursor is on the section's name, not on a pattern */
static bool    layer;               /* the layer SECTION is shown */
static int     param = UI_P_LENGTH;
static bool    open_pattern;

static const seq_clip_t *clipboard; /* clips never change, so a pointer is a copy */

static struct { int param; uint8_t section; uint32_t at; } last;    /* for joining undo steps */
static struct { int param, sum; value_source_t from; } turn;

/* ---- cursor --------------------------------------------------------------- */

static uint8_t order[SEQ_MAX_SECTIONS];

static int row_of(uint8_t section)
{
    seq_section_order(app_song(), order);
    for (int i = 0; i < app_song()->section_count; i++) if (order[i] == section) return i;
    return 0;
}

static const char *name(void) { return seq_section_name(app_song(), sel); }
static bool is_intro(void) { return seq_section_type(app_song(), sel) == SEQ_TYPE_INTRO; }

void sections_reset(void)
{
    sel = 0u;
    sel_part = 0u;
    on_name = false;
    clipboard = 0;
    open_pattern = false;
    last.param = turn.param = -1;
}

/* the bank was changed by a key, the controller or a swipe: the cursor stays in sight */
static void follow_bank(void)
{
    sel_part = (uint8_t)(app_part_bank() * 8u + sel_part % 8u);
}

void sections_model(ui_model_t *m)
{
    follow_bank();
    if (sel >= app_song()->section_count) sel = (uint8_t)(app_song()->section_count - 1u);
    m->sel_section = sel;
    m->sel_part = sel_part;
    m->on_name = on_name;
    m->param = param;
    m->can_undo = edit_undo_map(-1) != 0;
}

void sections_layer(bool on)
{
    layer = on;
    if (on) on_name = false;
}

void sections_select(uint8_t s)
{
    if (s < app_song()->section_count) sel = s;
}

void sections_choose_pattern(uint8_t s, uint8_t p)
{
    sections_select(s);
    on_name = false;
    sel_part = p < SEQ_MAX_PARTS ? p : 0u;
    app_show_part_bank(sel_part / 8u);
}

void sections_selected(uint8_t *s, uint8_t *p)
{
    follow_bank();
    if (sel >= app_song()->section_count) sel = (uint8_t)(app_song()->section_count - 1u);
    *s = sel;
    *p = sel_part;
}

bool sections_open_pattern(void)
{
    bool open = open_pattern;
    open_pattern = false;
    return open;
}

static void select_row(int row)
{
    int n = app_song()->section_count;
    (void)row_of(sel);
    sel = order[row < 0 ? 0 : row >= n ? n - 1 : row];
}

static void select_part(int p)
{
    sel_part = (uint8_t)(p < 0 ? 0 : p > (int)SEQ_MAX_PARTS - 1 ? (int)SEQ_MAX_PARTS - 1 : p);
    app_show_part_bank(sel_part / 8u);
}

/* The table is as on the screen: 8 parts of the bank, then the name; one more
 * step to the right goes on to the next bank. */
void sections_move(int dx, int dy)
{
    follow_bank();
    if (layer) {
        int p = sel_part + dx + 8 * dy;
        if (p >= 0 && p < (int)SEQ_MAX_PARTS) select_part(p);
        return;
    }
    if (dy > 0 && row_of(sel) == app_song()->section_count - 1) { song_bar_enter(); return; }    /* under the table */
    if (dy) select_row(row_of(sel) + dy);
    if (dx > 0) {
        if (on_name && sel_part / 8u < 3u)  { on_name = false; select_part((sel_part / 8 + 1) * 8); }
        else if (sel_part % 8u == 7u)       on_name = true;
        else if (!on_name)                  select_part(sel_part + 1);
    } else if (dx < 0) {
        if (on_name)                        { on_name = false; select_part(sel_part / 8 * 8 + 7); }
        else if (sel_part % 8u != 0u)       select_part(sel_part - 1);
        else if (sel_part != 0u)            { on_name = true; select_part(sel_part - 1); }
    }
}

int sections_rows(void) { return song_bar_shown() ? UI_SECTION_ROWS_BAR : UI_SECTION_ROWS; }

void sections_page(int dir)
{
    int n = app_song()->section_count, row = row_of(sel);
    if (layer) select_row((row + n + dir) % n);
    else       select_row(row + dir * sections_rows());
}

void sections_end(int dir)
{
    if (layer) select_part(dir < 0 ? 0 : (int)SEQ_MAX_PARTS - 1);
    else       select_row(dir < 0 ? 0 : (int)SEQ_MAX_SECTIONS);
}

bool sections_enter(void)
{
    if (on_name) return true;
    sections_do(SEC_OPEN);
    return false;
}

/* ---- changes ---------------------------------------------------------------- */

static void failed(const char *what) { app_say("%s: %s", what, edit_error()); }

static void edited(uint8_t now)
{
    sel = now;
    last.param = -1;
    app_edited();
}

static void no_part(void) { app_say("Part %u is empty", sel_part + 1u); }

static void set_pattern(const seq_clip_t *c, const char *what)
{
    const seq_song_t *s = app_song();
    if (sel_part >= s->part_count) { no_part(); return; }
    if (!edit_set_pattern(sel, sel_part, c, what)) { failed("Pattern"); return; }
    edited(sel);
}

static void copy_pattern(bool cut)
{
    const seq_song_t *s = app_song();
    const seq_clip_t *c = s->sections[sel].pattern[sel_part];
    if (on_name)  { app_say("Copy: choose a pattern first"); return; }
    if (c == 0)   { app_say("Copy: there is no pattern here"); return; }
    clipboard = c;
    edit_keep_clip(0u, c);
    if (cut) set_pattern(0, "cut");
    app_say("%s: %s in %s", cut ? "Cut" : "Copied", seq_part_name(app_song(), sel_part), name());
}

static void erase(void)
{
    if (on_name) { sections_do(SEC_DELETE); return; }
    if (app_song()->sections[sel].pattern[sel_part] == 0) { app_say("There is no pattern here"); return; }
    set_pattern(0, "clear");
    app_say("Cleared: %s in %s", seq_part_name(app_song(), sel_part), name());
}

void sections_do(section_op_t op)
{
    const seq_song_t *s = app_song();
    uint8_t now, map[SEQ_MAX_SECTIONS];
    char was[EDIT_NAME_BYTES];
    follow_bank();
    switch (op) {
    case SEC_NEW:
        now = edit_new_section(sel);
        if (now == SEQ_NONE) { failed("New section"); return; }
        edited(now);
        on_name = !layer;
        app_say("New: %s", name());
        break;
    case SEC_NEW_FILL: {
        snprintf(was, sizeof was, "%s", name());
        uint8_t user = sel;
        now = edit_new_fill(sel);
        if (now == SEQ_NONE) { failed("New fill"); return; }
        edited(now);
        on_name = !layer;
        bool given = app_song()->sections[user].fill == now;
        app_say(given ? "New: %s, fill of %s" : "New: %s", name(), was);
        break;
    }
    case SEC_DUPLICATE:
        snprintf(was, sizeof was, "%s", name());
        now = edit_duplicate(sel);
        if (now == SEQ_NONE) { failed("Duplicate"); return; }
        edited(now);
        app_say("%s copied to %s", was, name());
        break;
    case SEC_CLEAR:
        if (!edit_clear(sel)) { failed("Clear"); return; }
        edited(sel);
        app_say("Cleared: all patterns of %s", name());
        break;
    case SEC_DELETE: {
        for (uint8_t i = 0; i < SEQ_MAX_SECTIONS; i++) map[i] = i == sel ? SEQ_NONE : i;
        if (!app_sections_free(map, "Delete")) return;
        int row = row_of(sel);
        snprintf(was, sizeof was, "%s", name());
        if (!edit_delete(sel)) { failed("Delete"); return; }
        edited(0u);
        select_row(row);
        app_say("Deleted: %s  (UNDO brings it back)", was);
        break;
    }
    case SEC_START: app_start_section(sel); break;
    case SEC_COPY:  copy_pattern(false); break;
    case SEC_CUT:   copy_pattern(true); break;
    case SEC_PASTE:
        if (clipboard == 0)                 { app_say("Paste: copy a pattern first"); return; }
        if (on_name)                        { app_say("Paste: choose a place first"); return; }
        if (sel_part >= s->part_count)      { no_part(); return; }
        set_pattern(clipboard, "paste");
        app_say("Pasted: %s in %s", seq_part_name(app_song(), sel_part), name());
        break;
    case SEC_ERASE: erase(); break;
    case SEC_INSERT: sections_do(on_name ? SEC_NEW : SEC_OPEN); break;
    case SEC_OPEN:
        if (sel_part >= s->part_count)      { no_part(); return; }
        if (s->sections[sel].pattern[sel_part]) { open_pattern = true; return; }
        set_pattern(edit_empty_clip(NEW_BARS), "new pattern");
        app_say("New pattern: %s in %s, %u bars, no notes yet", seq_part_name(app_song(), sel_part), name(), NEW_BARS);
        break;
    }
}

void sections_undo(int dir)
{
    const char *what = dir < 0 ? "Undo" : "Redo";
    const uint8_t *map = edit_undo_map(dir);
    if (map == 0) { app_say("Nothing to %s", dir < 0 ? "undo" : "redo"); return; }
    if (!app_sections_free(map, what)) return;
    uint8_t old = app_song()->section_count;
    const char *label = edit_undo(dir);
    map = edit_map();
    uint8_t now = map[sel];
    /* a section that came back is what one wants to see */
    for (uint8_t i = 0; i < edit_song()->section_count; i++) {
        bool known = false;
        for (uint8_t k = 0; k < old; k++) if (map[k] == i) known = true;
        if (!known) now = i;
    }
    if (now == SEQ_NONE) now = sel > 0u ? (uint8_t)(sel - 1u) : 0u;     /* a copy is gone: back to its original */
    if (now >= edit_song()->section_count) now = (uint8_t)(edit_song()->section_count - 1u);
    edited(now);
    app_say("%s: %s", what, label);
}

/* ---- touch --------------------------------------------------------------------- */

void sections_pick(int row, int c)
{
    int i = row_of(sel) / sections_rows() * sections_rows() + row;
    if (i >= app_song()->section_count) return;
    sel = order[i];
    on_name = c == 8;
    if (!on_name) sel_part = (uint8_t)(app_part_bank() * 8 + c);
}

int sections_cell(void) { return row_of(sel) % sections_rows() * 9 + (on_name ? 8 : sel_part % 8); }

bool sections_tap(int row, int c)
{
    int n = app_song()->section_count, i = row_of(sel) / sections_rows() * sections_rows() + row;
    if (i == n && c == 8) {                     /* the field with + */
        sel = order[seq_slot_count(app_song()) - 1];        /* after the last one that is not a fill */
        sections_do(SEC_NEW);
        return false;
    }
    if (i >= n) return false;
    if (order[i] == sel && on_name == (c == 8) && (on_name || sel_part == app_part_bank() * 8 + c)) return sections_enter();
    sections_pick(row, c);
    return false;
}

void sections_tap_part(int p)
{
    if (p == sel_part) sections_do(SEC_OPEN);
    else               select_part(p);
}

/* ---- values ----------------------------------------------------------------------- */

void sections_param(int p)
{
    param = p;
    switch (p) {
    case UI_P_NAME:   app_say("NAME: tap to type it, hold to choose from a list"); break;
    case UI_P_HARMONY: app_say("HARMONY: hold to choose from a list, or drag up or down"); break;
    case UI_P_CHORD:  app_say("CHORD it is recorded over: drag for the root, hold for the type"); break;
    case UI_P_HOTKEY: app_say("The F key follows POSITION"); break;
    case UI_P_LENGTH: app_say("LENGTH: drag up or down to change it"); break;
    case UI_P_POSITION: app_say("POSITION: drag up or down to move the section"); break;
    case UI_P_FILL:   app_say(is_intro() ? "NEXT after the intro: hold to choose from a list, or drag up or down" : "FILL: hold to choose from a list, or drag up or down"); break;
    case UI_P_TYPE:   app_say("TYPE: hold to choose from a list, or drag up or down"); break;
    default: break;
    }
}

void sections_next_param(int dir)
{
    param = (param + UI_P_HOTKEY + dir) % UI_P_HOTKEY;          /* HOTKEY follows POSITION */
}

static void change_length(int d)
{
    int was = app_song()->sections[sel].bars, bars = was + d;
    if (bars < 1) bars = 1;
    if (bars > (int)SEQ_MAX_BARS) bars = (int)SEQ_MAX_BARS;
    if (bars != was) {
        if (!edit_set_bars(sel, (uint8_t)bars)) { failed("LENGTH"); return; }
        app_edited();
    }
    app_say("%s: %d bar%s", name(), bars, bars == 1 ? "" : "s");
}

/* ---- what comes after an intro ---- */

/* the i-th of the sections it can be, SEQ_NONE = no more */
static uint8_t follower(int i)
{
    const seq_song_t *s = app_song();
    for (uint8_t k = 0; k < seq_slot_count(s); k++) {
        uint8_t t = seq_slot_section(s, k);
        if (t != sel && i-- == 0) return t;
    }
    return SEQ_NONE;
}

static void set_next(uint8_t t)
{
    if (t != app_song()->sections[sel].next) {
        if (!edit_set_next(sel, t)) { failed("NEXT"); return; }
        app_edited();
    }
    app_say(t == SEQ_NONE ? "After %s: %s, found by the name" : "After %s: %s", name(), seq_section_name(app_song(), seq_section_next(app_song(), sel)));
}

static void change_next(int d)
{
    const seq_song_t *s = app_song();
    int n = seq_slot_count(s) - 1, was = -1;
    for (int i = 0; i < n; i++) if (follower(i) == s->sections[sel].next) was = i;
    int now = was + d;
    if (now < -1) now = -1;
    if (now >= n) now = n - 1;
    set_next(now < 0 ? SEQ_NONE : follower(now));
}

static void change_fill(int d)
{
    const seq_song_t *s = app_song();
    if (is_intro()) { change_next(d); return; }
    if (seq_section_is_fill(s, sel)) { app_say("A fill has no fill of its own"); return; }
    int first = seq_slot_count(s), n = s->section_count - first, was = -1;
    if (n == 0) { app_say("There are no fills yet: MENU, New fill"); return; }
    (void)row_of(sel);
    for (int i = 0; i < n; i++) if (order[first + i] == s->sections[sel].fill) was = i;
    int now = was + d;
    if (now < -1) now = -1;
    if (now >= n) now = n - 1;
    if (now != was) {
        if (!edit_set_fill(sel, now < 0 ? SEQ_NONE : order[first + now])) { failed("FILL"); return; }
        app_edited();
    }
    app_say("%s: %s", name(), now < 0 ? "no fill" : seq_section_name(app_song(), app_song()->sections[sel].fill));
}

static void change_position(int d)
{
    const seq_song_t *s = app_song();
    bool fill = seq_section_is_fill(s, sel);
    int slots = seq_slot_count(s), from = fill ? slots : 0, to = fill ? s->section_count : slots;
    int was = row_of(sel), now = was + d;
    if (now < from) now = from;
    if (now >= to) now = to - 1;
    if (now != was) {
        uint8_t place = order[now];
        if (!edit_move(sel, place)) { failed("POSITION"); return; }
        sel = place;
        app_edited();
    }
    app_say("%s: position %d", name(), now - from + 1);
}

static void set_type(int type)
{
    if (type < 0) type = 0;
    if (type >= SEQ_TYPES) type = SEQ_TYPES - 1;
    if (type != (int)seq_section_type(app_song(), sel)) {
        if (!edit_set_type(sel, (seq_type_t)type)) { failed("TYPE"); return; }
        app_edited();
    }
    if (type == SEQ_TYPE_INTRO)       app_say("%s: intro, once, then %s", name(), seq_section_name(app_song(), seq_section_next(app_song(), sel)));
    else if (type == SEQ_TYPE_ENDING) app_say("%s: ending, once, then stop", name());
    else                              app_say("%s: %s", name(), sections_type_name[type]);
}

/* ---- harmony ---- */

static void set_harmony(uint8_t s, int h)
{
    static const char *const text[SEQ_HARMONY_MODES] = { "harmony off, plays as recorded", "follows the chord", "only moves with the root of the chord" };
    const seq_song_t *g = app_song();
    if (s == SEQ_NONE || g->sections[s].harmony != h) {
        if (!edit_set_harmony(s, (uint8_t)h)) { failed("HARMONY"); return; }
        app_edited();
        g = app_song();
    }
    bool rules = false;
    for (uint8_t p = 0; p < g->part_count; p++) if (seq_rule_of(g, &g->sections[sel], p)->rule != HARM_OFF) rules = true;
    if (h != SEQ_HARMONY_OFF && !rules) app_say("Harmony on, but no part has a rule: PARTS / HARMONY");
    else                                app_say("%s: %s", s == SEQ_NONE ? "All sections" : name(), text[h]);
}

static seq_chord_t the_chord(void)
{
    static const seq_rule_t none = { 0 };
    return seq_source_chord(&app_song()->sections[sel], &none);
}

static void set_chord(int root, int type)
{
    char b[CHORD_NAME_BYTES];
    seq_chord_t c = the_chord();
    if (c.root != root || c.type != type) {
        if (!edit_set_chord(sel, (uint8_t)root, (uint8_t)type)) { failed("CHORD"); return; }
        app_edited();
        c = the_chord();
    }
    app_say("%s: recorded over %s", name(), chord_name(&c, b));
}

/* ---- lists of values ---- */

static bool used_as_fill(uint8_t s)
{
    const seq_song_t *g = app_song();
    for (uint8_t i = 0; i < g->section_count; i++) if (g->sections[i].fill == s) return true;
    return false;
}

static const char *const names[] = {
    "Intro", "Verse", "Pre-chorus", "Chorus", "Bridge", "Solo", "Break", "Interlude", "Build", "Drop", "Outro", "Ending"
};

static uint8_t typed_for;

static void rename_to(const char *text)
{
    if (typed_for >= app_song()->section_count) return;
    if (strcmp(text, seq_section_name(app_song(), typed_for)) != 0) {
        if (!edit_set_section_name(typed_for, text)) { failed("NAME"); return; }
        app_edited();
    }
    app_say("%s %d: %s", seq_section_is_fill(app_song(), typed_for) ? "Fill" : "Section",
            seq_section_is_fill(app_song(), typed_for) ? row_of(typed_for) - seq_slot_count(app_song()) + 1 : row_of(typed_for) + 1,
            seq_section_name(app_song(), typed_for));
}

void sections_rename(void)
{
    last.param = -1;                            /* its own undo step */
    param = UI_P_NAME;
    typed_for = sel;
    typing_open(seq_section_is_fill(app_song(), sel) ? "Name of the fill" : "Name of the section", name(), EDIT_NAME_BYTES, rename_to);
}

/* NAME: usual ones. TYPE: section, intro, ending, fill. FILL: none, every fill, a new one; of an intro what comes after it. */
int sections_choices(int p)
{
    const seq_song_t *s = app_song();
    if (p == UI_P_NAME) return (int)(sizeof names / sizeof names[0]);
    if (p == UI_P_TYPE) return SEQ_TYPES;
    if (p == UI_P_HARMONY) return 5;
    if (p == UI_P_CHORD) return (int)CHORD_TYPES + 1;
    if (p != UI_P_FILL) return 0;
    if (seq_section_is_fill(s, sel)) { app_say("A fill has no fill of its own"); return 0; }
    if (is_intro()) return seq_slot_count(s);           /* by itself, then all but this one */
    return s->section_count - seq_slot_count(s) + 2;
}

void sections_choice(int p, int i, ui_menu_item_t *item)
{
    const seq_song_t *s = app_song();
    const seq_section_t *sec = &s->sections[sel];
    bool is = seq_section_is_fill(s, sel);
    memset(item, 0, sizeof *item);
    if (p == UI_P_NAME) {
        item->name = names[i];
        item->now = strcmp(names[i], name()) == 0;
        return;
    }
    if (p == UI_P_TYPE) {
        item->name = sections_type_name[i];
        item->now = (int)seq_section_type(s, sel) == i;
        item->off = !item->now && (i == SEQ_TYPE_FILL ? sec->fill != SEQ_NONE || seq_slot_count(s) < 2u : is && used_as_fill(sel));
        return;
    }
    if (p == UI_P_HARMONY) {
        static const char *const t[5] = { "off", "on", "root only", "on in all sections", "off in all sections" };
        item->name = t[i];
        item->now = sec->harmony == i;
        return;
    }
    if (p == UI_P_CHORD) {
        static char text[UI_MENU_MAX][CHORD_NAME_BYTES + 12u];
        char b[CHORD_NAME_BYTES];
        seq_chord_t c = the_chord();
        item->name = text[i % (int)UI_MENU_MAX];
        if (i == 0) {                           /* the one that is played now */
            item->off = !seq_engine_chord(&c);
            c.bass = CHORD_NO_BASS;
            snprintf(text[0], sizeof text[0], "as played: %s", item->off ? "none" : chord_name(&c, b));
            return;
        }
        item->now = c.type == i - 1;
        c.type = (uint8_t)(i - 1);
        snprintf(text[i % (int)UI_MENU_MAX], sizeof text[0], "%s", chord_name(&c, b));
        return;
    }
    if (is_intro()) {
        uint8_t t = i ? follower(i - 1) : SEQ_NONE;
        item->name = i ? seq_section_name(s, t) : "by the name";
        item->now = sec->next == t;
        return;
    }
    if (i == 0) {
        item->name = "none";
        item->now = sec->fill == SEQ_NONE;
    } else if (i == sections_choices(p) - 1) {
        item->name = "+ New fill";
    } else {
        (void)row_of(sel);
        uint8_t f = order[seq_slot_count(s) + i - 1];
        item->name = seq_section_name(s, f);
        item->now = sec->fill == f;
    }
}

void sections_choose(int p, int i)
{
    const seq_song_t *before = app_song();
    param = p;
    last.param = -1;                            /* its own undo step */
    if (p == UI_P_NAME) {
        typed_for = sel;
        rename_to(names[i]);
    } else if (p == UI_P_TYPE) {
        set_type(i);
    } else if (p == UI_P_HARMONY) {
        set_harmony(i < 3 ? sel : SEQ_NONE, i < 3 ? i : i == 3 ? SEQ_HARMONY_ON : SEQ_HARMONY_OFF);
    } else if (p == UI_P_CHORD) {
        seq_chord_t c = the_chord();
        if (i > 0)                         set_chord(c.root, i - 1);
        else if (seq_engine_chord(&c))     set_chord(c.root, c.type);
        else                               app_say("No chord is played: SYSTEM / INPUTS chooses the keyboard");
    } else if (is_intro()) {
        set_next(i ? follower(i - 1) : SEQ_NONE);
    } else if (i > 0 && i == sections_choices(p) - 1) {
        uint8_t f = edit_new_fill(sel);
        if (f == SEQ_NONE) { failed("New fill"); return; }
        if (edit_song()->sections[sel].fill != f) {     /* it had another one */
            app_edited();
            edit_join(true);
            if (!edit_set_fill(sel, f)) { failed("FILL"); return; }
        }
        app_edited();
        app_say("New: %s, fill of %s, still empty", seq_section_name(app_song(), f), name());
    } else {
        uint8_t f = SEQ_NONE;
        (void)row_of(sel);
        if (i > 0) f = order[seq_slot_count(before) + i - 1];
        if (f != before->sections[sel].fill) {
            if (!edit_set_fill(sel, f)) { failed("FILL"); return; }
            app_edited();
        }
        app_say("%s: %s", name(), f == SEQ_NONE ? "no fill" : seq_section_name(app_song(), f));
    }
}

const char *sections_choice_title(int p)
{
    static char t[EDIT_NAME_BYTES + 12u];
    snprintf(t, sizeof t, "%s of %s", p == UI_P_NAME ? "NAME" : p == UI_P_TYPE ? "TYPE" : p == UI_P_HARMONY ? "HARMONY" : p == UI_P_CHORD ? "CHORD" : is_intro() ? "NEXT" : "FILL", name());
    return t;
}

void sections_change(int p, int steps, value_source_t from)
{
    if (p < 0) p = param;
    if (p != UI_P_LENGTH && p != UI_P_FILL && p != UI_P_POSITION && p != UI_P_TYPE && p != UI_P_HARMONY && p != UI_P_CHORD) {
        sections_param(p);
        return;
    }
    param = p;

    /* lists go slower than numbers: 4 steps of a knob or 3 of a finger */
    int div = p == UI_P_LENGTH || from == VALUE_KEY ? 1 : from == VALUE_KNOB ? 4 : 3;
    if (turn.param != p || turn.from != from || (turn.sum > 0) != (steps > 0)) turn.sum = 0;
    turn.param = p;
    turn.from = from;
    turn.sum += steps;
    int d = turn.sum / div;
    turn.sum -= d * div;
    if (d == 0) return;

    uint32_t now = board_millis();
    if (last.param == p && last.section == sel && (uint32_t)(now - last.at) < JOIN_MS) edit_join(true);
    const seq_song_t *before = app_song();
    switch (p) {
    case UI_P_LENGTH:   change_length(d); break;
    case UI_P_FILL:     change_fill(d); break;
    case UI_P_POSITION: change_position(d); break;
    case UI_P_HARMONY: {
        int h = app_song()->sections[sel].harmony + d;
        set_harmony(sel, h < 0 ? 0 : h >= SEQ_HARMONY_MODES ? SEQ_HARMONY_MODES - 1 : h);
        break;
    }
    case UI_P_CHORD:    set_chord(((the_chord().root + d) % 12 + 12) % 12, the_chord().type); break;
    default:            set_type((int)seq_section_type(app_song(), sel) + d); break;
    }
    edit_join(false);
    if (app_song() != before) {
        last.param = p;
        last.section = sel;
        last.at = now;
    }
}
