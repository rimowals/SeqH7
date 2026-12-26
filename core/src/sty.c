/*
 * sty.c - see sty.h.
 */
#include "sty.h"
#include <stdio.h>
#include <string.h>

static const char *const plays[8] = { "Rhythm 1", "Rhythm 2", "Bass", "Chord 1", "Chord 2", "Pad", "Phrase 1", "Phrase 2" };

static uint32_t be(const uint8_t *p, int n)
{
    uint32_t v = 0u;
    while (n-- > 0) v = v << 8 | *p++;
    return v;
}

/* ---- sections ------------------------------------------------------------------ */

static bool kind_of(const char *name, uint8_t *kind)
{
    static const char *const begins[4] = { "Main ", "Intro ", "Ending ", "Fill In " };
    for (uint8_t k = 0; k < 4u; k++) {
        if (strncmp(name, begins[k], strlen(begins[k])) == 0) { *kind = k; return true; }
    }
    return false;
}

static void find_sections(const smf_t *s, sty_t *y)
{
    for (uint8_t i = 0; i < s->marker_count; i++) {
        const smf_marker_t *m = &s->marker[i];
        sty_section_t c;
        bool twice = false;
        if (strncmp(m->name, "SFF", 3) == 0) y->format = (uint8_t)(m->name[3] - '0');
        memset(&c, 0, sizeof c);
        if (!kind_of(m->name, &c.kind)) continue;
        memcpy(c.name, m->name, sizeof c.name);
        c.from = m->tick;
        c.to = i + 1u < s->marker_count ? s->marker[i + 1u].tick : s->end;
        for (uint8_t k = 0; k < y->section_count; k++) twice = twice || strcmp(y->section[k].name, c.name) == 0;
        if (twice || c.to <= c.from || y->section_count == STY_SECTIONS) continue;
        uint8_t k = y->section_count++;
        for (; k > 0u; k--) {
            const sty_section_t *b = &y->section[k - 1u];
            if (b->kind < c.kind || (b->kind == c.kind && strcmp(b->name, c.name) < 0)) break;
            y->section[k] = *b;
        }
        y->section[k] = c;
    }
}

/* ---- CASM ------------------------------------------------------------------------ */

enum { NTR_MOVES = 0, NTR_NEAR, NTR_GUITAR };

/* ntt: as in SFF2, 0 bypass, 1 melody, 2 chord, then minor scales in pairs; bit 7 = follows the bass */
static uint8_t rule_of(uint8_t ntr, uint8_t ntt)
{
    static const uint8_t minor[8] = { HARM_MEL_MINOR, HARM_MEL_MINOR, HARM_HARM_MINOR, HARM_HARM_MINOR, HARM_NAT_MINOR, HARM_NAT_MINOR, HARM_DORIAN, HARM_DORIAN };
    uint8_t k = ntt & 0x7Fu;
    if (ntr == NTR_GUITAR)      return HARM_CHORD;
    if (k >= 3u && k <= 10u)    return minor[k - 3u];
    if (k == 2u)                return ntr == NTR_NEAR ? HARM_CHORD : (ntt & 0x80u) != 0u ? HARM_BASS : HARM_ARPEGGIO;
    if (k == 1u)                return (ntt & 0x80u) != 0u ? HARM_BASS : HARM_MELODY;
    return ntr == NTR_NEAR ? HARM_OFF : HARM_ROOT;
}

static void set_rule(seq_rule_t *r, uint8_t ntr, uint8_t ntt, uint8_t high_key, uint8_t low, uint8_t high, uint8_t rtr)
{
    r->rule = rule_of(ntr, ntt);
    r->high_root = ntr == NTR_NEAR || high_key > 11u ? (uint8_t)((r->from_root + 6u) % 12u + 1u) : (uint8_t)(high_key + 1u);
    if (r->rule != HARM_OFF && low <= high && high <= 127u) { r->low = low; r->high = high == 127u ? 0u : high; }
    r->held = rtr == 0u ? HARM_HELD_STOP : HARM_HELD_AGAIN;
}

/* Ctab (27 bytes) and Ctb2 (47): channel, name, channel it plays on, may be edited, roots it plays over (2), chords (5), root
 * and type of the source chord, then the rule. Ctb2 has it for three ranges of keys: the one in the middle is taken. */
static bool read_ctab(const uint8_t *b, uint32_t n, bool two, uint8_t *channel, sty_cell_t *c)
{
    if (n < (two ? 34u : 25u) || b[0] > 15u || b[9] > 15u) return false;
    memset(c, 0, sizeof *c);
    *channel = b[0];
    c->there = true;
    c->dest = b[9];
    int len = 0;
    for (int i = 1; i <= 8; i++) {
        c->name[i - 1] = (char)(b[i] >= 0x20u && b[i] < 0x7Fu ? b[i] : ' ');
        if (c->name[i - 1] != ' ') len = i;
    }
    c->name[len] = 0;
    c->rule.skip_roots = (uint16_t)(~be(b + 11, 2) & 0xFFFu);
    c->rule.skip = ~be(b + 14, 4);
    c->rule.skip_hi = (uint8_t)(~b[13] & 3u);
    c->rule.from_root = b[18] < 12u ? b[18] : 0u;
    c->rule.from_type = (uint8_t)((b[19] < CHORD_TYPES ? b[19] : (uint8_t)CHORD_MAJ7) + 1u);
    if (two) {
        const uint8_t *k = b + 28;                      /* after the two limits and the low range */
        set_rule(&c->rule, k[0], k[1], k[2], k[3], k[4], k[5]);
    } else {
        static const uint8_t ntt[6] = { 0u, 1u, 2u, 0x81u, 3u, 5u };
        set_rule(&c->rule, b[20], b[21] < 6u ? ntt[b[21]] : 0u, b[22], b[23], b[24], n > 25u ? b[25] : 1u);
    }
    return true;
}

static bool lists(const uint8_t *b, uint32_t n, const char *name)
{
    size_t k = strlen(name);
    for (uint32_t i = 0; i + k <= n; i++) {
        if ((i == 0u || b[i - 1u] == ',') && memcmp(b + i, name, k) == 0 && (i + k == n || b[i + k] == ',' || b[i + k] == 0u)) return true;
    }
    return false;
}

static void read_cseg(const uint8_t *p, uint32_t n, sty_t *y)
{
    bool in[STY_SECTIONS] = { false };
    while (n >= 8u) {
        uint32_t len = be(p + 4, 4);
        const uint8_t *b = p + 8;
        if (len > n - 8u) return;
        sty_cell_t c;
        uint8_t ch;
        if (memcmp(p, "Sdec", 4) == 0) {
            for (uint8_t i = 0; i < y->section_count; i++) in[i] = lists(b, len, y->section[i].name);
        } else if (memcmp(p, "Ctab", 4) == 0 || memcmp(p, "Ctb2", 4) == 0) {
            if (read_ctab(b, len, p[3] == '2', &ch, &c)) for (uint8_t i = 0; i < y->section_count; i++) if (in[i]) y->cell[i][ch] = c;
        } else if (memcmp(p, "Cntt", 4) == 0 && len >= 2u && b[0] < 16u) {     /* a later addition to Ctab: rules it cannot name */
            for (uint8_t i = 0; i < y->section_count; i++) {
                sty_cell_t *k = &y->cell[i][b[0]];
                bool near = k->rule.rule == HARM_OFF || k->rule.rule == HARM_CHORD;
                if (in[i] && k->there) k->rule.rule = rule_of(near ? NTR_NEAR : NTR_MOVES, b[1]);
            }
        }
        p = b + len;
        n -= 8u + len;
    }
}

static void usual_rules(sty_t *y)
{
    for (uint8_t i = 0; i < y->section_count; i++) for (uint8_t ch = 8u; ch < 16u; ch++) {
        sty_cell_t *c = &y->cell[i][ch];
        if (c->there) continue;
        c->there = true;
        c->dest = ch;
        c->rule.from_type = CHORD_MAJ7 + 1u;
        c->rule.rule = ch < 10u ? HARM_OFF : ch == 10u ? HARM_BASS : ch < 14u ? HARM_CHORD : HARM_MELODY;
    }
}

/* ---- One Touch ------------------------------------------------------------------- */

typedef struct { const uint8_t *p, *end; } bytes_t;

static uint8_t byte(bytes_t *b) { return b->p < b->end ? *b->p++ : 0u; }

static uint32_t varlen(bytes_t *b)
{
    uint32_t v = 0u;
    for (int i = 0; i < 4 && b->p < b->end; i++) {
        uint8_t c = *b->p++;
        v = v << 7 | (c & 0x7Fu);
        if (c < 0x80u) break;
    }
    return v;
}

/* One track of OTSc is a set: programs, controllers and SysEx 43 73 01 50 08 <voice> <what> <value> of Yamaha
 * keyboards (what 0: on or off, 3: octave + 64). Voices and channels: 0 Right 1, 1 Right 2, 2 Left, 3 Right 3. */
static void read_ots(bytes_t b, sty_voice_t to[SEQ_HANDS])
{
    static const uint8_t place[4] = { 0u, 1u, SEQ_NONE, 2u };
    static const uint8_t panel[5] = { 0x43u, 0x73u, 0x01u, 0x50u, 0x08u };
    uint8_t status = 0u;
    memset(to, 0, SEQ_HANDS * sizeof *to);
    for (int i = 0; i < (int)SEQ_HANDS; i++) {
        to[i].on = i == 0;
        to[i].volume = to[i].pan = to[i].reverb = to[i].chorus = 255u;
    }
    while (b.p < b.end) {
        (void)varlen(&b);
        if (b.p < b.end && *b.p >= 0x80u) status = byte(&b);
        if (status >= 0xF0u) {
            if (status == 0xFFu) (void)byte(&b);
            uint32_t n = varlen(&b);
            if (n > (uint32_t)(b.end - b.p)) return;
            if (status == 0xF0u && n >= 8u && memcmp(b.p, panel, 5) == 0 && b.p[5] < 4u && place[b.p[5]] != SEQ_NONE) {
                sty_voice_t *v = &to[place[b.p[5]]];
                if (b.p[6] == 0u) v->on = b.p[7] >= 64u;
                if (b.p[6] == 3u) v->octave = (int8_t)((int)b.p[7] - 64 < -SEQ_HAND_OCTAVES ? -SEQ_HAND_OCTAVES : (int)b.p[7] - 64 > SEQ_HAND_OCTAVES ? SEQ_HAND_OCTAVES : (int)b.p[7] - 64);
            }
            b.p += n;
            status = 0u;
            continue;
        }
        if (status < 0x80u) return;                     /* no status: not a track */
        uint8_t kind = status & 0xF0u, ch = status & 0x0Fu, d1 = byte(&b) & 0x7Fu, d2 = kind == 0xC0u || kind == 0xD0u ? 0u : byte(&b) & 0x7Fu;
        if (ch > 3u || place[ch] == SEQ_NONE) continue;
        sty_voice_t *v = &to[place[ch]];
        if (kind == 0xC0u) { v->program = d1; v->there = true; }
        if (kind != 0xB0u) continue;
        switch (d1) {
        case 0u:  v->msb = d2; break;
        case 32u: v->lsb = d2; break;
        case 7u:  v->volume = d2; break;
        case 10u: v->pan = d2; break;
        case 91u: v->reverb = d2; break;
        case 93u: v->chorus = d2; break;
        default:  break;
        }
    }
}

smf_err_t sty_read(const uint8_t *f, size_t n, smf_t *s, sty_t *y)
{
    memset(y, 0, sizeof *y);
    smf_err_t e = smf_read(f, n, s);
    if (e != SMF_OK) return e;
    find_sections(s, y);
    if (y->section_count == 0u) return SMF_NO_STYLE;
    for (size_t at = 0u; n - at >= 8u; ) {
        uint32_t len = be(f + at + 4, 4);
        if (len > n - at - 8u) break;
        if (memcmp(f + at, "CASM", 4) == 0) {
            const uint8_t *p = f + at + 8;
            uint32_t left = len;
            y->casm = true;
            while (left >= 8u) {
                uint32_t k = be(p + 4, 4);
                if (k > left - 8u) break;
                if (memcmp(p, "CSEG", 4) == 0) read_cseg(p + 8, k, y);
                p += 8u + k;
                left -= 8u + k;
            }
        }
        if (memcmp(f + at, "OTSc", 4) == 0) {
            const uint8_t *p = f + at + 8;
            uint32_t left = len;
            for (unsigned i = 0; i < PROJECT_SETS && left >= 8u && memcmp(p, "MTrk", 4) == 0; i++) {
                uint32_t k = be(p + 4, 4);
                if (k > left - 8u) break;
                read_ots((bytes_t){ p + 8, p + 8 + k }, y->ots[i]);
                p += 8u + k;
                left -= 8u + k;
            }
        }
        at += 8u + len;
    }
    usual_rules(y);

    /* what a part plays; variants of the same are told apart by their own names */
    uint8_t dest[SEQ_MAX_PARTS];
    const char *own[SEQ_MAX_PARTS];
    for (uint8_t p = 0; p < s->part_count; p++) {
        uint8_t ch = s->part[p].channel;
        dest[p] = SEQ_NONE;
        own[p] = "";
        for (uint8_t i = 0; i < y->section_count && dest[p] == SEQ_NONE; i++) if (y->cell[i][ch].there) { dest[p] = y->cell[i][ch].dest; own[p] = y->cell[i][ch].name; }
    }
    for (uint8_t p = 0; p < s->part_count; p++) {
        bool more = false;
        for (uint8_t q = 0; q < s->part_count; q++) more = more || (q != p && dest[q] == dest[p]);
        if (dest[p] == SEQ_NONE)            snprintf(s->part[p].name, SMF_NAME_BYTES, "Channel %u", s->part[p].channel + 1u);
        else if (more && own[p][0])         snprintf(s->part[p].name, SMF_NAME_BYTES, "%s", own[p]);
        else if (dest[p] >= 8u)             snprintf(s->part[p].name, SMF_NAME_BYTES, "%s", plays[dest[p] - 8u]);
        else                                snprintf(s->part[p].name, SMF_NAME_BYTES, "%s", own[p]);
    }
    return SMF_OK;
}

/* ---- the song ----------------------------------------------------------------------- */

/* Places of values a channel has: 0..127 controllers, then these. */
enum { V_PROGRAM = 128, V_BEND, V_PRESSURE, VALUES };
#define UNSET 0xFFFFu

typedef struct {
    uint16_t set[VALUES];               /* by the bar before the first section */
    bool     moves[VALUES];             /* a section sets another one */
    uint16_t bend_range;                /* RPN 0, UNSET = the usual 2 */
} channel_t;

static int value_of(const smf_event_t *e, uint16_t *v)
{
    *v = e->d1;
    switch (e->status) {
    case 0xB0u: *v = e->d2; return e->d1;
    case 0xC0u: return V_PROGRAM;
    case 0xD0u: return V_PRESSURE;
    case 0xE0u: *v = (uint16_t)(e->d1 | e->d2 << 7); return V_BEND;
    default:    return -1;
    }
}

static bool is_rpn(int k) { return k == 6 || k == 38 || (k >= 98 && k <= 101); }
static bool is_sound(int k) { return k == 0 || k == 32 || k == V_PROGRAM; }

/* What is left of an event: with the sounds of GM the banks go, without sounds the programs too. */
static bool wanted(int k, uint8_t sounds) { return !is_sound(k) || sounds == STY_YAMAHA || (sounds == STY_GM && k == V_PROGRAM); }

static uint16_t usual(int k) { return k == 7 ? 100u : k == 10 || k == 74 || k == 71 || (k >= 72 && k <= 78) ? 64u : k == 11 ? 127u : k == 91 ? 40u : k == V_BEND ? 0x2000u : 0u; }

static void look_at(const smf_t *s, const sty_t *y, uint8_t part, uint32_t begins, channel_t *c)
{
    uint16_t v, rpn_hi = 127u, rpn_lo = 127u;
    memset(c, 0, sizeof *c);
    for (int k = 0; k < VALUES; k++) c->set[k] = UNSET;
    c->bend_range = UNSET;
    for (uint32_t i = s->from[part]; i < s->from[part + 1u]; i++) {
        const smf_event_t *e = &s->ev[i];
        int k = value_of(e, &v);
        if (e->tick >= begins || k < 0) continue;
        c->set[k] = v;
        if (k == 101) rpn_hi = v;
        if (k == 100) rpn_lo = v;
        if (k == 98 || k == 99) rpn_hi = rpn_lo = 127u;
        if (k == 6 && rpn_hi == 0u && rpn_lo == 0u) c->bend_range = v;
    }
    for (uint8_t q = 0; q < y->section_count; q++) for (uint32_t i = s->from[part]; i < s->from[part + 1u]; i++) {
        const smf_event_t *e = &s->ev[i];
        int k = value_of(e, &v);
        if (k < 0 || e->tick < y->section[q].from || e->tick >= y->section[q].to) continue;
        if (v != (c->set[k] != UNSET ? c->set[k] : usual(k)) || (c->set[k] == UNSET && is_sound(k))) c->moves[k] = true;
    }
}

static seq_event_t event_of(int k, uint16_t v)
{
    seq_event_t e = { 0u, 0u, 0xB0u, (uint8_t)k, (uint8_t)v };
    if (k == V_PROGRAM || k == V_PRESSURE) { e.status = k == V_PROGRAM ? 0xC0u : 0xD0u; e.d1 = (uint8_t)v; e.d2 = 0u; }
    if (k == V_BEND) { e.status = 0xE0u; e.d1 = (uint8_t)(v & 0x7Fu); e.d2 = (uint8_t)(v >> 7); }
    return e;
}

/* The pattern of a part in a section, at the end of the pool; 0 = no notes. What another section may have changed
 * is set at its beginning: every section begins as in the style. -1: no room. */
static int32_t take_pattern(const smf_t *s, const sty_section_t *q, uint8_t part, const channel_t *c, uint8_t sounds, uint32_t length, project_pool_t *pool, uint32_t used)
{
    static bool here[VALUES];
    seq_event_t *to = &pool->events[used];
    uint32_t n = 0u, room = PROJECT_MAX_EVENTS - used, first = s->from[part], last;
    bool notes = false;
    uint16_t v;
    while (first < s->from[part + 1u] && s->ev[first].tick < q->from) first++;
    for (last = first; last < s->from[part + 1u] && s->ev[last].tick < q->to; last++) notes = notes || s->ev[last].status == 0x90u;
    if (!notes) return 0;
    if (room < last - first + VALUES + 4u) return -1;

    memset(here, 0, sizeof here);
    for (uint32_t i = first; i < last && s->ev[i].tick == q->from; i++) { int k = value_of(&s->ev[i], &v); if (k >= 0) here[k] = true; }
    static const uint8_t order[2] = { 0u, 32u };        /* banks before the program */
    for (int i = 0; i < 2 + VALUES; i++) {
        int k = i < 2 ? order[i] : i - 2;
        if ((i >= 2 && (k == 0 || k == 32)) || !c->moves[k] || here[k] || is_rpn(k) || !wanted(k, sounds)) continue;
        if (is_sound(k) && c->set[k] == UNSET) continue;
        to[n++] = event_of(k, c->set[k] != UNSET ? c->set[k] : usual(k));
    }
    if (c->bend_range != UNSET && c->bend_range != 2u && c->moves[V_BEND]) {
        to[n++] = event_of(101, 0u);
        to[n++] = event_of(100, 0u);
        to[n++] = event_of(6, c->bend_range);
    }
    for (uint32_t i = first; i < last; i++) {
        const smf_event_t *e = &s->ev[i];
        int k = value_of(e, &v);
        uint32_t at = e->tick - q->from;
        if (at >= length || (k >= 0 && (!wanted(k, sounds) || (!c->moves[k] && !is_rpn(k))))) continue;
        seq_event_t x = { at, e->gate > length - at ? length - at : e->gate, e->status, e->d1, e->d2 };
        to[n++] = x;
    }
    return (int32_t)n;
}

static uint8_t own_rule(project_pool_t *pool, const seq_rule_t *r)
{
    seq_song_t *g = &pool->song;
    uint8_t i = 0u;
    while (i < g->rule_count && !harm_rule_same(&pool->rules[i], r)) i++;
    if (i == SEQ_MAX_RULES) return 0u;                          /* that of the part instead */
    if (i == g->rule_count) pool->rules[g->rule_count++] = *r;
    return (uint8_t)(i + 1u);
}

/* The rule and the channel most sections have. */
static const sty_cell_t *most(const sty_t *y, uint8_t ch)
{
    const sty_cell_t *best = NULL;
    int votes = 0;
    for (uint8_t i = 0; i < y->section_count; i++) {
        const sty_cell_t *c = &y->cell[i][ch];
        int n = 0;
        if (!c->there) continue;
        for (uint8_t k = 0; k < y->section_count; k++) n += y->cell[k][ch].there && y->cell[k][ch].dest == c->dest && harm_rule_same(&y->cell[k][ch].rule, &c->rule);
        if (n > votes) { votes = n; best = c; }
    }
    return best;
}

static bool other_sound(const seq_part_t *a, const seq_part_t *b)
{
    return b->sound != 0u && (a->sound != b->sound || a->program != b->program || a->msb != b->msb || a->lsb != b->lsb);
}

static void set_up(seq_part_t *k, const channel_t *c, const sty_options_t *o)
{
    if (c->set[7] != UNSET)  k->volume = (uint8_t)(c->set[7] + 1u);
    if (c->set[10] != UNSET) k->pan = (uint8_t)(c->set[10] + 1u);
    if (c->set[91] != UNSET) k->reverb = (uint8_t)(c->set[91] + 1u);
    if (c->set[93] != UNSET) k->chorus = (uint8_t)(c->set[93] + 1u);
    if (o->sounds == STY_NO_SOUNDS || c->set[V_PROGRAM] == UNSET) return;
    k->sound = SEQ_SOUND_PROGRAM;
    k->program = (uint8_t)c->set[V_PROGRAM];
    if (o->sounds == STY_GM) {
        if (k->channel != 9u) k->sound |= SEQ_SOUND_MSB;        /* bank 0 */
        return;
    }
    if (c->set[0] != UNSET)  { k->sound |= SEQ_SOUND_MSB; k->msb = (uint8_t)c->set[0]; }
    if (c->set[32] != UNSET) { k->sound |= SEQ_SOUND_LSB; k->lsb = (uint8_t)c->set[32]; }
}

static bool same_sound(const seq_part_t *a, const seq_part_t *b)
{
    return a->sound == b->sound && a->program == b->program && a->msb == b->msb && a->lsb == b->lsb;
}

/* The part that plays the voice, a new one when there is none yet; SEQ_NONE = no channel is left. `mates`: the set so far. */
static uint8_t part_of(const sty_voice_t *v, unsigned set, unsigned hand, const seq_hand_t mates[SEQ_HANDS], const sty_options_t *o, uint8_t first, project_pool_t *pool)
{
    static channel_t c;
    seq_song_t *g = &pool->song;
    seq_part_t mine;
    for (int k = 0; k < VALUES; k++) c.set[k] = UNSET;
    c.set[0] = v->msb;
    c.set[32] = v->lsb;
    c.set[V_PROGRAM] = v->program;
    if (v->volume != 255u) c.set[7] = v->volume;
    if (v->pan != 255u)    c.set[10] = v->pan;
    if (v->reverb != 255u) c.set[91] = v->reverb;
    if (v->chorus != 255u) c.set[93] = v->chorus;
    memset(&mine, 0, sizeof mine);
    set_up(&mine, &c, o);
    uint8_t alike = SEQ_NONE;
    for (uint8_t p = first; p < g->part_count; p++) {
        const seq_part_t *k = &g->parts[p];
        bool clash = false;                             /* another voice of this set is on its channel */
        for (unsigned h = 0; h < SEQ_HANDS; h++) clash = clash || (mates[h].part != 0u && mates[h].part != p + 1u && g->parts[mates[h].part - 1u].channel == k->channel);
        if (clash || !same_sound(k, &mine)) continue;
        if (k->volume == mine.volume && k->pan == mine.pan && k->reverb == mine.reverb && k->chorus == mine.chorus) return p;
        if (alike == SEQ_NONE) alike = p;
    }
    if (g->part_count == SEQ_MAX_PARTS) return alike;
    for (uint8_t i = 0; i < 32u; i++) {                 /* a free channel, then one of another set */
        uint8_t to = i & 15u;
        bool taken = to == 9u;
        if (i == 16u && alike != SEQ_NONE && !v->on) return alike;                  /* with the volume of another set */
        for (uint8_t q = 0; q < (i < 16u ? g->part_count : first); q++) taken = taken || g->parts[q].channel == to;
        for (unsigned h = 0; h < SEQ_HANDS; h++) taken = taken || (mates[h].part != 0u && g->parts[mates[h].part - 1u].channel == to);
        if (taken) continue;
        uint8_t k = g->part_count++;
        pool->plays_on[k] = SEQ_NONE;
        snprintf(pool->part_name[k], PROJECT_NAME_BYTES, "OTS %u R%u", set + 1u, hand + 1u);
        mine.name = pool->part_name[k];
        mine.port = o->port;
        mine.channel = to;
        g->parts[k] = mine;
        return k;
    }
    return alike;
}

/* Those that are on come first: they need the free channels more. */
static void make_sets(const sty_t *y, const sty_options_t *o, project_pool_t *pool, project_settings_t *set)
{
    uint8_t first = pool->song.part_count;
    memset(set->sets, 0, sizeof set->sets);
    memset(set->hands, 0, sizeof set->hands);
    set->set_link = false;
    if (o->sounds == STY_NO_SOUNDS) return;
    for (int off = 0; off < 2; off++) for (unsigned i = 0; i < PROJECT_SETS; i++) for (unsigned h = 0; h < SEQ_HANDS; h++) {
        const sty_voice_t *v = &y->ots[i][h];
        if (!v->there || v->on != (off == 0) || (o->sounds == STY_GM && v->msb >= 120u)) continue;     /* a drum kit: GM has it on channel 10 only */
        uint8_t p = part_of(v, i, h, set->sets[i], o, first, pool);
        if (p != SEQ_NONE) set->sets[i][h] = (seq_hand_t){ (uint8_t)(p + 1u), v->on, v->octave, 0u, 127u };
    }
    for (unsigned i = 0; i < PROJECT_SETS; i++) for (unsigned h = 0; h < SEQ_HANDS; h++) if (set->sets[i][h].part != 0u) {
        memcpy(set->hands, set->sets[i], sizeof set->hands);
        return;
    }
}

smf_err_t sty_build(smf_t *s, const sty_t *y, const sty_options_t *o, project_pool_t *pool, project_settings_t *set)
{
    static channel_t chan[SEQ_MAX_PARTS];
    uint8_t from[SEQ_MAX_PARTS];
    seq_song_t *g = &pool->song;
    uint32_t bar = 4u * SEQ_PPQN / s->meter_den * s->meter_num, begins = 0xFFFFFFFFu, events = 0u, clips = 0u;
    memset(g, 0, sizeof *g);
    memset(pool->sections, 0, sizeof pool->sections);
    pool->instrument_count = 0u;
    pool->name[0] = 0;
    g->name = pool->name;
    g->sections = pool->sections;
    g->chain = pool->chain;
    g->tempos = pool->tempos;
    g->inits = pool->inits;
    g->chords = pool->chords;
    g->rules = pool->rules;
    g->meter_num = s->meter_num;
    g->meter_den = s->meter_den;
    for (uint8_t i = 0; i < y->section_count; i++) if (y->section[i].from < begins) begins = y->section[i].from;

    /* parts in the order of the channels they play on */
    for (uint8_t dest = 0; dest < 16u; dest++) for (uint8_t p = 0; p < s->part_count; p++) {
        const sty_cell_t *c = most(y, s->part[p].channel);
        if ((o->take >> p & 1u) == 0u || c == NULL || c->dest != dest) continue;
        uint8_t k = g->part_count++;
        seq_part_t *part = &g->parts[k];
        from[k] = p;
        look_at(s, y, p, begins, &chan[k]);
        pool->plays_on[k] = SEQ_NONE;
        snprintf(pool->part_name[k], PROJECT_NAME_BYTES, "%s", s->part[p].name);
        part->name = pool->part_name[k];
        part->port = o->port;
        uint16_t bank = chan[k].set[0];
        bool drums = dest == 9u || (dest == 8u && c->rule.rule == HARM_OFF && (bank == UNSET || bank >= 120u));
        part->channel = drums && o->sounds != STY_YAMAHA ? 9u : dest;
        part->harm = c->rule;
        uint8_t first = 0u;
        while (g->parts[first].channel != part->channel) first++;
        if (first == k) { set_up(part, &chan[k], o); continue; }        /* the first one on a channel sets it up */
        if (part->channel == 9u) continue;
        seq_part_t mine = *part;
        set_up(&mine, &chan[k], o);
        if (!other_sound(&g->parts[first], &mine)) continue;
        for (uint8_t to = 0; to < 8u; to++) {                      /* a variant with another sound: on a free channel */
            bool taken = false;
            for (uint8_t q = 0; q < k; q++) taken = taken || g->parts[q].channel == to;
            for (uint8_t q = 0; q < s->part_count; q++) { const sty_cell_t *d = most(y, s->part[q].channel); taken = taken || (d != NULL && d->dest == to); }
            if (taken) continue;
            *part = mine;
            part->channel = to;
            break;
        }
    }
    if (g->part_count == 0u) return SMF_NO_PARTS;

    /* in the order they are played: Intro, Main, Ending, then the fills */
    static const uint8_t order[4] = { STY_INTRO, STY_MAIN, STY_ENDING, STY_FILL };
    for (uint8_t n_kind = 0; n_kind < 4u; n_kind++) for (uint8_t i = 0; i < y->section_count; i++) {
        const sty_section_t *q = &y->section[i];
        if (q->kind != order[n_kind]) continue;
        uint32_t bars = (q->to - q->from + bar / 2u) / bar;
        seq_section_t *sec = &pool->sections[g->section_count];
        if (bars == 0u) bars = 1u;
        if (bars > SEQ_MAX_BARS) bars = SEQ_MAX_BARS;
        snprintf(pool->section_name[g->section_count], PROJECT_NAME_BYTES, "%s", q->name);
        sec->name = pool->section_name[g->section_count];
        sec->bars = (uint8_t)bars;
        sec->fill = SEQ_NONE;
        sec->is_fill = q->kind == STY_FILL;
        sec->kind = q->kind == STY_INTRO ? SEQ_TYPE_INTRO : q->kind == STY_ENDING ? SEQ_TYPE_ENDING : SEQ_TYPE_SECTION;
        sec->next = SEQ_NONE;                                   /* "Intro A" finds "Main A" */
        sec->harmony = SEQ_HARMONY_ON;
        for (uint8_t p = 0; p < g->part_count; p++) {
            const sty_cell_t *c = &y->cell[i][s->part[from[p]].channel];
            if (!c->there) continue;
            int32_t n = take_pattern(s, q, from[p], &chan[p], o->sounds, bars * bar, pool, events);
            if (n < 0) return SMF_TOO_BIG;
            if (n == 0) continue;
            seq_clip_t *clip = &pool->clips[clips++];
            clip->events = &pool->events[events];
            clip->count = (uint16_t)n;
            clip->length = bars * bar;
            events += (uint32_t)n;
            sec->pattern[p] = clip;
            if (!harm_rule_same(&c->rule, &g->parts[p].harm)) sec->rule[p] = own_rule(pool, &c->rule);
        }
        g->section_count++;
    }
    /* "Fill In BB" comes before "Main B" */
    for (uint8_t i = 0; i < g->section_count; i++) for (uint8_t k = 0; k < g->section_count; k++) {
        const char *f = pool->section_name[k];
        char main_letter = pool->section_name[i][5];
        if (pool->sections[i].kind == SEQ_TYPE_SECTION && !pool->sections[i].is_fill && pool->sections[k].is_fill && f[8] == main_letter && f[9] == main_letter && f[10] == 0) pool->sections[i].fill = k;
    }
    make_sets(y, o, pool, set);
    uint32_t us = s->tempo_count ? s->tempo[0].us : 500000u, t = us ? (uint32_t)((6000000000ull + us / 2u) / us) : 12000u;
    set->tempo_x100 = (uint16_t)(t < SEQ_TEMPO_MIN_X100 ? SEQ_TEMPO_MIN_X100 : t > SEQ_TEMPO_MAX_X100 ? SEQ_TEMPO_MAX_X100 : t);
    return SMF_OK;
}
