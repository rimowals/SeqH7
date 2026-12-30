/*
 * parts.c - see parts.h.
 */
#include "devices.h"
#include "typing.h"
#include "parts.h"
#include "mixer.h"
#include "devices.h"
#include "app_priv.h"
#include "song_edit.h"
#include "seq_engine.h"
#include "sounds.h"
#include "board.h"
#include <stdio.h>
#include <string.h>

#define JOIN_MS 1000u               /* turns of one knob within this time are one undo step */

static uint8_t sel;                 /* 0..31, may be a free place */
static int     param = UI_PP_CHANNEL;

static struct { int param; uint8_t part; uint32_t at; } last;       /* for joining undo steps */
static struct { int param, sum; value_source_t from; } turn;

static int     group, group_page, page;        /* of the sounds shown on INIT */
static int     sound = -1;          /* the part's one in the opened list */
static struct { uint8_t part, sound, msb, lsb, program; int list; char name[SEQ_LIST_BYTES]; } seen = { .part = SEQ_NONE };
static bool    on_init;

/* ---- cursor ---------------------------------------------------------------- */

static const char *name(void) { return seq_part_name(app_song(), sel); }

/* the bank may have been changed by a key or the controller */
static void follow_bank(void) { sel = (uint8_t)(app_part_bank() * 8u + sel % 8u); }

void parts_reset(void)
{
    sel = 0u;
    last.param = turn.param = -1;
    seen.part = SEQ_NONE;
}

void parts_new_lists(void) { seen.part = SEQ_NONE; }

static void show_group(int g)
{
    group = g;
    group_page = g / UI_GROUP_ROWS(sounds_groups());
    page = 0;
}

/* INIT shows the place of the part's sound when the part or its sound changes. */
static void follow_sound(void)
{
    const seq_song_t *s = app_song();
    if (sounds_opened() < 0) sounds_open(0);
    if (sel >= s->part_count) { sound = -1; seen.part = SEQ_NONE; return; }
    const seq_part_t *p = &s->parts[sel];
    bool same = seen.part == sel && seen.sound == p->sound && seen.msb == p->msb && seen.lsb == p->lsb &&
                seen.program == p->program && strcmp(seen.name, p->list) == 0;
    if (same && seen.list == sounds_opened()) return;
    if (!same && p->sound) sounds_open(sounds_find_list(p->list));
    seen.part = sel;
    seen.sound = p->sound;
    seen.msb = p->msb;
    seen.lsb = p->lsb;
    seen.program = p->program;
    seen.list = sounds_opened();
    memcpy(seen.name, p->list, sizeof seen.name);
    sound = sounds_find(p);
    if (sound >= 0) {
        show_group(sounds_at(sound)->group);
        int first = sounds_group_first(group), n = sounds_group_first(group + 1) - first;
        page = (sound - first) / UI_SOUND_ROWS(n);
    } else {
        show_group(p->channel == 9u && sounds_is_kit(sounds_count() - 1) ? sounds_groups() - 1 : 0);
    }
}

void parts_model(ui_model_t *m)
{
    follow_bank();
    m->part = sel;
    m->part_param = param;
    follow_sound();
    m->sound_group = group;
    m->sound_group_page = group_page;
    m->sound_page = page;
    m->sound = sound;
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

static int limit(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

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
    app_say("%s: %u %s%s", on ? "Mute" : "Unmute", sel + 1u, name(), seq_engine_any_solo() ? ", but SOLO is on" : "");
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
        app_say("New: %s on %s, channel %u", name(), devices_name(part->port), part->channel + 1u);
        return;
    }
    if (op == PART_UNMUTE_ALL) {
        for (uint8_t p = 0; p < app_song()->part_count; p++) { seq_engine_set_mute(p, false); seq_engine_set_solo(p, false); }
        app_say("All parts play");
        return;
    }
    if (!exists()) return;
    if (op == PART_MUTE) {
        mute();
    } else if (op == PART_SEND) {
        const seq_part_t *part = &app_song()->parts[sel];
        app_send_levels(sel);
        if (part->sound)  app_say("Sent: INIT of %s, %s", name(), part->sound_name);
        else if (part->volume || part->pan || part->reverb || part->chorus) app_say("Sent: INIT of %s, without a sound", name());
        else              app_say("%s: INIT is empty, nothing to send", name());
    } else if (op == PART_SOLO) {
        mixer_solo(sel);
    } else if (op == PART_LOCK) {
        mixer_lock(sel);
    } else if (op == PART_NO_SOUND) {
        seq_part_t v = app_song()->parts[sel];
        if (v.sound == 0u) { app_say("%s has no sound set", name()); return; }
        v.sound = v.msb = v.lsb = v.program = 0u;
        memset(v.list, 0, sizeof v.list);
        memset(v.sound_name, 0, sizeof v.sound_name);
        if (!edit_set_part(sel, &v, "sound of")) { failed("SOUND"); return; }
        app_edited();
        app_say("%s: no sound is sent, the instrument keeps its own", name());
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
    case UI_PP_NAME:  app_say("NAME: tap to type it, hold to choose from a list"); break;
    case UI_PP_MUTE:  mute(); break;
    case UI_PP_INPUT: app_say("INPUT: Coming soon"); break;
    case UI_PP_SOUND: app_say("SOUND: tap one below, or drag up or down here"); break;
    default:          app_say("%s: hold to choose from a list, or drag up or down", ui_part_param_name[p]); break;
    }
}

void parts_view(bool init)
{
    on_init = init;
    if (init) param = UI_PP_SOUND;
    else if (param > UI_PP_INPUT) param = UI_PP_CHANNEL;
}

void parts_next_param(int dir)
{
    if (!on_init) { param = (param + UI_PP_INPUT + dir) % UI_PP_INPUT; return; }        /* INPUT: not yet */
    int i = 0;
    while (i < UI_PARAMS - 1 && ui_init_row[i] != param) i++;
    param = ui_init_row[(i + UI_PARAMS + dir) % UI_PARAMS];
}

static void told(int p)
{
    const seq_part_t *part = &app_song()->parts[sel];
    char b[16];
    switch (p) {
    case UI_PP_REVERB: case UI_PP_CHORUS: {
        uint8_t v = p == UI_PP_REVERB ? part->reverb : part->chorus;
        const char *what = p == UI_PP_REVERB ? "reverb" : "chorus";
        if (v) app_say("%s: %s %u", name(), what, v - 1u);
        else   app_say("%s: %s not sent, the instrument keeps its own", name(), what);
        break;
    }
    case UI_PP_SOUND: {
        int i = sounds_find(part), k = sounds_count() - 1;
        bool on_10 = sounds_is_kit(k) && sounds_at(k)->send == SEQ_SOUND_PROGRAM;        /* kits only there */
        if (on_10 && sounds_is_kit(i) && part->channel != 9u)       app_say("%s: %s plays only on channel 10", name(), part->sound_name);
        else if (on_10 && !sounds_is_kit(i) && part->channel == 9u) app_say("%s: channel 10 plays drum kits, not %s", name(), part->sound_name);
        else app_say("%s: %u %s", name(), part->program + 1u, part->sound_name);
        break;
    }
    case UI_PP_PORT:    app_say(devices_ready(part->port) ? "%s: %s" : "%s: %s, not plugged in now", name(), devices_name(part->port)); break;
    case UI_PP_CHANNEL:
        if (devices_part_channel(part->port)) app_say("%s: channel %u", name(), part->channel + 1u);
        else                                  app_say("%s: %s has channels of its own", name(), devices_name(part->port));
        break;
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


static void set(int p, const seq_part_t *v)
{
    const char *what = p == UI_PP_PORT ? "output of" : p == UI_PP_CHANNEL ? "channel of" : p == UI_PP_VOLUME ? "volume of"
                     : p == UI_PP_PAN ? "pan of" : p == UI_PP_REVERB ? "reverb of" : p == UI_PP_CHORUS ? "chorus of"
                     : p == UI_PP_SOUND ? "sound of" : "transposition of";
    const seq_part_t *now = &app_song()->parts[sel];
    if (v->port != now->port || v->channel != now->channel || v->volume != now->volume || v->pan != now->pan ||
        v->transpose != now->transpose || v->reverb != now->reverb || v->chorus != now->chorus || v->sound != now->sound ||
        v->msb != now->msb || v->lsb != now->lsb || v->program != now->program || strcmp(v->list, now->list) != 0) {
        if (!edit_set_part(sel, v, what)) { failed(ui_part_param_name[p]); return; }
        app_edited();
    }
    told(p);
}

/* ---- sounds ---- */

static void take_sound(seq_part_t *v, int i)
{
    const sound_t *s = sounds_at(i);
    if (s == NULL) return;
    v->sound = s->send;
    v->msb = s->msb;
    v->lsb = s->lsb;
    v->program = s->program;
    sounds_copy_name(v->list, sizeof v->list, sounds_list_name(sounds_opened()));
    sounds_copy_name(v->sound_name, sizeof v->sound_name, s->name);
}

static void open_list(int l)
{
    if (sounds_lists() == 0) { app_say("LIST: there are none"); return; }
    sounds_open(limit(l, 0, sounds_lists() - 1));
    app_say("%s: %d sounds, choose one for %s", sounds_list_name(sounds_opened()), sounds_count(), name());
}

static void set_sound(int i)
{
    last.param = -1;                            /* its own undo step */
    param = UI_PP_SOUND;
    seq_part_t v = app_song()->parts[sel];
    take_sound(&v, i);
    set(UI_PP_SOUND, &v);
}

void parts_next(int dir) { follow_bank(); go_to(limit(sel + dir, 0, app_song()->part_count - 1)); }

void parts_group(int cell)
{
    int n = sounds_groups(), rows = UI_GROUP_ROWS(n), g = group_page * rows + cell;
    if (cell >= rows)   group_page = (group_page + 1) % ((n + rows - 1) / rows);
    else if (g < n)     show_group(g);
}

void parts_sound_page(int dir)
{
    int n = sounds_group_first(group + 1) - sounds_group_first(group), rows = UI_SOUND_ROWS(n), pages = (n + rows - 1) / rows;
    if (pages > 0) page = (page + pages + dir) % pages;
}

void parts_tap_sound(int cell)
{
    int first = sounds_group_first(group), n = sounds_group_first(group + 1) - first, rows = UI_SOUND_ROWS(n);
    if (cell >= rows) { parts_sound_page(1); return; }
    int i = page * rows + cell;
    if (i >= n || !exists()) return;
    set_sound(first + i);
}

void parts_first_sound(int dir)
{
    if (!exists()) return;
    follow_sound();
    show_group(limit(group + dir, 0, sounds_groups() - 1));
    set_sound(sounds_group_first(group));
}

void parts_change(int p, int steps, value_source_t from)
{
    follow_bank();
    if (p < 0) p = param;
    if (p == UI_PP_NAME || p == UI_PP_INPUT) { parts_param(p); return; }
    if (!exists()) return;
    param = p;

    /* lists go slower than numbers, as on SECTIONS */
    bool list = p == UI_PP_PORT || p == UI_PP_CHANNEL || p == UI_PP_MUTE || p == UI_PP_LIST || p == UI_PP_SOUND;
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
    follow_sound();
    if (p == UI_PP_LIST) { open_list(sounds_opened() + d); return; }
    seq_part_t v = app_song()->parts[sel];
    switch (p) {
    case UI_PP_SOUND:   take_sound(&v, sound < 0 ? sounds_group_first(group) : limit(sound + d, 0, sounds_count() - 1)); break;
    case UI_PP_REVERB:  v.reverb = v.reverb ? (uint8_t)limit(v.reverb + d, 1, 128) : 41u; break;
    case UI_PP_CHORUS:  v.chorus = v.chorus ? (uint8_t)limit(v.chorus + d, 1, 128) : 21u; break;
    case UI_PP_PORT:    v.port = (uint8_t)devices_at(limit(devices_row(v.port) + d, 0, devices_count() - 1)); break;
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

static const char *const names[] = {            /* the others are typed */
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
    case UI_PP_PORT:    return devices_count();
    case UI_PP_CHANNEL: return 16;
    case UI_PP_LIST:    return sounds_lists();
    case UI_PP_REVERB:
    case UI_PP_CHORUS:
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
        snprintf(b, size, devices_ready((uint8_t)devices_at(i)) ? "%s" : "%s  (away)", devices_name((uint8_t)devices_at(i)));
        item->now = part->port == devices_at(i);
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
    case UI_PP_LIST:
        item->name = sounds_list_name(i);
        item->now = i == sounds_opened();
        break;
    case UI_PP_REVERB:
    case UI_PP_CHORUS:
    case UI_PP_VOLUME:
        if (volumes[i] < 0) snprintf(b, size, "not sent");
        else                snprintf(b, size, "%d", volumes[i]);
        item->now = (p == UI_PP_VOLUME ? part->volume : p == UI_PP_REVERB ? part->reverb : part->chorus) == volumes[i] + 1;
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
    if (p == UI_PP_LIST) { open_list(i); return; }
    seq_part_t v = app_song()->parts[sel];
    switch (p) {
    case UI_PP_REVERB:  v.reverb = (uint8_t)(volumes[i] + 1); break;
    case UI_PP_CHORUS:  v.chorus = (uint8_t)(volumes[i] + 1); break;
    case UI_PP_PORT:    v.port = (uint8_t)devices_at(i); break;
    case UI_PP_CHANNEL: v.channel = (uint8_t)i; break;
    case UI_PP_VOLUME:  v.volume = (uint8_t)(volumes[i] + 1); break;
    case UI_PP_PAN:     v.pan = (uint8_t)(pans[i] + 1); break;
    default:            v.transpose = (int8_t)semitones[i]; break;
    }
    set(p, &v);
}

static uint8_t typed_for;

static void rename_to(const char *text)
{
    if (typed_for >= app_song()->part_count) return;
    if (strcmp(text, seq_part_name(app_song(), typed_for)) != 0) {
        if (!edit_set_part_name(typed_for, text)) { failed("NAME"); return; }
        app_edited();
    }
    app_say("Part %u: %s", typed_for + 1u, seq_part_name(app_song(), typed_for));
}

void parts_rename(void)
{
    char t[32];
    follow_bank();
    if (!exists()) return;
    last.param = -1;                            /* its own undo step */
    param = UI_PP_NAME;
    typed_for = sel;
    snprintf(t, sizeof t, "Name of part %u", sel + 1u);
    typing_open(t, name(), EDIT_NAME_BYTES, rename_to);
}

const char *parts_choice_title(int p)
{
    static char t[EDIT_NAME_BYTES + 16u];
    snprintf(t, sizeof t, "%s of %s", ui_part_param_name[p], name());
    return t;
}
