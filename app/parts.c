/*
 * parts.c - see parts.h.
 */
#include "parts.h"
#include "app_priv.h"
#include "song_edit.h"
#include "seq_engine.h"
#include "board.h"
#include <stdio.h>
#include <string.h>

#define JOIN_MS 1000u               /* turns of one knob within this time are one undo step */

static uint8_t sel;                 /* 0..31, may be a free place */
static int     param = UI_PP_CHANNEL;

static struct { int param; uint8_t part; uint32_t at; } last;       /* for joining undo steps */
static struct { int param, sum; value_source_t from; } turn;

/* ---- cursor ---------------------------------------------------------------- */

static const char *name(void) { return seq_part_name(app_song(), sel); }

/* the bank may have been changed by a key or the controller */
static void follow_bank(void) { sel = (uint8_t)(app_part_bank() * 8u + sel % 8u); }

void parts_reset(void)
{
    sel = 0u;
    last.param = turn.param = -1;
}

void parts_model(ui_model_t *m)
{
    follow_bank();
    m->part = sel;
    m->part_param = param;
}

void parts_select(uint8_t p)
{
    if (p >= SEQ_MAX_PARTS) return;
    sel = p;
    app_show_part_bank(p / 8u);
}

void parts_moved(const uint8_t *map, uint8_t old_count)
{
    uint8_t n = app_song()->part_count;
    if (n == old_count) return;
    uint8_t now = map[sel];
    for (uint8_t i = 0; i < n; i++) {           /* a part that came back is what one wants to see */
        bool known = false;
        for (uint8_t k = 0; k < old_count; k++) if (map[k] == i) known = true;
        if (!known) now = i;
    }
    parts_select(now < n ? now : (uint8_t)(n - 1u));
}

static void go_to(int p)
{
    int max = app_song()->part_count;           /* the first free place can be chosen too */
    if (max > (int)SEQ_MAX_PARTS - 1) max = (int)SEQ_MAX_PARTS - 1;
    parts_select((uint8_t)(p < 0 ? 0 : p > max ? max : p));
}

void parts_move(int dx, int dy)
{
    follow_bank();
    if (sel + dx + 2 * dy >= 0) go_to(sel + dx + 2 * dy);
}

void parts_page(int dir) { follow_bank(); go_to(sel + 8 * dir); }
void parts_end(int dir)  { go_to(dir < 0 ? 0 : app_song()->part_count - 1); }

/* ---- changes ----------------------------------------------------------------- */

static void failed(const char *what) { app_say("%s: %s", what, edit_error()); }

static bool exists(void)
{
    if (sel < app_song()->part_count) return true;
    app_say("Part %u is empty", sel + 1u);
    return false;
}

static void mute(void)
{
    bool on = !seq_engine_muted(sel);
    seq_engine_set_mute(sel, on);
    app_say("%s: %u %s", on ? "Mute" : "Unmute", sel + 1u, name());
}

void parts_do(part_op_t op)
{
    char was[EDIT_NAME_BYTES];
    follow_bank();
    last.param = -1;
    if (op == PART_NEW) {
        uint8_t p = edit_new_part();
        if (p == SEQ_NONE) { failed("New part"); return; }
        app_edited();
        parts_select(p);
        const seq_part_t *part = &app_song()->parts[p];
        app_say("New: %s on OUT-%c, channel %u", name(), 'A' + part->port, part->channel + 1u);
        return;
    }
    if (op == PART_UNMUTE_ALL) {
        for (uint8_t p = 0; p < app_song()->part_count; p++) seq_engine_set_mute(p, false);
        app_say("All parts play");
        return;
    }
    if (!exists()) return;
    if (op == PART_MUTE) {
        mute();
    } else if (op == PART_SEND) {
        const seq_part_t *part = &app_song()->parts[sel];
        app_send_levels(sel);
        if (part->volume || part->pan) app_say("Sent: volume and pan of %s", name());
        else                           app_say("%s has no volume or pan to send", name());
    } else {
        snprintf(was, sizeof was, "%s", name());
        if (!edit_delete_part(sel)) { failed("Delete"); return; }
        app_edited();
        if (sel >= app_song()->part_count) parts_select((uint8_t)(app_song()->part_count - 1u));
        app_say("Deleted: %s with its patterns  (UNDO brings it back)", was);
    }
}

void parts_tap(int cell)
{
    int p = app_part_bank() * 8 + cell, n = app_song()->part_count;
    if (p == n)     parts_do(PART_NEW);
    else if (p > n) app_say("Part %d is empty", p + 1);
    else            parts_select((uint8_t)p);
}

/* ---- values -------------------------------------------------------------------- */

void parts_param(int p)
{
    follow_bank();
    if (!exists()) return;
    param = p;
    switch (p) {
    case UI_PP_NAME:  app_say("NAME: hold to choose from a list"); break;
    case UI_PP_MUTE:  mute(); break;
    case UI_PP_INPUT: app_say("INPUT: Coming soon"); break;
    default:          app_say("%s: hold to choose from a list, or drag up or down", ui_part_param_name[p]); break;
    }
}

void parts_next_param(int dir) { param = (param + UI_PP_INPUT + dir) % UI_PP_INPUT; }      /* INPUT: not yet */

static void told(int p)
{
    const seq_part_t *part = &app_song()->parts[sel];
    char b[16];
    switch (p) {
    case UI_PP_PORT:    app_say("%s: OUT-%c", name(), 'A' + part->port); break;
    case UI_PP_CHANNEL: app_say("%s: channel %u", name(), part->channel + 1u); break;
    case UI_PP_VOLUME:
        if (part->volume) app_say("%s: volume %u", name(), part->volume - 1u);
        else              app_say("%s: volume not sent, the instrument keeps its own", name());
        break;
    case UI_PP_PAN:
        if (part->pan) app_say("%s: pan %s", name(), ui_pan_text(b, sizeof b, part->pan - 1));
        else           app_say("%s: pan not sent, the instrument keeps its own", name());
        break;
    default:
        app_say("%s: %+d semitone%s", name(), part->transpose, part->transpose == 1 || part->transpose == -1 ? "" : "s");
        break;
    }
}

static int limit(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

static void set(int p, const seq_part_t *v)
{
    const char *what = p == UI_PP_PORT ? "port of" : p == UI_PP_CHANNEL ? "channel of" : p == UI_PP_VOLUME ? "volume of"
                     : p == UI_PP_PAN ? "pan of" : "transposition of";
    const seq_part_t *now = &app_song()->parts[sel];
    if (v->port != now->port || v->channel != now->channel || v->volume != now->volume || v->pan != now->pan ||
        v->transpose != now->transpose) {
        if (!edit_set_part(sel, v, what)) { failed(ui_part_param_name[p]); return; }
        app_edited();
    }
    told(p);
}

void parts_change(int p, int steps, value_source_t from)
{
    follow_bank();
    if (p < 0) p = param;
    if (p == UI_PP_NAME || p == UI_PP_INPUT) { parts_param(p); return; }
    if (!exists()) return;
    param = p;

    /* lists go slower than numbers, as on SECTIONS */
    bool list = p == UI_PP_PORT || p == UI_PP_CHANNEL || p == UI_PP_MUTE;
    int div = !list || from == VALUE_KEY ? 1 : from == VALUE_KNOB ? 4 : 3;
    if (turn.param != p || turn.from != from || (turn.sum > 0) != (steps > 0)) turn.sum = 0;
    turn.param = p;
    turn.from = from;
    turn.sum += steps;
    int d = turn.sum / div;
    turn.sum -= d * div;
    if (d == 0) return;

    if (p == UI_PP_MUTE) {
        if (seq_engine_muted(sel) != (d > 0)) mute();
        return;
    }
    seq_part_t v = app_song()->parts[sel];
    switch (p) {
    case UI_PP_PORT:    v.port = (uint8_t)limit(v.port + d, 0, (int)SEQ_MIDI_PORTS - 1); break;
    case UI_PP_CHANNEL: v.channel = (uint8_t)limit(v.channel + d, 0, 15); break;
    /* the first step gives the usual value: nobody knows what the instrument has now */
    case UI_PP_VOLUME:  v.volume = v.volume ? (uint8_t)limit(v.volume + d, 1, 128) : 101u; break;
    case UI_PP_PAN:     v.pan = v.pan ? (uint8_t)limit(v.pan + d, 1, 128) : 65u; break;
    default:            v.transpose = (int8_t)limit(v.transpose + d, -SEQ_MAX_TRANSPOSE, SEQ_MAX_TRANSPOSE); break;
    }
    uint32_t now = board_millis();
    edit_join(last.param == p && last.part == sel && (uint32_t)(now - last.at) < JOIN_MS);
    const seq_song_t *before = app_song();
    set(p, &v);
    edit_join(false);
    if (app_song() != before) {
        last.param = p;
        last.part = sel;
        last.at = now;
    }
}

/* ---- lists of values ---- */

static const char *const names[] = {            /* until names can be typed */
    "Bass", "Lead", "Pad", "Piano", "Organ", "Guitar", "Strings", "Brass", "Arp", "Synth", "Drums", "Perc",
    "Choir", "Flute", "Sax", "Bells", "Vocal", "FX"
};
#define NOT_SENT (-1)
static const int16_t volumes[]   = { NOT_SENT, 127, 120, 110, 100, 90, 80, 70, 60, 40, 20, 0 };
static const int16_t pans[]      = { NOT_SENT, 64, 0, 127, 24, 104, 44, 84, 54, 74 };
static const int16_t semitones[] = { 0, 12, -12, 24, -24, 7, -7, 5, -5 };
#define COUNT(a) (int)(sizeof a / sizeof a[0])

int parts_choices(int p)
{
    switch (p) {
    case UI_PP_NAME:    return COUNT(names);
    case UI_PP_PORT:    return (int)SEQ_MIDI_PORTS;
    case UI_PP_CHANNEL: return 16;
    case UI_PP_VOLUME:  return COUNT(volumes);
    case UI_PP_PAN:     return COUNT(pans);
    case UI_PP_TRANSP:  return COUNT(semitones);
    default:            return 0;
    }
}

void parts_choice(int p, int i, ui_menu_item_t *item)
{
    static char text[UI_MENU_MAX][32];          /* stays valid for all items of a page */
    const seq_song_t *s = app_song();
    const seq_part_t *part = &s->parts[sel];
    char *b = text[i % (int)UI_MENU_MAX];
    const size_t size = sizeof text[0];
    memset(item, 0, sizeof *item);
    item->name = b;
    switch (p) {
    case UI_PP_NAME:
        item->name = names[i];
        item->now = strcmp(names[i], name()) == 0;
        break;
    case UI_PP_PORT:
        snprintf(b, size, "OUT-%c", 'A' + i);
        item->now = part->port == i;
        break;
    case UI_PP_CHANNEL: {
        const char *user = "";                  /* who uses it already */
        for (uint8_t k = 0; k < s->part_count; k++) {
            if (k != sel && s->parts[k].port == part->port && s->parts[k].channel == i) user = seq_part_name(s, k);
        }
        snprintf(b, size, *user ? "%d  (%.20s)" : "%d", i + 1, user);
        item->now = part->channel == i;
        break;
    }
    case UI_PP_VOLUME:
        if (volumes[i] < 0) snprintf(b, size, "not sent");
        else                snprintf(b, size, "%d", volumes[i]);
        item->now = part->volume == volumes[i] + 1;
        break;
    case UI_PP_PAN:
        if (pans[i] < 0) snprintf(b, size, "not sent");
        else             ui_pan_text(b, size, pans[i]);
        item->now = part->pan == pans[i] + 1;
        break;
    default:
        if (semitones[i] == 0) snprintf(b, size, "0");
        else                   snprintf(b, size, "%+d", semitones[i]);
        item->now = part->transpose == semitones[i];
        break;
    }
}

void parts_choose(int p, int i)
{
    if (!exists()) return;
    last.param = -1;                            /* its own undo step */
    param = p;
    if (p == UI_PP_NAME) {
        if (strcmp(names[i], name()) != 0) {
            if (!edit_set_part_name(sel, names[i])) { failed("NAME"); return; }
            app_edited();
        }
        app_say("Part %u: %s", sel + 1u, name());
        return;
    }
    seq_part_t v = app_song()->parts[sel];
    switch (p) {
    case UI_PP_PORT:    v.port = (uint8_t)i; break;
    case UI_PP_CHANNEL: v.channel = (uint8_t)i; break;
    case UI_PP_VOLUME:  v.volume = (uint8_t)(volumes[i] + 1); break;
    case UI_PP_PAN:     v.pan = (uint8_t)(pans[i] + 1); break;
    default:            v.transpose = (int8_t)semitones[i]; break;
    }
    set(p, &v);
}

const char *parts_choice_title(int p)
{
    static char t[EDIT_NAME_BYTES + 16u];
    snprintf(t, sizeof t, "%s of %s", ui_part_param_name[p], name());
    return t;
}
