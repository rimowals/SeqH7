/*
 * song_edit.c - see song_edit.h.
 */
#include "song_edit.h"
#include <stdio.h>
#include <string.h>

#define VERSIONS (EDIT_UNDO_STEPS + 1u)
/* More slots than versions: a version that was dropped may still play until
 * the next tick, so its slot is not used again at once. */
#define SLOTS    (VERSIONS + 7u)

/* Patterns made here; the ones of the project stay where they were read. */
#define CLIPS    2200u
#define EVENTS   200000u

typedef struct {
    seq_song_t    song;
    seq_section_t sections[SEQ_MAX_SECTIONS];
    char          names[SEQ_MAX_SECTIONS][EDIT_NAME_BYTES];
    char          part_names[SEQ_MAX_PARTS][EDIT_NAME_BYTES];
    seq_step_t    chain[SEQ_MAX_STEPS];
    seq_tempo_t   tempos[SEQ_MAX_TEMPOS];
    seq_init_t    inits[SEQ_MAX_INITS];
    seq_rule_t    rules[SEQ_MAX_RULES];
    seq_chord_change_t chords[SEQ_MAX_CHORDS];
    uint8_t       map[SEQ_MAX_SECTIONS];        /* from the version before it in the history */
    uint8_t       parts[SEQ_MAX_PARTS];         /* the same for parts */
    char          label[EDIT_NAME_BYTES + 24u];
} version_t;

typedef struct {
    version_t  slot[SLOTS];
    seq_clip_t empty[SEQ_MAX_BARS];
    seq_clip_t clips[CLIPS];                    /* events NULL = free */
    seq_event_t events[EVENTS];
} memory_t;

static memory_t         *mem;
static const seq_song_t *current;
static const char       *error = "";
static uint8_t  history[VERSIONS];              /* slots, oldest first */
static uint8_t  count, at;                      /* versions, the current one */
static uint8_t  unused[SLOTS], unused_count;    /* the longest unused first */
static uint8_t  map[SEQ_MAX_SECTIONS], part_map[SEQ_MAX_PARTS];
static bool     join;
static uint16_t step_id;                        /* the last one given to a step of the chain */
static const seq_clip_t *keep[EDIT_KEEP];
static const seq_clip_t *batch[SEQ_MAX_PARTS];  /* for the next version */
static uint32_t clip_at, clip_room;             /* the place edit_clip_space() gave */

size_t edit_memory_size(void) { return (sizeof(memory_t) + 31u) & ~(size_t)31u; }

void edit_init(void *memory)
{
    mem = memory;
    current = NULL;
    count = at = 0u;
}

const seq_song_t *edit_song(void)  { return current; }
const uint8_t    *edit_map(void)   { return map; }
const uint8_t    *edit_part_map(void) { return part_map; }
const char       *edit_error(void) { return error; }
void              edit_join(bool on) { join = on; }

static void identity(uint8_t *m, uint8_t n)
{
    for (uint8_t i = 0; i < n; i++) m[i] = i;
}

static bool fail(const char *why)
{
    error = why;
    join = false;
    return false;
}

/* ---- versions ------------------------------------------------------------- */

static void set_name(version_t *v, uint8_t s, const char *name)
{
    snprintf(v->names[s], EDIT_NAME_BYTES, "%s", name ? name : "");
    v->sections[s].name = v->names[s];
}

static void set_part_name(version_t *v, uint8_t p, const char *name)
{
    snprintf(v->part_names[p], EDIT_NAME_BYTES, "%s", name ? name : "");
    v->song.parts[p].name = v->part_names[p];
}

static void copy_version(version_t *v, const seq_song_t *from)
{
    v->song = *from;
    v->song.sections = v->sections;
    for (uint8_t i = 0; i < from->section_count; i++) {
        v->sections[i] = from->sections[i];
        set_name(v, i, from->sections[i].name);
    }
    for (uint8_t p = 0; p < from->part_count; p++) set_part_name(v, p, from->parts[p].name);
    v->song.chain_count = from->chain_count <= SEQ_MAX_STEPS ? from->chain_count : SEQ_MAX_STEPS;
    if (v->song.chain_count) memcpy(v->chain, from->chain, v->song.chain_count * sizeof v->chain[0]);
    v->song.chain = v->chain;
    v->song.tempo_count = from->tempo_count <= SEQ_MAX_TEMPOS ? from->tempo_count : SEQ_MAX_TEMPOS;
    if (v->song.tempo_count) memcpy(v->tempos, from->tempos, v->song.tempo_count * sizeof v->tempos[0]);
    v->song.tempos = v->tempos;
    v->song.init_count = from->init_count <= SEQ_MAX_INITS ? from->init_count : SEQ_MAX_INITS;
    if (v->song.init_count) memcpy(v->inits, from->inits, v->song.init_count * sizeof v->inits[0]);
    v->song.inits = v->inits;
    v->song.rule_count = from->rule_count <= SEQ_MAX_RULES ? from->rule_count : SEQ_MAX_RULES;
    if (v->song.rule_count) memcpy(v->rules, from->rules, v->song.rule_count * sizeof v->rules[0]);
    v->song.rules = v->rules;
    v->song.chord_count = from->chord_count <= SEQ_MAX_CHORDS ? from->chord_count : SEQ_MAX_CHORDS;
    if (v->song.chord_count) memcpy(v->chords, from->chords, v->song.chord_count * sizeof v->chords[0]);
    v->song.chords = v->chords;
    identity(v->map, SEQ_MAX_SECTIONS);
    identity(v->parts, SEQ_MAX_PARTS);
    v->label[0] = 0;
}

/* A copy of the current version to work on; it counts only after commit(). */
static version_t *begin(void)
{
    if (mem == NULL || current == NULL) {
        (void)fail("no memory");
        return NULL;
    }
    version_t *v = &mem->slot[unused[0]];
    copy_version(v, current);
    return v;
}

static void drop(uint8_t slot) { unused[unused_count++] = slot; }

/* The tempo and INIT changes and the chords are still at the steps of the current version. */
static void follow_steps(version_t *v)
{
    uint8_t to[SEQ_MAX_STEPS], n = 0;
    for (uint8_t i = 0; i < current->chain_count; i++) {
        to[i] = 0;
        while (to[i] < v->song.chain_count && v->chain[to[i]].id != current->chain[i].id) to[i]++;
    }
    for (uint8_t i = 0; i < v->song.tempo_count; i++) {
        seq_tempo_t t = v->tempos[i];
        t.step = to[t.step];
        if (t.step >= v->song.chain_count) continue;
        uint8_t k = n++;
        for (; k > 0u && seq_tempo_order(&v->tempos[k - 1u], &t) > 0; k--) v->tempos[k] = v->tempos[k - 1u];
        v->tempos[k] = t;
    }
    v->song.tempo_count = n;
    n = 0;
    for (uint8_t i = 0; i < v->song.init_count; i++) {
        seq_init_t c = v->inits[i];
        c.step = to[c.step];
        c.part = v->parts[c.part];
        if (c.step >= v->song.chain_count || c.part >= v->song.part_count) continue;
        uint8_t k = n++;
        for (; k > 0u && seq_init_order(&v->inits[k - 1u], &c) > 0; k--) v->inits[k] = v->inits[k - 1u];
        v->inits[k] = c;
    }
    v->song.init_count = n;
    uint16_t m = 0;
    for (uint16_t i = 0; i < v->song.chord_count; i++) {
        seq_chord_change_t c = v->chords[i];
        c.step = to[c.step];
        if (c.step >= v->song.chain_count) continue;
        uint16_t k = m++;
        for (; k > 0u && seq_chord_order(&v->chords[k - 1u], &c) > 0; k--) v->chords[k] = v->chords[k - 1u];
        v->chords[k] = c;
    }
    v->song.chord_count = m;
}

static bool commit(version_t *v, const char *what, const char *name)
{
    uint8_t steps = 0;                                          /* the chain follows the sections; a step of one deleted goes */
    for (uint8_t i = 0; i < v->song.chain_count; i++) {
        uint8_t s = v->map[v->chain[i].section];
        if (s >= v->song.section_count) continue;
        v->chain[steps] = v->chain[i];
        v->chain[steps++].section = s;
    }
    v->song.chain_count = steps;
    if (v->song.tempo_count || v->song.init_count || v->song.chord_count) follow_steps(v);
    if (seq_song_validate(&v->song, NULL) != SEQ_OK) return fail("not possible");
    uint8_t slot = unused[0];
    unused_count--;
    memmove(unused, unused + 1, unused_count);
    snprintf(v->label, sizeof v->label, "%s %s", what, name);
    memcpy(map, v->map, sizeof map);
    memcpy(part_map, v->parts, sizeof part_map);

    while (count > at + 1u) drop(history[--count]);             /* nothing to redo any more */
    if (join && at > 0u) {
        const version_t *old = &mem->slot[history[at]];
        uint8_t both[SEQ_MAX_SECTIONS];
        for (uint8_t i = 0; i < SEQ_MAX_SECTIONS; i++) {
            both[i] = old->map[i] < SEQ_MAX_SECTIONS ? v->map[old->map[i]] : SEQ_NONE;
        }
        memcpy(v->map, both, sizeof both);
        for (uint8_t i = 0; i < SEQ_MAX_PARTS; i++) {
            both[i] = old->parts[i] < SEQ_MAX_PARTS ? v->parts[old->parts[i]] : SEQ_NONE;
        }
        memcpy(v->parts, both, sizeof v->parts);
        drop(history[at]);
    } else {
        if (count == VERSIONS) {
            drop(history[0]);
            memmove(history, history + 1, --count);
            at--;
        }
        count++;
        at++;
    }
    history[at] = slot;
    join = false;
    current = &v->song;
    return true;
}

const seq_song_t *edit_load(const seq_song_t *s)
{
    join = false;
    identity(map, SEQ_MAX_SECTIONS);
    identity(part_map, SEQ_MAX_PARTS);
    current = s;
    if (mem == NULL) return s;
    for (uint8_t i = 0; i < SLOTS; i++) mem->slot[i].song.section_count = 0u;
    for (uint32_t i = 0; i < CLIPS; i++) mem->clips[i].events = NULL;
    for (uint8_t i = 0; i < EDIT_KEEP; i++) keep[i] = NULL;
    clip_at = clip_room = 0u;
    unused_count = 0u;
    for (uint8_t i = 1; i < SLOTS; i++) unused[unused_count++] = i;
    history[0] = 0u;
    count = 1u;
    at = 0u;
    version_t *v = &mem->slot[0];
    copy_version(v, s);
    for (step_id = 0u; step_id < v->song.chain_count; step_id++) v->chain[step_id].id = (uint16_t)(step_id + 1u);
    for (uint8_t i = 0; i < s->section_count; i++) {            /* files from before the flag */
        if (seq_section_is_fill(s, i)) { v->sections[i].is_fill = true; v->sections[i].kind = SEQ_TYPE_SECTION; }
    }
    for (uint8_t i = 0; i < SEQ_MAX_BARS; i++) {
        mem->empty[i].events = NULL;
        mem->empty[i].count = 0u;
        mem->empty[i].length = seq_song_bar_ticks(s) * (i + 1u);
    }
    current = &v->song;
    return current;
}

static void inverse(uint8_t *m, const uint8_t *forward, uint8_t n)
{
    memset(m, (int)SEQ_NONE, n);
    for (uint8_t i = 0; i < n; i++) if (forward[i] < n) m[forward[i]] = i;
}

const uint8_t *edit_undo_map(int dir)
{
    static uint8_t m[SEQ_MAX_SECTIONS];
    if (mem == NULL || (dir < 0 ? at == 0u : at + 1u >= count)) return NULL;
    if (dir > 0) return mem->slot[history[at + 1u]].map;
    inverse(m, mem->slot[history[at]].map, SEQ_MAX_SECTIONS);
    return m;
}

const char *edit_undo(int dir)
{
    const uint8_t *m = edit_undo_map(dir);
    if (m == NULL) return NULL;
    memcpy(map, m, sizeof map);
    if (dir > 0) memcpy(part_map, mem->slot[history[at + 1u]].parts, sizeof part_map);
    else         inverse(part_map, mem->slot[history[at]].parts, SEQ_MAX_PARTS);
    join = false;
    const char *label = mem->slot[history[dir < 0 ? at : at + 1u]].label;
    at = (uint8_t)(at + dir);
    current = &mem->slot[history[at]].song;
    return label;
}

/* ---- sections -------------------------------------------------------------- */

static const char *name_of(uint8_t s) { return seq_section_name(current, s); }

static void fix_fills(version_t *v, const uint8_t *m)
{
    for (uint8_t i = 0; i < v->song.section_count; i++) {
        uint8_t f = v->sections[i].fill;
        if (f != SEQ_NONE) v->sections[i].fill = m[f];
        if (v->sections[i].kind == SEQ_TYPE_INTRO && v->sections[i].next != SEQ_NONE) v->sections[i].next = m[v->sections[i].next];
    }
}

/* Makes room at `pos`; the place holds a section without patterns. */
static bool insert(version_t *v, uint8_t pos)
{
    uint8_t n = v->song.section_count;
    if (n >= SEQ_MAX_SECTIONS) return fail("64 sections at most");
    for (uint8_t i = n; i > pos; i--) {
        v->sections[i] = v->sections[i - 1u];
        set_name(v, i, v->names[i - 1u]);
    }
    for (uint8_t i = 0; i < n; i++) v->map[i] = i >= pos ? (uint8_t)(i + 1u) : i;
    for (uint8_t i = n; i < SEQ_MAX_SECTIONS; i++) v->map[i] = SEQ_NONE;
    v->song.section_count = (uint8_t)(n + 1u);
    memset(&v->sections[pos], 0, sizeof v->sections[pos]);
    v->sections[pos].fill = SEQ_NONE;
    v->sections[pos].bars = 4u;
    fix_fills(v, v->map);
    return true;
}

static bool name_taken(const char *name)
{
    for (uint8_t i = 0; i < current->section_count; i++) if (strcmp(name_of(i), name) == 0) return true;
    return false;
}

/* "Sec 5", "FILL 3", "Verse 2": the first free number from `from` on. */
static void free_name(char out[EDIT_NAME_BYTES], const char *base, unsigned from)
{
    size_t n = strlen(base);
    if (n > EDIT_NAME_BYTES - 5u) {
        n = EDIT_NAME_BYTES - 5u;
        while (n > 0u && ((uint8_t)base[n] & 0xC0u) == 0x80u) n--;
    }
    do {
        snprintf(out, EDIT_NAME_BYTES, "%.*s %u", (int)n, base, from % 1000u);
        from++;
    } while (name_taken(out));
}

bool edit_set_bars(uint8_t s, uint8_t bars)
{
    version_t *v = begin();
    if (v == NULL || s >= v->song.section_count) return false;
    if (bars < 1u || bars > SEQ_MAX_BARS) return fail("1 to 64 bars");
    v->sections[s].bars = bars;
    return commit(v, "length of", name_of(s));
}

/* no intro goes on to a fill */
static void now_fill(version_t *v, uint8_t s)
{
    v->sections[s].is_fill = true;
    v->sections[s].kind = SEQ_TYPE_SECTION;
    for (uint8_t i = 0; i < v->song.section_count; i++) if (v->sections[i].next == s) v->sections[i].next = SEQ_NONE;
}

bool edit_set_fill(uint8_t s, uint8_t fill)
{
    version_t *v = begin();
    if (v == NULL || s >= v->song.section_count) return false;
    if (fill != SEQ_NONE && seq_section_is_fill(current, s)) return fail("a fill has no fill of its own");
    if (fill != SEQ_NONE && v->sections[s].kind == SEQ_TYPE_INTRO) return fail("an intro has no fill");
    v->sections[s].fill = fill;
    if (fill < v->song.section_count) now_fill(v, fill);
    return commit(v, "fill of", name_of(s));
}

bool edit_set_section_name(uint8_t s, const char *name)
{
    version_t *v = begin();
    if (v == NULL || s >= v->song.section_count) return false;
    set_name(v, s, name);
    return commit(v, "name of", name_of(s));
}

bool edit_set_is_fill(uint8_t s, bool fill) { return edit_set_type(s, fill ? SEQ_TYPE_FILL : SEQ_TYPE_SECTION); }

bool edit_set_next(uint8_t s, uint8_t next)
{
    version_t *v = begin();
    if (v == NULL || s >= v->song.section_count) return false;
    if (v->sections[s].kind != SEQ_TYPE_INTRO) return fail("only an intro goes on by itself");
    if (next != SEQ_NONE && (next >= v->song.section_count || next == s || seq_section_is_fill(current, next))) return fail("it needs another section");
    v->sections[s].next = next;
    return commit(v, "what follows", name_of(s));
}

bool edit_set_type(uint8_t s, seq_type_t type)
{
    bool fill = type == SEQ_TYPE_FILL;
    version_t *v = begin();
    if (v == NULL || s >= v->song.section_count) return false;
    if (fill) {
        if (v->sections[s].fill != SEQ_NONE) return fail("it has a fill of its own, set FILL to none first");
        if (seq_slot_count(current) < 2u) return fail("the song needs at least one section");
        for (uint8_t i = 0; i < current->chain_count; i++) {
            if (current->chain[i].section == s) return fail("the chain plays it, take it out of the chain first");
        }
    } else {
        for (uint8_t i = 0; i < v->song.section_count; i++) {
            if (v->sections[i].fill == s) return fail("other sections use it as a fill");
        }
    }
    v->sections[s].is_fill = false;
    v->sections[s].kind = fill ? SEQ_TYPE_SECTION : (uint8_t)type;
    v->sections[s].next = SEQ_NONE;
    if (fill) now_fill(v, s);
    if (type == SEQ_TYPE_INTRO) v->sections[s].fill = SEQ_NONE;
    return commit(v, "type of", name_of(s));
}

bool edit_move(uint8_t s, uint8_t to)
{
    version_t *v = begin();
    if (v == NULL || s >= v->song.section_count || to >= v->song.section_count) return false;
    int d = to > s ? 1 : -1;
    for (int i = s; i != (int)to; i += d) {
        v->sections[i] = current->sections[i + d];
        set_name(v, (uint8_t)i, name_of((uint8_t)(i + d)));
        v->map[i + d] = (uint8_t)i;
    }
    v->sections[to] = current->sections[s];
    set_name(v, to, name_of(s));
    v->map[s] = to;
    fix_fills(v, v->map);
    return commit(v, "move section", name_of(s));
}

static uint8_t after_last_section(void)
{
    uint8_t n = seq_slot_count(current);
    return n ? (uint8_t)(seq_slot_section(current, (uint8_t)(n - 1u)) + 1u) : current->section_count;
}

uint8_t edit_new_section(uint8_t after)
{
    char name[EDIT_NAME_BYTES];
    version_t *v = begin();
    if (v == NULL) return SEQ_NONE;
    uint8_t pos = after < v->song.section_count && !seq_section_is_fill(current, after) ? (uint8_t)(after + 1u)
                                                                                        : after_last_section();
    if (!insert(v, pos)) return SEQ_NONE;
    free_name(name, "Sec", seq_slot_count(current) + 1u);
    set_name(v, pos, name);
    return commit(v, "new section", name) ? pos : SEQ_NONE;
}

uint8_t edit_new_fill(uint8_t s)
{
    char name[EDIT_NAME_BYTES];
    version_t *v = begin();
    if (v == NULL) return SEQ_NONE;
    uint8_t pos = v->song.section_count;
    if (!insert(v, pos)) return SEQ_NONE;
    free_name(name, "FILL", pos - seq_slot_count(current) + 1u);
    set_name(v, pos, name);
    v->sections[pos].bars = 1u;
    v->sections[pos].is_fill = true;
    if (s < pos && !seq_section_is_fill(current, s) && v->sections[s].fill == SEQ_NONE) v->sections[s].fill = pos;
    return commit(v, "new fill", name) ? pos : SEQ_NONE;
}

uint8_t edit_duplicate(uint8_t s)
{
    char name[EDIT_NAME_BYTES], base[EDIT_NAME_BYTES];
    version_t *v = begin();
    if (v == NULL || s >= v->song.section_count) return SEQ_NONE;
    if (!insert(v, (uint8_t)(s + 1u))) return SEQ_NONE;
    v->sections[s + 1u] = v->sections[s];
    /* "Verse" -> "Verse 2" -> "Verse 3" */
    snprintf(base, sizeof base, "%s", name_of(s));
    unsigned number = 1u;
    char *space = strrchr(base, ' ');
    if (space != NULL && space != base && space[1] != 0 && strspn(space + 1, "0123456789") == strlen(space + 1) && strlen(space) < 5u) {
        number = 0u;
        for (const char *c = space + 1; *c; c++) number = number * 10u + (unsigned)(*c - '0');
        *space = 0;
    }
    free_name(name, base, number + 1u);
    set_name(v, (uint8_t)(s + 1u), name);
    return commit(v, "duplicate section", name_of(s)) ? (uint8_t)(s + 1u) : SEQ_NONE;
}

bool edit_delete(uint8_t s)
{
    version_t *v = begin();
    if (v == NULL || s >= v->song.section_count) return false;
    if (!seq_section_is_fill(current, s) && seq_slot_count(current) < 2u) return fail("the song needs at least one section");
    uint8_t n = (uint8_t)(v->song.section_count - 1u);
    for (uint8_t i = s; i < n; i++) {
        v->sections[i] = v->sections[i + 1u];
        set_name(v, i, v->names[i + 1u]);
    }
    v->song.section_count = n;
    for (uint8_t i = 0; i < SEQ_MAX_SECTIONS; i++) v->map[i] = i < s ? i : i == s || i > n ? SEQ_NONE : (uint8_t)(i - 1u);
    fix_fills(v, v->map);
    return commit(v, "delete section", name_of(s));
}

/* ---- the chain --------------------------------------------------------------- */

static bool step_ok(uint8_t section, uint8_t repeats)
{
    if (section >= current->section_count || seq_section_is_fill(current, section)) return fail("a fill is not a step of the chain");
    if (repeats < 1u || repeats > SEQ_MAX_REPEATS) return fail("1 to 99 times");
    return true;
}

/* The engine finds the playing step by it, so no two steps have the same one. */
static uint16_t new_step_id(void)
{
    uint8_t i;
    do {
        step_id = (uint16_t)(step_id + 1u);
        for (i = 0; i < current->chain_count && current->chain[i].id != step_id; i++) { }
    } while (step_id == 0u || i < current->chain_count);
    return step_id;
}

bool edit_chain_insert(uint8_t step, uint8_t section, uint8_t repeats)
{
    version_t *v = begin();
    if (v == NULL || !step_ok(section, repeats)) return false;
    uint8_t n = v->song.chain_count;
    if (n >= SEQ_MAX_STEPS) return fail("128 steps at most");
    if (step > n) step = n;
    memmove(&v->chain[step + 1u], &v->chain[step], (size_t)(n - step) * sizeof v->chain[0]);
    v->chain[step].section = section;
    v->chain[step].repeats = repeats;
    v->chain[step].id = new_step_id();
    v->song.chain_count = (uint8_t)(n + 1u);
    return commit(v, "chain step", name_of(section));
}

bool edit_chain_delete(uint8_t step)
{
    version_t *v = begin();
    if (v == NULL || step >= v->song.chain_count) return false;
    uint8_t n = (uint8_t)(v->song.chain_count - 1u), s = v->chain[step].section;
    memmove(&v->chain[step], &v->chain[step + 1u], (size_t)(n - step) * sizeof v->chain[0]);
    v->song.chain_count = n;
    return commit(v, "delete chain step", name_of(s));
}

bool edit_chain_set(uint8_t step, uint8_t section, uint8_t repeats)
{
    version_t *v = begin();
    if (v == NULL || step >= v->song.chain_count || !step_ok(section, repeats)) return false;
    v->chain[step].section = section;
    v->chain[step].repeats = repeats;
    return commit(v, "chain step", name_of(section));
}

bool edit_chain_move(uint8_t step, uint8_t to)
{
    version_t *v = begin();
    if (v == NULL || step >= v->song.chain_count || to >= v->song.chain_count) return false;
    seq_step_t st = v->chain[step];
    if (to > step) memmove(&v->chain[step], &v->chain[step + 1u], (size_t)(to - step) * sizeof st);
    else         memmove(&v->chain[to + 1u], &v->chain[to], (size_t)(step - to) * sizeof st);
    v->chain[to] = st;
    return commit(v, "move chain step", name_of(st.section));
}

bool edit_chain_loop(bool loop)
{
    version_t *v = begin();
    if (v == NULL) return false;
    v->song.chain_loop = loop;
    return commit(v, "end of the chain", "");
}

/* ---- tempo ------------------------------------------------------------------- */

/* the first change at this place or after it */
static uint8_t tempo_from(const seq_song_t *s, const seq_tempo_t *place)
{
    uint8_t i = 0;
    while (i < s->tempo_count && seq_tempo_order(&s->tempos[i], place) < 0) i++;
    return i;
}

bool edit_set_tempo(const seq_tempo_t *t)
{
    version_t *v = begin();
    if (v == NULL) return false;
    if (t->step >= v->song.chain_count || !seq_tempo_reached(current, t)) return fail("the chain has no such place");
    if (t->tempo_x100 < SEQ_TEMPO_MIN_X100 || t->tempo_x100 > SEQ_TEMPO_MAX_X100) return fail("25 to 300 BPM");
    uint8_t i = tempo_from(&v->song, t);
    if (i == v->song.tempo_count || seq_tempo_order(&v->tempos[i], t) != 0) {
        if (v->song.tempo_count >= SEQ_MAX_TEMPOS) {        /* those that are not reached make room */
            uint8_t n = 0;
            for (uint8_t k = 0; k < v->song.tempo_count; k++) if (seq_tempo_reached(current, &v->tempos[k])) v->tempos[n++] = v->tempos[k];
            v->song.tempo_count = n;
            if (n >= SEQ_MAX_TEMPOS) return fail("128 changes at most");
            i = tempo_from(&v->song, t);
        }
        memmove(&v->tempos[i + 1u], &v->tempos[i], (size_t)(v->song.tempo_count - i) * sizeof v->tempos[0]);
        v->song.tempo_count++;
    }
    v->tempos[i] = *t;
    char value[16];
    snprintf(value, sizeof value, "%u.%02u", t->tempo_x100 / 100u, t->tempo_x100 % 100u);
    return commit(v, "tempo", value);
}

bool edit_delete_tempo(const seq_tempo_t *place)
{
    version_t *v = begin();
    if (v == NULL) return false;
    uint8_t i = tempo_from(&v->song, place);
    if (i == v->song.tempo_count || seq_tempo_order(&v->tempos[i], place) != 0) return fail("no tempo change here");
    v->song.tempo_count--;
    memmove(&v->tempos[i], &v->tempos[i + 1u], (size_t)(v->song.tempo_count - i) * sizeof v->tempos[0]);
    return commit(v, "delete", "tempo change");
}

/* ---- INIT changes -------------------------------------------------------------- */

static uint8_t init_from(const seq_song_t *s, const seq_init_t *place)
{
    uint8_t i = 0;
    while (i < s->init_count && seq_init_order(&s->inits[i], place) < 0) i++;
    return i;
}

bool edit_set_init(const seq_init_t *c)
{
    version_t *v = begin();
    if (v == NULL) return false;
    seq_tempo_t place = seq_init_place(c);
    if (c->step >= v->song.chain_count || !seq_tempo_reached(current, &place)) return fail("the chain has no such place");
    if (c->part >= v->song.part_count) return fail("there is no such part");
    uint8_t i = init_from(&v->song, c);
    if (i == v->song.init_count || seq_init_order(&v->inits[i], c) != 0) {
        if (v->song.init_count >= SEQ_MAX_INITS) {          /* those that are not reached make room */
            uint8_t n = 0;
            for (uint8_t k = 0; k < v->song.init_count; k++) {
                seq_tempo_t t = seq_init_place(&v->inits[k]);
                if (seq_tempo_reached(current, &t)) v->inits[n++] = v->inits[k];
            }
            v->song.init_count = n;
            if (n >= SEQ_MAX_INITS) return fail("128 changes at most");
            i = init_from(&v->song, c);
        }
        memmove(&v->inits[i + 1u], &v->inits[i], (size_t)(v->song.init_count - i) * sizeof v->inits[0]);
        v->song.init_count++;
    }
    v->inits[i] = *c;
    return commit(v, "INIT change of", seq_part_name(current, c->part));
}

bool edit_delete_init(const seq_init_t *place)
{
    version_t *v = begin();
    if (v == NULL) return false;
    uint8_t i = init_from(&v->song, place);
    if (i == v->song.init_count || seq_init_order(&v->inits[i], place) != 0) return fail("no INIT change here");
    v->song.init_count--;
    memmove(&v->inits[i], &v->inits[i + 1u], (size_t)(v->song.init_count - i) * sizeof v->inits[0]);
    return commit(v, "delete INIT change of", seq_part_name(current, place->part));
}

bool edit_set_chords(const seq_chord_change_t *c, uint16_t n, const char *what, const char *name)
{
    version_t *v = begin();
    if (v == NULL) return false;
    if (n > SEQ_MAX_CHORDS) return fail("512 chords at most");
    for (uint16_t i = 0; i < n; i++) if (c[i].step >= v->song.chain_count || (i && seq_chord_order(&c[i - 1u], &c[i]) >= 0)) return fail("the chain has no such place");
    if (n) memcpy(v->chords, c, n * sizeof v->chords[0]);
    v->song.chord_count = n;
    return commit(v, what, name);
}

/* ---- parts ------------------------------------------------------------------- */

static const char *part_name_of(uint8_t p) { return seq_part_name(current, p); }

bool edit_set_part(uint8_t p, const seq_part_t *values, const char *what)
{
    version_t *v = begin();
    if (v == NULL || p >= v->song.part_count) return false;
    seq_part_t *part = &v->song.parts[p];
    seq_part_t was = *part;
    *part = *values;
    part->name = was.name;
    part->mute = was.mute;
    return commit(v, what, part_name_of(p));
}

/* Leaves only the rules some section uses. */
static void pack_rules(version_t *v)
{
    uint8_t to[SEQ_MAX_RULES + 1u] = { 0 }, n = 0;
    for (uint8_t s = 0; s < v->song.section_count; s++) for (uint8_t p = 0; p < SEQ_MAX_PARTS; p++) to[v->sections[s].rule[p]] = 1u;
    to[0] = 0u;
    for (uint8_t i = 0; i < v->song.rule_count; i++) {
        if (to[i + 1u] == 0u) continue;
        v->rules[n] = v->rules[i];
        to[i + 1u] = ++n;
    }
    v->song.rule_count = n;
    for (uint8_t s = 0; s < v->song.section_count; s++) for (uint8_t p = 0; p < SEQ_MAX_PARTS; p++) v->sections[s].rule[p] = to[v->sections[s].rule[p]];
}

bool edit_set_rule(uint8_t s, uint8_t p, const seq_rule_t *r)
{
    version_t *v = begin();
    if (v == NULL || p >= v->song.part_count || (s != SEQ_NONE && s >= v->song.section_count) || (s == SEQ_NONE && r == NULL)) return false;
    if (r != NULL && !harm_rule_ok(r)) return fail("not possible");
    if (s == SEQ_NONE) {
        v->song.parts[p].harm = *r;
    } else {
        v->sections[s].rule[p] = 0u;
        pack_rules(v);
        if (r != NULL) {
            uint8_t i = 0;
            while (i < v->song.rule_count && !harm_rule_same(&v->rules[i], r)) i++;
            if (i == SEQ_MAX_RULES) return fail("128 rules of sections at most");
            if (i == v->song.rule_count) v->rules[v->song.rule_count++] = *r;
            v->sections[s].rule[p] = (uint8_t)(i + 1u);
        }
    }
    return commit(v, "harmony of", part_name_of(p));
}

bool edit_set_rules(const seq_rule_t *r)
{
    version_t *v = begin();
    if (v == NULL) return false;
    for (uint8_t p = 0; p < v->song.part_count; p++) v->song.parts[p].harm = r[p];
    return commit(v, "harmony of", "all parts");
}

bool edit_set_harmony(uint8_t s, uint8_t harmony)
{
    version_t *v = begin();
    if (v == NULL || (s != SEQ_NONE && s >= v->song.section_count)) return false;
    for (uint8_t i = 0; i < v->song.section_count; i++) {
        if (s == SEQ_NONE ? harmony != SEQ_HARMONY_ON || v->sections[i].harmony == SEQ_HARMONY_OFF : i == s) v->sections[i].harmony = harmony;
    }
    return commit(v, "harmony of", s == SEQ_NONE ? "all sections" : name_of(s));
}

bool edit_set_chord(uint8_t s, uint8_t root, uint8_t type)
{
    version_t *v = begin();
    if (v == NULL || s >= v->song.section_count) return false;
    v->sections[s].chord_root = root;
    v->sections[s].chord_type = (uint8_t)(type + 1u);
    return commit(v, "chord of", name_of(s));
}

bool edit_set_part_name(uint8_t p, const char *name)
{
    version_t *v = begin();
    if (v == NULL || p >= v->song.part_count) return false;
    set_part_name(v, p, name);
    return commit(v, "name of", part_name_of(p));
}

uint8_t edit_new_part(void)
{
    version_t *v = begin();
    if (v == NULL) return SEQ_NONE;
    uint8_t p = v->song.part_count;
    if (p >= SEQ_MAX_PARTS) { (void)fail("32 parts at most"); return SEQ_NONE; }
    seq_part_t *part = &v->song.parts[p];
    memset(part, 0, sizeof *part);
    for (uint8_t i = 0; i < 2u * 16u; i++) {
        bool used = i % 16u == 9u;                              /* channel 10 is for drums */
        for (uint8_t k = 0; k < p; k++) if (current->parts[k].port * 16u + current->parts[k].channel == i) used = true;
        if (used) continue;
        part->port = (uint8_t)(i / 16u);
        part->channel = (uint8_t)(i % 16u);
        break;
    }
    char name[EDIT_NAME_BYTES];
    snprintf(name, sizeof name, "Part %u", p + 1u);
    set_part_name(v, p, name);
    v->song.part_count = (uint8_t)(p + 1u);
    for (uint8_t s = 0; s < v->song.section_count; s++) { v->sections[s].pattern[p] = NULL; v->sections[s].rule[p] = 0u; }
    return commit(v, "new part", name) ? p : SEQ_NONE;
}

bool edit_delete_part(uint8_t p)
{
    version_t *v = begin();
    if (v == NULL || p >= v->song.part_count) return false;
    if (v->song.part_count < 2u) return fail("the song needs at least one part");
    uint8_t n = (uint8_t)(v->song.part_count - 1u);
    for (uint8_t i = p; i < n; i++) {
        v->song.parts[i] = current->parts[i + 1u];
        set_part_name(v, i, part_name_of((uint8_t)(i + 1u)));
    }
    v->song.part_count = n;
    for (uint8_t s = 0; s < v->song.section_count; s++) {
        const seq_clip_t **c = v->sections[s].pattern;
        uint8_t *r = v->sections[s].rule;
        for (uint8_t i = p; i < n; i++) { c[i] = c[i + 1u]; r[i] = r[i + 1u]; }
        c[n] = NULL;
        r[n] = 0u;
    }
    for (uint8_t i = 0; i < SEQ_MAX_PARTS; i++) v->parts[i] = i < p ? i : i == p ? SEQ_NONE : (uint8_t)(i - 1u);
    return commit(v, "delete part", part_name_of(p));
}

/* ---- patterns ---------------------------------------------------------------- */

bool edit_clear(uint8_t s)
{
    version_t *v = begin();
    if (v == NULL || s >= v->song.section_count) return false;
    bool any = false;
    for (uint8_t p = 0; p < SEQ_MAX_PARTS; p++) {
        if (v->sections[s].pattern[p] != NULL) any = true;
        v->sections[s].pattern[p] = NULL;
    }
    if (!any) return fail("it is empty already");
    return commit(v, "clear section", name_of(s));
}

bool edit_set_pattern(uint8_t s, uint8_t part, const seq_clip_t *clip, const char *what)
{
    version_t *v = begin();
    if (v == NULL || s >= v->song.section_count) return false;
    if (part >= v->song.part_count) return fail("there is no such part");
    v->sections[s].pattern[part] = clip;
    char label[EDIT_NAME_BYTES + 20u];
    snprintf(label, sizeof label, "%.12s in %s", seq_part_name(current, part), name_of(s));
    return commit(v, what, label);
}

const seq_clip_t *edit_empty_clip(uint8_t bars)
{
    return mem != NULL && bars >= 1u && bars <= SEQ_MAX_BARS ? &mem->empty[bars - 1u] : NULL;
}

/* ---- storage for new patterns --------------------------------------------------- */

void edit_keep_clip(uint8_t slot, const seq_clip_t *clip) { if (slot < EDIT_KEEP) keep[slot] = clip; }

void edit_batch_begin(void)                             { for (uint8_t i = 0; i < SEQ_MAX_PARTS; i++) batch[i] = NULL; }
void edit_batch(uint8_t part, const seq_clip_t *clip)   { if (part < SEQ_MAX_PARTS) batch[part] = clip; }

bool edit_batch_done(uint8_t s, const char *what, const char *name)
{
    version_t *v = begin();
    if (v == NULL || s >= v->song.section_count) { edit_batch_begin(); return false; }
    for (uint8_t p = 0; p < v->song.part_count; p++) if (batch[p] != NULL) v->sections[s].pattern[p] = batch[p];
    bool ok = commit(v, what, name);
    edit_batch_begin();
    return ok;
}

static void mark(uint8_t *used, const seq_clip_t *c)
{
    if (c >= mem->clips && c < mem->clips + CLIPS) used[(c - mem->clips) / 8] |= (uint8_t)(1u << ((c - mem->clips) % 8));
}

static void mark_version(uint8_t *used, const version_t *v)
{
    for (uint8_t s = 0; s < v->song.section_count; s++) {
        for (uint8_t p = 0; p < v->song.part_count; p++) mark(used, v->sections[s].pattern[p]);
    }
}

/* Frees what no version needs. The versions dropped last may still play. */
static void free_clips(void)
{
    static uint8_t used[CLIPS / 8u + 1u];
    memset(used, 0, sizeof used);
    for (uint8_t i = 0; i < count; i++) mark_version(used, &mem->slot[history[i]]);
    for (uint8_t i = 0; i < 4u && i < unused_count; i++) mark_version(used, &mem->slot[unused[unused_count - 1u - i]]);
    for (uint8_t i = 0; i < EDIT_KEEP; i++) mark(used, keep[i]);
    for (uint8_t i = 0; i < SEQ_MAX_PARTS; i++) mark(used, batch[i]);
    for (uint32_t i = 0; i < CLIPS; i++) if ((used[i / 8u] >> (i % 8u) & 1u) == 0u) mem->clips[i].events = NULL;
}

/* A clip that has an event in [from, from + n). */
static const seq_clip_t *in_the_way(uint32_t from, uint32_t n)
{
    for (uint32_t i = 0; i < CLIPS; i++) {
        const seq_clip_t *c = &mem->clips[i];
        if (c->events == NULL || c->count == 0u) continue;
        uint32_t first = (uint32_t)(c->events - mem->events);
        if (first < from + n && from < first + c->count) return c;
    }
    return NULL;
}

seq_event_t *edit_clip_space(uint32_t n)
{
    if (mem == NULL || current == NULL) { (void)fail("no memory"); return NULL; }
    if (n > EDIT_CLIP_EVENTS) { (void)fail("the pattern is full"); return NULL; }
    free_clips();
    uint32_t from = clip_at;                        /* go on after the last one, then once from 0 */
    for (int round = 0; round < 2; round++, from = 0u) {
        while (from + n <= EVENTS) {
            const seq_clip_t *c = in_the_way(from, n);
            if (c == NULL) {
                clip_at = from;
                clip_room = n;
                return &mem->events[from];
            }
            from = (uint32_t)(c->events - mem->events) + c->count;
        }
    }
    (void)fail("no room for more notes");
    return NULL;
}

const seq_clip_t *edit_clip_done(uint32_t n, uint32_t length)
{
    if (mem == NULL || n > clip_room) return NULL;
    for (uint32_t i = 0; i < CLIPS; i++) {
        seq_clip_t *c = &mem->clips[i];
        if (c->events != NULL) continue;
        c->events = &mem->events[clip_at];
        c->count = (uint16_t)n;
        c->length = length;
        clip_at += n;
        clip_room = 0u;
        return c;
    }
    (void)fail("too many patterns");
    return NULL;
}
