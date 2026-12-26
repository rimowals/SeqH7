/*
 * harmony.c - see harmony.h.
 */
#include "harmony.h"
#include <stdio.h>

#define B(n) (1u << (n))

typedef struct {
    const char *name;
    uint16_t must, may;         /* recognition: intervals that have to be there, those that can */
    uint8_t  tone[4];           /* root, third, fifth, and the fourth note or the root again */
    uint8_t  scale[7];          /* degrees 1..7, never falling */
} type_t;

static const type_t types[CHORD_TYPES] = {
    [CHORD_MAJ]      = { "",        B(0)|B(4)|B(7),            0,         { 0, 4, 7, 12 }, { 0, 2, 4, 5, 7, 9, 11 } },
    [CHORD_6]        = { "6",       B(0)|B(4)|B(7)|B(9),       0,         { 0, 4, 7, 9 },  { 0, 2, 4, 5, 7, 9, 11 } },
    [CHORD_MAJ7]     = { "Maj7",    B(0)|B(4)|B(11),           B(7),      { 0, 4, 7, 11 }, { 0, 2, 4, 5, 7, 9, 11 } },
    [CHORD_MAJ7_S11] = { "Maj7#11", B(0)|B(4)|B(6)|B(11),      B(7),      { 0, 4, 7, 11 }, { 0, 2, 4, 6, 7, 9, 11 } },
    [CHORD_ADD9]     = { "add9",    B(0)|B(2)|B(4)|B(7),       0,         { 0, 4, 7, 14 }, { 0, 2, 4, 5, 7, 9, 11 } },
    [CHORD_MAJ9]     = { "Maj9",    B(0)|B(2)|B(4)|B(11),      B(7),      { 0, 4, 7, 11 }, { 0, 2, 4, 5, 7, 9, 11 } },
    [CHORD_69]       = { "6/9",     B(0)|B(2)|B(4)|B(7)|B(9),  0,         { 0, 4, 7, 9 },  { 0, 2, 4, 5, 7, 9, 11 } },
    [CHORD_AUG]      = { "aug",     B(0)|B(4)|B(8),            0,         { 0, 4, 8, 12 }, { 0, 2, 4, 5, 8, 9, 11 } },
    [CHORD_MIN]      = { "m",       B(0)|B(3)|B(7),            0,         { 0, 3, 7, 12 }, { 0, 2, 3, 5, 7, 8, 10 } },
    [CHORD_MIN6]     = { "m6",      B(0)|B(3)|B(7)|B(9),       0,         { 0, 3, 7, 9 },  { 0, 2, 3, 5, 7, 9, 10 } },
    [CHORD_MIN7]     = { "m7",      B(0)|B(3)|B(10),           B(7),      { 0, 3, 7, 10 }, { 0, 2, 3, 5, 7, 9, 10 } },
    [CHORD_MIN7_B5]  = { "m7b5",    B(0)|B(3)|B(6)|B(10),      0,         { 0, 3, 6, 10 }, { 0, 2, 3, 5, 6, 8, 10 } },
    [CHORD_MIN_ADD9] = { "madd9",   B(0)|B(2)|B(3)|B(7),       0,         { 0, 3, 7, 14 }, { 0, 2, 3, 5, 7, 8, 10 } },
    [CHORD_MIN9]     = { "m9",      B(0)|B(2)|B(3)|B(10),      B(7),      { 0, 3, 7, 10 }, { 0, 2, 3, 5, 7, 9, 10 } },
    [CHORD_MIN11]    = { "m11",     B(0)|B(3)|B(5)|B(10),      B(2)|B(7), { 0, 3, 7, 10 }, { 0, 2, 3, 5, 7, 9, 10 } },
    [CHORD_MINMAJ7]  = { "mMaj7",   B(0)|B(3)|B(11),           B(7),      { 0, 3, 7, 11 }, { 0, 2, 3, 5, 7, 9, 11 } },
    [CHORD_MINMAJ9]  = { "mMaj9",   B(0)|B(2)|B(3)|B(11),      B(7),      { 0, 3, 7, 11 }, { 0, 2, 3, 5, 7, 9, 11 } },
    [CHORD_DIM]      = { "dim",     B(0)|B(3)|B(6),            0,         { 0, 3, 6, 12 }, { 0, 2, 3, 5, 6, 8, 9 } },
    [CHORD_DIM7]     = { "dim7",    B(0)|B(3)|B(6)|B(9),       0,         { 0, 3, 6, 9 },  { 0, 2, 3, 5, 6, 8, 9 } },
    [CHORD_7]        = { "7",       B(0)|B(4)|B(10),           B(7),      { 0, 4, 7, 10 }, { 0, 2, 4, 5, 7, 9, 10 } },
    [CHORD_7SUS4]    = { "7sus4",   B(0)|B(5)|B(7)|B(10),      0,         { 0, 5, 7, 10 }, { 0, 2, 5, 5, 7, 9, 10 } },
    [CHORD_7_B5]     = { "7b5",     B(0)|B(4)|B(6)|B(10),      0,         { 0, 4, 6, 10 }, { 0, 2, 4, 5, 6, 9, 10 } },
    [CHORD_9]        = { "9",       B(0)|B(2)|B(4)|B(10),      B(7),      { 0, 4, 7, 10 }, { 0, 2, 4, 5, 7, 9, 10 } },
    [CHORD_7_S11]    = { "7#11",    B(0)|B(4)|B(6)|B(7)|B(10), B(2),      { 0, 4, 7, 10 }, { 0, 2, 4, 6, 7, 9, 10 } },
    [CHORD_13]       = { "13",      B(0)|B(4)|B(9)|B(10),      B(2)|B(7), { 0, 4, 7, 10 }, { 0, 2, 4, 5, 7, 9, 10 } },
    [CHORD_7_B9]     = { "7b9",     B(0)|B(1)|B(4)|B(10),      B(7),      { 0, 4, 7, 10 }, { 0, 1, 4, 5, 7, 9, 10 } },
    [CHORD_7_B13]    = { "7b13",    B(0)|B(4)|B(7)|B(8)|B(10), 0,         { 0, 4, 7, 10 }, { 0, 2, 4, 5, 7, 8, 10 } },
    [CHORD_7_S9]     = { "7#9",     B(0)|B(3)|B(4)|B(10),      B(7),      { 0, 4, 7, 10 }, { 0, 3, 4, 5, 7, 9, 10 } },
    [CHORD_MAJ7_AUG] = { "Maj7aug", B(0)|B(4)|B(8)|B(11),      0,         { 0, 4, 8, 11 }, { 0, 2, 4, 6, 8, 9, 11 } },
    [CHORD_7_AUG]    = { "7aug",    B(0)|B(4)|B(8)|B(10),      0,         { 0, 4, 8, 10 }, { 0, 2, 4, 5, 8, 9, 10 } },
    [CHORD_OCTAVE]   = { "1+8",     B(0),                      0,         { 0, 0, 12, 12 }, { 0, 0, 0, 0, 12, 12, 12 } },
    [CHORD_FIFTH]    = { "5",       B(0)|B(7),                 0,         { 0, 0, 7, 12 }, { 0, 0, 0, 7, 7, 7, 12 } },
    [CHORD_SUS4]     = { "sus4",    B(0)|B(5)|B(7),            0,         { 0, 5, 7, 12 }, { 0, 2, 5, 5, 7, 9, 10 } },
    [CHORD_SUS2]     = { "sus2",    B(0)|B(2)|B(7),            0,         { 0, 2, 7, 12 }, { 0, 2, 2, 5, 7, 9, 10 } },
};

static const char *const note_name[12] = { "C", "C#", "D", "Eb", "E", "F", "F#", "G", "Ab", "A", "Bb", "B" };

const char *chord_name(const seq_chord_t *c, char b[CHORD_NAME_BYTES])
{
    const char *type = c->type < CHORD_TYPES ? types[c->type].name : "?";
    if (c->bass < 12u) snprintf(b, CHORD_NAME_BYTES, "%s%s/%s", note_name[c->root % 12u], type, note_name[c->bass]);
    else               snprintf(b, CHORD_NAME_BYTES, "%s%s", note_name[c->root % 12u], type);
    return b;
}

/* ---- recognition ------------------------------------------------------------ */

static bool is_black(int key) { return (0x54Au >> (key % 12) & 1u) != 0u; }

static int members(unsigned set) { int n = 0; for (; set; set &= set - 1u) n++; return n; }

/* The chord made of exactly these notes; the root is `low` when that makes one, otherwise the next one above it. */
static bool match(unsigned set, int low, seq_chord_t *c)
{
    for (int k = 0; k < 12; k++) {
        int root = (low + k) % 12;
        if ((set >> root & 1u) == 0u) continue;
        unsigned rel = (set >> root | set << (12 - root)) & 0xFFFu;
        for (int t = 0; t < CHORD_TYPES; t++) {
            if ((rel & types[t].must) != types[t].must || (rel & ~(unsigned)(types[t].must | types[t].may)) != 0u) continue;
            *c = (seq_chord_t){ (uint8_t)root, (uint8_t)t, CHORD_NO_BASS };
            return true;
        }
    }
    return false;
}

static bool single(const int *key, int n, seq_chord_t *c)
{
    if (n < 1 || n > 3) return false;
    int root = key[n - 1];
    bool black = false, white = false;
    for (int i = 0; i < n - 1; i++) {
        if (root - key[i] > 12) return false;           /* another hand */
        if (is_black(key[i])) black = true; else white = true;
    }
    if (n == 3 && !(black && white)) return false;
    *c = (seq_chord_t){ (uint8_t)(root % 12), (uint8_t)(black ? white ? CHORD_MIN7 : CHORD_MIN : white ? CHORD_7 : CHORD_MAJ), CHORD_NO_BASS };
    return true;
}

static unsigned notes_of(const int *key, int n) { unsigned s = 0; for (int i = 0; i < n; i++) s |= 1u << (key[i] % 12); return s; }

static bool on_bass(const int *key, int n, int least, seq_chord_t *c)
{
    unsigned all = notes_of(key, n), above = notes_of(key + 1, n - 1);
    int low = key[0] % 12;
    if (members(all) < least) return false;
    if (!match(all, low, c)) {                          /* the bass is no note of the chord: D and C E G */
        if (members(above) < 3 || !match(above, key[1] % 12, c)) return false;
    }
    if (c->root != low) c->bass = (uint8_t)low;
    return true;
}

bool chord_find(chord_method_t method, const chord_keys_t *keys, seq_chord_t *c)
{
    int key[16], n = 0;
    seq_chord_t found = { 0u, CHORD_MAJ, CHORD_NO_BASS };
    for (int k = 0; k < 128 && n < 16; k++) if ((keys->bit[k / 32] >> (k % 32) & 1u) != 0u) key[n++] = k;
    if (n == 0) return false;
    bool ok = false;
    switch (method) {
    case CHORD_FINGER_SINGLE: ok = single(key, n, &found); break;
    case CHORD_FINGERED:      ok = n >= 2 && match(notes_of(key, n), key[0] % 12, &found); break;
    case CHORD_MULTI:         ok = (n >= 3 && match(notes_of(key, n), key[0] % 12, &found)) || single(key, n, &found); break;
    case CHORD_ON_BASS:       ok = n >= 2 && on_bass(key, n, 1, &found); break;
    case CHORD_FULL:
        for (; !ok && n >= 3; n--) ok = on_bass(key, n, 3, &found);
        break;
    default: break;
    }
    if (ok) *c = found;
    return ok;
}

/* ---- rules -------------------------------------------------------------------- */

bool harm_rule_ok(const seq_rule_t *r)
{
    return r->rule < HARM_RULES && r->high_root <= 12u && r->held < HARM_HELDS && r->low <= 127u && r->high <= 127u &&
           r->from_root < 12u && r->from_type <= CHORD_TYPES &&
           (r->high == 0u || r->high >= r->low);
}

bool harm_rule_same(const seq_rule_t *a, const seq_rule_t *b)
{
    return a->rule == b->rule && a->high_root == b->high_root && a->low == b->low && a->high == b->high && a->held == b->held &&
           a->from_root == b->from_root && a->from_type == b->from_type && a->skip_hi == b->skip_hi && a->skip_roots == b->skip_roots && a->skip == b->skip;
}

bool harm_plays(const seq_rule_t *r, const seq_chord_t *c)
{
    uint32_t types_off = c->type < 32u ? r->skip >> c->type : (uint32_t)r->skip_hi >> (c->type - 32u);
    return (types_off & 1u) == 0u && (r->skip_roots >> c->root & 1u) == 0u;
}

static int mod12(int v) { v %= 12; return v < 0 ? v + 12 : v; }
static int gap(int a, int b) { return a < b ? b - a : a - b; }

/* interval i over the root in the scale of one chord -> in that of the other */
static int degree(const type_t *from, const type_t *to, int i)
{
    int d = 6;
    while (d > 0 && from->scale[d] > i) d--;
    while (d > 0 && from->scale[d - 1] == from->scale[d]) d--;      /* sus4 has one of them twice */
    int v = to->scale[d] + i - from->scale[d], next = d < 6 ? to->scale[d + 1] : 12;
    return i != from->scale[d] && v > next ? next : v;              /* a passing note stays between its two */
}

/* how far the root moves */
static int shift(const seq_rule_t *r, int from, int to)
{
    int up = mod12(to - from), most = mod12((r->high_root ? r->high_root - 1 : 6) - from);
    return up > most ? up - 12 : up;
}

/* the note of pitch class pc nearest to n */
static int nearest(int n, int pc)
{
    int d = mod12(pc - n);
    return d > 6 ? n + d - 12 : n + d;
}

/* The notes of one chord go to those of the other in their order round the octave, turned so
 * that they move least: no two of them meet unless the new chord has fewer notes. */
static int voice(const type_t *f, const type_t *t, const seq_chord_t *from, const seq_chord_t *to, int note)
{
    int own = -1, a[4], b[4];
    for (int k = 0; k < 4; k++) {
        a[k] = mod12(from->root + f->tone[k]);
        b[k] = mod12(to->root + t->tone[k]);
        if (own < 0 && a[k] == mod12(note)) own = a[k];
    }
    if (own < 0) {                                      /* no note of the chord: to the nearest one */
        int best = note, far = 99;
        for (int k = 0; k < 4; k++) {
            int n = nearest(note, b[k]);
            if (gap(n, note) < far) { far = gap(n, note); best = n; }
        }
        return best;
    }
    for (int i = 0; i < 4; i++) for (int k = 0; k < 3; k++) {
        if (a[k] > a[k + 1]) { int x = a[k]; a[k] = a[k + 1]; a[k + 1] = x; }
        if (b[k] > b[k + 1]) { int x = b[k]; b[k] = b[k + 1]; b[k + 1] = x; }
    }
    int turn = 0, least = 999;
    for (int r = 0; r < 4; r++) {
        int sum = 0;
        for (int k = 0; k < 4; k++) sum += gap(a[k], nearest(a[k], b[(k + r) % 4]));
        if (sum < least) { least = sum; turn = r; }
    }
    for (int k = 0; k < 4; k++) if (a[k] == own) return nearest(note, b[(k + turn) % 4]);
    return note;
}

int harm_note(const seq_rule_t *r, const seq_chord_t *from, const seq_chord_t *to, int note)
{
    if (r->rule == HARM_OFF || r->rule >= HARM_RULES || from->type >= CHORD_TYPES || to->type >= CHORD_TYPES) return note;
    if (from->root == to->root && from->type == to->type && from->bass == to->bass) return note;
    const type_t *f = &types[from->type], *t = &types[to->type];
    int i = mod12(note - from->root), root = note - i + shift(r, from->root, to->root), n = root + i;
    bool minor = t->scale[2] == 3u && f->scale[2] == 4u;
    switch (r->rule) {
    case HARM_MELODY: n = root + degree(f, t, i); break;
    case HARM_ARPEGGIO:
        n = root + degree(f, t, i);
        for (int k = 0; k < 4; k++) if (f->tone[k] == i) n = root + t->tone[k];
        break;
    case HARM_CHORD:  n = voice(f, t, from, to, note); break;
    case HARM_BASS:
        n = root + degree(f, t, i);
        if (i == 0 && to->bass < 12u) n = nearest(root, to->bass);
        break;
    case HARM_MEL_MINOR:  if (minor && i == 4) n--; break;
    case HARM_HARM_MINOR: if (minor && (i == 4 || i == 9)) n--; break;
    case HARM_NAT_MINOR:  if (minor && (i == 4 || i == 9 || i == 11)) n--; break;
    case HARM_DORIAN:     if (minor && (i == 4 || i == 11)) n--; break;
    default: break;                                     /* HARM_ROOT */
    }
    int high = r->high ? r->high : 127;
    while (n < r->low && n + 12 <= high) n += 12;
    while (n > high && n - 12 >= r->low) n -= 12;
    return n;
}
