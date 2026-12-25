/*
 * control.c - see control.h.
 */
#include "control.h"
#include "app_priv.h"
#include "app.h"
#include "song.h"
#include "song_edit.h"
#include "seq_engine.h"
#include "board.h"
#include <stdio.h>

#define JOIN_MS 1000u               /* turns of one knob within this time are one undo step */

static const uint8_t views[3] = { 16, 32, 64 };     /* bars on the screen */
static const char *const view_name[3] = { "16 bar", "32 bar", "64 bar" };
static const char *const label[UI_PARAMS] = { "TRACK", "BAR", "BEAT", "CHANGE", "TEMPO", "FINE", "STEP", "VIEW" };

static int  bar, beat;              /* the cursor, from 0 at the beginning of the chain */
static int  first;                  /* the bar at the left edge, a multiple of the view */
static int  view = 1;
static int  param = CONTROL_P_TEMPO;
static int  played = -1;            /* the page that played: the screen follows when it turns */
static struct { int param, sum; value_source_t from; } turn = { -1, 0, VALUE_KEY };
static struct { int bar, beat; uint32_t at; bool on; } last;        /* for joining undo steps */

static ui_tempo_t changes[SEQ_MAX_TEMPOS];      /* those that are reached */
static int        n_changes;

static int beats(void) { return app_song()->meter_num; }

void control_reset(void)
{
    bar = beat = first = 0;
    played = turn.param = -1;
    last.on = false;
}

static void fix(void)
{
    int n = song_bars();
    if (n < 1) n = 1;
    if (bar >= n) { bar = n - 1; beat = 0; }
    if (beat >= beats()) beat = 0;
    if (first >= n) first = (n - 1) / views[view] * views[view];
}

static void find_changes(void)
{
    const seq_song_t *g = app_song();
    n_changes = 0;
    for (int i = 0; i < g->tempo_count; i++) {
        const seq_tempo_t *t = &g->tempos[i];
        if (!seq_tempo_reached(g, t)) continue;
        changes[n_changes++] = (ui_tempo_t){ song_first_bar(t->step) + (t->pass - 1) * g->sections[g->chain[t->step].section].bars + t->bar, t->beat, t->tempo_x100 };
    }
}

/* -1, 0, 1: change i is before the cursor, at it, after it */
static int side(int i)
{
    int d = changes[i].bar != bar ? changes[i].bar - bar : changes[i].beat - beat;
    return d < 0 ? -1 : d > 0;
}

/* the place of the cursor in the chain, with the tempo there; false: the chain is empty */
static bool place(seq_tempo_t *t)
{
    song_place_t p;
    fix();
    if (!song_place(bar, &p)) return false;
    *t = (seq_tempo_t){ (uint8_t)p.step, (uint8_t)p.pass, (uint8_t)p.bar, (uint8_t)beat, app_tempo() };
    const seq_tempo_t *rules = seq_tempo_at(app_song(), t);
    if (rules) t->tempo_x100 = rules->tempo_x100;
    return true;
}

/* ---- cursor ---------------------------------------------------------------- */

static void set(int b, int q)
{
    int n = song_bars();
    if (b >= n) { b = n - 1; q = beats() - 1; }
    if (b < 0)  { b = 0; q = 0; }
    bar = b;
    beat = q;
    first = b / views[view] * views[view];
    song_place_t p;
    if (song_place(b, &p)) song_select(p.step);     /* CHAIN has the same step chosen */
}

void control_open(void)
{
    int k = song_selected();
    song_place_t p;
    if (song_place(bar, &p) && p.step == k) { set(bar, beat); return; }
    set(song_first_bar(k), 0);
}

void control_move(int bars, int d)
{
    fix();
    if (bars) {
        int b = bar + bars, n = song_bars();
        set(b < 0 ? 0 : b >= n ? n - 1 : b, beat);
    }
    if (d) {
        int at = bar * beats() + beat + d;
        if (at < 0) at = 0;
        set(at / beats(), at % beats());
    }
}

void control_end(int dir) { set(dir < 0 ? 0 : song_bars() - 1, 0); }

void control_page(int dir)
{
    int pages = (song_bars() + views[view] - 1) / views[view];
    if (pages <= 1) { app_say("CONTROL: all bars are on the screen"); return; }
    int f = (first / views[view] + dir + pages) % pages * views[view], n = song_bars();
    set(f + bar % views[view] < n ? f + bar % views[view] : n - 1, 0);
}

void control_next(int dir)
{
    int i;
    fix();
    find_changes();
    if (n_changes == 0) { app_say("TEMPO: no changes in the chain yet"); return; }
    if (dir > 0) { for (i = 0; i < n_changes && side(i) <= 0; i++) { } }
    else         { for (i = n_changes - 1; i >= 0 && side(i) >= 0; i--) { } }
    if (i < 0 || i >= n_changes) { app_say(dir > 0 ? "TEMPO: no change after this place" : "TEMPO: no change before this place"); return; }
    set(changes[i].bar, changes[i].beat);
}

bool control_pick(int row, int x)
{
    if (song_bars() == 0) { app_say("CONTROL: the chain is empty"); return false; }
    if (row >= 3) { app_say("%s: Coming soon", ui_control_name[row]); return false; }
    if (x < UI_TRACK_X - 4) return false;
    int w = UI_TRACK_WIDTH / views[view], b = first + (x > UI_TRACK_X ? x - UI_TRACK_X : 0) / w, q = 0;
    if (b >= first + views[view]) b = first + views[view] - 1;
    if (b >= song_bars()) return false;
    find_changes();
    if (row == 0) {                         /* a change in this bar: the nearest one */
        int near = w;
        for (int i = 0; i < n_changes; i++) {
            int d = UI_TRACK_X + (b - first) * w + changes[i].beat * w / beats() - x;
            if (d < 0) d = -d;
            if (changes[i].bar == b && d <= near) { near = d; q = changes[i].beat; }
        }
    }
    set(b, q);
    return true;
}

void control_tap(int row, int x)
{
    int b = bar, q = beat;
    if (!control_pick(row, x)) return;
    if (row == 1)      app_say("METER: %u/%u in the whole song", app_song()->meter_num, app_song()->meter_den);
    else if (row == 2) app_say("SECTIONS: change them in CHAIN");
    else if (b == bar && q == beat) {
        if (!control_has()) (void)control_add();
        else                app_say("TEMPO: the field TEMPO changes it, DELETE takes it away");
    }
}

/* ---- changes ----------------------------------------------------------------- */

static bool here(const seq_tempo_t *t)
{
    const seq_tempo_t *r = seq_tempo_at(app_song(), t);
    return r != NULL && seq_tempo_order(r, t) == 0;
}

bool control_has(void)
{
    seq_tempo_t t;
    return place(&t) && here(&t);
}

static bool put(const seq_tempo_t *t)
{
    uint32_t now = board_millis();
    if (last.on && last.bar == bar && last.beat == beat && (uint32_t)(now - last.at) < JOIN_MS) edit_join(true);
    bool ok = edit_set_tempo(t);
    edit_join(false);
    if (!ok) { app_say("TEMPO: %s", edit_error()); return false; }
    app_edited();
    last.bar = bar;
    last.beat = beat;
    last.at = now;
    last.on = true;
    app_say("TEMPO: %u.%02u from bar %d beat %d", t->tempo_x100 / 100u, t->tempo_x100 % 100u, bar + 1, beat + 1);
    return true;
}

bool control_add(void)
{
    seq_tempo_t t;
    if (!place(&t)) { app_say("CONTROL: the chain is empty"); return false; }
    last.on = false;
    return here(&t) || put(&t);
}

void control_delete(void)
{
    seq_tempo_t t;
    last.on = false;
    if (!place(&t)) { app_say("CONTROL: the chain is empty"); return; }
    if (!edit_delete_tempo(&t)) { app_say("DELETE: %s", edit_error()); return; }
    app_edited();
    app_say("TEMPO: change at bar %d beat %d deleted", bar + 1, beat + 1);
}

void control_tempo(int delta_x100)
{
    seq_tempo_t t;
    if (!place(&t)) { app_say("CONTROL: the chain is empty"); return; }
    int v = t.tempo_x100 + delta_x100;
    if (v < (int)SEQ_TEMPO_MIN_X100) v = (int)SEQ_TEMPO_MIN_X100;
    if (v > (int)SEQ_TEMPO_MAX_X100) v = (int)SEQ_TEMPO_MAX_X100;
    if (v == t.tempo_x100) return;
    t.tempo_x100 = (uint16_t)v;
    (void)put(&t);
}

/* ---- fields -------------------------------------------------------------------- */

void control_model(ui_model_t *m)
{
    const seq_song_t *g = app_song();
    fix();
    int now = song_play_bar(), page = now < 0 ? -1 : now / views[view] * views[view];
    if (page >= 0 && page != played) first = page;
    played = page;
    find_changes();

    m->track_first = first;
    m->track_bars = views[view];
    m->track_total = song_bars();
    m->track_from = m->track_to = bar;
    m->track_play = now;
    m->control_beat = beat;
    m->control_has = control_has();
    m->tempos = changes;
    m->tempo_changes = n_changes;
    m->tempo_first = app_tempo();
    m->song_param = param;
    seq_tempo_t t = { 0, 0, 0, 0, app_tempo() };
    song_place_t p = { 0, 0, 0, 0, 0u };
    bool on = place(&t) && song_place(bar, &p);
    for (int i = 0; i < UI_PARAMS; i++) {
        char *b = m->song_value[i];
        size_t n = sizeof m->song_value[i];
        m->song_label[i] = label[i];
        m->song_later[i] = false;
        switch (i) {
        case CONTROL_P_TRACK:  snprintf(b, n, "TEMPO"); break;
        case CONTROL_P_BAR:    snprintf(b, n, "%d", bar + 1); break;
        case CONTROL_P_BEAT:   snprintf(b, n, "%d", beat + 1); break;
        case CONTROL_P_CHANGE: {
            int k = 0;
            while (k < n_changes && side(k) < 0) k++;
            if (k < n_changes && side(k) == 0) snprintf(b, n, "%d/%d", k + 1, n_changes);
            else                               snprintf(b, n, "—/%d", n_changes);
            break;
        }
        case CONTROL_P_TEMPO:  snprintf(b, n, "%u.%02u", t.tempo_x100 / 100u, t.tempo_x100 % 100u); break;
        case CONTROL_P_FINE:   snprintf(b, n, ".%02u", t.tempo_x100 % 100u); break;
        case CONTROL_P_STEP:   if (on) snprintf(b, n, "%d %s", p.step + 1, seq_section_name(g, p.section)); else snprintf(b, n, "—"); break;
        default:               snprintf(b, n, "%s", view_name[view]); break;
        }
    }
}

static bool shown_only(int p)
{
    if (p == CONTROL_P_TRACK) { app_say("TRACK: only TEMPO can be changed now, the others: Coming soon"); return true; }
    if (p == CONTROL_P_STEP)  { app_say("STEP: the step of the chain at this bar, change it in CHAIN"); return true; }
    return false;
}

void control_param(int p)
{
    if (p >= 0 && p < UI_PARAMS && !shown_only(p)) param = p;
}

int control_param_now(void) { return param; }

void control_next_param(int dir)
{
    do param = (param + dir + UI_PARAMS) % UI_PARAMS; while (param == CONTROL_P_TRACK || param == CONTROL_P_STEP);
}

static void set_view(int v)
{
    view = v < 0 ? 0 : v > 2 ? 2 : v;
    first = bar / views[view] * views[view];
}

void control_change(int p, int steps, value_source_t source)
{
    if (p < 0) p = param;
    if (p >= UI_PARAMS || shown_only(p)) return;
    param = p;
    int div = source == VALUE_KEY || p == CONTROL_P_BAR || p == CONTROL_P_TEMPO || p == CONTROL_P_FINE ? 1 : source == VALUE_KNOB ? 4 : 3;
    if (turn.param != p || turn.from != source || (turn.sum > 0) != (steps > 0)) turn.sum = 0;
    turn.param = p;
    turn.from = source;
    turn.sum += steps;
    int d = turn.sum / div;
    turn.sum -= d * div;
    if (d == 0) return;
    switch (p) {
    case CONTROL_P_BAR:    control_move(d, 0); break;
    case CONTROL_P_BEAT:   control_move(0, d); break;
    case CONTROL_P_CHANGE: control_next(d); break;
    case CONTROL_P_TEMPO:  control_tempo(d * 100); break;
    case CONTROL_P_FINE:   control_tempo(d); break;
    default:               set_view(view + d); break;
    }
}

int control_choices(int p) { return p == CONTROL_P_VIEW ? 3 : 0; }

void control_choice(int p, int i, ui_menu_item_t *item)
{
    (void)p;
    *item = (ui_menu_item_t){ view_name[i], false, i == view, false };
}

void control_choose(int p, int i)
{
    param = p;
    set_view(i);
}

const char *control_choice_title(int p) { (void)p; return "VIEW: bars on the screen"; }
