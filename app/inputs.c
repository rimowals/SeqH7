/*
 * inputs.c - see inputs.h.
 *
 * The file inputs.txt, a line each:
 *   K|key|name|place|chords|method|low|high|keys play
 */
#include "inputs.h"
#include "app_priv.h"
#include "storage.h"
#include "ui.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FILE_NAME "inputs.txt"
#define FILE_NEW  "inputs.tmp"
#define SAVE_MS   1000u
#define AWAY      (-1)
#define DIN       (-2)

typedef struct {
    char    key[PROJECT_KEY_BYTES], name[ROUTE_NAME_BYTES];
    uint8_t place;
    int     device;                 /* of devices_attach(), AWAY or DIN */
    seq_chord_input_t set;
    bool    paused;                 /* gave the chords until inputs_toggle() */
} input_t;

static const seq_chord_input_t usual = { false, false, CHORD_FINGERED, 0u, 54u };       /* up to F#3, as on arrangers */

static input_t  in[INPUTS_MAX];     /* the first one is MIDI IN */
static int      count, sel, param = INPUTS_P_CHORDS;
static bool     changed, touched;
static uint32_t changed_at;
static struct { int param, sum; value_source_t from; } turn;

const char *const inputs_param_name[INPUTS_PARAMS] = { "INPUT", "CHORDS", "FINGERS", "LOW KEY", "HIGH KEY", "KEYS" };

static uint8_t engine_device(int i) { return in[i].device == DIN ? SEQ_DEVICE_DIN : (uint8_t)(SEQ_DEVICE_USB + in[i].device); }
static bool    is_usual(int i)      { return memcmp(&in[i].set, &usual, sizeof usual) == 0; }

void inputs_apply(void)
{
    bool any = false;
    for (int i = 0; i < count; i++) {
        any = any || in[i].set.chords;
        if (in[i].device != AWAY) seq_engine_chord_input(engine_device(i), &in[i].set);
    }
    if (!any) seq_engine_set_chord(NULL);       /* nobody could change it: as recorded */
}

static void edited(void)
{
    changed = touched = true;
    inputs_apply();
}

static void forget(int i)
{
    count--;
    memmove(&in[i], &in[i + 1], (size_t)(count - i) * sizeof in[0]);
    if (sel > i || sel >= count) sel--;
}

static int add(const char *key, const char *name, uint8_t place)
{
    for (int i = 1; count == INPUTS_MAX && i < count; i++) if (in[i].device == AWAY) forget(i);
    if (count == INPUTS_MAX) return -1;
    input_t *k = &in[count];
    memset(k, 0, sizeof *k);
    snprintf(k->key, sizeof k->key, "%s", key);
    snprintf(k->name, sizeof k->name, "%s", name);
    k->place = place;
    k->device = AWAY;
    k->set = usual;
    return count++;
}

/* one that is away, best in the same socket */
static int find(const char *key, int place)
{
    int found = -1;
    for (int i = 0; i < count; i++) {
        if (in[i].device >= 0 || strcmp(in[i].key, key) != 0) continue;
        if (in[i].place == place) return i;
        if (found < 0) found = i;
    }
    return found;
}

void inputs_attach(int device, const device_info_t *d)
{
    char key[PROJECT_KEY_BYTES], name[ROUTE_NAME_BYTES];
    if (d->inputs == 0u) return;
    if (d->name[0]) snprintf(name, sizeof name, "%s", d->name);
    else            snprintf(name, sizeof name, "USB %04X:%04X", d->vid, d->pid);
    snprintf(key, sizeof key, "%04X:%04X:%s", d->vid, d->pid, d->serial);
    for (char *p = key; *p; p++) if (*p == '|' || (uint8_t)*p < 0x20u) *p = '-';
    for (char *p = name; *p; p++) if (*p == '|' || (uint8_t)*p < 0x20u) *p = '-';
    int i = find(key, d->place);
    if (i < 0) i = add(key, name, d->place);
    if (i < 0) return;
    in[i].place = d->place;
    in[i].device = device;
    inputs_apply();
}

void inputs_detach(int device)
{
    for (int i = count - 1; i > 0; i--) {
        if (in[i].device != device) continue;
        seq_engine_chord_input(engine_device(i), NULL);
        in[i].device = AWAY;
        if (is_usual(i)) forget(i);
    }
}

void inputs_init(void)
{
    memset(in, 0, sizeof in);
    count = sel = 0;
    param = INPUTS_P_CHORDS;
    changed = touched = false;
    in[add("MIDI IN", "MIDI IN", 0u)].device = DIN;
}

/* ---- the file ------------------------------------------------------------------ */

static char text[2048];

static bool save(void)
{
    size_t n = 0u;
    for (int i = 0; i < count; i++) {
        const seq_chord_input_t *s = &in[i].set;
        if (is_usual(i)) continue;
        n += (size_t)snprintf(text + n, sizeof text - n, "K|%s|%s|%u|%u|%u|%u|%u|%u\r\n", in[i].key, in[i].name, in[i].place, s->chords, s->method, s->low, s->high, s->plays);
    }
    return storage_write(FILE_NEW, (const uint8_t *)text, (uint32_t)n) && storage_remove(FILE_NAME) && storage_rename(FILE_NEW, FILE_NAME);
}

static void load(void)
{
    int32_t size = storage_read(storage_exists(FILE_NAME) ? FILE_NAME : FILE_NEW, (uint8_t *)text, sizeof text - 1u);
    bool taken[INPUTS_MAX] = { false };
    if (size <= 0) return;
    text[size] = 0;
    for (char *line = text; *line; ) {
        char *end = line + strcspn(line, "\r\n"), *next = end + strspn(end, "\r\n"), *f[9];
        int n = 0;
        *end = 0;
        for (char *p = line; p != NULL && n < 9; ) {
            f[n++] = p;
            p = strchr(p, '|');
            if (p != NULL) *p++ = 0;
        }
        line = next;
        if (n != 9 || strcmp(f[0], "K") != 0 || f[1][0] == 0) continue;
        static const long hi[6] = { 255, 1, CHORD_METHODS - 1, 127, 127, 1 };
        long v[6];
        bool ok = true;
        for (int k = 0; k < 6; k++) {
            char *stop;
            v[k] = strtol(f[k + 3], &stop, 10);
            if (stop == f[k + 3] || *stop || v[k] < 0 || v[k] > hi[k]) ok = false;
        }
        if (!ok || v[3] > v[4]) continue;
        int at = -1;                            /* also one that is plugged in now */
        for (int i = 0; i < count; i++) {
            if (taken[i] || strcmp(in[i].key, f[1]) != 0) continue;
            if (at < 0 || in[i].place == v[0]) at = i;
        }
        if (at < 0 && count == INPUTS_MAX) continue;
        if (at < 0) at = add(f[1], f[2], (uint8_t)v[0]);
        taken[at] = true;
        in[at].set = (seq_chord_input_t){ v[1] != 0, v[5] != 0, (uint8_t)v[2], (uint8_t)v[3], (uint8_t)v[4] };
    }
    inputs_apply();
}

void inputs_card(void) { load(); }

void inputs_task(uint32_t now, bool card)
{
    if (!changed) return;
    if (touched) { touched = false; changed_at = now; }
    if (!card || (uint32_t)(now - changed_at) < SAVE_MS) return;
    if (save()) { changed = false; return; }
    changed_at = now + 10000u - SAVE_MS;
    app_say("INPUTS: cannot be saved, card error");
}

/* ---- the screen ------------------------------------------------------------------ */

static const char *const method_name[CHORD_METHODS] = { "single", "fingered", "multi", "on bass", "full" };
static const char *const method_long[CHORD_METHODS] = {
    "single finger", "fingered", "multi (both)", "fingered on bass", "full keyboard"
};
static const char *const method_help[CHORD_METHODS] = {
    "root = major | + black key on its left: minor | + white: 7 | both: m7",
    "all notes of the chord, in any order: C E G = C, E G C = C",
    "one key as SINGLE, or all notes of the chord",
    "all notes of the chord, the lowest key is the bass: E G C = C/E",
    "both hands play freely: set the keys to all and KEYS to play"
};

int  inputs_count(void)                    { return count; }
const char *inputs_name(int i)             { return in[i].name; }
bool inputs_there(int i)                   { return in[i].device != AWAY; }
const seq_chord_input_t *inputs_at(int i)  { return &in[i].set; }
int  inputs_selected(void)                 { return sel; }
int  inputs_first(void)                    { return sel / INPUTS_ROWS * INPUTS_ROWS; }
int  inputs_param_now(void)                { return param; }
const char *inputs_method_text(void)       { return method_help[in[sel].set.method]; }
void inputs_first_param(void)              { param = INPUTS_P_CHORDS; }
void inputs_next_param(int dir)            { param = (param + INPUTS_PARAMS + dir) % INPUTS_PARAMS; }
void inputs_select(int i)                  { if (i >= 0 && i < count) sel = i; }

bool inputs_page(int dir)
{
    int to = inputs_first() + dir * INPUTS_ROWS;
    if (to < 0 || to >= count) return false;
    sel = to;
    return true;
}

void inputs_value(int p, char *b, size_t n)
{
    const seq_chord_input_t *s = &in[sel].set;
    switch (p) {
    case INPUTS_P_INPUT:  snprintf(b, n, "%s", in[sel].name); break;
    case INPUTS_P_CHORDS: snprintf(b, n, "%s", s->chords ? "on" : "off"); break;
    case INPUTS_P_METHOD: snprintf(b, n, "%s", method_name[s->method]); break;
    case INPUTS_P_LOW:    snprintf(b, n, "%s", ui_note_name(s->low)); break;
    case INPUTS_P_HIGH:   snprintf(b, n, "%s", ui_note_name(s->high)); break;
    default:              snprintf(b, n, "%s", s->plays ? "play" : "silent"); break;
    }
}

static int limit(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

static void set(int p, int v)
{
    seq_chord_input_t *s = &in[sel].set, was = *s;
    char b[40];
    switch (p) {
    case INPUTS_P_CHORDS: s->chords = v != 0; break;
    case INPUTS_P_METHOD: s->method = (uint8_t)limit(v, 0, CHORD_METHODS - 1); break;
    case INPUTS_P_LOW:    s->low = (uint8_t)limit(v, 0, s->high); break;
    case INPUTS_P_HIGH:   s->high = (uint8_t)limit(v, s->low, 127); break;
    case INPUTS_P_KEYS:   s->plays = v != 0; break;
    default:              return;
    }
    if (memcmp(&was, s, sizeof was) != 0) edited();
    inputs_value(p, b, sizeof b);
    if (p == INPUTS_P_CHORDS)    app_say(s->chords ? "%s gives the chords" : "%s gives no chords", in[sel].name);
    else if (p == INPUTS_P_KEYS) app_say(s->plays ? "The keys of the chord also play" : "The keys of the chord are silent");
    else                         app_say("%s: %s", inputs_param_name[p], b);
}

void inputs_tap(int i)
{
    if (i < 0 || i >= count) return;
    if (i == sel) set(INPUTS_P_CHORDS, !in[sel].set.chords);
    sel = i;
}

/* The one to begin with when none is remembered (after power-up): one that was set up, else a USB keyboard. */
static int likely(void)
{
    for (int i = 0; i < count; i++) if (in[i].device != AWAY && !is_usual(i)) return i;
    for (int i = 1; i < count; i++) if (in[i].device != AWAY) return i;
    return 0;
}

void inputs_toggle(void)
{
    bool on = false;
    int who = -1;
    for (int i = 0; i < count; i++) on = on || (in[i].set.chords && in[i].device != AWAY);
    for (int i = 0; i < count; i++) {
        if (on) in[i].paused = in[i].set.chords;
        in[i].set.chords = !on && (in[i].paused || in[i].set.chords);
        if (who < 0 && in[i].set.chords && in[i].device != AWAY) who = i;
    }
    if (!on && who < 0) in[who = likely()].set.chords = true;
    edited();
    if (on) app_say("CHORDS off: all keys play, the patterns as recorded");
    else    app_say("CHORDS on: %s", in[who].name);
}

bool inputs_picks(void) { return param == INPUTS_P_LOW || param == INPUTS_P_HIGH; }

static void set_limit(int p, int key)           /* the other one makes room */
{
    seq_chord_input_t *s = &in[sel].set;
    if (p == INPUTS_P_LOW && key > s->high) s->high = (uint8_t)key;
    if (p == INPUTS_P_HIGH && key < s->low) s->low = (uint8_t)key;
    edited();
    set(p, key);
}

void inputs_picked(int key) { if (inputs_picks() && key >= 0 && key < 128) set_limit(param, key); }

void inputs_param(int p)
{
    if (p < 0 || p >= INPUTS_PARAMS) return;
    param = p;
    if (p == INPUTS_P_CHORDS)    set(p, !in[sel].set.chords);
    else if (p == INPUTS_P_KEYS) set(p, !in[sel].set.plays);
    else if (inputs_picks())     app_say("%s of the chords: press a key of the MIDI keyboard", inputs_param_name[p]);
    else                         app_say("%s: hold to choose from a list, or drag up or down", inputs_param_name[p]);
}

void inputs_change(int p, int steps, value_source_t from)
{
    const seq_chord_input_t *s = &in[sel].set;
    if (p < 0) p = param;
    if (p >= INPUTS_PARAMS) return;
    param = p;
    int div = p == INPUTS_P_LOW || p == INPUTS_P_HIGH || from == VALUE_KEY ? 1 : from == VALUE_KNOB ? 4 : 3;
    if (turn.param != p || turn.from != from || (turn.sum > 0) != (steps > 0)) turn.sum = 0;
    turn.param = p;
    turn.from = from;
    turn.sum += steps;
    int d = turn.sum / div;
    turn.sum -= d * div;
    if (d == 0) return;
    switch (p) {
    case INPUTS_P_INPUT:  inputs_select(limit(sel + d, 0, count - 1)); break;
    case INPUTS_P_METHOD: set(p, s->method + d); break;
    case INPUTS_P_LOW:    set(p, s->low + d); break;
    case INPUTS_P_HIGH:   set(p, s->high + d); break;
    default:              set(p, d > 0); break;
    }
}

int inputs_choices(int p)
{
    if (p < 0 || p >= INPUTS_PARAMS) return 0;          /* the empty places of the strip */
    return p == INPUTS_P_INPUT ? count : p == INPUTS_P_METHOD ? (int)CHORD_METHODS : p == INPUTS_P_LOW || p == INPUTS_P_HIGH ? 128 : 2;
}

void inputs_choice(int p, int i, ui_menu_item_t *item)
{
    static char t[UI_MENU_MAX][40];
    char *b = t[i % (int)UI_MENU_MAX];
    const seq_chord_input_t *s = &in[sel].set;
    memset(item, 0, sizeof *item);
    item->name = b;
    switch (p) {
    case INPUTS_P_INPUT:  snprintf(b, sizeof t[0], in[i].device != AWAY ? "%s" : "%s  (away)", in[i].name); item->now = i == sel; break;
    case INPUTS_P_CHORDS: item->name = i ? "on" : "off"; item->now = s->chords == (i == 1); break;
    case INPUTS_P_METHOD: item->name = method_long[i]; item->now = s->method == i; break;
    case INPUTS_P_KEYS:   item->name = i ? "play" : "silent"; item->now = s->plays == (i == 1); break;
    default:
        snprintf(b, sizeof t[0], "%s", ui_note_name(i));
        item->now = (p == INPUTS_P_LOW ? s->low : s->high) == i;
        break;
    }
}

void inputs_choose(int p, int i)
{
    param = p;
    if (p == INPUTS_P_INPUT)                             inputs_select(i);
    else if (p == INPUTS_P_LOW || p == INPUTS_P_HIGH)    set_limit(p, i);
    else                                                 set(p, i);
}

const char *inputs_choice_title(int p)
{
    static char t[64];
    snprintf(t, sizeof t, "%s of %s", inputs_param_name[p], in[sel].name);
    return p == INPUTS_P_INPUT ? "Input" : t;
}
