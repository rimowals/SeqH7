/*
 * sections.c - see sections.h.
 */
#include "sections.h"
#include "app_priv.h"
#include "song_edit.h"
#include "board.h"
#include <stdio.h>
#include <string.h>

#define JOIN_MS      1000u          /* turns of one knob within this time are one undo step */
#define NEW_BARS     4u             /* length of a new pattern */

static uint8_t sel;                 /* section, index in the song */
static uint8_t sel_part;            /* 0..31 */
static bool    on_name;             /* the cursor is on the section's name, not on a pattern */
static bool    layer;               /* the layer SECTION is shown */
static int     param = UI_P_LENGTH;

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

void sections_reset(void)
{
    sel = 0u;
    sel_part = 0u;
    on_name = false;
    clipboard = 0;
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

void sections_page(int dir)
{
    int n = app_song()->section_count, row = row_of(sel);
    if (layer) select_row((row + n + dir) % n);
    else       select_row(row + dir * UI_SECTION_ROWS);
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
        if (s->sections[sel].pattern[sel_part]) { app_say("PATTERN: Coming soon"); return; }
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
    int i = row_of(sel) / UI_SECTION_ROWS * UI_SECTION_ROWS + row;
    if (i >= app_song()->section_count) return;
    sel = order[i];
    on_name = c == 8;
    if (!on_name) sel_part = (uint8_t)(app_part_bank() * 8 + c);
}

bool sections_tap(int row, int c)
{
    int n = app_song()->section_count, i = row_of(sel) / UI_SECTION_ROWS * UI_SECTION_ROWS + row;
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
    case UI_P_NAME:   app_say("NAME: Coming soon"); break;
    case UI_P_TRANSP: app_say("TRANSPOSE: Coming soon"); break;
    case UI_P_INIT:   app_say("INIT: Coming soon"); break;
    case UI_P_HOTKEY: app_say("The F key follows POSITION"); break;
    default: break;
    }
}

void sections_next_param(int dir)
{
    static const int usable[4] = { UI_P_LENGTH, UI_P_FILL, UI_P_POSITION, UI_P_TYPE };
    int k = 0;
    while (k < 3 && usable[k] < param) k++;
    param = usable[(k + 4 + dir) % 4];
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

static void change_fill(int d)
{
    const seq_song_t *s = app_song();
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

static void change_type(int d)
{
    bool is = seq_section_is_fill(app_song(), sel), want = d > 0;
    if (is != want) {
        if (!edit_set_is_fill(sel, want)) { failed("TYPE"); return; }
        app_edited();
    }
    app_say("%s: %s", name(), want ? "fill" : "section");
}

void sections_change(int p, int steps, value_source_t from)
{
    if (p < 0) p = param;
    if (p != UI_P_LENGTH && p != UI_P_FILL && p != UI_P_POSITION && p != UI_P_TYPE) {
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
    default:            change_type(d); break;
    }
    edit_join(false);
    if (app_song() != before) {
        last.param = p;
        last.section = sel;
        last.at = now;
    }
}
