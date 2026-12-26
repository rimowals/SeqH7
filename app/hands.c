/*
 * hands.c - see hands.h.
 */
#include "hands.h"
#include "app_priv.h"
#include "song_edit.h"
#include <stdio.h>
#include <string.h>

static seq_hand_t hand[SEQ_HANDS];              /* part 0 = none, otherwise its number + 1 */
static seq_hand_t lost[SEQ_HANDS];              /* its part was deleted: UNDO brings it back */
static int sel, param = HANDS_P_PART;
static struct { int param, sum; value_source_t from; } turn;

const char *const hands_param_name[HANDS_PARAMS] = { "HAND", "PLAYS", "PART", "OCTAVE", "LOW KEY", "HIGH KEY" };

static int parts(void) { return app_song()->part_count; }

void hands_set(const seq_hand_t h[SEQ_HANDS])
{
    memset(hand, 0, sizeof hand);
    memset(lost, 0, sizeof lost);
    sel = 0;
    param = HANDS_P_PART;
    for (unsigned i = 0; h != NULL && i < SEQ_HANDS; i++) {
        if (h[i].part == 0u || h[i].part > parts()) continue;
        hand[i] = h[i];
    }
}

void hands_get(seq_hand_t h[SEQ_HANDS]) { memcpy(h, hand, sizeof hand); }

void hands_moved(const uint8_t *map)
{
    for (unsigned i = 0; i < SEQ_HANDS; i++) {
        if (hand[i].part == 0u) continue;
        uint8_t to = map[hand[i].part - 1u];
        if (to < SEQ_MAX_PARTS) { hand[i].part = (uint8_t)(to + 1u); continue; }
        lost[i] = hand[i];
        memset(&hand[i], 0, sizeof hand[i]);
    }
}

void hands_undone(void)
{
    const uint8_t *map = edit_part_map();
    for (unsigned i = 0; i < SEQ_HANDS; i++) {
        if (lost[i].part == 0u || lost[i].part > parts()) continue;
        bool back = true;                       /* this number is of no part that was there before */
        for (unsigned p = 0; p < SEQ_MAX_PARTS; p++) if (map[p] == lost[i].part - 1u) back = false;
        if (!back) continue;
        if (hand[i].part == 0u) hand[i] = lost[i];
        lost[i].part = 0u;
    }
}

void hands_play(uint8_t part)
{
    bool any = false;
    for (unsigned i = 0; i < SEQ_HANDS; i++) any = any || hand[i].part != 0u;
    if (part == SEQ_NONE && !any) part = app_edited_part();
    if (part != SEQ_NONE) seq_engine_live_part(part);
    else                  seq_engine_hands(hand);
}

const seq_hand_t *hands_at(int i) { return &hand[i]; }
bool hands_has(int i)             { return hand[i].part != 0u && hand[i].part <= parts(); }
static const char *name(int i)    { return seq_part_name(app_song(), (uint8_t)(hand[i].part - 1u)); }

void hands_toggle(int i)
{
    if (!hands_has(i)) { app_say("R%d is empty: tap it on PLAY to choose a part", i + 1); return; }
    hand[i].on = !hand[i].on;
    app_unsaved();
    bool any = false;
    for (unsigned k = 0; k < SEQ_HANDS; k++) any = any || (hands_has((int)k) && hand[k].on);
    app_say("R%d %s: %s%s", i + 1, name(i), hand[i].on ? "on" : "off", any ? "" : ", the keys are silent");
}

/* ---- the screen ------------------------------------------------------------------ */

int  hands_selected(void)  { return sel; }
int  hands_param_now(void) { return param; }
void hands_select(int i)   { sel = i; }

void hands_tap(int i)
{
    bool again = i == sel;
    sel = i;
    if (again && hands_has(i)) hands_toggle(i);
}

void hands_clear(void)
{
    if (!hands_has(sel)) { app_say("R%d is empty", sel + 1); return; }
    app_say("R%d: no part, was %s", sel + 1, name(sel));
    memset(&hand[sel], 0, sizeof hand[sel]);
    lost[sel].part = 0u;
    app_unsaved();
}

void hands_value(int p, char *b, size_t n)
{
    const seq_hand_t *h = &hand[sel];
    snprintf(b, n, "—");
    if (p == HANDS_P_HAND) { snprintf(b, n, "R%d", sel + 1); return; }
    if (!hands_has(sel)) return;
    switch (p) {
    case HANDS_P_PLAYS:  snprintf(b, n, "%s", h->on ? "on" : "off"); break;
    case HANDS_P_PART:   snprintf(b, n, "%s", name(sel)); break;
    case HANDS_P_OCTAVE: snprintf(b, n, h->octave ? "%+d" : "%d", h->octave); break;
    case HANDS_P_LOW:    snprintf(b, n, "%s", ui_note_name(h->low)); break;
    default:             snprintf(b, n, "%s", ui_note_name(h->high)); break;
    }
}

static void told(int p)
{
    char b[64];
    hands_value(p, b, sizeof b);
    app_say("R%d %s: %s", sel + 1, hands_param_name[p], b);
}

static void give(int part)                      /* -1 = none */
{
    seq_hand_t *h = &hand[sel];
    if (part < 0) { if (hands_has(sel)) hands_clear(); return; }
    if (!hands_has(sel)) *h = (seq_hand_t){ 0u, true, 0, 0u, 127u };
    h->part = (uint8_t)(part + 1);
    lost[sel].part = 0u;
    app_unsaved();
    app_say("R%d: %d %s", sel + 1, part + 1, name(sel));
}

static bool chosen(int p)
{
    if (p == HANDS_P_HAND || p == HANDS_P_PART || hands_has(sel)) return true;
    app_say("R%d is empty: choose its PART first", sel + 1);
    return false;
}

bool hands_picks(void) { return (param == HANDS_P_LOW || param == HANDS_P_HIGH) && hands_has(sel); }

/* a limit from the keyboard or the list: the other one makes room */
static void set_limit(int p, int key)
{
    seq_hand_t *h = &hand[sel];
    bool low = p == HANDS_P_LOW, both = low ? key > h->high : key < h->low;
    if (low || both)  h->low = (uint8_t)key;
    if (!low || both) h->high = (uint8_t)key;
    app_unsaved();
    app_say("R%d %s: %s%s", sel + 1, hands_param_name[p], ui_note_name(key), !both ? "" : low ? ", HIGH KEY too" : ", LOW KEY too");
}

void hands_picked(int key) { if (hands_picks() && key >= 0 && key < 128) set_limit(param, key); }

void hands_param(int p)
{
    if (p < 0 || p >= HANDS_PARAMS) return;
    param = p;
    if (!chosen(p)) return;
    if (p == HANDS_P_PLAYS) hands_toggle(sel);
    else if (hands_picks()) app_say("%s of R%d: press a key of the MIDI keyboard", hands_param_name[p], sel + 1);
    else                    app_say("%s: hold to choose from a list, or drag up or down", hands_param_name[p]);
}

void hands_first_param(void)       { param = HANDS_P_PART; }
void hands_next_param(int dir) { param = (param + HANDS_PARAMS + dir) % HANDS_PARAMS; }

static int limit(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

static void set(int p, int v)
{
    seq_hand_t *h = &hand[sel], was = *h;
    switch (p) {
    case HANDS_P_PLAYS:  h->on = v != 0; break;
    case HANDS_P_OCTAVE: h->octave = (int8_t)limit(v, -SEQ_HAND_OCTAVES, SEQ_HAND_OCTAVES); break;
    case HANDS_P_LOW:    h->low = (uint8_t)limit(v, 0, h->high); break;
    case HANDS_P_HIGH:   h->high = (uint8_t)limit(v, h->low, 127); break;
    default:             return;
    }
    if (memcmp(&was, h, sizeof was) != 0) app_unsaved();
    told(p);
}

void hands_change(int p, int steps, value_source_t from)
{
    if (p < 0) p = param;
    if (p >= HANDS_PARAMS) return;
    param = p;
    int div = p == HANDS_P_LOW || p == HANDS_P_HIGH || from == VALUE_KEY ? 1 : from == VALUE_KNOB ? 4 : 3;
    if (turn.param != p || turn.from != from || (turn.sum > 0) != (steps > 0)) turn.sum = 0;
    turn.param = p;
    turn.from = from;
    turn.sum += steps;
    int d = turn.sum / div;
    turn.sum -= d * div;
    if (d == 0 || !chosen(p)) return;
    const seq_hand_t *h = &hand[sel];
    switch (p) {
    case HANDS_P_HAND:   sel = limit(sel + d, 0, (int)SEQ_HANDS - 1); break;
    case HANDS_P_PLAYS:  set(p, d > 0); break;
    case HANDS_P_PART: {
        int to = limit((hands_has(sel) ? h->part : 0) + d, 0, parts());
        if (to != h->part) give(to - 1);
        break;
    }
    case HANDS_P_OCTAVE: set(p, h->octave + d); break;
    case HANDS_P_LOW:    set(p, h->low + d); break;
    default:             set(p, h->high + d); break;
    }
}

int hands_choices(int p)
{
    if (p < 0 || p >= HANDS_PARAMS || !chosen(p)) return 0;
    switch (p) {
    case HANDS_P_HAND:   return (int)SEQ_HANDS;
    case HANDS_P_PLAYS:  return 2;
    case HANDS_P_PART:   return parts() + 1;
    case HANDS_P_OCTAVE: return 2 * SEQ_HAND_OCTAVES + 1;
    default:             return 128;
    }
}

void hands_choice(int p, int i, ui_menu_item_t *item)
{
    static char t[UI_MENU_MAX][64];
    char *b = t[i % (int)UI_MENU_MAX];
    const seq_hand_t *h = &hand[sel];
    memset(item, 0, sizeof *item);
    item->name = b;
    switch (p) {
    case HANDS_P_HAND:   snprintf(b, sizeof t[0], hands_has(i) ? "R%d %s" : "R%d", i + 1, hands_has(i) ? name(i) : ""); item->now = i == sel; break;
    case HANDS_P_PLAYS:  item->name = i ? "on" : "off"; item->now = h->on == (i == 1); break;
    case HANDS_P_PART:
        if (i == 0) snprintf(b, sizeof t[0], "none");
        else        snprintf(b, sizeof t[0], "%d %s", i, seq_part_name(app_song(), (uint8_t)(i - 1)));
        item->now = (hands_has(sel) ? h->part : 0) == i;
        break;
    case HANDS_P_OCTAVE:
        snprintf(b, sizeof t[0], i == SEQ_HAND_OCTAVES ? "%d" : "%+d", i - SEQ_HAND_OCTAVES);
        item->now = h->octave == i - SEQ_HAND_OCTAVES;
        break;
    default:
        snprintf(b, sizeof t[0], "%s", ui_note_name(i));
        item->now = (p == HANDS_P_LOW ? h->low : h->high) == i;
        break;
    }
}

void hands_choose(int p, int i)
{
    param = p;
    switch (p) {
    case HANDS_P_HAND:   sel = i; break;
    case HANDS_P_PART:   give(i - 1); break;
    case HANDS_P_OCTAVE: set(p, i - SEQ_HAND_OCTAVES); break;
    case HANDS_P_LOW:
    case HANDS_P_HIGH:   set_limit(p, i); break;
    default:             set(p, i); break;
    }
}

const char *hands_choice_title(int p)
{
    static char t[32];
    snprintf(t, sizeof t, "%s of R%d", hands_param_name[p], sel + 1);
    return p == HANDS_P_HAND ? "Right hand" : t;
}
