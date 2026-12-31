/*
 * devices.c - see devices.h.
 *
 * The file devices.txt, a line each:
 *   O|key|name|place|clock                              an output, numbered from 0
 *   I|name                                              an instrument of the user
 *   Z|output|channel|low|high|transpose|sends           its zones; channel 16 = of the part
 */
#include "devices.h"
#include "app_priv.h"
#include "board.h"
#include "midi_out.h"
#include "seq_engine.h"
#include "storage.h"
#include "typing.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FILE_NAME "devices.txt"
#define FILE_NEW  "devices.tmp"
#define SAVE_MS   1000u
#define OUTS      (int)SEQ_MIDI_PORTS
#define INSTS     (int)SEQ_INSTRUMENTS
#define HAS_OUT_B 0                 /* 1 when the board has a UART for it. Until then the lists show it only where a project uses it */

typedef struct {
    char    key[PROJECT_KEY_BYTES];     /* "" = a free place */
    char    name[ROUTE_NAME_BYTES];
    uint8_t place;
    bool    clock;
    int8_t  device;                     /* -1 = not plugged in; OUT-A and OUT-B always are there */
} out_t;

static out_t              outs[SEQ_MIDI_PORTS];
static route_instrument_t inst[SEQ_INSTRUMENTS];
static uint8_t            direct[SEQ_INSTRUMENTS];      /* made for this output + 1; 0 = by the user */
static bool               gone[SEQ_INSTRUMENTS];        /* deleted, but UNDO may bring back a part that has it */
static bool               dirty, changed, touched;      /* not in the engine; not on the card; changed_at is not set */
static uint32_t           changed_at;
static uint32_t           come;                         /* bit per output: its instruments get their INIT */

static int sel, zone, param = DEV_P_OUTPUT;
static struct { int param, sum; value_source_t from; } turn;

static void edited(void) { dirty = changed = touched = true; }

/* ---- outputs and instruments ------------------------------------------------- */

static bool there(int out) { return out >= 0 && out < OUTS && (HAS_OUT_B || out != (int)SEQ_PORT_OUT_B) && midi_out_connected((uint8_t)out); }

static bool named(const char *name, int but)
{
    for (int i = 0; i < INSTS; i++) if (i != but && strcmp(inst[i].name, name) == 0) return true;
    return false;
}

/* a name nobody has: "Piano", "Piano 2"... */
static void free_name(char out[ROUTE_NAME_BYTES], const char *name, int but)
{
    char base[ROUTE_NAME_BYTES];
    size_t n = 0u;
    for (const char *s = name; *s && n < sizeof base - 1u; s++) base[n++] = (uint8_t)*s < 0x20u || *s == '|' ? '-' : *s;
    while (n > 0u && base[n - 1u] == ' ') n--;
    while (n > 0u && n == sizeof base - 1u && ((uint8_t)base[n - 1u] & 0x80u) != 0u) n--;      /* no half of a character */
    base[n] = 0;
    snprintf(out, ROUTE_NAME_BYTES, "%s", n ? base : "Instrument");
    for (unsigned k = 2u; named(out, but) && k < 100u; k++) snprintf(out, ROUTE_NAME_BYTES, "%.*s %u", (int)ROUTE_NAME_BYTES - 4, base, k);
}

static int used_by(int i)                       /* a part of the song, -1 = none */
{
    const seq_song_t *s = app_song();
    for (uint8_t p = 0; s != NULL && p < s->part_count; p++) if (s->parts[p].port == i) return p;
    return -1;
}

static bool clicks(int i)                       /* the metronome plays on it */
{
    seq_click_t c;
    seq_engine_get_click(&c);
    return c.port == i;
}

static int find_direct(int out)
{
    for (int i = 0; i < INSTS; i++) if (direct[i] == out + 1) return i;
    return -1;
}

static int free_place(void)
{
    for (int i = 2; i < INSTS; i++) if (inst[i].name[0] == 0 && !gone[i]) return i;
    return -1;
}

static int zones_use(int out)                   /* an instrument of the user, -1 = none */
{
    for (int i = 0; i < INSTS; i++) {
        if (direct[i]) continue;
        for (int z = 0; z < inst[i].zones; z++) if (inst[i].zone[z].out == out) return i;
    }
    return -1;
}

static bool shown(int i)
{
    if (i < 0 || i >= INSTS || inst[i].name[0] == 0) return false;
    return HAS_OUT_B || direct[i] != SEQ_PORT_OUT_B + 1u || used_by(i) >= 0 || clicks(i);
}

static void forget(int i)
{
    memset(&inst[i], 0, sizeof inst[i]);
    direct[i] = 0u;
    gone[i] = true;
}

/* an output that nothing uses, with its instrument */
static void forget_output(int o)
{
    int i = find_direct(o);
    if (i >= 0) forget(i);
    memset(&outs[o], 0, sizeof outs[o]);
    outs[o].device = -1;
    seq_engine_set_clock_out((uint8_t)o, false);        /* the next one here does not inherit it */
}

/* A place for an output that is not known yet, with its instrument; -1 = all are in use. */
static int new_output(const char *key, const char *name, uint8_t place)
{
    int o = 2, i;
    while (o < OUTS && outs[o].key[0]) o++;
    if (o == OUTS) {                            /* one that nothing uses gives way */
        for (o = 2; o < OUTS; o++) if (!there(o) && zones_use(o) < 0 && used_by(find_direct(o)) < 0 && !clicks(find_direct(o))) break;
        if (o == OUTS) return -1;
        forget_output(o);
    }
    i = free_place();
    if (i < 0) { outs[o].key[0] = 0; return -1; }
    memset(&outs[o], 0, sizeof outs[o]);
    snprintf(outs[o].key, sizeof outs[o].key, "%s", key);
    outs[o].place = place;
    outs[o].device = -1;
    char n[ROUTE_NAME_BYTES];
    free_name(n, name, -1);
    memcpy(outs[o].name, n, sizeof n);
    route_direct(&inst[i], n, (uint8_t)o);
    direct[i] = (uint8_t)(o + 1);
    edited();
    return o;
}

/* a known output that is not plugged in, best in the same socket */
static int find_output(const char *key, int place)
{
    int found = -1;
    for (int o = 0; o < OUTS; o++) {
        if (strcmp(outs[o].key, key) != 0 || (o >= 2 && outs[o].device >= 0)) continue;
        if (outs[o].place == place) return o;
        if (found < 0) found = o;
    }
    return found;
}

void devices_attach(int device, const device_info_t *d)
{
    char key[PROJECT_KEY_BYTES], name[ROUTE_NAME_BYTES], base[ROUTE_NAME_BYTES] = "";
    snprintf(base, sizeof base, "%s", d->name);
    if (base[0] == 0) snprintf(base, sizeof base, "USB %04X:%04X", d->vid, d->pid);
    for (uint8_t c = 0; c < d->outputs; c++) {
        snprintf(key, sizeof key, "%04X:%04X:%s:%u", d->vid, d->pid, d->serial, c);
        for (char *p = key; *p; p++) if (*p == '|' || (uint8_t)*p < 0x20u) *p = '-';
        if (d->outputs > 1u) snprintf(name, sizeof name, "%.*s p%u", (int)sizeof name - 5, base, (c & 15u) + 1u);
        else                 snprintf(name, sizeof name, "%s", base);
        int o = find_output(key, d->place);
        if (o < 0) o = new_output(key, name, d->place);
        if (o < 0) { app_say("%s: too many MIDI outputs", base); return; }
        if (outs[o].place != d->place) { outs[o].place = d->place; changed = touched = true; }
        outs[o].device = (int8_t)device;
        board_midi_out((uint8_t)o, device, c);
        midi_out_connect((uint8_t)o, true);
        come |= 1ul << o;
    }
}

void devices_detach(int device)
{
    for (int o = 2; o < OUTS; o++) {
        if (outs[o].device != device) continue;
        midi_out_connect((uint8_t)o, false);
        board_midi_out((uint8_t)o, -1, 0u);
        outs[o].device = -1;
    }
}

void devices_apply(void)
{
    for (int o = 0; o < OUTS; o++) seq_engine_set_clock_out((uint8_t)o, outs[o].clock);
    dirty = !route_set(inst);
}

/* ---- the file ------------------------------------------------------------------ */

static char text[24576];

static bool save(void)
{
    size_t n = 0u;
    uint8_t number[SEQ_MIDI_PORTS] = { 0 }, count = 0u;
    for (int o = 0; o < OUTS; o++) {
        if (outs[o].key[0] == 0) continue;
        number[o] = count++;
        n += (size_t)snprintf(text + n, sizeof text - n, "O|%s|%s|%u|%u\r\n", outs[o].key, outs[o].name, outs[o].place, outs[o].clock);
    }
    for (int i = 0; i < INSTS; i++) {
        if (inst[i].name[0] == 0 || direct[i]) continue;
        n += (size_t)snprintf(text + n, sizeof text - n, "I|%s\r\n", inst[i].name);
        for (int z = 0; z < inst[i].zones; z++) {
            const route_zone_t *v = &inst[i].zone[z];
            n += (size_t)snprintf(text + n, sizeof text - n, "Z|%d|%u|%u|%u|%d|%u\r\n", v->out < SEQ_MIDI_PORTS ? number[v->out] : -1,
                                  v->channel, v->low, v->high, v->transpose, v->sends);
        }
    }
    return storage_write(FILE_NEW, (const uint8_t *)text, (uint32_t)n) && storage_remove(FILE_NAME) && storage_rename(FILE_NEW, FILE_NAME);
}

static bool number_in(const char *s, long lo, long hi, long *v)
{
    char *end;
    *v = strtol(s, &end, 10);
    return end != s && *end == 0 && *v >= lo && *v <= hi;
}

/* What the card says comes to what is known already; for the same instrument the card is right. */
static void load(void)
{
    int32_t size = storage_read(storage_exists(FILE_NAME) ? FILE_NAME : FILE_NEW, (uint8_t *)text, sizeof text - 1u);
    if (size <= 0) return;
    text[size] = 0;
    int number[SEQ_MIDI_PORTS], n_outs = 0, at = -1;
    bool taken[SEQ_MIDI_PORTS] = { false };
    for (char *line = text; *line; ) {
        char *end = line + strcspn(line, "\r\n"), *next = end + strspn(end, "\r\n"), *f[8];
        int n = 0;
        *end = 0;
        for (char *p = line; p != NULL && n < 8; ) {
            f[n++] = p;
            p = strchr(p, '|');
            if (p != NULL) *p++ = 0;
        }
        line = next;
        long a, b;
        if (n == 5 && strcmp(f[0], "O") == 0 && n_outs < OUTS) {
            int o = -1;
            number[n_outs++] = -1;
            if (f[1][0] == 0 || !number_in(f[3], 0, 255, &a) || !number_in(f[4], 0, 1, &b)) continue;
            for (int k = 0; k < OUTS; k++) {        /* also one that is plugged in now */
                if (taken[k] || strcmp(outs[k].key, f[1]) != 0) continue;
                if (o < 0 || outs[k].place == a) o = k;
            }
            if (o < 0) o = new_output(f[1], f[2], (uint8_t)a);
            if (o < 0) continue;
            outs[o].clock = b != 0;
            taken[o] = true;
            number[n_outs - 1] = o;
        } else if (n == 2 && strcmp(f[0], "I") == 0) {
            char name[ROUTE_NAME_BYTES];
            at = -1;
            for (int i = 0; i < INSTS; i++) if (!direct[i] && inst[i].name[0] && strcmp(inst[i].name, f[1]) == 0) at = i;
            if (at < 0) at = free_place();
            if (at < 0 || f[1][0] == 0) { at = -1; continue; }
            free_name(name, f[1], at);
            memset(&inst[at], 0, sizeof inst[at]);
            memcpy(inst[at].name, name, sizeof name);
        } else if (n == 7 && strcmp(f[0], "Z") == 0 && at >= 0 && inst[at].zones < ROUTE_ZONES) {
            long v[6];
            static const long lo[6] = { -1, 0, 0, 0, -127, 0 }, hi[6] = { OUTS - 1, ROUTE_CH_PART, 127, 127, 127, ROUTE_NOTES };
            bool ok = true;
            for (int i = 0; i < 6; i++) if (!number_in(f[i + 1], lo[i], hi[i], &v[i])) ok = false;
            if (!ok) continue;
            int o = v[0] >= 0 && v[0] < n_outs ? number[v[0]] : -1;
            inst[at].zone[inst[at].zones++] = (route_zone_t){ o < 0 ? ROUTE_NO_OUT : (uint8_t)o, (uint8_t)v[1], (uint8_t)v[2], (uint8_t)v[3], (int8_t)v[4], (uint8_t)v[5] };
        }
    }
    devices_apply();
}

void devices_card(void)
{
    bool waits = changed;
    load();
    changed = waits;
}

static bool fill(uint8_t i, project_instrument_t *k)
{
    if (i >= INSTS || inst[i].name[0] == 0) return false;
    memset(k, 0, sizeof *k);
    k->def = inst[i];
    k->direct = direct[i] != 0u;
    for (int z = 0; z < k->def.zones; z++) {
        uint8_t o = k->def.zone[z].out;
        if (o >= OUTS) continue;
        memcpy(k->out[z].key, outs[o].key, sizeof k->out[z].key);
        memcpy(k->out[z].name, outs[o].name, sizeof k->out[z].name);
    }
    return true;
}

void devices_init(void)
{
    for (int o = 2; o < OUTS; o++) midi_out_connect((uint8_t)o, false);
    memset(outs, 0, sizeof outs);
    memset(inst, 0, sizeof inst);
    memset(direct, 0, sizeof direct);
    memset(gone, 0, sizeof gone);
    for (int o = 0; o < 2; o++) {
        snprintf(outs[o].key, sizeof outs[o].key, "OUT-%c", 'A' + o);
        memcpy(outs[o].name, outs[o].key, 6u);
        route_direct(&inst[o], outs[o].name, (uint8_t)o);
        direct[o] = (uint8_t)(o + 1);
    }
    for (int o = 0; o < OUTS; o++) outs[o].device = -1;
    outs[0].clock = true;                       /* the others only when the user says so: Start would run the pattern of a drum machine */
    changed = touched = false;
    come = 0u;
    sel = zone = 0;
    param = DEV_P_OUTPUT;
    route_init();
    project_instrument = fill;
    devices_apply();
}

void devices_task(uint32_t now, bool card)
{
    if (dirty && route_set(inst)) dirty = false;
    if (!dirty && come != 0u && !route_waiting()) {     /* a synthesizer was switched on: it gets its sounds */
        const seq_song_t *s = app_song();
        for (uint8_t p = 0; p < s->part_count; p++) {
            const route_instrument_t *k = &inst[s->parts[p].port];
            for (int z = 0; z < k->zones; z++) {
                if (k->zone[z].out < OUTS && (come >> k->zone[z].out & 1u) != 0u) { app_send_levels(p); break; }
            }
        }
        come = 0u;
    }
    if (!changed) return;
    if (touched) { touched = false; changed_at = now; }
    if (!card || (uint32_t)(now - changed_at) < SAVE_MS) return;
    if (save()) { changed = false; return; }
    changed_at = now + 10000u - SAVE_MS;
    app_say("DEVICES: cannot be saved, card error");
}

/* ---- projects ------------------------------------------------------------------- */

void devices_use(project_pool_t *p, seq_click_t *click)
{
    uint8_t here[SEQ_MAX_PARTS + 1u];
    for (uint8_t n = 0; n < p->instrument_count; n++) {
        const project_instrument_t *k = &p->instruments[n];
        int found = -1;
        for (int i = 0; i < INSTS && !k->direct; i++) if (!direct[i] && inst[i].name[0] && strcmp(inst[i].name, k->def.name) == 0) found = i;
        if (k->direct) {                        /* the same output; of two equal ones that with the name */
            for (int i = 0; i < INSTS; i++) {
                if (!direct[i] || strcmp(outs[direct[i] - 1].key, k->out[0].key) != 0) continue;
                if (found < 0 || strcmp(inst[i].name, k->def.name) == 0) found = i;
            }
            if (found < 0 && k->out[0].key[0]) {
                int o = new_output(k->out[0].key, k->out[0].name, 0u);
                if (o >= 0) found = find_direct(o);
            }
        } else if (found < 0 && (found = free_place()) >= 0) {
            route_instrument_t v = k->def;
            free_name(v.name, k->def.name, -1);
            inst[found] = v;                    /* new_output() looks for a free place too */
            for (int z = 0; z < v.zones; z++) {
                int o = -1;
                for (int a = 0; a < OUTS && k->out[z].key[0]; a++) {
                    if (strcmp(outs[a].key, k->out[z].key) == 0 && (o < 0 || strcmp(outs[a].name, k->out[z].name) == 0)) o = a;
                }
                if (o < 0 && k->out[z].key[0]) o = new_output(k->out[z].key, k->out[z].name, 0u);
                inst[found].zone[z].out = o < 0 ? ROUTE_NO_OUT : (uint8_t)o;
            }
            edited();
        }
        here[n] = found < 0 ? 0u : (uint8_t)found;
    }
    for (uint8_t i = 0; i < p->song.part_count; i++) {
        if (p->plays_on[i] < p->instrument_count) p->song.parts[i].port = here[p->plays_on[i]];
    }
    if (p->click_on < p->instrument_count) click->port = here[p->click_on];
}

void devices_new_song(void) { memset(gone, 0, sizeof gone); }

/* ---- for the screens --------------------------------------------------------------- */

const char *devices_name(uint8_t i) { return i < INSTS && inst[i].name[0] ? inst[i].name : "?"; }

bool devices_ready(uint8_t i)
{
    if (i >= INSTS || inst[i].zones == 0u) return false;
    for (int z = 0; z < inst[i].zones; z++) if (!there(inst[i].zone[z].out)) return false;
    return true;
}

bool devices_is_output(uint8_t i) { return i < INSTS && direct[i] != 0u; }

bool devices_clock(uint8_t i) { return devices_is_output(i) && outs[direct[i] - 1].clock; }

bool devices_part_channel(uint8_t i)
{
    for (int z = 0; i < INSTS && z < inst[i].zones; z++) if (inst[i].zone[z].channel == ROUTE_CH_PART) return true;
    return false;
}

int devices_at(int row)                         /* those of the user first */
{
    for (int mine = 1; mine >= 0; mine--) {
        for (int i = 0; i < INSTS; i++) if (shown(i) && (direct[i] == 0u) == (mine == 1) && row-- == 0) return i;
    }
    return -1;
}

int devices_count(void)
{
    int n = 0;
    for (int i = 0; i < INSTS; i++) n += shown(i);
    return n;
}

int devices_row(uint8_t instrument)
{
    for (int r = 0; r < devices_count(); r++) if (devices_at(r) == instrument) return r;
    return 0;
}

const char *const devices_param_name[DEV_PARAMS] = { "INSTRUM.", "OUTPUT", "CHANNEL", "LOW KEY", "HIGH KEY", "TRANSP.", "SENDS", "CLOCK" };
static const char *const sends_name[3] = { "all", "no sound", "notes" };

int devices_selected(void)
{
    if (!shown(sel)) { sel = devices_at(0); zone = 0; }                 /* its output gave way to another */
    return sel;
}
int  devices_zone(void)      { return zone; }
int  devices_first(void)     { return devices_row((uint8_t)devices_selected()) / DEVICES_ROWS * DEVICES_ROWS; }
int  devices_param_now(void) { return param; }
bool devices_direct(void)    { return direct[devices_selected()] != 0u; }

static const char *out_name(uint8_t o) { return o < OUTS && outs[o].key[0] ? outs[o].name : "none"; }

static void channel_text(char *b, size_t n, uint8_t c)
{
    if (c < 16u) snprintf(b, n, "%u", c + 1u);
    else         snprintf(b, n, "of part");
}

static route_zone_t *now(void) { return zone < inst[sel].zones ? &inst[sel].zone[zone] : NULL; }

void devices_value(int p, char *b, size_t n)
{
    const route_zone_t *z = now();
    snprintf(b, n, "—");
    if (p == DEV_P_INSTRUMENT) { snprintf(b, n, "%s", devices_name((uint8_t)sel)); return; }
    if (z == NULL) return;
    switch (p) {
    case DEV_P_OUTPUT:    snprintf(b, n, "%s", out_name(z->out)); break;
    case DEV_P_CHANNEL:   channel_text(b, n, z->channel); break;
    case DEV_P_LOW:       snprintf(b, n, "%s", ui_note_name(z->low)); break;
    case DEV_P_HIGH:      snprintf(b, n, "%s", ui_note_name(z->high)); break;
    case DEV_P_TRANSPOSE: snprintf(b, n, z->transpose ? "%+d" : "%d", z->transpose); break;
    case DEV_P_SENDS:     snprintf(b, n, "%s", sends_name[z->sends]); break;
    default:              if (z->out < OUTS) snprintf(b, n, "%s", outs[z->out].clock ? "on" : "off"); break;
    }
}

bool devices_zone_text(int k, char *a, char *b, size_t n, bool *is_there)
{
    char ch[12], low[12], add[16] = "";
    if (k >= inst[sel].zones) return false;
    const route_zone_t *z = &inst[sel].zone[k];
    *is_there = there(z->out);
    channel_text(ch, sizeof ch, z->channel);
    snprintf(a, n, "%s  ch. %s", out_name(z->out), ch);
    snprintf(low, sizeof low, "%s", ui_note_name(z->low));
    if (z->transpose) snprintf(add, sizeof add, "  %+d", z->transpose);
    snprintf(b, n, "%s–%s%s%s%s", low, ui_note_name(z->high), add, z->sends ? "  " : "", z->sends == ROUTE_NOTES ? "only notes" : z->sends ? "no sound change" : "");
    return true;
}

/* ---- cursor ---- */

static void go(int i)
{
    if (i < 0) return;
    if (i != sel) zone = 0;
    sel = i;
}

void devices_tap(int cell)
{
    if (cell == DEVICES_ROWS) (void)devices_do(DEV_NEW);
    else                      go(devices_at(devices_first() + cell));
}

static void set_clock(bool on);

void devices_tap_param(int p)
{
    if (p != DEV_P_CLOCK) { devices_param(p); return; }
    param = p;
    if (now() == NULL) devices_param(p);        /* says what is missing */
    else               set_clock(now()->out >= OUTS || !outs[now()->out].clock);
}

void devices_tap_zone(int k)
{
    if (direct[sel] && k == 1) { zone = 0; devices_tap_param(DEV_P_CLOCK); return; }
    if (k < inst[sel].zones) { zone = k; if (param == DEV_P_INSTRUMENT) param = DEV_P_OUTPUT; }
    else if (k == inst[sel].zones) (void)devices_do(DEV_ADD_ZONE);
}

void devices_move(int dx, int dy)
{
    int r = devices_row((uint8_t)sel) + dy, z = zone + dx;
    if (r >= 0 && r < devices_count()) go(devices_at(r));
    if (z >= 0 && z < inst[sel].zones) zone = z;
}

void devices_page(int dir)
{
    int n = devices_count(), r = devices_first() + dir * DEVICES_ROWS;
    go(devices_at(r < 0 ? (n - 1) / DEVICES_ROWS * DEVICES_ROWS : r >= n ? 0 : r));
}

void devices_next_param(int dir)   { param = (param + DEV_PARAMS + dir) % DEV_PARAMS; }

/* ---- changes ---- */

static int limit(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

/* true: the zone can be changed */
static bool mine(int p)
{
    if (now() == NULL) { app_say("%s has no zone: ADD ZONE", devices_name((uint8_t)sel)); return false; }
    if (!direct[sel] || p == DEV_P_CLOCK) return true;
    app_say("%s is an output itself: make a new instrument or a copy", devices_name((uint8_t)sel));
    return false;
}

void devices_param(int p)
{
    param = p;
    if (p == DEV_P_INSTRUMENT || mine(p)) app_say("%s: hold to choose from a list, or drag up or down", devices_param_name[p]);
}

static void take(int p, const route_zone_t *v)
{
    route_zone_t *z = now();
    char b[32];
    if (memcmp(z, v, sizeof *z) != 0) { *z = *v; edited(); }
    devices_value(p, b, sizeof b);
    if (p == DEV_P_OUTPUT && !there(z->out)) app_say("OUTPUT: %s, not plugged in now", b);
    else                                     app_say("%s: %s", devices_param_name[p], b);
}

static void set_clock(bool on)
{
    uint8_t o = now()->out;
    if (o >= OUTS) { app_say("CLOCK: choose an output first"); return; }
    if (outs[o].clock != on) {
        outs[o].clock = on;
        seq_engine_set_clock_out(o, on);
        changed = touched = true;
    }
    app_say("%s: %s", outs[o].name, on ? "gets MIDI clock, Start and Stop" : "no MIDI clock");
}

/* output number i of those that are known */
static bool listed(int o) { return outs[o].key[0] && (HAS_OUT_B || o != (int)SEQ_PORT_OUT_B || zones_use(o) >= 0); }
static int nth_out(int i) { for (int o = 0; o < OUTS; o++) if (listed(o) && i-- == 0) return o; return -1; }
static int out_count(void) { int n = 0; while (nth_out(n) >= 0) n++; return n; }

void devices_change(int p, int steps, value_source_t from)
{
    if (p < 0) p = param;
    param = p;
    bool list = p != DEV_P_LOW && p != DEV_P_HIGH && p != DEV_P_TRANSPOSE;
    int div = !list || from == VALUE_KEY ? 1 : from == VALUE_KNOB ? 4 : 3;
    if (turn.param != p || turn.from != from || (turn.sum > 0) != (steps > 0)) turn.sum = 0;
    turn.param = p;
    turn.from = from;
    turn.sum += steps;
    int d = turn.sum / div;
    turn.sum -= d * div;
    if (d == 0) return;
    if (p == DEV_P_INSTRUMENT) { go(devices_at(limit(devices_row((uint8_t)sel) + d, 0, devices_count() - 1))); return; }
    if (!mine(p)) return;
    route_zone_t v = *now();
    switch (p) {
    case DEV_P_OUTPUT: {
        int k = 0;
        while (nth_out(k) >= 0 && nth_out(k) != v.out) k++;
        v.out = (uint8_t)nth_out(limit(k + d, 0, out_count() - 1));
        break;
    }
    case DEV_P_CHANNEL:   v.channel = (uint8_t)((limit((v.channel + 1) % 17 + d, 0, 16) + 16) % 17); break;    /* "of part" comes before 1 */
    case DEV_P_LOW:       v.low = (uint8_t)limit(v.low + d, 0, v.high); break;
    case DEV_P_HIGH:      v.high = (uint8_t)limit(v.high + d, v.low, 127); break;
    case DEV_P_TRANSPOSE: v.transpose = (int8_t)limit(v.transpose + d, -96, 96); break;
    case DEV_P_SENDS:     v.sends = (uint8_t)limit(v.sends + d, 0, ROUTE_NOTES); break;
    default:              set_clock(d > 0); return;
    }
    take(p, &v);
}

static const int8_t semitones[] = { 0, 12, -12, 24, -24, 36, -36, 7, -7, 5, -5 };

int devices_choices(int p)
{
    if (p != DEV_P_INSTRUMENT && !mine(p)) return 0;
    switch (p) {
    case DEV_P_INSTRUMENT: return devices_count();
    case DEV_P_OUTPUT:     return out_count();
    case DEV_P_CHANNEL:    return 17;
    case DEV_P_LOW:
    case DEV_P_HIGH:       return 128;
    case DEV_P_TRANSPOSE:  return (int)sizeof semitones;
    case DEV_P_SENDS:      return 3;
    default:               return 2;
    }
}

void devices_choice(int p, int i, ui_menu_item_t *item)
{
    static char t[UI_MENU_MAX][40];
    char *b = t[i % (int)UI_MENU_MAX];
    const route_zone_t none = { ROUTE_NO_OUT, 0xFFu, 0xFFu, 0xFFu, 127, 0xFFu }, *z = now() ? now() : &none;
    memset(item, 0, sizeof *item);
    item->name = b;
    switch (p) {
    case DEV_P_INSTRUMENT:
        snprintf(b, sizeof t[0], "%s", devices_name((uint8_t)devices_at(i)));
        item->now = devices_at(i) == sel;
        break;
    case DEV_P_OUTPUT: {
        int o = nth_out(i);
        snprintf(b, sizeof t[0], there(o) ? "%s" : "%s  (away)", out_name((uint8_t)o));
        item->now = z->out == o;
        break;
    }
    case DEV_P_CHANNEL:
        channel_text(b, sizeof t[0], (uint8_t)((i + 16) % 17));
        item->now = z->channel == (i + 16) % 17;
        break;
    case DEV_P_LOW:
    case DEV_P_HIGH:
        snprintf(b, sizeof t[0], "%s", ui_note_name(i));
        item->now = (p == DEV_P_LOW ? z->low : z->high) == i;
        break;
    case DEV_P_TRANSPOSE:
        snprintf(b, sizeof t[0], semitones[i] ? "%+d" : "%d", semitones[i]);
        item->now = z->transpose == semitones[i];
        break;
    case DEV_P_SENDS: {
        static const char *const name[3] = { "all", "all but the choice of a sound", "only notes" };
        item->name = name[i];
        item->now = z->sends == i;
        break;
    }
    default:
        item->name = i ? "on" : "off";
        item->now = z->out < OUTS && outs[z->out].clock == (i == 1);
        break;
    }
}

const char *devices_choice_title(int p)
{
    static char t[64];
    if (p == DEV_P_INSTRUMENT) return "Instrument";
    if (p == DEV_P_CLOCK)      snprintf(t, sizeof t, "MIDI clock to %s", out_name(now() ? now()->out : ROUTE_NO_OUT));
    else                       snprintf(t, sizeof t, "%s of %s, zone %d", devices_param_name[p], devices_name((uint8_t)sel), zone + 1);
    return t;
}

void devices_choose(int p, int i)
{
    param = p;
    if (p == DEV_P_INSTRUMENT) { go(devices_at(i)); return; }
    if (!mine(p)) return;
    route_zone_t v = *now();
    switch (p) {
    case DEV_P_OUTPUT:    v.out = (uint8_t)nth_out(i); break;
    case DEV_P_CHANNEL:   v.channel = (uint8_t)((i + 16) % 17); break;
    case DEV_P_LOW:       v.low = (uint8_t)(i <= v.high ? i : v.high); break;
    case DEV_P_HIGH:      v.high = (uint8_t)(i >= v.low ? i : v.low); break;
    case DEV_P_TRANSPOSE: v.transpose = semitones[i]; break;
    case DEV_P_SENDS:     v.sends = (uint8_t)i; break;
    default:              set_clock(i == 1); return;
    }
    take(p, &v);
}

bool devices_may_delete(void)
{
    const char *name = devices_name((uint8_t)sel);
    int p = used_by(sel), o = (int)direct[sel] - 1, i = o >= 0 ? zones_use(o) : -1;
    if (o == 0 || o == 1) { app_say("%s is a socket of the sequencer, it stays", name); return false; }
    if (o >= 0 && there(o)) { app_say("%s is plugged in: unplug it first", name); return false; }
    if (i >= 0) { app_say("%s: %s has a zone on it", name, inst[i].name); return false; }
    if (p >= 0) { app_say("%s: part %d %s plays on it", name, p + 1, seq_part_name(app_song(), (uint8_t)p)); return false; }
    if (clicks(sel)) { app_say("%s: the metronome plays on it, SYSTEM / METRONOME", name); return false; }
    return true;
}

bool devices_do(devices_op_t op)
{
    route_instrument_t *k = &inst[sel];
    if (op == DEV_NEW || op == DEV_COPY) {
        int i = free_place();
        if (i < 0) { app_say("No room for more instruments"); return false; }
        char name[ROUTE_NAME_BYTES];
        free_name(name, op == DEV_COPY ? k->name : "Instrument", -1);
        if (op == DEV_COPY) inst[i] = *k;
        else                route_direct(&inst[i], name, direct[sel] ? (uint8_t)(direct[sel] - 1u) : SEQ_PORT_OUT_A);
        memcpy(inst[i].name, name, sizeof name);
        direct[i] = 0u;
        sel = i;
        zone = 0;
        param = DEV_P_OUTPUT;
        edited();
        app_say("New instrument: %s", name);
        return true;
    }
    if (op != DEV_DELETE && direct[sel]) { app_say("%s is an output itself: make a new instrument or a copy", k->name); return false; }
    if (op == DEV_ADD_ZONE) {
        if (k->zones >= ROUTE_ZONES) { app_say("%u zones at most", ROUTE_ZONES); return false; }
        route_zone_t v = { SEQ_PORT_OUT_A, ROUTE_CH_PART, 0u, 127u, 0, ROUTE_ALL };
        if (k->zones) {                         /* goes on above the last one */
            v = k->zone[k->zones - 1u];
            if (v.high < 127u) { v.low = (uint8_t)(v.high + 1u); v.high = 127u; }
        }
        k->zone[k->zones] = v;
        zone = k->zones++;
        param = DEV_P_OUTPUT;
        edited();
        app_say("%s: zone %d, from %s", k->name, zone + 1, ui_note_name(v.low));
        return true;
    }
    if (op == DEV_DELETE_ZONE) {
        if (zone >= k->zones) { app_say("%s has no zone", k->name); return false; }
        k->zones--;
        memmove(&k->zone[zone], &k->zone[zone + 1], (size_t)(k->zones - zone) * sizeof k->zone[0]);
        app_say("%s: zone %d deleted", k->name, zone + 1);
        if (zone > 0 && zone >= k->zones) zone--;
        edited();
        return true;
    }
    if (!devices_may_delete()) return false;
    int r = devices_row((uint8_t)sel);
    app_say("Deleted: %s", k->name);
    if (direct[sel]) forget_output(direct[sel] - 1);
    else             forget(sel);
    zone = 0;
    sel = devices_at(r) >= 0 ? devices_at(r) : 0;
    edited();
    return true;
}

static int typed_for;

static void rename_to(const char *name)
{
    char b[ROUTE_NAME_BYTES];
    int i = typed_for;
    if (direct[i] || inst[i].name[0] == 0) return;
    free_name(b, name, i);
    memcpy(inst[i].name, b, sizeof b);
    edited();
    app_say("Instrument: %s", b);
}

void devices_type_name(void)
{
    if (direct[sel]) { app_say("%s is an output itself: make a new instrument or a copy", devices_name((uint8_t)sel)); return; }
    typed_for = sel;
    typing_open("Name of the instrument", inst[sel].name, ROUTE_NAME_BYTES, rename_to);
}
