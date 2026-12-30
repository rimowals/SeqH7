/*
 * mixer.c - see mixer.h.
 */
#include "mixer.h"
#include "app_priv.h"
#include "seq_engine.h"
#include "song_edit.h"
#include "board.h"
#include "parts.h"
#include <stdio.h>
#include <string.h>

#define CELLS     8
#define JOIN_MS   1000u             /* changes of one parameter within this time are one undo step, also of several parts */
#define APPLY_MS  4u                /* faders: one part so often at most */
#define REST      3u                /* a change of a long song takes a while: then this many times as long for the rest */
#define DRAG_PX   6                 /* so far a finger may tremble */

static int  knobs = UI_PP_PAN;
static bool on_volume = true, solos;

/* values as in seq_part_t: 0 = not sent, otherwise value + 1 */
static struct {
    uint8_t part, pos, mine;        /* where the fader is, the volume it has set */
    bool    caught;
    uint8_t want, want_part;        /* waits for mixer_poll(), 0 = nothing */
} fader[CELLS];
static struct { int16_t x, y; uint8_t part, from; bool moves; } finger[CELLS];
static uint32_t applied_at, gap = APPLY_MS;
static int      turn;               /* whose fader comes next */

static struct { int param; const seq_song_t *song; uint32_t at; } last;

void mixer_forget(void) { memset(fader, 0, sizeof fader); }

void mixer_reset(void)
{
    solos = false;                  /* the engine forgets them with the song */
    for (int i = 0; i < CELLS; i++) { fader[i].caught = false; fader[i].want = 0u; finger[i].moves = false; }
    last.param = -1;
}

static uint8_t part_of(int cell) { return (uint8_t)(app_part_bank() * 8u + (unsigned)cell); }

static uint8_t *field(seq_part_t *p, int param)
{
    return param == UI_PP_PAN ? &p->pan : param == UI_PP_REVERB ? &p->reverb : param == UI_PP_CHORUS ? &p->chorus : &p->volume;
}

/* what a part starts from: nobody knows what the instrument has now */
static uint8_t usual(int param) { return param == UI_PP_PAN ? 65u : param == UI_PP_REVERB ? 41u : param == UI_PP_CHORUS ? 21u : 101u; }

static seq_mix_t cc_of(int param)
{
    return param == UI_PP_PAN ? SEQ_MIX_PAN : param == UI_PP_REVERB ? SEQ_MIX_REVERB : param == UI_PP_CHORUS ? SEQ_MIX_CHORUS : SEQ_MIX_VOLUME;
}

/* What the instrument has now: the song may have set another value than the one of the part. */
static uint8_t value_of(uint8_t part, int param)
{
    uint8_t live = seq_engine_mix(part, cc_of(param));
    seq_part_t v = app_song()->parts[part];
    return live ? live : *field(&v, param);
}

static void told(uint8_t part, int param)
{
    uint8_t v = value_of(part, param);
    char b[16];
    const char *name = seq_part_name(app_song(), part);
    if (v == 0u)                  return;
    if (param == UI_PP_PAN)       app_say("%s: pan %s", name, ui_pan_text(b, sizeof b, v - 1));
    else app_say("%s: %s %u", name, param == UI_PP_REVERB ? "reverb" : param == UI_PP_CHORUS ? "chorus" : "volume", v - 1u);
}

static void put(uint8_t part, int param, uint8_t value)
{
    seq_part_t v = app_song()->parts[part];
    if (*field(&v, param) != value) {
        uint32_t now = board_millis();
        *field(&v, param) = value;
        edit_join(last.param == param && last.song == app_song() && (uint32_t)(now - last.at) < JOIN_MS);
        bool ok = edit_set_part(part, &v, param == UI_PP_PAN ? "pan of" : param == UI_PP_REVERB ? "reverb of" : param == UI_PP_CHORUS ? "chorus of" : "volume of");
        edit_join(false);
        if (!ok) { app_say("MIXER: %s", edit_error()); return; }
        app_edited();
        last.param = param;
        last.song = app_song();
        last.at = now;
    } else if (seq_engine_mix(part, cc_of(param)) != 0u) app_send_mix(part, cc_of(param));
    told(part, param);
}

static bool exists(uint8_t part)
{
    if (part < app_song()->part_count) return true;
    app_say("Part %u is empty", part + 1u);
    return false;
}

void mixer_change(int cell, int param, int steps)
{
    uint8_t part = part_of(cell);
    if (!exists(part)) return;
    int v = value_of(part, param);
    v = v == 0 ? usual(param) : v + steps;      /* the first step gives the usual value, as on PARTS */
    put(part, param, (uint8_t)(v < 1 ? 1 : v > 128 ? 128 : v));
}

void mixer_knob(int cell, int steps) { mixer_change(cell, knobs, steps); }

void mixer_lock(uint8_t part)
{
    if (!exists(part)) return;
    seq_part_t v = app_song()->parts[part];
    v.lock = !v.lock;
    if (v.lock && value_of(part, UI_PP_VOLUME)) v.volume = value_of(part, UI_PP_VOLUME);      /* the fader stays where it is */
    if (!edit_set_part(part, &v, "lock of")) { app_say("LOCK: %s", edit_error()); return; }
    app_edited();
    if (v.lock) app_send_mix(part, SEQ_MIX_VOLUME);
    app_say(v.lock ? "%s: only the fader sets the volume" : "%s: the song sets the volume too", seq_part_name(app_song(), part));
}

bool mixer_solos(void) { return solos; }

void mixer_next_buttons(void)
{
    bool any = seq_engine_any_solo();
    solos = !solos;
    for (uint8_t p = 0; p < SEQ_MAX_PARTS; p++) seq_engine_set_solo(p, false);
    app_say(solos ? "Buttons: SOLO, only the chosen parts play" : any ? "Buttons: MUTE, solo is off" : "Buttons: MUTE");
}

void mixer_solo(uint8_t part)
{
    if (!exists(part)) return;
    bool on = !seq_engine_solo(part);
    solos = true;
    seq_engine_set_solo(part, on);
    app_say(on ? "Solo: %u %s" : seq_engine_any_solo() ? "Solo off: %u %s" : "Solo off: %u %s, all play but the muted ones", part + 1u, seq_part_name(app_song(), part));
}

void mixer_defaults(uint8_t part)
{
    static const int all[4] = { UI_PP_VOLUME, UI_PP_PAN, UI_PP_REVERB, UI_PP_CHORUS };
    if (!exists(part)) return;
    const char *name = seq_part_name(app_song(), part);
    seq_part_t v = app_song()->parts[part];
    bool sent = false, other = false, moved = false;
    for (int i = 0; i < 4; i++) {
        uint8_t *f = field(&v, all[i]);
        if (*f == 0u) continue;                 /* the instrument keeps its own */
        sent = true;
        if (*f != usual(all[i])) other = true;
        if (seq_engine_mix(part, cc_of(all[i])) != 0u) moved = true;
        *f = usual(all[i]);
    }
    if (!sent) { app_say("%s: nothing is sent, nothing to reset", name); return; }
    if (other) {
        if (!edit_set_part(part, &v, "mix of")) { app_say("RESET: %s", edit_error()); return; }
        app_edited();
    }
    if (moved) for (int i = 0; i < 4; i++) app_send_mix(part, cc_of(all[i]));
    app_say("%s: usual volume, pan and effects", seq_part_name(app_song(), part));
}

/* ---- what is changed ------------------------------------------------------------- */

int  mixer_param(void)          { return on_volume ? UI_PP_VOLUME : knobs; }
void mixer_focus(bool volume)   { on_volume = volume; }

static void told_knobs(void)
{
    app_say("Knobs and the upper row: %s", ui_part_param_name[knobs]);
}

void mixer_next_knobs(void)
{
    knobs = knobs == UI_PP_PAN ? UI_PP_REVERB : knobs == UI_PP_REVERB ? UI_PP_CHORUS : UI_PP_PAN;
    on_volume = false;
    told_knobs();
}

void mixer_next_param(int dir)
{
    static const int all[4] = { UI_PP_VOLUME, UI_PP_PAN, UI_PP_REVERB, UI_PP_CHORUS };
    int i = 0;
    while (all[i] != mixer_param()) i++;
    i = (i + 4 + dir) % 4;
    on_volume = i == 0;
    if (!on_volume) { knobs = all[i]; told_knobs(); }
    else            app_say("VOLUME");
}

/* ---- faders and fingers ------------------------------------------------------------- */

static uint8_t volume_now(int cell, uint8_t part)      /* with the change that waits */
{
    if (fader[cell].want && fader[cell].want_part == part) return fader[cell].want;
    uint8_t v = value_of(part, UI_PP_VOLUME);
    return v ? v : usual(UI_PP_VOLUME);
}

static void want(int cell, uint8_t part, uint8_t value)
{
    if (fader[cell].want && fader[cell].want_part != part) put(fader[cell].want_part, UI_PP_VOLUME, fader[cell].want);
    fader[cell].want = value;
    fader[cell].want_part = part;
}

void mixer_fader(int i, uint8_t value)
{
    uint8_t part = part_of(i), pos = (uint8_t)(value + 1u), was = fader[i].pos;
    fader[i].pos = pos;
    if (part >= app_song()->part_count) { fader[i].caught = false; return; }
    int now = volume_now(i, part), d = pos - now;
    if (fader[i].part != part || fader[i].mine != now) fader[i].caught = false;     /* another part, or changed elsewhere */
    fader[i].part = part;
    if (!fader[i].caught) fader[i].caught = (d >= -1 && d <= 1) || (was != 0u && (was < now) != (pos < now));
    if (!fader[i].caught) {
        app_say("%s: volume %d, the fader is at %u, move it %s", seq_part_name(app_song(), part), now - 1, value, pos < now ? "up" : "down");
        return;
    }
    fader[i].mine = pos;
    want(i, part, pos);
}

void mixer_drag_begin(int cell, int x, int y)
{
    finger[cell].x = (int16_t)x;
    finger[cell].y = (int16_t)y;
    finger[cell].part = part_of(cell);
    finger[cell].moves = false;
}

bool mixer_drag(int i, int x, int y)
{
    int dx = x - finger[i].x, dy = y - finger[i].y;
    uint8_t part = finger[i].part;
    if (part >= app_song()->part_count) return false;
    if (!finger[i].moves) {
        if ((dy < 0 ? -dy : dy) < DRAG_PX || (dy < 0 ? -dy : dy) < (dx < 0 ? -dx : dx)) return false;
        finger[i].moves = true;
        finger[i].y = (int16_t)y;               /* no jump at the beginning */
        finger[i].from = volume_now(i, part);
        on_volume = true;
        parts_select(part);
        return true;
    }
    int v = finger[i].from - dy * 127 / UI_MIX_TRACK;
    want(i, part, (uint8_t)(v < 1 ? 1 : v > 128 ? 128 : v));
    return true;
}

void mixer_poll(uint32_t now)
{
    if ((uint32_t)(now - applied_at) < gap) return;
    for (int k = 0; k < CELLS; k++) {
        int i = turn;
        turn = (turn + 1) % CELLS;
        uint8_t v = fader[i].want;
        fader[i].want = 0u;
        if (v == 0u || fader[i].want_part >= app_song()->part_count) continue;
        uint32_t t0 = board_millis();
        put(fader[i].want_part, UI_PP_VOLUME, v);
        applied_at = board_millis();
        gap = (applied_at - t0) * REST;
        if (gap < APPLY_MS) gap = APPLY_MS;
        return;
    }
}

void mixer_model(ui_model_t *m)
{
    m->mix_param = mixer_param();
    m->mix_knobs = knobs;
    m->mix_solos = solos;
    for (int i = 0; i < CELLS; i++) {
        uint8_t part = part_of(i);
        bool there = part < app_song()->part_count && fader[i].pos != 0u;
        bool caught = there && fader[i].caught && fader[i].part == part && fader[i].mine == volume_now(i, part);
        m->mix_volume[i] = part < app_song()->part_count ? value_of(part, UI_PP_VOLUME) : 0u;
        m->mix_value[i] = part < app_song()->part_count ? value_of(part, knobs) : 0u;
        m->mix_fader[i] = there && !caught ? fader[i].pos : 0u;
    }
}
