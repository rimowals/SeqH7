/*
 * control.c - see control.h.
 */
#include "control.h"
#include "app_priv.h"
#include "app.h"
#include "song.h"
#include "song_edit.h"
#include "seq_engine.h"
#include "sounds.h"
#include "parts.h"
#include "board.h"
#include <stdio.h>
#include <string.h>

#define JOIN_MS 1000u               /* turns of one knob within this time are one undo step */

static const uint8_t views[3] = { 16, 32, 64 };     /* bars on the screen */
static const char *const view_name[3] = { "16 bar", "32 bar", "64 bar" };
static const char *const label[UI_PARAMS] = { "TRACK", "BAR", "BEAT", "CHANGE", "TEMPO", "FINE", "STEP", "VIEW" };
static const char *const init_label[UI_PARAMS] = { "TRACK", "BAR.BEAT", "PART", "SOUND", "VOLUME", "PAN", "REVERB", "CHORUS" };

static int  bar, beat;              /* the cursor, from 0 at the beginning of the chain */
static int  first;                  /* the bar at the left edge, a multiple of the view */
static int  view = 1;
static bool inits;                  /* the track INIT, otherwise TEMPO */
static int  part;                   /* its part */
static int  param = CONTROL_P_TEMPO, other_param = CONTROL_I_SOUND;        /* the chosen field; of the other track */
static int  played = -1;            /* the page that played: the screen follows when it turns */
static struct { int param, sum; value_source_t from; } turn = { -1, 0, VALUE_KEY };
static struct { int bar, beat, part, param; uint32_t at; bool on; } last;      /* for joining undo steps */

static ui_tempo_t changes[SEQ_MAX_TEMPOS];      /* those that are reached */
static int        n_changes;
static ui_init_t  setups[SEQ_MAX_INITS];        /* the same of all parts */
static int        n_setups;

static int beats(void) { return app_song()->meter_num; }

void control_reset(void)
{
    bar = beat = first = part = 0;
    played = turn.param = -1;
    last.on = false;
}

static void fix(void)
{
    int n = song_bars();
    if (n < 1) n = 1;
    if (part >= app_song()->part_count) part = app_song()->part_count - 1;
    if (bar >= n) { bar = n - 1; beat = 0; }
    if (beat >= beats()) beat = 0;
    if (first >= n) first = (n - 1) / views[view] * views[view];
}

static int bar_of(const seq_tempo_t *t)
{
    const seq_song_t *g = app_song();
    return song_first_bar(t->step) + (t->pass - 1) * g->sections[g->chain[t->step].section].bars + t->bar;
}

static void find_changes(void)
{
    const seq_song_t *g = app_song();
    n_changes = n_setups = 0;
    for (int i = 0; i < g->init_count; i++) {
        seq_tempo_t t = seq_init_place(&g->inits[i]);
        if (seq_tempo_reached(g, &t)) setups[n_setups++] = (ui_init_t){ bar_of(&t), t.beat, &g->inits[i] };
    }
    for (int i = 0; i < g->tempo_count; i++) {
        const seq_tempo_t *t = &g->tempos[i];
        if (!seq_tempo_reached(g, t)) continue;
        changes[n_changes++] = (ui_tempo_t){ bar_of(t), t->beat, t->tempo_x100 };
    }
}

/* how many there are on the chosen track */
static int found(void) { return inits ? n_setups : n_changes; }

/* -1, 0, 1: change i is before the cursor, at it, after it */
static int side(int i)
{
    if (inits) {
        const ui_init_t *s = &setups[i];
        int d = s->bar != bar ? s->bar - bar : s->beat != beat ? s->beat - beat : s->c->part - part;
        return d < 0 ? -1 : d > 0;
    }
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
    const char *track = ui_control_name[inits ? UI_CONTROL_INIT : UI_CONTROL_TEMPO];
    int n = found();
    if (n == 0) { app_say("%s: no changes in the chain yet", track); return; }
    if (dir > 0) { for (i = 0; i < n && side(i) <= 0; i++) { } }
    else         { for (i = n - 1; i >= 0 && side(i) >= 0; i--) { } }
    if (i < 0 || i >= n) { app_say("%s: no change %s this place", track, dir > 0 ? "after" : "before"); return; }
    if (inits) { part = setups[i].c->part; set(setups[i].bar, setups[i].beat); return; }
    set(changes[i].bar, changes[i].beat);
}

bool control_pick(int row, int x)
{
    if (row == UI_CONTROL_TEMPO || row == UI_CONTROL_INIT) control_track(row == UI_CONTROL_INIT);
    if (song_bars() == 0) { app_say("CONTROL: the chain is empty"); return false; }
    if (row == 3) { app_say("%s: Coming soon", ui_control_name[row]); return false; }
    if (x < UI_TRACK_X - 4) return false;
    int w = UI_TRACK_WIDTH / views[view], b = first + (x > UI_TRACK_X ? x - UI_TRACK_X : 0) / w, q = 0;
    if (b >= first + views[view]) b = first + views[view] - 1;
    if (b >= song_bars()) return false;
    find_changes();
    if (row == UI_CONTROL_TEMPO || row == UI_CONTROL_INIT) {        /* a change in this bar: the nearest one */
        int near = w;
        for (int i = 0; i < found(); i++) {
            if (inits ? setups[i].bar != b || setups[i].c->part != part : changes[i].bar != b) continue;
            int at = inits ? setups[i].beat : changes[i].beat, d = UI_TRACK_X + (b - first) * w + at * w / beats() - x;
            if (d < 0) d = -d;
            if (d <= near) { near = d; q = at; }
        }
    }
    set(b, q);
    return true;
}

void control_tap(int row, int x)
{
    int b = bar, q = beat;
    bool other = inits != (row == UI_CONTROL_INIT);
    if (!control_pick(row, x)) return;
    if (row == 1)      app_say("METER: %u/%u in the whole song", app_song()->meter_num, app_song()->meter_den);
    else if (row == 2) app_say("SECTIONS: change them in CHAIN");
    else if (b == bar && q == beat && !other) {
        if (!control_has()) (void)control_add();
        else if (inits)     app_say("INIT: the fields SOUND to CHORUS change it, DELETE takes it away");
        else                app_say("TEMPO: the field TEMPO changes it, DELETE takes it away");
    }
}

/* ---- changes ----------------------------------------------------------------- */

static bool here(const seq_tempo_t *t)
{
    const seq_tempo_t *r = seq_tempo_at(app_song(), t);
    return r != NULL && seq_tempo_order(r, t) == 0;
}

/* The INIT change at the cursor, an empty one when there is none yet (*is false). False: the chain is empty. */
static bool setup_here(seq_init_t *c, bool *is)
{
    const seq_song_t *g = app_song();
    seq_tempo_t t;
    *is = false;
    if (!place(&t)) return false;
    memset(c, 0, sizeof *c);
    c->step = t.step;
    c->pass = t.pass;
    c->bar = t.bar;
    c->beat = t.beat;
    c->part = (uint8_t)part;
    for (int i = 0; i < g->init_count; i++) if (seq_init_order(&g->inits[i], c) == 0) { *c = g->inits[i]; *is = true; break; }
    return true;
}

bool control_has(void)
{
    seq_tempo_t t;
    seq_init_t c;
    bool is;
    if (inits) return setup_here(&c, &is) && is;
    return place(&t) && here(&t);
}

/* turns of the same field at the same place are one undo step */
static void join(void)
{
    if (last.on && last.bar == bar && last.beat == beat && (!inits || (last.part == part && last.param == param)) &&
        (uint32_t)(board_millis() - last.at) < JOIN_MS) edit_join(true);
}

static void joined(void)
{
    last.bar = bar;
    last.beat = beat;
    last.part = part;
    last.param = param;
    last.at = board_millis();
    last.on = true;
}

static const char *part_name(void) { return seq_part_name(app_song(), (uint8_t)part); }

static bool put_setup(const seq_init_t *c, const char *what)
{
    join();
    bool ok = edit_set_init(c);
    edit_join(false);
    if (!ok) { app_say("INIT: %s", edit_error()); return false; }
    app_edited();
    joined();
    app_say("%s: %s from bar %d beat %d", part_name(), what, bar + 1, beat + 1);
    return true;
}

static bool put(const seq_tempo_t *t)
{
    join();
    bool ok = edit_set_tempo(t);
    edit_join(false);
    if (!ok) { app_say("TEMPO: %s", edit_error()); return false; }
    app_edited();
    joined();
    app_say("TEMPO: %u.%02u from bar %d beat %d", t->tempo_x100 / 100u, t->tempo_x100 % 100u, bar + 1, beat + 1);
    return true;
}

bool control_add(void)
{
    seq_tempo_t t;
    if (!place(&t)) { app_say("CONTROL: the chain is empty"); return false; }
    last.on = false;
    if (inits) {
        seq_init_t c;
        bool is;
        return setup_here(&c, &is) && (is || put_setup(&c, "INIT change, set SOUND, VOLUME…"));
    }
    return here(&t) || put(&t);
}

void control_delete(void)
{
    seq_tempo_t t;
    last.on = false;
    if (!place(&t)) { app_say("CONTROL: the chain is empty"); return; }
    if (inits) {
        seq_init_t c;
        bool is;
        if (!setup_here(&c, &is)) return;
        if (!edit_delete_init(&c)) { app_say("DELETE: %s", edit_error()); return; }
        app_edited();
        app_say("%s: INIT change at bar %d beat %d deleted", part_name(), bar + 1, beat + 1);
        return;
    }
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

/* ---- INIT values ---------------------------------------------------------------- */

/* The part as it sounds at the cursor: its INIT and the changes up to there. */
static bool rules(seq_part_t *v)
{
    seq_tempo_t t;
    fix();
    *v = app_song()->parts[part];
    if (!place(&t)) return false;
    (void)seq_init_at(app_song(), &t, (uint8_t)part, v);
    return true;
}

static uint8_t *value_of(seq_init_t *c, int p)
{
    return p == CONTROL_I_VOLUME ? &c->volume : p == CONTROL_I_PAN ? &c->pan : p == CONTROL_I_REVERB ? &c->reverb : &c->chorus;
}
static uint8_t ruling_value(const seq_part_t *v, int p)
{
    return p == CONTROL_I_VOLUME ? v->volume : p == CONTROL_I_PAN ? v->pan : p == CONTROL_I_REVERB ? v->reverb : v->chorus;
}

/* v: value + 1, 0 = the change leaves it */
static void set_value(int p, int v)
{
    static const char *const name[UI_PARAMS] = { "", "", "", "", "volume", "pan", "reverb", "chorus" };
    seq_init_t c;
    bool is;
    char b[40], pan[8];
    if (!setup_here(&c, &is)) { app_say("CONTROL: the chain is empty"); return; }
    uint8_t *to = value_of(&c, p);
    if (*to == v && (is || v == 0)) return;
    *to = (uint8_t)v;
    if (v == 0)                  snprintf(b, sizeof b, "%s not changed", name[p]);
    else if (p == CONTROL_I_PAN) snprintf(b, sizeof b, "pan %s", ui_pan_text(pan, sizeof pan, v - 1));
    else                         snprintf(b, sizeof b, "%s %d", name[p], v - 1);
    (void)put_setup(&c, b);
}

/* the list of sounds that the one ruling here comes from */
static int sound_list = -1;                     /* chosen by hand, -1 = that one */
static void open_sounds(const seq_part_t *v)
{
    int l = sound_list >= 0 ? sound_list : v->sound ? sounds_find_list(v->list) : -1;
    if (l >= 0) sounds_open(l);
    else if (sounds_opened() < 0) sounds_open(0);
}

static void set_sound(int i)                    /* -1 = the change leaves it */
{
    seq_init_t c;
    bool is;
    const sound_t *s = sounds_at(i);
    if (!setup_here(&c, &is)) { app_say("CONTROL: the chain is empty"); return; }
    if (i >= 0 && s == NULL) { app_say("SOUND: there are no lists"); return; }
    if (s == NULL && c.sound == 0u) return;
    c.sound = c.msb = c.lsb = c.program = 0u;
    memset(c.list, 0, sizeof c.list);
    memset(c.sound_name, 0, sizeof c.sound_name);
    if (s != NULL) {
        c.sound = s->send;
        c.msb = s->msb;
        c.lsb = s->lsb;
        c.program = s->program;
        sounds_copy_name(c.list, sizeof c.list, sounds_list_name(sounds_opened()));
        sounds_copy_name(c.sound_name, sizeof c.sound_name, s->name);
    }
    (void)put_setup(&c, s ? c.sound_name : "sound not changed");
}

static void turn_sound(int d)
{
    seq_part_t v;
    if (!rules(&v)) { app_say("CONTROL: the chain is empty"); return; }
    open_sounds(&v);
    int i = sounds_find(&v), n = sounds_count();
    i = i < 0 ? 0 : i + d < 0 ? 0 : i + d >= n ? n - 1 : i + d;
    set_sound(i);
    parts_new_lists();                          /* INIT opens its own list again */
}

static void turn_value(int p, int d)
{
    static const uint8_t usual[UI_PARAMS] = { 0, 0, 0, 0, 101, 65, 41, 21 };        /* as in PARTS */
    seq_part_t v;
    if (!rules(&v)) { app_say("CONTROL: the chain is empty"); return; }
    int now = ruling_value(&v, p), to = now ? now + d : usual[p];
    set_value(p, to < 1 ? 1 : to > 128 ? 128 : to);
}

bool control_inits(void) { return inits; }

void control_track(bool on)
{
    if (inits == on) return;
    inits = on;
    int p = param;
    param = other_param;
    other_param = p;
    last.on = false;
    turn.param = -1;
}

static void set_part(int p)
{
    int n = app_song()->part_count;
    part = p < 0 ? 0 : p >= n ? n - 1 : p;
    sound_list = -1;
}

/* ---- fields -------------------------------------------------------------------- */

static void init_fields(ui_model_t *m)
{
    seq_init_t c;
    seq_part_t v;
    bool is, on = setup_here(&c, &is);
    (void)rules(&v);
    for (int i = 0; i < UI_PARAMS; i++) {
        char *b = m->song_value[i], t[SEQ_SOUND_BYTES] = "";
        size_t n = sizeof m->song_value[i];
        m->song_label[i] = init_label[i];
        m->song_later[i] = false;
        if (i == CONTROL_I_TRACK)      { snprintf(b, n, "INIT"); continue; }
        else if (i == CONTROL_I_WHERE) { snprintf(b, n, "%d.%d", bar + 1, beat + 1); continue; }
        else if (i == CONTROL_I_PART)  { snprintf(b, n, "%s", part_name()); continue; }
        bool set = on && (i == CONTROL_I_SOUND ? c.sound : *value_of(&c, i)) != 0u;
        if (i == CONTROL_I_SOUND) { if (v.sound) snprintf(t, sizeof t, "%s", v.sound_name); }
        else {
            int x = ruling_value(&v, i);
            if (x && i == CONTROL_I_PAN) ui_pan_text(t, sizeof t, x - 1);
            else if (x)                  snprintf(t, sizeof t, "%d", x - 1);
        }
        snprintf(b, n, t[0] == 0 ? "—" : set ? "%s" : "(%s)", t);       /* in brackets: from before */
    }
}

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
    m->control_row = inits ? UI_CONTROL_INIT : UI_CONTROL_TEMPO;
    m->control_part = part;
    m->inits = setups;
    m->init_changes = n_setups;
    if (inits) { init_fields(m); return; }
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
    if (!inits && p == CONTROL_P_STEP)  { app_say("STEP: the step of the chain at this bar, change it in CHAIN"); return true; }
    return false;
}

void control_param(int p)
{
    if (p >= 0 && p < UI_PARAMS && !shown_only(p)) param = p;
}

int control_param_now(void) { return param; }

int control_value_param(void) { return !inits ? CONTROL_P_TEMPO : param >= CONTROL_I_SOUND ? param : CONTROL_I_SOUND; }

void control_next_param(int dir)
{
    do param = (param + dir + UI_PARAMS) % UI_PARAMS; while (!inits && param == CONTROL_P_STEP);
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
    int div = inits ? (source == VALUE_KEY || p == CONTROL_I_WHERE || p >= CONTROL_I_VOLUME ? 1 : source == VALUE_KNOB ? 4 : 3)
            : source == VALUE_KEY || p == CONTROL_P_BAR || p == CONTROL_P_TEMPO || p == CONTROL_P_FINE ? 1 : source == VALUE_KNOB ? 4 : 3;
    if (turn.param != p || turn.from != source || (turn.sum > 0) != (steps > 0)) turn.sum = 0;
    turn.param = p;
    turn.from = source;
    turn.sum += steps;
    int d = turn.sum / div;
    turn.sum -= d * div;
    if (d == 0) return;
    if (p == CONTROL_P_TRACK) { control_track(d > 0); param = CONTROL_P_TRACK; return; }
    if (inits) {
        if (p == CONTROL_I_WHERE)      control_move(0, d);
        else if (p == CONTROL_I_PART)  set_part(part + d);
        else if (p == CONTROL_I_SOUND) turn_sound(d);
        else                           turn_value(p, d);
        return;
    }
    switch (p) {
    case CONTROL_P_BAR:    control_move(d, 0); break;
    case CONTROL_P_BEAT:   control_move(0, d); break;
    case CONTROL_P_CHANGE: control_next(d); break;
    case CONTROL_P_TEMPO:  control_tempo(d * 100); break;
    case CONTROL_P_FINE:   control_tempo(d); break;
    default:               set_view(view + d); break;
    }
}

void control_view_next(void)
{
    set_view((view + 1) % 3);
    app_say("VIEW: %s on the screen", view_name[view]);
}

/* ---- lists ---- */

static const uint8_t levels[] = { 0, 128, 121, 111, 101, 91, 81, 71, 61, 41, 21, 1 };       /* value + 1; 0 = no change */
static const uint8_t pans[]   = { 0, 65, 1, 128, 25, 105, 45, 85, 55, 75 };
#define COUNT(a) (int)(sizeof a / sizeof a[0])

/* SOUND: first a group (or another list), then a sound of it */
static enum { PICK_GROUP = 0, PICK_LIST, PICK_SOUND } pick;
static bool picking;                /* control_choose() wants the next list */
static int  pick_group;

int control_choices(int p)
{
    seq_part_t v;
    if (p == CONTROL_P_TRACK) return 2;
    if (!inits) return p == CONTROL_P_VIEW ? 3 : 0;
    switch (p) {
    case CONTROL_I_WHERE: return 0;
    case CONTROL_I_PART:  return app_song()->part_count;
    case CONTROL_I_SOUND:
        if (!picking) { pick = PICK_GROUP; sound_list = -1; }
        picking = false;
        (void)rules(&v);
        open_sounds(&v);
        parts_new_lists();
        if (pick == PICK_LIST)  return sounds_lists();
        if (pick == PICK_SOUND) return sounds_group_first(pick_group + 1) - sounds_group_first(pick_group);
        return sounds_groups() + 2;
    case CONTROL_I_PAN:   return COUNT(pans);
    default:              return COUNT(levels);
    }
}

void control_choice(int p, int i, ui_menu_item_t *item)
{
    static char text[UI_MENU_MAX][32];          /* stays valid for all items of a page */
    char *b = text[i % (int)UI_MENU_MAX];
    const size_t size = sizeof text[0];
    seq_init_t c;
    seq_part_t v;
    bool is;
    *item = (ui_menu_item_t){ b, false, false, false };
    if (p == CONTROL_P_TRACK) { item->name = i ? "INIT: sound, volume, pan…" : "TEMPO"; item->now = (i != 0) == inits; return; }
    if (!inits) { item->name = view_name[i]; item->now = i == view; return; }
    if (p == CONTROL_I_PART) { snprintf(b, size, "%d %.18s", i + 1, seq_part_name(app_song(), (uint8_t)i)); item->now = i == part; return; }
    (void)setup_here(&c, &is);
    if (p == CONTROL_I_SOUND) {
        (void)rules(&v);
        open_sounds(&v);                        /* PARTS may have opened its own in between */
        int at = sounds_find(&v);
        const sound_t *s = sounds_at(at);
        if (pick == PICK_LIST) {
            sounds_copy_name(b, size, sounds_list_name(i));
            item->now = i == sounds_opened();
        } else if (pick == PICK_SOUND) {
            int k = sounds_group_first(pick_group) + i;
            sounds_copy_name(b, size, sounds_at(k) ? sounds_at(k)->name : "");
            item->now = k == at;
        } else if (i == 0) {
            snprintf(b, size, "no sound change");
            item->now = c.sound == 0u;
        } else if (i == 1) {
            snprintf(b, size, "List: %.22s…", sounds_list_name(sounds_opened()));
        } else {
            sounds_copy_name(b, size, sounds_group_name(i - 2));
            item->now = c.sound != 0u && s != NULL && s->group == i - 2;
        }
        parts_new_lists();
        return;
    }
    int x = p == CONTROL_I_PAN ? pans[i] : levels[i];
    if (x == 0)                  snprintf(b, size, "no change");
    else if (p == CONTROL_I_PAN) ui_pan_text(b, size, x - 1);
    else                         snprintf(b, size, "%d", x - 1);
    item->now = x == *value_of(&c, p);
}

bool control_choose(int p, int i)
{
    seq_part_t v;
    last.on = false;                            /* its own undo step */
    if (p == CONTROL_P_TRACK) { control_track(i != 0); return false; }
    param = p;
    if (!inits) { set_view(i); return false; }
    if (p == CONTROL_I_PART) { set_part(i); return false; }
    if (p == CONTROL_I_SOUND) {
        picking = true;
        if (pick == PICK_LIST) { sound_list = i; pick = PICK_GROUP; return true; }
        if (pick == PICK_GROUP && i == 1) { pick = PICK_LIST; return true; }
        if (pick == PICK_GROUP && i > 1)  { pick = PICK_SOUND; pick_group = i - 2; return true; }
        picking = false;
        (void)rules(&v);
        open_sounds(&v);
        set_sound(pick == PICK_SOUND ? sounds_group_first(pick_group) + i : -1);
        parts_new_lists();
        sound_list = -1;                        /* the list of this sound from now on */
        return false;
    }
    set_value(p, p == CONTROL_I_PAN ? pans[i] : levels[i]);
    return false;
}

const char *control_choice_title(int p)
{
    static char t[80];
    if (p == CONTROL_P_TRACK) return "TRACK";
    if (!inits) return "VIEW: bars on the screen";
    if (p == CONTROL_I_PART) return "PART";
    snprintf(t, sizeof t, "%s of %.24s from bar %d beat %d", init_label[p], part_name(), bar + 1, beat + 1);
    return t;
}
