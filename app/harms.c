/*
 * harms.c - see harms.h.
 */
#include "harms.h"
#include "app_priv.h"
#include "parts.h"
#include "song_edit.h"
#include "board.h"
#include <stdio.h>
#include <string.h>

#define JOIN_MS 1000u               /* as in parts.c */

const char *const harms_param_name[HARMS_PARAMS] = { "SECTION", "RULE", "HIGH ROOT", "LOW NOTE", "HIGH NOTE", "HELD NOTE", "SOURCE", "CHORDS" };

static const char *const rule_name[HARM_RULES] = { "off", "root", "melody", "chord", "bass", "mel.minor", "harm.minor", "nat.minor", "dorian", "arpeggio" };
static const char *const rule_long[HARM_RULES] = {
    "off: as recorded", "root: only moved", "melody: by the scale", "chord: nearest notes", "bass: as melody, C/E",
    "melodic minor", "harmonic minor", "natural minor", "dorian", "arpeggio"
};
static const char *const rule_help[HARM_RULES] = {
    "plays as recorded, for drums", "moves with the root", "moves, each note fits the scale of the chord", "takes the nearest notes of the chord", "a bass line, plays the bass of C/E",
    "moves, a minor chord lowers the third", "moves, a minor chord lowers the 3rd and 6th", "moves, a minor chord lowers the 3rd, 6th, 7th", "moves, a minor chord lowers the 3rd and 7th",
    "moves, notes of the chord become those of the new one"
};
static const char *const root_name[12] = { "C", "C#", "D", "Eb", "E", "F", "F#", "G", "G#", "A", "Bb", "B" };
static const char *const held_name[HARM_HELDS] = { "again", "stop", "stays" };
static const char *const held_long[HARM_HELDS] = { "starts again", "stops", "plays on" };

/* the chords a rule is silent over: over all but the major or the minor ones */
#define BIT(t) (1ull << (t))
#define MINOR (BIT(CHORD_MIN) | BIT(CHORD_MIN6) | BIT(CHORD_MIN7) | BIT(CHORD_MIN7_B5) | BIT(CHORD_MIN_ADD9) | BIT(CHORD_MIN9) | \
               BIT(CHORD_MIN11) | BIT(CHORD_MINMAJ7) | BIT(CHORD_MINMAJ9) | BIT(CHORD_DIM) | BIT(CHORD_DIM7))
#define EVERY (BIT(CHORD_TYPES) - 1u)
enum { OVER_ALL = 0, OVER_MAJOR, OVER_MINOR, OVER_SOME };
static const char *const over_name[4] = { "all", "major", "minor", "some" };

static int  param = HARMS_P_RULE;
static bool in_section;
static struct { int param, part, section; uint32_t at; } last = { -1, 0, 0, 0u };
static struct { int param, sum; value_source_t from; } turn = { -1, 0, VALUE_KEY };

static int limit(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

/* ---- what is shown --------------------------------------------------------------- */

static uint8_t the_section(void)
{
    uint8_t s, p;
    sections_selected(&s, &p);
    return s;
}

static uint8_t the_part(void)
{
    static ui_model_t m;            /* only its part is used */
    parts_model(&m);
    return m.part;
}

int harms_section(void) { return in_section ? the_section() : -1; }

const seq_rule_t *harms_rule(uint8_t p)
{
    const seq_song_t *s = app_song();
    return in_section ? seq_rule_of(s, &s->sections[the_section()], p) : &s->parts[p].harm;
}

static bool own(uint8_t p) { return in_section && app_song()->sections[the_section()].rule[p] != 0u; }

static int over_of(const seq_rule_t *r)
{
    uint64_t skip = ((uint64_t)r->skip_hi << 32 | r->skip) & EVERY;
    if (r->skip_roots & 0xFFFu) return OVER_SOME;
    return skip == 0u ? OVER_ALL : skip == MINOR ? OVER_MAJOR : skip == (EVERY & ~MINOR) ? OVER_MINOR : OVER_SOME;
}

static void set_over(seq_rule_t *r, int over)
{
    uint64_t skip = over == OVER_MAJOR ? MINOR : over == OVER_MINOR ? EVERY & ~MINOR : 0u;
    r->skip_roots = 0u;
    r->skip = (uint32_t)skip;
    r->skip_hi = (uint8_t)(skip >> 32);
}

static int high_root(const seq_rule_t *r) { return r->high_root ? r->high_root - 1 : 6; }
static int high_note(const seq_rule_t *r) { return r->high ? r->high : 127; }

static void source_name(const seq_rule_t *r, char *b, size_t n)
{
    char name[CHORD_NAME_BYTES];
    seq_chord_t c = { r->from_root, (uint8_t)(r->from_type - 1u), CHORD_NO_BASS };
    snprintf(b, n, "%s", r->from_type ? chord_name(&c, name) : "section");
}

void harms_value(int p, uint8_t part, char *b, size_t n)
{
    const seq_song_t *s = app_song();
    snprintf(b, n, "—");
    if (p == HARMS_P_SECTION) { snprintf(b, n, "%s", in_section ? seq_section_name(s, the_section()) : "all"); return; }
    if (part >= s->part_count) return;
    const seq_rule_t *r = harms_rule(part);
    switch (p) {
    case HARMS_P_RULE:   snprintf(b, n, "%s", rule_name[r->rule]); break;
    case HARMS_P_ROOT:   snprintf(b, n, "%s", root_name[high_root(r)]); break;
    case HARMS_P_LOW:    snprintf(b, n, "%s", ui_note_name(r->low)); break;
    case HARMS_P_HIGH:   snprintf(b, n, "%s", ui_note_name(high_note(r))); break;
    case HARMS_P_HELD:   snprintf(b, n, "%s", held_name[r->held]); break;
    case HARMS_P_SOURCE: source_name(r, b, n); break;
    default:             snprintf(b, n, "%s", over_name[over_of(r)]); break;
    }
}

void harms_text(uint8_t part, char *b, size_t n)
{
    const seq_rule_t *r = harms_rule(part);
    char t[96] = "", a[16];
    size_t k = 0u;
    if (r->rule != HARM_OFF) {
        if (r->low || r->high) {
            snprintf(a, sizeof a, "%s", ui_note_name(r->low));
            k += (size_t)snprintf(t + k, sizeof t - k, ", %s to %s", a, ui_note_name(high_note(r)));
        }
        if (r->from_type) { source_name(r, a, sizeof a); k += (size_t)snprintf(t + k, sizeof t - k, ", from %s", a); }
        if (r->held)      k += (size_t)snprintf(t + k, sizeof t - k, ", held %s", held_long[r->held]);
    }
    if (over_of(r) != OVER_ALL) k += (size_t)snprintf(t + k, sizeof t - k, ", %s chords", over_name[over_of(r)]);
    snprintf(b, n, "%s", k ? t + 2 : r->rule == HARM_OFF ? "as recorded" : "");
}

void harms_where(uint8_t part, char *b, size_t n)
{
    const seq_song_t *s = app_song();
    if (in_section) {
        const seq_section_t *sec = &s->sections[the_section()];
        snprintf(b, n, "%s", sec->pattern[part] == NULL ? "no pattern" : own(part) ? "only here" : "as the part");
        return;
    }
    int k = 0;
    for (uint8_t i = 0; i < s->section_count; i++) if (s->sections[i].rule[part] != 0u) k++;
    b[0] = 0;
    if (k) snprintf(b, n, "other in %d", k);
}

int harms_on(char *b, size_t n)
{
    const seq_song_t *s = app_song();
    int k = 0;
    if (in_section) {
        uint8_t h = s->sections[the_section()].harmony;
        snprintf(b, n, "%s", h == SEQ_HARMONY_OFF ? "off" : h == SEQ_HARMONY_ROOT ? "root only" : "on");
        return h ? 2 : 0;
    }
    for (uint8_t i = 0; i < s->section_count; i++) if (s->sections[i].harmony) k++;
    if (k > 0 && k < s->section_count) snprintf(b, n, "%d of %u", k, s->section_count);
    else                               snprintf(b, n, "%s", k ? "on" : "off");
    return k == 0 ? 0 : k == s->section_count ? 2 : 1;
}

/* ---- changes --------------------------------------------------------------------- */

static void failed(const char *what) { app_say("%s: %s", what, edit_error()); }

static bool exists(uint8_t part)
{
    if (part < app_song()->part_count) return true;
    app_say("Part %u is empty", part + 1u);
    return false;
}

static void told(int p, uint8_t part)
{
    char b[EDIT_NAME_BYTES];
    const char *name = seq_part_name(app_song(), part);
    const seq_rule_t *r = harms_rule(part);
    harms_value(p, part, b, sizeof b);
    switch (p) {
    case HARMS_P_RULE:   app_say("%s: %s", name, rule_help[r->rule]); break;
    case HARMS_P_ROOT:   app_say("%s: chords up to %s move it up, those above down", name, b); break;
    case HARMS_P_HELD:   app_say("%s: a note held over a change %s", name, held_long[r->held]); break;
    case HARMS_P_SOURCE: app_say(r->from_type ? "%s: recorded over %s" : "%s: recorded over the chord of its section", name, b); break;
    case HARMS_P_CHORDS: app_say("%s: plays over %s chords", name, b); break;
    default:             app_say("%s: %s %s", name, p == HARMS_P_LOW ? "lowest note" : "highest note", b); break;
    }
}

static void put(int p, uint8_t part, const seq_rule_t *r, bool turning)
{
    if (!harm_rule_same(r, harms_rule(part))) {
        uint32_t now = board_millis();
        uint8_t s = in_section ? the_section() : SEQ_NONE;
        edit_join(turning && last.param == p && last.part == part && last.section == s && (uint32_t)(now - last.at) < JOIN_MS);
        bool ok = edit_set_rule(s, part, r);
        edit_join(false);
        if (!ok) { failed("HARMONY"); return; }
        app_edited();
        last.param = turning ? p : -1;
        last.part = part;
        last.section = s;
        last.at = now;
    }
    told(p, part);
}

static void set_low(seq_rule_t *r, int v)  { r->low = (uint8_t)limit(v, 0, high_note(r)); }
static void set_high(seq_rule_t *r, int v) { v = limit(v, r->low, 127); r->high = v == 127 ? 0u : (uint8_t)(v ? v : 1); }

/* a limit from a key or the list: the other one makes room */
static void set_limit(int p, uint8_t part, int key)
{
    seq_rule_t r = *harms_rule(part);
    if (p == HARMS_P_LOW) { if (key > high_note(&r)) set_high(&r, key); set_low(&r, key); }
    else                  { if (key < r.low) r.low = (uint8_t)key; set_high(&r, key); }
    put(p, part, &r, false);
}

static void show(bool section, int s)
{
    in_section = section;
    if (section && s >= 0) sections_select((uint8_t)s);
    if (section) app_say("%s: rules of this section only", seq_section_name(app_song(), the_section()));
    else         app_say("all: the rule of the part, for every section without its own");
}

static void move_section(int d)                 /* all, then the sections in their order */
{
    uint8_t order[SEQ_MAX_SECTIONS];
    int n = app_song()->section_count, at = -1;
    seq_section_order(app_song(), order);
    if (in_section) for (at = 0; at < n - 1 && order[at] != the_section(); ) at++;
    at = limit(at + d, -1, n - 1);
    show(at >= 0, at >= 0 ? order[at] : -1);
}

void harms_reset(void)
{
    in_section = false;
    last.param = turn.param = -1;
}

void harms_first_param(void) { param = HARMS_P_RULE; }
int  harms_param_now(void)   { return param; }
void harms_next_param(int d) { param = (param + HARMS_PARAMS + d) % HARMS_PARAMS; }

bool harms_picks(void) { return (param == HARMS_P_LOW || param == HARMS_P_HIGH) && the_part() < app_song()->part_count; }
void harms_picked(int key) { if (harms_picks() && key >= 0 && key < 128) set_limit(param, the_part(), key); }

void harms_param(int p)
{
    if (p < 0 || p >= HARMS_PARAMS || (p != HARMS_P_SECTION && !exists(the_part()))) return;
    param = p;
    if (harms_picks()) app_say("%s: press a key of the MIDI keyboard", harms_param_name[p]);
    else               app_say("%s: hold to choose from a list, or drag up or down", harms_param_name[p]);
}

void harms_change(int p, int steps, value_source_t from)
{
    uint8_t part = the_part();
    if (p < 0) p = param;
    if (p >= HARMS_PARAMS || (p != HARMS_P_SECTION && !exists(part))) return;
    param = p;
    int div = p == HARMS_P_LOW || p == HARMS_P_HIGH || from == VALUE_KEY ? 1 : from == VALUE_KNOB ? 4 : 3;
    if (turn.param != p || turn.from != from || (turn.sum > 0) != (steps > 0)) turn.sum = 0;
    turn.param = p;
    turn.from = from;
    turn.sum += steps;
    int d = turn.sum / div;
    turn.sum -= d * div;
    if (d == 0) return;
    if (p == HARMS_P_SECTION) { move_section(d); return; }
    seq_rule_t r = *harms_rule(part);
    switch (p) {
    case HARMS_P_RULE:   r.rule = (uint8_t)limit(r.rule + d, 0, HARM_RULES - 1); break;
    case HARMS_P_ROOT:   r.high_root = (uint8_t)(limit(high_root(&r) + d, 0, 11) + 1); break;
    case HARMS_P_LOW:    set_low(&r, r.low + d); break;
    case HARMS_P_HIGH:   set_high(&r, high_note(&r) + d); break;
    case HARMS_P_HELD:   r.held = (uint8_t)limit(r.held + d, 0, HARM_HELDS - 1); break;
    case HARMS_P_SOURCE: {                      /* that of the section, then C..B; the list has the types */
        int v = limit((r.from_type ? r.from_root + 1 : 0) + d, 0, 12);
        if (v && r.from_type == 0u) r.from_type = CHORD_MAJ7 + 1u;
        if (v == 0) r.from_type = 0u;
        r.from_root = (uint8_t)(v ? v - 1 : 0);
        break;
    }
    default: {
        int v = over_of(&r);
        set_over(&r, v == OVER_SOME ? OVER_ALL : limit(v + d, OVER_ALL, OVER_MINOR));
        break;
    }
    }
    put(p, part, &r, true);
}

/* ---- lists ---- */

int harms_choices(int p)
{
    if (p == HARMS_P_SECTION) return app_song()->section_count + 1;
    if (!exists(the_part())) return 0;
    switch (p) {
    case HARMS_P_RULE:   return (int)HARM_RULES + (in_section ? 1 : 0);
    case HARMS_P_ROOT:   return 12;
    case HARMS_P_LOW:
    case HARMS_P_HIGH:   return 128;
    case HARMS_P_HELD:   return HARM_HELDS;
    case HARMS_P_SOURCE: return (int)CHORD_TYPES + 1;
    default:             return OVER_SOME;
    }
}

static seq_chord_t source_choice(const seq_rule_t *r, int i)
{
    const seq_song_t *s = app_song();
    uint8_t root = r->from_type ? r->from_root : s->sections[the_section()].chord_root;
    return (seq_chord_t){ root, (uint8_t)(i - 1), CHORD_NO_BASS };
}

void harms_choice(int p, int i, ui_menu_item_t *item)
{
    static char text[UI_MENU_MAX][CHORD_NAME_BYTES];
    char *b = text[i % (int)UI_MENU_MAX];
    uint8_t part = the_part();
    memset(item, 0, sizeof *item);
    if (p == HARMS_P_SECTION) {
        uint8_t order[SEQ_MAX_SECTIONS];
        seq_section_order(app_song(), order);
        item->name = i ? seq_section_name(app_song(), order[i - 1]) : "all";
        item->now = i ? in_section && order[i - 1] == the_section() : !in_section;
        return;
    }
    const seq_rule_t *r = harms_rule(part);
    switch (p) {
    case HARMS_P_RULE:
        if (in_section && i == 0) { item->name = "as the part"; item->now = !own(part); break; }
        if (in_section) i--;
        item->name = rule_long[i];
        item->now = r->rule == i && (!in_section || own(part));
        break;
    case HARMS_P_ROOT: item->name = root_name[i]; item->now = high_root(r) == i; break;
    case HARMS_P_LOW:
    case HARMS_P_HIGH:
        snprintf(b, sizeof text[0], "%s", ui_note_name(i));
        item->name = b;
        item->now = (p == HARMS_P_LOW ? r->low : high_note(r)) == i;
        break;
    case HARMS_P_HELD: item->name = held_long[i]; item->now = r->held == i; break;
    case HARMS_P_SOURCE: {
        if (i == 0) { item->name = "that of the section"; item->now = r->from_type == 0u; break; }
        seq_chord_t c = source_choice(r, i);
        item->name = chord_name(&c, b);
        item->now = r->from_type == i;
        break;
    }
    default:
        item->name = i == OVER_ALL ? "over all chords" : i == OVER_MAJOR ? "only major, 7, sus" : "only minor, dim";
        item->now = over_of(r) == i;
        break;
    }
}

void harms_choose(int p, int i)
{
    uint8_t part = the_part();
    param = p;
    if (p == HARMS_P_SECTION) {
        uint8_t order[SEQ_MAX_SECTIONS];
        seq_section_order(app_song(), order);
        if (i <= app_song()->section_count) show(i > 0, i > 0 ? order[i - 1] : -1);
        return;
    }
    if (!exists(part)) return;
    if (p == HARMS_P_LOW || p == HARMS_P_HIGH) { set_limit(p, part, i); return; }
    seq_rule_t r = *harms_rule(part);
    switch (p) {
    case HARMS_P_RULE:
        if (in_section && i == 0) { harms_clear(); return; }
        r.rule = (uint8_t)(in_section ? i - 1 : i);
        break;
    case HARMS_P_ROOT:   r.high_root = (uint8_t)(i + 1); break;
    case HARMS_P_HELD:   r.held = (uint8_t)i; break;
    case HARMS_P_SOURCE: {
        seq_chord_t c = i ? source_choice(&r, i) : (seq_chord_t){ 0u, 0u, CHORD_NO_BASS };
        r.from_root = c.root;
        r.from_type = (uint8_t)i;
        break;
    }
    default: set_over(&r, i); break;
    }
    put(p, part, &r, false);
}

const char *harms_choice_title(int p)
{
    static char t[2u * EDIT_NAME_BYTES + 24u];
    uint8_t part = the_part();
    if (p == HARMS_P_SECTION) return "Rules of";
    int n = snprintf(t, sizeof t, "%s of %s", harms_param_name[p], part < app_song()->part_count ? seq_part_name(app_song(), part) : "—");
    if (in_section) snprintf(t + n, sizeof t - (size_t)n, " in %s", seq_section_name(app_song(), the_section()));
    return t;
}

/* ---- buttons ---- */

static bool some_rule(void)
{
    const seq_song_t *s = app_song();
    for (uint8_t p = 0; p < s->part_count; p++) if (harms_rule(p)->rule != HARM_OFF) return true;
    return false;
}

void harms_switch(void)
{
    char b[16];
    bool on = harms_on(b, sizeof b) != 2;
    last.param = -1;
    if (!edit_set_harmony(in_section ? the_section() : SEQ_NONE, on ? SEQ_HARMONY_ON : SEQ_HARMONY_OFF)) { failed("HARMONY"); return; }
    app_edited();
    const char *who = in_section ? seq_section_name(app_song(), the_section()) : "All sections";
    if (!on)               app_say("%s: harmony off, plays as recorded", who);
    else if (!some_rule()) app_say("%s: harmony on, but no part has a RULE yet", who);
    else                   app_say("%s: harmony on, follows the chord", who);
}

static bool named(const char *name, const char *what)       /* what in small letters */
{
    size_t n = strlen(what);
    for (; *name; name++) {
        size_t k = 0u;
        while (k < n && (name[k] | 0x20) == what[k]) k++;
        if (k == n) return true;
    }
    return false;
}

static uint8_t usual_for(uint8_t p)
{
    const seq_part_t *part = &app_song()->parts[p];
    const char *name = seq_part_name(app_song(), p);
    if (part->channel == 9u || named(name, "drum") || named(name, "perc") || named(name, "kit")) return HARM_OFF;
    if (named(name, "bass")) return HARM_BASS;
    if (named(name, "lead") || named(name, "melod") || named(name, "solo") || named(name, "phrase")) return HARM_MELODY;
    return HARM_CHORD;
}

void harms_usual(void)
{
    const seq_song_t *s = app_song();
    seq_rule_t r[SEQ_MAX_PARTS];
    int n = 0;
    last.param = -1;
    for (uint8_t p = 0; p < s->part_count; p++) {
        r[p] = s->parts[p].harm;
        if (r[p].rule != HARM_OFF || usual_for(p) == HARM_OFF) continue;
        r[p].rule = usual_for(p);
        n++;
    }
    if (n == 0) { app_say("USUAL: every part but the drums has a rule already"); return; }
    if (!edit_set_rules(r)) { failed("USUAL"); return; }
    app_edited();
    app_say("USUAL: rules for %d part%s, drums stay as recorded", n, n == 1 ? "" : "s");
}

void harms_clear(void)
{
    uint8_t part = the_part();
    if (!exists(part)) return;
    const char *name = seq_part_name(app_song(), part);
    last.param = -1;
    if (!in_section) {
        seq_rule_t r;
        memset(&r, 0, sizeof r);
        put(HARMS_P_RULE, part, &r, false);
        return;
    }
    if (own(part)) {
        if (!edit_set_rule(the_section(), part, NULL)) { failed("RULE"); return; }
        app_edited();
    }
    app_say("%s: as the part, %s", name, rule_name[harms_rule(part)->rule]);
}
