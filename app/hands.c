/*
 * hands.c - see hands.h.
 */
#include "hands.h"
#include "app_priv.h"
#include "song_edit.h"
#include <stdio.h>
#include <string.h>

#define SETS   ((int)PROJECT_SETS)
#define PLACES (SEQ_HANDS * (PROJECT_SETS + 1u))

/* part 0 = none, otherwise its number + 1. The first four are R1..R4 as they play, then the One Touch sets */
static seq_hand_t place[PLACES];
static seq_hand_t lost[PLACES];                 /* its part was deleted: UNDO brings it back */
static seq_hand_t *const hand = place;
static bool link;
static int  last = -1;                          /* the set recalled last */
static int  linked = -1;                        /* the set of the section that played last */
static int sel, param = HANDS_P_PART;
static struct { int param, sum; value_source_t from; } turn;

const char *const hands_param_name[HANDS_PARAMS] = { "HAND", "PLAYS", "PART", "OCTAVE", "LOW KEY", "HIGH KEY", "ONE TOUCH", "OTS LINK" };

static int parts(void) { return app_song()->part_count; }

static seq_hand_t *set_at(int i) { return &place[SEQ_HANDS * (unsigned)(i + 1)]; }
static bool same(int i)          { return memcmp(hand, set_at(i), SEQ_HANDS * sizeof *hand) == 0; }

static bool any_part(const seq_hand_t *h)
{
    for (unsigned i = 0; i < SEQ_HANDS; i++) if (h[i].part != 0u) return true;
    return false;
}

void hands_set(const project_settings_t *s)
{
    memset(place, 0, sizeof place);
    memset(lost, 0, sizeof lost);
    link = s != NULL && s->set_link;
    hands_unsent();
    last = linked = -1;
    sel = 0;
    param = HANDS_P_PART;
    for (unsigned i = 0; s != NULL && i < PLACES; i++) {
        const seq_hand_t *h = i < SEQ_HANDS ? &s->hands[i] : &s->sets[i / SEQ_HANDS - 1u][i % SEQ_HANDS];
        if (h->part != 0u && h->part <= parts()) place[i] = *h;
    }
    for (int i = SETS - 1; i >= 0; i--) if (any_part(hand) && same(i)) last = i;
}

void hands_get(project_settings_t *s)
{
    memcpy(s->hands, hand, sizeof s->hands);
    memcpy(s->sets, set_at(0), sizeof s->sets);
    s->set_link = link;
}

void hands_moved(const uint8_t *map)
{
    for (unsigned i = 0; i < PLACES; i++) {
        if (place[i].part == 0u) continue;
        uint8_t to = map[place[i].part - 1u];
        if (to < SEQ_MAX_PARTS) { place[i].part = (uint8_t)(to + 1u); continue; }
        lost[i] = place[i];
        memset(&place[i], 0, sizeof place[i]);
    }
}

void hands_undone(void)
{
    const uint8_t *map = edit_part_map();
    for (unsigned i = 0; i < PLACES; i++) {
        if (lost[i].part == 0u || lost[i].part > parts()) continue;
        bool back = true;                       /* this number is of no part that was there before */
        for (unsigned p = 0; p < SEQ_MAX_PARTS; p++) if (map[p] == lost[i].part - 1u) back = false;
        if (!back) continue;
        if (place[i].part == 0u) place[i] = lost[i];
        lost[i].part = 0u;
    }
}

static uint8_t played[SEQ_HANDS];              /* the keys play on these: number + 1 */

void hands_unsent(void) { memset(played, 0, sizeof played); }

/* The voices of One Touch sets may share a channel: the part that begins to play sends its sound again. */
static void send_shared(const uint8_t now[SEQ_HANDS])
{
    const seq_song_t *s = app_song();
    for (unsigned i = 0; i < SEQ_HANDS; i++) {
        if (now[i] == 0u || now[i] > s->part_count || memchr(played, now[i], sizeof played) != NULL) continue;
        const seq_part_t *p = &s->parts[now[i] - 1u];
        bool shared = false;
        for (uint8_t q = 0; q < s->part_count; q++) {
            const seq_part_t *k = &s->parts[q];
            if (k == p || k->port != p->port || k->channel != p->channel || k->sound == 0u) continue;
            shared = shared || k->sound != p->sound || k->program != p->program || k->msb != p->msb || k->lsb != p->lsb || k->volume != p->volume;
        }
        if (shared) app_send_levels((uint8_t)(now[i] - 1u));
    }
    memcpy(played, now, sizeof played);
}

void hands_play(uint8_t part)
{
    bool any = false;
    uint8_t now[SEQ_HANDS] = { 0u };
    for (unsigned i = 0; i < SEQ_HANDS; i++) any = any || hand[i].part != 0u;
    if (part == SEQ_NONE && !any) part = app_edited_part();
    if (part != SEQ_NONE) now[0] = (uint8_t)(part + 1u);
    else for (unsigned i = 0; i < SEQ_HANDS; i++) now[i] = hand[i].on ? hand[i].part : 0u;
    if (memcmp(now, played, sizeof now) != 0) send_shared(now);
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

/* ---- One Touch ------------------------------------------------------------------- */

hands_set_state_t hands_set_state(int i)
{
    if (!any_part(set_at(i))) return HANDS_SET_EMPTY;
    return i != last ? HANDS_SET_READY : same(i) ? HANDS_SET_NOW : HANDS_SET_CHANGED;
}

void hands_set_text(int i, char *b, size_t n)
{
    const seq_hand_t *s = set_at(i), *first = NULL;
    int more = 0;
    for (unsigned k = 0; k < SEQ_HANDS; k++) {
        if (s[k].part == 0u || !s[k].on) continue;
        if (first == NULL) first = &s[k];
        else               more++;
    }
    if (first == NULL) { snprintf(b, n, any_part(s) ? "all off" : "empty"); return; }
    /* the number of the others stays when the name is long */
    char name8[SEQ_HANDS * 16u];
    const char *full = seq_part_name(app_song(), (uint8_t)(first->part - 1u));
    size_t len = 0, chars = 0;
    while (full[len] != 0 && len < sizeof name8 - 4u) {
        if (((uint8_t)full[len] & 0xC0u) != 0x80u && ++chars > (more ? 7u : 10u)) break;
        name8[len] = full[len];
        len++;
    }
    while (len > 0u && name8[len - 1u] == ' ') len--;
    name8[len] = 0;
    if (more) snprintf(b, n, "%s +%d", name8, more);
    else      snprintf(b, n, "%s", name8);
}

static void take_set(int i)
{
    memcpy(hand, set_at(i), SEQ_HANDS * sizeof *hand);
    for (unsigned k = 0; k < SEQ_HANDS; k++) lost[k].part = 0u;
    last = i;
}

void hands_recall(int i)
{
    char b[64];
    if (i < 0 || i >= SETS) return;
    if (!any_part(set_at(i))) { app_say("OTS %d is empty: hold it on PLAY to store R1–R4", i + 1); return; }
    take_set(i);
    hands_set_text(i, b, sizeof b);
    app_say("OTS %d: %s", i + 1, b);
}

void hands_store(int i)
{
    char b[64];
    bool was = any_part(set_at(i));
    if (!any_part(hand) && !was) { app_say("R1–R4 are empty: choose their parts first"); return; }
    memcpy(set_at(i), hand, SEQ_HANDS * sizeof *hand);
    memset(&lost[SEQ_HANDS * (unsigned)(i + 1)], 0, SEQ_HANDS * sizeof *lost);
    app_unsaved();
    if (!any_part(hand)) { app_say("OTS %d: cleared", i + 1); return; }
    last = i;
    hands_set_text(i, b, sizeof b);
    app_say("Stored in OTS %d: %s", i + 1, b);
}

/* "Main B": the second one. Without a letter: by the order of the sections. Intro, ending, fill: none. */
static int set_of(uint8_t section)
{
    const seq_song_t *s = app_song();
    if (section >= s->section_count || seq_section_type(s, section) != SEQ_TYPE_SECTION) return -1;
    const char *nm = seq_section_name(s, section);
    size_t n = strlen(nm);
    if (n > 2u && nm[n - 2u] == ' ' && nm[n - 1u] >= 'A' && nm[n - 1u] < 'A' + SETS) return nm[n - 1u] - 'A';
    int at = 0;
    for (uint8_t i = 0; i < section; i++) at += seq_section_type(s, i) == SEQ_TYPE_SECTION;
    return at < SETS ? at : -1;
}

void hands_follow(const seq_status_t *st)
{
    if (!link || st->in_fill) return;
    int i = set_of(st->section);
    if (i < 0 || i == linked) return;
    linked = i;
    if (any_part(set_at(i))) take_set(i);
}

static void set_link(bool on)
{
    if (on != link) app_unsaved();
    link = on;
    linked = -1;                                /* the set of this section at once */
    app_say(on ? "OTS LINK: Main A brings OTS 1, Main B OTS 2..." : "OTS LINK: off");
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
    if (p == HANDS_P_LINK) { snprintf(b, n, "%s", link ? "on" : "off"); return; }
    if (p == HANDS_P_SET) {
        if (last >= 0 && hands_set_state(last) != HANDS_SET_EMPTY) snprintf(b, n, hands_set_state(last) == HANDS_SET_NOW ? "OTS %d" : "OTS %d*", last + 1);
        return;
    }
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
    if (p == HANDS_P_HAND || p == HANDS_P_PART || p == HANDS_P_SET || p == HANDS_P_LINK || hands_has(sel)) return true;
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
    else if (p == HANDS_P_LINK) set_link(!link);
    else if (p == HANDS_P_SET)  app_say("ONE TOUCH: hold to recall or store a set, or drag up or down");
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
    case HANDS_P_LINK:   set_link(d > 0); break;
    case HANDS_P_SET: {
        int to = last;
        do to += d > 0 ? 1 : -1; while (to >= 0 && to < SETS && !any_part(set_at(to)));
        if (to >= 0 && to < SETS) hands_recall(to);
        break;
    }
    case HANDS_P_LOW:    set(p, h->low + d); break;
    default:             set(p, h->high + d); break;
    }
}

int hands_choices(int p)
{
    if (p < 0 || p >= HANDS_PARAMS || !chosen(p)) return 0;
    switch (p) {
    case HANDS_P_HAND:   return (int)SEQ_HANDS;
    case HANDS_P_PLAYS:
    case HANDS_P_LINK:   return 2;
    case HANDS_P_SET:    return 2 * SETS;                       /* two columns: recall, store */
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
    case HANDS_P_LINK:   item->name = i ? "on" : "off"; item->now = link == (i == 1); break;
    case HANDS_P_SET: {
        char what[32];
        int s = i / 2;
        hands_set_text(s, what, sizeof what);
        if (i % 2 == 0)           snprintf(b, sizeof t[0], "OTS %d: %s", s + 1, what);
        else                      snprintf(b, sizeof t[0], any_part(hand) ? "Store in OTS %d" : "Clear OTS %d", s + 1);
        item->now = i % 2 == 0 && hands_set_state(s) == HANDS_SET_NOW;
        item->off = !any_part(set_at(s)) && (i % 2 == 0 || !any_part(hand));
        break;
    }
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
    case HANDS_P_LINK:   set_link(i == 1); break;
    case HANDS_P_SET:    if (i % 2) hands_store(i / 2); else hands_recall(i / 2); break;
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
    return p == HANDS_P_HAND ? "Right hand" : p == HANDS_P_SET ? "One Touch" : p == HANDS_P_LINK ? "OTS LINK" : t;
}
