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

static bool    bar = true, bar_focus;        /* shown in SECTIONS; a step is chosen there */
static int     bar_first;           /* the step on its first tile, a multiple of 8 */
static int     bar_played = -1;     /* it follows the chain when another step begins */

static struct { int param; uint8_t step; uint32_t at; } last = { -1, 0u, 0u };   /* for joining undo steps */
static struct { int param, sum; value_source_t from; } turn = { -1, 0, VALUE_KEY };

static const char *const label[UI_PARAMS] = { "SECTION", "REPEAT", "FILL", "TRANSP.", "INIT", "TEMPO", "POSITION", "AT END" };

static bool later(int p) { return p == SONG_P_FILL || p == SONG_P_TRANSP || p == SONG_P_INIT || p == SONG_P_TEMPO; }

static bool cannot(int p)
{
    if (!later(p)) return false;
    if (p == SONG_P_TEMPO) app_say("TEMPO: the tempo where the step begins, change it in CONTROL");
    else                   app_say("%s: Coming soon", label[p]);
    return true;
}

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

void song_reset(void)
{
    sel = 0u;
    first = bar_first = 0;
    bar_focus = false;
    bar_played = -1;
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
    seq_status_t st;
    seq_engine_status(&st);
    int plays = st.running && st.chain && st.chain_step != SEQ_NONE ? st.chain_step : -1;
    if (plays != bar_played && plays >= 0 && !bar_focus) bar_first = plays / 8 * 8;
    bar_played = plays;
    if (bar_first > g->chain_count) bar_first = g->chain_count / 8 * 8;
    m->chain_bar = bar;
    m->on_bar = bar_focus;
    m->bar_first = bar_first;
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
        case SONG_P_TEMPO: {
            const seq_tempo_t at = { sel, 1u, 0u, 0u, 0u }, *t = seq_tempo_at(g, &at);
            if (t) snprintf(b, n, "%u.%02u", t->tempo_x100 / 100u, t->tempo_x100 % 100u); else snprintf(b, n, "—");
            break;
        }
        case SONG_P_POSITION: snprintf(b, n, "%d", song_first_bar(sel) + 1); break;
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
    bar_first = sel / 8 * 8;
}

void song_move(int dx, int dy) { choose(sel + dx + 8 * dy); }

void song_page(int dir)
{
    if (bar_focus) { choose(sel + dir * 8); return; }
    int f = first + dir * PAGE;
    if (f < 0 || f > count()) return;
    first = f;
    choose(sel + dir * PAGE);
    if (sel < first) choose(first);
}

void song_end(int dir) { choose(dir < 0 ? 0 : count()); }

int  song_selected(void) { fix(); return sel; }
void song_select(int step) { choose(step); }

static int step_bars(const seq_song_t *g, int k) { return g->sections[g->chain[k].section].bars * g->chain[k].repeats; }

int song_first_bar(int step)
{
    const seq_song_t *g = app_song();
    int n = 0;
    for (int k = 0; k < step && k < g->chain_count; k++) n += step_bars(g, k);
    return n;
}

int song_bars(void) { return song_first_bar(count()); }

bool song_place(int b, song_place_t *p)
{
    const seq_song_t *g = app_song();
    int start = 0;
    if (b < 0) return false;
    for (int k = 0; k < g->chain_count; k++) {
        int n = step_bars(g, k), bars = g->sections[g->chain[k].section].bars;
        if (b < start + n) {
            *p = (song_place_t){ k, start, (b - start) / bars + 1, (b - start) % bars, g->chain[k].section };
            return true;
        }
        start += n;
    }
    return false;
}

int song_play_bar(void)
{
    const seq_song_t *g = app_song();
    seq_status_t st;
    seq_engine_status(&st);
    /* with a request or a fill the step is still to come */
    if (st.song != g || !st.running || !st.chain || st.chain_step >= g->chain_count || st.pending != SEQ_NONE || st.in_fill) return -1;
    int bars = g->sections[g->chain[st.chain_step].section].bars, at = (int)(st.section_pos / st.bar_len);
    return song_first_bar(st.chain_step) + (st.chain_pass > 0u ? st.chain_pass - 1 : 0) * bars + (at < bars ? at : bars - 1);     /* its old section may be longer */
}

void song_pick(int tile) { choose(first + tile); }

/* the chain goes to the chosen step */
static void go(void)
{
    seq_engine_chain(sel);
    if (seq_engine_running()) app_say("CHAIN: step %u %s comes next, then the chain goes on", sel + 1u, step_name(sel));
    else                      app_say("CHAIN: PLAY begins with step %u %s", sel + 1u, step_name(sel));
}

void song_tap(int tile)
{
    int k = first + tile;
    if (k > count()) k = count();
    if (k == sel && k < count()) go();
    else                         choose(k);
}

/* ---- the bar in SECTIONS ----------------------------------------------------- */

bool song_bar_shown(void) { return bar; }

void song_bar_show(bool on)
{
    bar = on;
    bar_focus = false;
    app_say(on ? "CHAIN is under the table in SECTIONS" : "CHAIN hidden in SECTIONS, SONG has it: MENU there shows it again");
}

bool song_bar_focus(void) { return bar_focus; }
void song_bar_leave(void) { bar_focus = false; }

void song_bar_enter(void)
{
    if (!bar) return;
    bar_focus = true;
    choose(bar_first);
}

bool song_bar_pick(int tile)
{
    if (bar_first + tile >= count()) return false;
    choose(bar_first + tile);
    bar_focus = true;
    return true;
}

void song_bar_page(int dir)
{
    int pages = (count() < SEQ_MAX_STEPS ? count() : SEQ_MAX_STEPS - 1u) / 8 + 1;
    if (pages == 1) { app_say("CHAIN: one page of steps, hold to open SONG"); return; }
    bar_focus = false;
    bar_first = (bar_first / 8 + dir + pages) % pages * 8;
}

/* ---- changes ----------------------------------------------------------------- */

bool song_start(void)
{
    if (count() == 0u) { app_say("CHAIN is empty: choose a section in SECTIONS, then ADD"); return false; }
    uint8_t k = sel < count() ? sel : 0u;
    seq_engine_chain(k);
    app_say(seq_engine_running() ? "CHAIN: step %u %s comes next" : "Play: CHAIN from step %u %s", k + 1u, step_name(k));
    return !seq_engine_running();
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

/* the free place of the bar: the section chosen in the table goes to the end,
 * and the table keeps the cursor for the next one */
static void append(void)
{
    uint8_t s, p, at = count();
    sections_selected(&s, &p);
    if (!edit_chain_insert(at, s, 1u)) { failed("CHAIN"); return; }
    edited(at);
    if (count() < SEQ_MAX_STEPS) bar_first = count() / 8 * 8;
    app_say("CHAIN: step %u %s", at + 1u, step_name(at));
}

void song_bar_tap(int tile)
{
    int k = bar_first + tile;
    if (k > count() || k >= (int)SEQ_MAX_STEPS) return;
    if (k == count())               { bar_focus = false; append(); }
    else if (bar_focus && k == sel) go();
    else                            (void)song_bar_pick(tile);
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
    if (cannot(p)) return;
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
    if (cannot(p)) return;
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
