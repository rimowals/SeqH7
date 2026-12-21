/*
 * song.c - see song.h.
 */
#include "song.h"
#include "app_priv.h"
#include "song_edit.h"
#include "seq_engine.h"
#include "board.h"
#include <stdio.h>

#define JOIN_MS 1000u               /* turns of one knob within this time are one undo step */
#define PAGE    UI_CHAIN_TILES

static uint8_t sel;                 /* the chosen step; chain_count = the free place after the last */
static int     first;               /* the step on the first tile, a multiple of 8 */
static int     param = SONG_P_SECTION;

static struct { int param; uint8_t step; uint32_t at; } last = { -1, 0u, 0u };   /* for joining undo steps */
static struct { int param, sum; value_source_t from; } turn = { -1, 0, VALUE_KEY };

static const char *const label[UI_PARAMS] = { "SECTION", "REPEAT", "FILL", "TRANSP.", "INIT", "TEMPO", "POSITION", "AT END" };

static bool later(int p) { return p == SONG_P_FILL || p == SONG_P_TRANSP || p == SONG_P_INIT || p == SONG_P_TEMPO; }

static uint8_t count(void) { return app_song()->chain_count; }

/* the chosen one exists and is on the tiles */
static void fix(void)
{
    uint8_t n = count();
    if (sel > n) sel = n;
    if (sel >= SEQ_MAX_STEPS) sel = SEQ_MAX_STEPS - 1u;
    if (sel < first) first = sel / 8 * 8;
    if (sel >= first + PAGE) first = (sel / 8 - (PAGE / 8 - 1)) * 8;
}

static void failed(const char *what) { app_say("%s: %s", what, edit_error()); }

static const char *step_name(uint8_t k)
{
    const seq_song_t *g = app_song();
    return seq_section_name(g, g->chain[k].section);
}

/* the bar where step k begins, from 1 */
static unsigned bar_of(uint8_t k)
{
    const seq_song_t *g = app_song();
    unsigned bar = 1u;
    for (uint8_t i = 0; i < k && i < g->chain_count; i++) bar += (unsigned)g->sections[g->chain[i].section].bars * g->chain[i].repeats;
    return bar;
}

void song_reset(void)
{
    sel = 0u;
    first = 0;
    last.param = turn.param = -1;
}

bool song_has_step(void) { fix(); return sel < count(); }

void song_model(ui_model_t *m)
{
    const seq_song_t *g = app_song();
    fix();
    m->chain_first = first;
    m->chain_sel = sel;
    m->song_param = param;
    bool step = sel < g->chain_count;
    for (int i = 0; i < UI_PARAMS; i++) {
        m->song_label[i] = label[i];
        m->song_later[i] = later(i);
        char *b = m->song_value[i];
        size_t n = sizeof m->song_value[i];
        switch (i) {
        case SONG_P_SECTION:  snprintf(b, n, "%s", step ? step_name(sel) : "—"); break;
        case SONG_P_REPEAT:   snprintf(b, n, "%u", step ? g->chain[sel].repeats : 1u); break;
        case SONG_P_FILL:     snprintf(b, n, "none"); break;
        case SONG_P_TRANSP:   snprintf(b, n, "0"); break;
        case SONG_P_INIT:     snprintf(b, n, "none"); break;
        case SONG_P_TEMPO:    snprintf(b, n, "—"); break;
        case SONG_P_POSITION: snprintf(b, n, "%u", bar_of(sel)); break;
        default:              snprintf(b, n, "%s", g->chain_loop ? "Loop" : "Stop"); break;
        }
    }
}

/* ---- cursor ---------------------------------------------------------------- */

static void choose(int k)
{
    if (k < 0) k = 0;
    if (k > count()) k = count();
    sel = (uint8_t)k;
    fix();
}

void song_move(int dx, int dy) { choose(sel + dx + 8 * dy); }

void song_page(int dir)
{
    int f = first + dir * PAGE;
    if (f < 0 || f > count()) return;
    first = f;
    choose(sel + dir * PAGE);
    if (sel < first) choose(first);
}

void song_end(int dir) { choose(dir < 0 ? 0 : count()); }

void song_pick(int tile) { choose(first + tile); }

void song_tap(int tile)
{
    int k = first + tile;
    if (k > count()) k = count();
    if (k != sel || k >= count()) {
        choose(k);
        return;
    }
    seq_engine_chain(sel);
    if (seq_engine_running()) app_say("CHAIN: step %u %s comes next, then the chain goes on", sel + 1u, step_name(sel));
    else                      app_say("CHAIN: PLAY begins with step %u %s", sel + 1u, step_name(sel));
}

/* ---- changes ----------------------------------------------------------------- */

bool song_start(void)
{
    if (count() == 0u) { app_say("CHAIN is empty: choose a section in SECTIONS, then ADD"); return false; }
    uint8_t k = sel < count() ? sel : 0u;
    seq_engine_chain(k);
    if (seq_engine_running()) { app_say("CHAIN: step %u %s comes next", k + 1u, step_name(k)); return false; }
    return true;
}

static void edited(uint8_t now)
{
    app_edited();
    choose(now);
}

void song_add(void)
{
    const seq_song_t *g = app_song();
    uint8_t s, p;
    sections_selected(&s, &p);
    if (seq_section_is_fill(g, s)) s = seq_slot_section(g, 0u);
    uint8_t at = sel < g->chain_count ? (uint8_t)(sel + 1u) : g->chain_count;
    if (!edit_chain_insert(at, s, 1u)) { failed("ADD"); return; }
    edited(at);
    app_say("CHAIN: step %u %s", at + 1u, step_name(at));
}

void song_insert(void)
{
    const seq_song_t *g = app_song();
    if (sel >= g->chain_count) { song_add(); return; }
    seq_step_t st = g->chain[sel];
    if (!edit_chain_insert(sel, st.section, st.repeats)) { failed("INSERT"); return; }
    edited(sel);
    app_say("CHAIN: step %u %s, a copy", sel + 1u, step_name(sel));
}

void song_delete(void)
{
    if (sel >= count()) { app_say("DELETE: choose a step"); return; }
    uint8_t k = sel;
    if (!edit_chain_delete(k)) { failed("DELETE"); return; }
    edited(k);
    app_say("CHAIN: step %u deleted", k + 1u);
}

void song_shift(int dir)
{
    int to = sel + dir;
    if (sel >= count() || to < 0 || to >= count()) { app_say("MOVE: no place there"); return; }
    if (!edit_chain_move(sel, (uint8_t)to)) { failed("MOVE"); return; }
    edited((uint8_t)to);
    app_say("CHAIN: %s is step %d now", step_name(sel), to + 1);
}

/* ---- fields -------------------------------------------------------------------- */

void song_param(int p)
{
    if (p < 0 || p >= UI_PARAMS) return;
    if (later(p)) { app_say("%s: Coming soon", label[p]); return; }
    param = p;
    if (p == SONG_P_POSITION) app_say("POSITION: the bar where the step begins, after the steps before it");
}

void song_next_param(int dir)
{
    int p = param;
    do p = (p + dir + UI_PARAMS) % UI_PARAMS; while (later(p));
    param = p;
}

static void set_section(int s)
{
    const seq_song_t *g = app_song();
    if (sel >= g->chain_count) {
        if (!edit_chain_insert(sel, (uint8_t)s, 1u)) { failed("SECTION"); return; }
    } else if (!edit_chain_set(sel, (uint8_t)s, g->chain[sel].repeats)) {
        failed("SECTION");
        return;
    }
    edited(sel);
    app_say("Step %u: %s", sel + 1u, step_name(sel));
}

static void change_section(int d)
{
    const seq_song_t *g = app_song();
    int slots = seq_slot_count(g), i = 0;
    if (sel < g->chain_count) {
        while (i < slots && seq_slot_section(g, (uint8_t)i) != g->chain[sel].section) i++;
        i += d;
    } else {
        i = d > 0 ? d - 1 : 0;
    }
    if (i < 0) i = 0;
    if (i >= slots) i = slots - 1;
    uint8_t s = seq_slot_section(g, (uint8_t)i);
    if (sel < g->chain_count && s == g->chain[sel].section) return;
    set_section(s);
}

static void change_repeat(int d)
{
    const seq_song_t *g = app_song();
    if (sel >= g->chain_count) { app_say("REPEAT: ADD a step first"); return; }
    int r = g->chain[sel].repeats + d;
    if (r < 1) r = 1;
    if (r > (int)SEQ_MAX_REPEATS) r = (int)SEQ_MAX_REPEATS;
    if (r != g->chain[sel].repeats) {
        if (!edit_chain_set(sel, g->chain[sel].section, (uint8_t)r)) { failed("REPEAT"); return; }
        edited(sel);
    }
    app_say("Step %u: %s %d time%s", sel + 1u, step_name(sel), r, r == 1 ? "" : "s");
}

static void set_loop(bool loop)
{
    if (app_song()->chain_loop != loop) {
        if (!edit_chain_loop(loop)) { failed("AT END"); return; }
        app_edited();
    }
    app_say(loop ? "AT END: the chain begins again" : "AT END: the song stops after the last step");
}

void song_change(int p, int steps, value_source_t from)
{
    if (p < 0) p = param;
    if (p < 0 || p >= UI_PARAMS) return;
    if (later(p)) { app_say("%s: Coming soon", label[p]); return; }
    if (p == SONG_P_POSITION) { app_say("POSITION follows the steps before it: change them"); return; }
    param = p;
    /* lists go slower than numbers: 4 steps of a knob or 3 of a finger */
    int div = p == SONG_P_REPEAT || from == VALUE_KEY ? 1 : from == VALUE_KNOB ? 4 : 3;
    if (turn.param != p || turn.from != from || (turn.sum > 0) != (steps > 0)) turn.sum = 0;
    turn.param = p;
    turn.from = from;
    turn.sum += steps;
    int d = turn.sum / div;
    turn.sum -= d * div;
    if (d == 0) return;

    uint32_t now = board_millis();
    if (last.param == p && last.step == sel && (uint32_t)(now - last.at) < JOIN_MS) edit_join(true);
    const seq_song_t *before = app_song();
    switch (p) {
    case SONG_P_SECTION: change_section(d); break;
    case SONG_P_REPEAT:  change_repeat(d); break;
    default:             set_loop(d > 0); break;
    }
    edit_join(false);
    if (app_song() != before) {
        last.param = p;
        last.step = sel;
        last.at = now;
    }
}

/* ---- lists of values ------------------------------------------------------------ */

int song_choices(int p)
{
    if (p == SONG_P_SECTION) return seq_slot_count(app_song());
    if (p == SONG_P_AT_END) return 2;
    return 0;
}

void song_choice(int p, int i, ui_menu_item_t *item)
{
    const seq_song_t *g = app_song();
    item->off = item->red = false;
    if (p == SONG_P_SECTION) {
        uint8_t s = seq_slot_section(g, (uint8_t)i);
        item->name = seq_section_name(g, s);
        item->now = sel < g->chain_count && g->chain[sel].section == s;
    } else {
        item->name = i ? "Loop: begin again" : "Stop";
        item->now = (i != 0) == g->chain_loop;
    }
}

void song_choose(int p, int i)
{
    param = p;
    if (p == SONG_P_SECTION) set_section(seq_slot_section(app_song(), (uint8_t)i));
    else if (p == SONG_P_AT_END) set_loop(i != 0);
}

const char *song_choice_title(int p) { return p == SONG_P_SECTION ? "SECTION of the step" : "AT END of the chain"; }
