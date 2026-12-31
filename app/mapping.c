/*
 * mapping.c - MIDI learn, see mapping.h.
 *
 * The file midimap.txt has a line per function:
 *   SECTION 1=0763:0042 0 99 24
 * vendor and product, port, status and number (of the note or controller), all hexadecimal; then 1 when
 * the button sends 0 as it is pressed and 127 as it is let go (the transport of Behringer MOTOR).
 */
#include "mapping.h"
#include "app_priv.h"
#include "storage.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FILE_NAME "midimap.txt"
#define FILE_NEW  "midimap.tmp"
#define SAVE_MS   1000u
#define TWICE_MS  100u              /* one press may come on two ports */

static const struct { const char *name; uint8_t action; int8_t value; } functions[MAPPING_COUNT] = {
    { "SECTION 1", CTL_SECTION, 0 }, { "SECTION 2", CTL_SECTION, 1 }, { "SECTION 3", CTL_SECTION, 2 }, { "SECTION 4", CTL_SECTION, 3 },
    { "SECTION 5", CTL_SECTION, 4 }, { "SECTION 6", CTL_SECTION, 5 }, { "SECTION 7", CTL_SECTION, 6 }, { "SECTION 8", CTL_SECTION, 7 },
    { "PLAY", CTL_START, 0 }, { "STOP", CTL_STOP, 0 }, { "PLAY/STOP", CTL_START_STOP, 0 }, { "RECORD", CTL_RECORD, 0 },
    { "SECTION <", CTL_SECTION_PREV, 0 }, { "SECTION >", CTL_SECTION_NEXT, 0 }, { "BANK <", CTL_SECTION_BANK, -1 }, { "BANK >", CTL_SECTION_BANK, 1 },
    { "FILL", CTL_FILL, 0 }, { "CANCEL", CTL_CANCEL, 0 }, { "SWITCH", CTL_SWITCH_MODE, 0 }, { "CLICK", CTL_CLICK_TOGGLE, 0 },
    { "PARTS <", CTL_PART_BANK, -1 }, { "PARTS >", CTL_PART_BANK, 1 }, { "UNDO", CTL_UNDO, 0 }, { "ALL OFF", CTL_PANIC, 0 },
    { "MUTE 1", CTL_MUTE_TOGGLE, 0 }, { "MUTE 2", CTL_MUTE_TOGGLE, 1 }, { "MUTE 3", CTL_MUTE_TOGGLE, 2 }, { "MUTE 4", CTL_MUTE_TOGGLE, 3 },
    { "MUTE 5", CTL_MUTE_TOGGLE, 4 }, { "MUTE 6", CTL_MUTE_TOGGLE, 5 }, { "MUTE 7", CTL_MUTE_TOGGLE, 6 }, { "MUTE 8", CTL_MUTE_TOGGLE, 7 },
    { "PART 1", CTL_PART_SELECT, 0 }, { "PART 2", CTL_PART_SELECT, 1 }, { "PART 3", CTL_PART_SELECT, 2 }, { "PART 4", CTL_PART_SELECT, 3 },
    { "PART 5", CTL_PART_SELECT, 4 }, { "PART 6", CTL_PART_SELECT, 5 }, { "PART 7", CTL_PART_SELECT, 6 }, { "PART 8", CTL_PART_SELECT, 7 },
    { "RIGHT 1", CTL_HAND, 0 }, { "RIGHT 2", CTL_HAND, 1 }, { "RIGHT 3", CTL_HAND, 2 }, { "RIGHT 4", CTL_HAND, 3 },
    { "OTS 1", CTL_ONE_TOUCH, 0 }, { "OTS 2", CTL_ONE_TOUCH, 1 }, { "OTS 3", CTL_ONE_TOUCH, 2 }, { "OTS 4", CTL_ONE_TOUCH, 3 },
    { "CHORDS", CTL_CHORDS_TOGGLE, 0 },
};

typedef struct { mapping_source_t from; uint8_t status, number; bool inverted; } control_t;    /* status 0 = nothing */

static control_t map[MAPPING_COUNT];
static int       sel;
static bool      learning;
static bool      taught[MAPPING_COUNT];     /* since LEARN: what comes next from it is that it is let go */
static int       learned = -1;      /* the one before `sel` in this run */
static uint32_t  learned_at, changed_at;
static bool      changed;           /* not on the card yet */
static bool      touched;           /* changed_at waits for the time of the next task */

static bool same(const control_t *a, const control_t *b)
{
    return a->status == b->status && a->number == b->number && a->from.vid == b->from.vid && a->from.pid == b->from.pid
        && a->from.port == b->from.port;
}

static int find(const control_t *c)
{
    for (int i = 0; i < MAPPING_COUNT; i++) if (map[i].status != 0u && same(&map[i], c)) return i;
    return -1;
}

static void edited(void) { changed = touched = true; }

const char *mapping_name(int i)   { return functions[i].name; }
int  mapping_selected(void)       { return sel; }
bool mapping_learning(void)       { return learning; }
bool mapping_unsaved(void)        { return changed; }

int mapping_used(void)
{
    int n = 0;
    for (int i = 0; i < MAPPING_COUNT; i++) n += map[i].status != 0u;
    return n;
}

bool mapping_text(int i, char *b, size_t n)
{
    const control_t *c = &map[i];
    if (c->status == 0u) { snprintf(b, n, "-"); return false; }
    unsigned ch = (c->status & 0x0Fu) + 1u, hi = c->status & 0xF0u;
    snprintf(b, n, "%s%u ch%u", hi == 0x90u ? "n" : hi == 0xB0u ? "CC" : "PC", c->number, ch);
    return true;
}

void mapping_info(int i, char port[24], char channel[8], char type[12], char number[8])
{
    const control_t *c = &map[i];
    if (c->status == 0u) {
        strcpy(port, "-"); strcpy(channel, "-"); strcpy(type, "-"); strcpy(number, "-");
        return;
    }
    const char *who = c->from.vid == CTL_OXYGEN_VID ? "M-Audio" : c->from.vid == 0x0944u ? "Korg" : "USB";
    unsigned hi = c->status & 0xF0u;
    if (c->from.vid == 0u && c->from.pid == MAPPING_DIN_PID) snprintf(port, 24, "MIDI IN");
    else                                                     snprintf(port, 24, "%s %u", who, c->from.port + 1u);
    snprintf(channel, 8, "%u", (c->status & 0x0Fu) + 1u);
    snprintf(type, 12, "%s", hi == 0x90u ? "note" : hi == 0xB0u ? "CC" : "program");
    snprintf(number, 8, "%u", c->number);
}

void mapping_select(int i)
{
    if (i < 0 || i >= MAPPING_COUNT) return;
    sel = i;
    learned = -1;
}

void mapping_move(int dx, int dy)
{
    int x = sel % MAPPING_COLUMNS + (sel >= MAPPING_GRID ? MAPPING_ASIDE : 0) + dx, y = sel / MAPPING_COLUMNS + dy;
    if (x < 0 || x >= MAPPING_COLUMNS || y < 0) return;
    int to = y * MAPPING_COLUMNS + x;
    if (to >= MAPPING_GRID) {
        to -= MAPPING_ASIDE;
        if (dy > 0 && to < MAPPING_GRID) to = MAPPING_GRID;
        if (dy > 0 && to >= MAPPING_COUNT) to = MAPPING_COUNT - 1;
        if (to < MAPPING_GRID || to >= MAPPING_COUNT) return;
    }
    if (to != sel) mapping_select(to);
}

void mapping_learn(bool on)
{
    learning = on;
    learned = -1;
    memset(taught, 0, sizeof taught);
}

void mapping_clear(void)
{
    if (map[sel].status == 0u) { app_say("%s: nothing learned", functions[sel].name); return; }
    map[sel].status = 0u;
    edited();
    app_say("%s: cleared", functions[sel].name);
}

void mapping_clear_all(void)
{
    memset(map, 0, sizeof map);
    learning = false;
    edited();
    app_say("MAPPING: all cleared");
}

static void learn(const control_t *c, uint32_t now)
{
    if (learned >= 0) {
        if ((uint32_t)(now - learned_at) < TWICE_MS) return;
        if (same(&map[learned], c)) {
            app_say("%s has this one, press another for %s", functions[learned].name, functions[sel].name);
            return;
        }
    }
    int was = find(c);
    if (was >= 0) { map[was].status = 0u; taught[was] = false; }
    map[sel] = *c;
    taught[sel] = true;
    edited();
    char b[24];
    (void)mapping_text(sel, b, sizeof b);
    bool last = sel % MAPPING_COLUMNS == MAPPING_COLUMNS - 1 || sel == MAPPING_COUNT - 1;       /* a row at a time */
    if (was >= 0 && was != sel) app_say("%s: %s, taken from %s", functions[sel].name, b, functions[was].name);
    else                        app_say("%s: %s", functions[sel].name, b);
    learned = sel;
    learned_at = now;
    if (last) mapping_learn(false);
    else      sel++;
}

static control_t control(const mapping_source_t *from, uint8_t status, uint8_t d1)
{
    uint8_t hi = status & 0xF0u;
    return (control_t){ *from, (uint8_t)((hi <= 0xA0u ? 0x90u : hi) | (status & 0x0Fu)), d1, false };
}

bool mapping_wants(const mapping_source_t *from, uint8_t status, uint8_t d1)
{
    if (status < 0x80u || status >= 0xD0u) return false;
    control_t c = control(from, status, d1);
    return learning || find(&c) >= 0;
}

mapping_result_t mapping_midi(const mapping_source_t *from, const uint8_t m[3], uint32_t now, ctl_cmd_t *cmd)
{
    uint8_t hi = m[0] & 0xF0u;
    if (hi < 0x80u || hi > 0xC0u) return MAPPING_PASS;
    control_t c = control(from, m[0], m[1]);
    int i = find(&c);
    if (hi == 0xB0u && i >= 0 && (!learning || taught[i])) c.inverted = map[i].inverted;
    else if (hi == 0xB0u && learning)                      c.inverted = m[2] == 0u;      /* the first that comes is the press */
    bool press = (hi == 0x90u && m[2] != 0u) || (hi == 0xB0u && (m[2] >= 64u) != c.inverted) || hi == 0xC0u;
    if (learning) {
        if (press) { learn(&c, now); return MAPPING_TAKEN; }
        return i >= 0 ? MAPPING_TAKEN : MAPPING_PASS;               /* a key held since before is let go */
    }
    if (i < 0) return MAPPING_PASS;
    if (!press) return MAPPING_TAKEN;
    cmd->action = (ctl_action_t)functions[i].action;
    cmd->value = functions[i].value;
    cmd->index = 0u;
    return MAPPING_COMMAND;
}

/* ---- the file ---------------------------------------------------------------- */

static char text[MAPPING_COUNT * 48];

static bool save(void)
{
    size_t n = 0;
    for (int i = 0; i < MAPPING_COUNT; i++) {
        const control_t *c = &map[i];
        if (c->status == 0u) continue;
        n += (size_t)snprintf(text + n, sizeof text - n, "%s=%04X:%04X %X %02X %02X%s\r\n", functions[i].name,
                              c->from.vid, c->from.pid, c->from.port, c->status, c->number, c->inverted ? " 1" : "");
    }
    return storage_write(FILE_NEW, (const uint8_t *)text, (uint32_t)n) && storage_remove(FILE_NAME) && storage_rename(FILE_NEW, FILE_NAME);
}

static void load(void)
{
    memset(map, 0, sizeof map);
    int32_t n = storage_read(storage_exists(FILE_NAME) ? FILE_NAME : FILE_NEW, (uint8_t *)text, sizeof text - 1u);
    if (n <= 0) return;
    text[n] = 0;
    for (char *line = text; *line; ) {
        char *end = line + strcspn(line, "\r\n"), *p = strchr(line, '=');
        char *next = end + strspn(end, "\r\n");
        *end = 0;
        if (p != NULL && p < end) {
            *p++ = 0;
            unsigned long v[6] = { 0 };
            int got = 0;
            for (; got < 6; got++) {
                char *q;
                v[got] = strtoul(p, &q, 16);
                if (q == p) break;
                p = *q ? q + 1 : q;
            }
            unsigned hi = got >= 5 ? v[3] & 0xF0u : 0u;
            for (int i = 0; i < MAPPING_COUNT; i++) {
                if (strcmp(functions[i].name, line) != 0) continue;
                if ((hi != 0x90u && hi != 0xB0u && hi != 0xC0u) || v[0] > 0xFFFFu || v[1] > 0xFFFFu || v[2] > 15u || v[3] > 0xFFu || v[4] > 127u) continue;
                map[i] = (control_t){ { (uint16_t)v[0], (uint16_t)v[1], (uint8_t)v[2] }, (uint8_t)v[3], (uint8_t)v[4], hi == 0xB0u && v[5] == 1u };
            }
        }
        line = next;
    }
}

void mapping_card(void)
{
    if (!changed) load();
}

void mapping_task(uint32_t now, bool card, bool shown)
{
    if (!shown && learning) mapping_learn(false);
    if (!changed) return;
    if (touched) { touched = false; changed_at = now; }
    if (!card || (uint32_t)(now - changed_at) < SAVE_MS) return;
    if (save()) { changed = false; return; }
    changed_at = now + 10000u - SAVE_MS;                /* again in 10 s */
    app_say("MAPPING: cannot be saved, card error");
}
