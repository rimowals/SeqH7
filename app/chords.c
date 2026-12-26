/*
 * chords.c - see chords.h.
 */
#include "chords.h"
#include "app_priv.h"
#include "song.h"
#include "song_edit.h"
#include "seq_engine.h"
#include "board.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define JOIN_MS 1000u               /* turns of one knob within this time are one undo step */

const char *const chords_param_name[CHORDS_PARAMS] = { "BAR", "BEAT", "CHANGE", "ROOT", "TYPE", "BASS", "STEP", "REC" };
static const char *const step_name[4] = { "1 beat", "2 beat", "1 bar", "2 bar" };

static int  bar, beat, first;       /* the cursor, the bar of the first cell */
static int  param = CHORDS_P_ROOT, step = 2;
static int  played = -1;            /* the page that played */
static struct { int param, sum; value_source_t from; } turn = { -1, 0, VALUE_KEY };
static struct { int bar, beat, param; uint32_t at; bool on; } last;

static chords_place_t shown[SEQ_MAX_CHORDS];
static int            n_shown;
static seq_chord_change_t list[SEQ_MAX_CHORDS + 1u];        /* the next version of the track */

/* recording */
static bool rec;
static int  rec_from = -1;          /* the beat of the last chord recorded, -1 = none in this pass */
static int  rec_now;                /* the beat that played last */
static const seq_song_t *rec_song;  /* after its last change: the next one is the same undo step */

static int beats(void) { return app_song()->meter_num; }

static void fix(void)
{
    int n = song_bars();
    if (n < 1) n = 1;
    if (bar >= n) { bar = n - 1; beat = 0; }
    if (beat >= beats()) beat = 0;
    if (first >= n) first = (n - 1) / CHORDS_CELLS * CHORDS_CELLS;
}

void chords_reset(void)
{
    bar = beat = first = 0;
    played = turn.param = rec_from = -1;
    last.on = false;
    rec_song = 0;
    chords_record(false);
}

static int bar_of(const seq_tempo_t *t)
{
    const seq_song_t *g = app_song();
    return song_first_bar(t->step) + (t->pass - 1) * g->sections[g->chain[t->step].section].bars + t->bar;
}

void chords_refresh(void)
{
    const seq_song_t *g = app_song();
    fix();
    n_shown = 0;
    for (int i = 0; i < g->chord_count; i++) {
        seq_tempo_t t = seq_chord_place(&g->chords[i]);
        if (seq_tempo_reached(g, &t)) shown[n_shown++] = (chords_place_t){ bar_of(&t), t.beat, &g->chords[i] };
    }
    int now = song_play_bar(), page = now < 0 ? -1 : now / CHORDS_CELLS * CHORDS_CELLS;
    if (page >= 0 && page != played) first = page;
    played = page;
}

int  chords_count(void)                  { return n_shown; }
const chords_place_t *chords_get(int i)  { return &shown[i]; }
int  chords_first(void)                  { return first; }
int  chords_bars(void)                   { return song_bars(); }
int  chords_play_bar(void)               { return song_play_bar(); }
void chords_cursor(int *b, int *q)       { *b = bar; *q = beat; }
bool chords_recording(void)              { return rec; }
int  chords_param_now(void)              { return param; }

static seq_chord_t chord_of(const seq_chord_change_t *c)
{
    return (seq_chord_t){ c->root, (uint8_t)(c->type ? c->type - 1u : CHORD_MAJ), c->bass };
}

const char *chords_text(const seq_chord_change_t *c, char b[CHORD_NAME_BYTES])
{
    seq_chord_t k = chord_of(c);
    if (c->type) return chord_name(&k, b);
    snprintf(b, CHORD_NAME_BYTES, "N.C.");
    return b;
}

/* ---- places ----------------------------------------------------------------- */

static bool place(int b, int q, seq_chord_change_t *c)      /* false: the chain ends before */
{
    song_place_t p;
    if (!song_place(b, &p)) return false;
    c->step = (uint8_t)p.step;
    c->pass = (uint8_t)p.pass;
    c->bar = (uint8_t)p.bar;
    c->beat = (uint8_t)q;
    return true;
}

static void set_cursor(int b, int q)
{
    int n = song_bars();
    if (b >= n) { b = n - 1; q = beats() - 1; }
    if (b < 0)  { b = 0; q = 0; }
    bar = b;
    beat = q;
    first = b / CHORDS_CELLS * CHORDS_CELLS;
    song_place_t p;
    if (song_place(b, &p)) song_select(p.step);     /* CHAIN has the same step chosen */
}

void chords_open(void)
{
    int k = song_selected();
    song_place_t p;
    if (song_place(bar, &p) && p.step == k) { set_cursor(bar, beat); return; }
    set_cursor(song_first_bar(k), 0);
}

void chords_move(int bars, int d)
{
    int n = song_bars();
    fix();
    if (bars) set_cursor(bar + bars < 0 ? 0 : bar + bars >= n ? n - 1 : bar + bars, beat);
    if (d) {
        int at = bar * beats() + beat + d;
        if (at < 0) at = 0;
        set_cursor(at / beats(), at % beats());
    }
}

void chords_end(int dir) { set_cursor(dir < 0 ? 0 : song_bars() - 1, 0); }

bool chords_page(int dir)
{
    int f = first + dir * CHORDS_CELLS;
    if (f < 0 || f >= song_bars()) return false;
    set_cursor(f, 0);
    return true;
}

/* -1, 0, 1: change i is before the cursor, at it, after it */
static int side(int i)
{
    int d = shown[i].bar != bar ? shown[i].bar - bar : shown[i].beat - beat;
    return d < 0 ? -1 : d > 0;
}

void chords_next(int dir)
{
    int i;
    chords_refresh();
    if (n_shown == 0) { app_say("CHORDS: none in the chain yet"); return; }
    if (dir > 0) { for (i = 0; i < n_shown && side(i) <= 0; i++) { } }
    else         { for (i = n_shown - 1; i >= 0 && side(i) >= 0; i--) { } }
    if (i < 0 || i >= n_shown) { app_say("CHORDS: no chord %s this place", dir > 0 ? "after" : "before"); return; }
    set_cursor(shown[i].bar, shown[i].beat);
}

bool chords_pick(int cell, int x)
{
    int b = first + cell, q = beat;
    if (song_bars() == 0) { app_say("CHORDS: the chain is empty, add steps in CHAIN"); return false; }
    if (b >= song_bars()) return false;
    if (x >= 0) q = (x - 4 - cell % CHORDS_IN_ROW * 176) * beats() / 172;
    else if (b != bar) q = 0;
    set_cursor(b, q < 0 ? 0 : q >= beats() ? beats() - 1 : q);
    return true;
}

bool chords_tap(int cell, int x)
{
    int b = bar, q = beat;
    if (!chords_pick(cell, x) || b != bar || q != beat) return false;
    if (chords_has()) return true;
    (void)chords_add();
    return false;
}

/* ---- the track -------------------------------------------------------------- */

static int load(void)
{
    const seq_song_t *g = app_song();
    if (g->chord_count) memcpy(list, g->chords, g->chord_count * sizeof list[0]);
    return g->chord_count;
}

/* The chord that rules at a place, that one too when `with`. False: none yet. */
static bool ruling(const seq_chord_change_t *at, bool with, int n, seq_chord_change_t *c)
{
    bool found = false;
    for (int i = 0; i < n; i++) {
        int d = seq_chord_order(&list[i], at);
        seq_tempo_t t = seq_chord_place(&list[i]);
        if (d > 0 || (d == 0 && !with)) break;
        if (!seq_tempo_reached(app_song(), &t)) continue;
        *c = list[i];
        found = true;
    }
    return found;
}

static int put(int n, const seq_chord_change_t *c)          /* n after it, -1 = no room */
{
    int i = 0;
    while (i < n && seq_chord_order(&list[i], c) < 0) i++;
    if (i < n && seq_chord_order(&list[i], c) == 0) { list[i] = *c; return n; }
    if (n >= (int)SEQ_MAX_CHORDS) return -1;
    memmove(&list[i + 1], &list[i], (size_t)(n - i) * sizeof list[0]);
    list[i] = *c;
    return n + 1;
}

static bool save(int n, const char *what, const char *name)
{
    if (n < 0) { app_say("CHORDS: %u at most", SEQ_MAX_CHORDS); return false; }
    bool ok = edit_set_chords(list, (uint16_t)n, what, name);
    edit_join(false);
    if (!ok) { app_say("CHORDS: %s", edit_error()); return false; }
    app_edited();
    return true;
}

/* The change at the cursor, or what a new one begins with. *is: it is there. False: the chain is empty. */
static bool here(seq_chord_change_t *c, bool *is)
{
    seq_chord_change_t at = { 0 };
    seq_chord_t k;
    *is = false;
    fix();
    if (!place(bar, beat, &at)) return false;
    *c = at;
    c->type = CHORD_MAJ + 1u;
    c->bass = CHORD_NO_BASS;
    seq_chord_change_t r;
    if (ruling(&at, true, load(), &r)) {
        *is = seq_chord_order(&r, &at) == 0;
        c->root = r.root;
        c->type = r.type;
        c->bass = r.bass;
    } else if (seq_engine_chord(&k)) {
        c->root = k.root;
        c->type = (uint8_t)(k.type + 1u);
        c->bass = k.bass;
    }
    return true;
}

bool chords_has(void)
{
    seq_chord_change_t c;
    bool is;
    return here(&c, &is) && is;
}

static bool follows(void)                       /* some section of the chain does */
{
    const seq_song_t *g = app_song();
    for (int i = 0; i < g->chain_count; i++) if (g->sections[g->chain[i].section].harmony != SEQ_HARMONY_OFF) return true;
    return false;
}

static bool put_here(const seq_chord_change_t *c, bool turning)
{
    char b[CHORD_NAME_BYTES];
    if (turning && last.on && last.bar == bar && last.beat == beat && last.param == param && (uint32_t)(board_millis() - last.at) < JOIN_MS) edit_join(true);
    if (!save(put(load(), c), "chord", chords_text(c, b))) return false;
    last.bar = bar;
    last.beat = beat;
    last.param = param;
    last.at = board_millis();
    last.on = turning;
    if (follows()) app_say("%s from bar %d beat %d", b, bar + 1, beat + 1);
    else           app_say("%s, but no section follows: PARTS / HARMONY", b);
    return true;
}

bool chords_add(void)
{
    seq_chord_change_t c;
    seq_chord_t k;
    bool is;
    if (!here(&c, &is)) { app_say("CHORDS: the chain is empty, add steps in CHAIN"); return false; }
    if (is) return true;
    if (seq_engine_chord(&k)) { c.root = k.root; c.type = (uint8_t)(k.type + 1u); c.bass = k.bass; }      /* as it is played */
    return put_here(&c, false);
}

void chords_delete(void)
{
    seq_chord_change_t c;
    char b[CHORD_NAME_BYTES];
    bool is;
    last.on = false;
    if (!here(&c, &is) || !is) { app_say("CHORDS: no chord at this place"); return; }
    int n = load(), k = 0;
    for (int i = 0; i < n; i++) if (seq_chord_order(&list[i], &c) != 0) list[k++] = list[i];
    if (save(k, "delete chord", chords_text(&c, b))) app_say("Deleted: %s at bar %d beat %d", b, bar + 1, beat + 1);
}

void chords_clear(void)
{
    last.on = false;
    if (app_song()->chord_count == 0u) { app_say("CHORDS: none in the chain yet"); return; }
    if (save(0, "delete", "all chords")) app_say("All chords deleted  (UNDO brings them back)");
}

static int by_place(const void *a, const void *b) { return seq_chord_order(a, b); }

void chords_everywhere(void)
{
    static seq_chord_change_t part[SEQ_MAX_CHORDS];
    const seq_song_t *g = app_song();
    seq_chord_change_t at = { 0 }, c;
    int k = 0, n = load(), m = 0, places = 0;
    last.on = false;
    fix();
    if (!place(bar, 0, &at)) { app_say("CHORDS: the chain is empty, add steps in CHAIN"); return; }
    uint8_t section = g->chain[at.step].section;
    at.bar = 0u;
    if (ruling(&at, true, n, &c)) {             /* it begins with the one from before */
        c.step = at.step;
        c.pass = at.pass;
        c.bar = c.beat = 0u;
        part[k++] = c;
    }
    for (int i = 0; i < n; i++) {
        const seq_chord_change_t *x = &list[i];
        if (x->step == at.step && x->pass == at.pass && x->bar < g->sections[section].bars && (x->bar || x->beat) && k < (int)SEQ_MAX_CHORDS) part[k++] = *x;
    }
    if (k == 0) { app_say("CHORDS: %s has none here", seq_section_name(g, section)); return; }
    for (int i = 0; i < n; i++) if (g->chain[list[i].step].section != section) list[m++] = list[i];
    for (int s = 0; s < g->chain_count; s++) {
        for (int p = 1; g->chain[s].section == section && p <= g->chain[s].repeats; p++, places++) {
            if (m + k > (int)SEQ_MAX_CHORDS) { app_say("CHORDS: %u at most", SEQ_MAX_CHORDS); return; }
            for (int i = 0; i < k; i++) {
                list[m] = part[i];
                list[m].step = (uint8_t)s;
                list[m++].pass = (uint8_t)p;
            }
        }
    }
    qsort(list, (size_t)m, sizeof list[0], by_place);
    if (save(m, "chords of", seq_section_name(g, section))) app_say("The same chords in every %s: %d time%s", seq_section_name(app_song(), section), places, places == 1 ? "" : "s");
}

/* ---- recording ---------------------------------------------------------------- */

void chords_record(bool on)
{
    if (rec == on) return;
    rec = on;
    rec_from = -1;
    rec_song = 0;
    seq_engine_record_chords(on);
}

/* Takes away the changes after beat `from` and before `to`. */
static int erase(int n, int from, int to)
{
    int k = 0;
    for (int i = 0; i < n; i++) {
        seq_tempo_t t = seq_chord_place(&list[i]);
        int at = seq_tempo_reached(app_song(), &t) ? bar_of(&t) * beats() + t.beat : -1;
        if (at <= from || at >= to) list[k++] = list[i];
    }
    return k;
}

static bool rec_save(int n, const char *name)
{
    if (rec_song != 0 && rec_song == app_song()) edit_join(true);       /* one take is one undo step */
    if (!save(n, "record", name)) return false;
    rec_song = app_song();
    return true;
}

/* the chain stopped or began again: what was not played over since the last chord goes */
static void rec_end(void)
{
    int n = load(), k;
    if (rec_from >= 0 && rec_now > rec_from) {
        k = erase(n, rec_from, rec_now + 1);
        if (k != n) (void)rec_save(k, "chords");
    }
    rec_from = -1;
}

static void rec_put(int at, const seq_chord_t *chord)
{
    seq_chord_change_t c = { 0 }, r;
    char b[CHORD_NAME_BYTES];
    int total = song_bars() * beats();
    if (at >= total) {
        if (!app_song()->chain_loop) return;    /* after the last beat: it is never heard */
        at = 0;
    }
    if (at < rec_from) rec_end();
    if (!place(at / beats(), at % beats(), &c)) return;
    c.root = chord->root;
    c.type = (uint8_t)(chord->type + 1u);
    c.bass = chord->bass;
    int n = load();
    if (rec_from >= 0 && at > rec_from) n = erase(n, rec_from, at);
    bool same = ruling(&c, false, n, &r) && r.root == c.root && r.type == c.type && r.bass == c.bass;
    if (same) n = erase(n, at - 1, at + 1);
    else      n = put(n, &c);
    if (rec_save(n, "chords")) app_say("REC: %s at bar %d beat %d", chords_text(&c, b), at / beats() + 1, at % beats() + 1);
    rec_from = at;
    rec_now = at;
}

static void step_on(void)
{
    if (step < 2) chords_move(0, step + 1);
    else          set_cursor(bar + step - 1 < song_bars() ? bar + step - 1 : song_bars() - 1, beat);
}

void chords_poll(bool on_screen)
{
    seq_chord_played_t p;
    if (rec && !on_screen) { rec_end(); chords_record(false); }
    while (seq_engine_chord_played(&p)) {
        if (!rec) continue;
        const seq_song_t *g = app_song();
        if (song_bars() == 0) { app_say("CHORDS: the chain is empty, add steps in CHAIN"); continue; }
        if (p.chain) {
            uint32_t beat_len = (4u * SEQ_PPQN) / g->meter_den;
            if (p.step >= g->chain_count) continue;
            int pass_bars = g->sections[g->chain[p.step].section].bars;
            rec_put((song_first_bar(p.step) + (p.pass - 1) * pass_bars) * beats() + (int)((p.pos + beat_len - 1u) / beat_len), &p.chord);     /* the beat it is heard from */
        } else if (seq_engine_running()) {
            app_say("REC: the chain does not play, PLAY begins it");
        } else {
            seq_chord_change_t c;
            bool is;
            if (!here(&c, &is)) continue;
            c.root = p.chord.root;
            c.type = (uint8_t)(p.chord.type + 1u);
            c.bass = p.chord.bass;
            if (put_here(&c, false)) step_on();
        }
    }
    if (!rec) return;
    seq_status_t st;
    seq_engine_status(&st);
    if (!st.running || !st.chain) { rec_end(); return; }
    int now = song_play_bar();
    if (now < 0) return;                        /* the engine has not taken the last change yet, a fill */
    now = now * beats() + (int)(st.section_pos % st.bar_len / st.beat_len);
    if (rec_from >= 0 && now + 1 < rec_from) rec_end();     /* from the beginning again; a chord may come a little before its beat */
    else if (now > rec_now || rec_from < 0)  rec_now = now;
}

/* ---- fields ------------------------------------------------------------------- */

static const char *root_text(int root, char b[CHORD_NAME_BYTES])
{
    seq_chord_t c = { (uint8_t)root, CHORD_MAJ, CHORD_NO_BASS };
    return chord_name(&c, b);
}

static const char *type_text(int type, char b[CHORD_NAME_BYTES])
{
    seq_chord_t c = { 0u, (uint8_t)type, CHORD_NO_BASS };
    (void)chord_name(&c, b);
    return b[1] ? b + 1 : "major";
}

void chords_value(int p, char *b, size_t n)
{
    seq_chord_change_t c;
    char t[CHORD_NAME_BYTES];
    bool is, on = here(&c, &is);
    snprintf(b, n, "—");
    switch (p) {
    case CHORDS_P_BAR:  snprintf(b, n, "%d", bar + 1); return;
    case CHORDS_P_BEAT: snprintf(b, n, "%d", beat + 1); return;
    case CHORDS_P_CHANGE: {
        int k = 0;
        while (k < n_shown && side(k) < 0) k++;
        if (k < n_shown && side(k) == 0) snprintf(b, n, "%d/%d", k + 1, n_shown);
        else                             snprintf(b, n, "—/%d", n_shown);
        return;
    }
    case CHORDS_P_STEP: snprintf(b, n, "%s", step_name[step]); return;
    case CHORDS_P_REC:  snprintf(b, n, "%s", rec ? "on" : "off"); return;
    default: break;
    }
    if (!on) return;
    const char *v = p == CHORDS_P_ROOT ? (c.type ? root_text(c.root, t) : "N.C.") : c.type == 0u ? "—"
                  : p == CHORDS_P_TYPE ? type_text(c.type - 1, t) : c.bass < 12u ? root_text(c.bass, t) : "root";
    snprintf(b, n, is ? "%s" : "(%s)", v);      /* in brackets: from before */
}

static void toggle_rec(void)
{
    if (rec) rec_end();
    chords_record(!rec);
    if (!rec)                         app_say("REC: off");
    else if (!follows())              app_say("REC: on, but no section follows: PARTS / HARMONY");
    else if (seq_engine_running())    app_say("REC: the chords you play go into the chain");
    else                              app_say("REC: play chords one after another, or PLAY and go on");
}

void chords_param(int p)
{
    if (p < 0 || p >= CHORDS_PARAMS) return;
    param = p;
    if (p == CHORDS_P_REC) toggle_rec();
    else if (p == CHORDS_P_ROOT || p == CHORDS_P_TYPE || p == CHORDS_P_BASS || p == CHORDS_P_STEP) app_say("%s: hold to choose from a list, or drag up or down", chords_param_name[p]);
}

void chords_next_param(int dir) { param = (param + CHORDS_PARAMS + dir) % CHORDS_PARAMS; }

static int limit(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

static void set_step(int v)
{
    step = limit(v, 0, 3);
    app_say("STEP: %s after each chord", step_name[step]);
}

void chords_change(int p, int steps, value_source_t from)
{
    seq_chord_change_t c;
    bool is;
    if (p < 0) p = param;
    if (p >= CHORDS_PARAMS) return;
    param = p;
    int div = p <= CHORDS_P_BEAT || from == VALUE_KEY ? 1 : from == VALUE_KNOB ? 4 : 3;
    if (turn.param != p || turn.from != from || (turn.sum > 0) != (steps > 0)) turn.sum = 0;
    turn.param = p;
    turn.from = from;
    turn.sum += steps;
    int d = turn.sum / div;
    turn.sum -= d * div;
    if (d == 0) return;
    switch (p) {
    case CHORDS_P_BAR:    chords_move(d, 0); return;
    case CHORDS_P_BEAT:   chords_move(0, d); return;
    case CHORDS_P_CHANGE: chords_next(d); return;
    case CHORDS_P_STEP:   set_step(step + d); return;
    case CHORDS_P_REC:    if (rec != (d > 0)) toggle_rec(); return;
    default: break;
    }
    if (!here(&c, &is)) { app_say("CHORDS: the chain is empty, add steps in CHAIN"); return; }
    if (c.type == 0u)            { c.type = CHORD_MAJ + 1u; c.bass = CHORD_NO_BASS; }
    else if (p == CHORDS_P_ROOT) c.root = (uint8_t)(((c.root + d) % 12 + 12) % 12);
    else if (p == CHORDS_P_TYPE) c.type = (uint8_t)limit(c.type + d, 1, CHORD_TYPES);
    else {
        int v = limit((c.bass < 12u ? c.bass + 1 : 0) + d, 0, 12);
        c.bass = v ? (uint8_t)(v - 1) : CHORD_NO_BASS;
    }
    (void)put_here(&c, true);
}

/* ---- lists ---- */

int chords_choices(int p)
{
    seq_chord_change_t c;
    bool is;
    if (p == CHORDS_P_STEP) return 4;
    if (p != CHORDS_P_ROOT && p != CHORDS_P_TYPE && p != CHORDS_P_BASS) return 0;
    if (!here(&c, &is)) return 0;
    return p == CHORDS_P_TYPE ? (int)CHORD_TYPES : 13;
}

void chords_choice(int p, int i, ui_menu_item_t *item)
{
    static char text[UI_MENU_MAX][CHORD_NAME_BYTES];
    char *b = text[i % (int)UI_MENU_MAX];
    seq_chord_change_t c;
    bool is;
    memset(item, 0, sizeof *item);
    if (p == CHORDS_P_STEP) { item->name = step_name[i]; item->now = i == step; return; }
    if (!here(&c, &is)) { item->name = ""; return; }
    if (p == CHORDS_P_ROOT) {
        if (i == 12) { item->name = "N.C.: as recorded"; item->now = c.type == 0u; return; }
        item->name = root_text(i, b);
        item->now = c.type != 0u && c.root == i;
    } else if (p == CHORDS_P_TYPE) {
        seq_chord_t k = { c.root, (uint8_t)i, CHORD_NO_BASS };
        item->name = chord_name(&k, b);
        item->now = c.type == i + 1;
    } else {
        item->name = i ? root_text(i - 1, b) : "the root";
        item->now = i ? c.bass == i - 1 : c.bass > 11u;
    }
}

bool chords_choose(int p, int i)
{
    seq_chord_change_t c;
    bool is;
    param = p;
    last.on = false;                            /* its own undo step */
    if (p == CHORDS_P_STEP) { set_step(i); return false; }
    if (!here(&c, &is)) return false;
    if (p == CHORDS_P_ROOT && i == 12) { c.type = 0u; c.root = 0u; c.bass = CHORD_NO_BASS; }
    else if (p == CHORDS_P_ROOT) { if (c.type == 0u) c.type = CHORD_MAJ + 1u; c.root = (uint8_t)i; }
    else if (p == CHORDS_P_TYPE) c.type = (uint8_t)(i + 1);
    else                         { if (c.type == 0u) c.type = CHORD_MAJ + 1u; c.bass = i ? (uint8_t)(i - 1) : CHORD_NO_BASS; }
    if (!put_here(&c, false) || p != CHORDS_P_ROOT || i == 12) return false;
    param = CHORDS_P_TYPE;                      /* a root, then its type */
    return true;
}

const char *chords_choice_title(int p)
{
    static char t[48];
    snprintf(t, sizeof t, p == CHORDS_P_STEP ? "STEP after each chord" : "%s from bar %d beat %d", chords_param_name[p], bar + 1, beat + 1);
    return t;
}
