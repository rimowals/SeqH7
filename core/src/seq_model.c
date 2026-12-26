/*
 * seq_model.c - song model helpers and validation.
 */
#include "seq_model.h"
#include <stddef.h>
#include <string.h>

uint32_t seq_song_bar_ticks(const seq_song_t *s)
{
    return (4u * SEQ_PPQN * s->meter_num) / s->meter_den;
}

uint32_t seq_section_ticks(const seq_song_t *s, uint8_t section)
{
    return seq_song_bar_ticks(s) * s->sections[section].bars;
}

const char *seq_section_name(const seq_song_t *s, uint8_t section)
{
    return (section < s->section_count && s->sections[section].name) ? s->sections[section].name : "";
}

const char *seq_part_name(const seq_song_t *s, uint8_t part)
{
    return (part < s->part_count && s->parts[part].name) ? s->parts[part].name : "";
}

bool seq_section_is_fill(const seq_song_t *s, uint8_t section)
{
    if (section < s->section_count && s->sections[section].is_fill) return true;
    for (uint8_t i = 0; i < s->section_count; i++) {
        if (s->sections[i].fill == section) return true;
    }
    return false;
}

seq_type_t seq_section_type(const seq_song_t *s, uint8_t section)
{
    if (seq_section_is_fill(s, section)) return SEQ_TYPE_FILL;
    return section < s->section_count ? (seq_type_t)s->sections[section].kind : SEQ_TYPE_SECTION;
}

/* the X of "Main X", 0 = there is none */
static char name_letter(const char *name)
{
    size_t n = strlen(name);
    return n > 2u && name[n - 2u] == ' ' ? name[n - 1u] : 0;
}

uint8_t seq_section_next(const seq_song_t *s, uint8_t intro)
{
    uint8_t after = SEQ_NONE, first = SEQ_NONE;
    if (intro >= s->section_count) return SEQ_NONE;
    const seq_section_t *sec = &s->sections[intro];
    if (sec->kind == SEQ_TYPE_INTRO && sec->next < s->section_count) return sec->next;
    char letter = name_letter(seq_section_name(s, intro));
    for (uint8_t i = 0; i < s->section_count; i++) {
        if (i == intro || seq_section_type(s, i) != SEQ_TYPE_SECTION) continue;
        if (letter != 0 && name_letter(seq_section_name(s, i)) == letter) return i;
        if (first == SEQ_NONE) first = i;
        if (after == SEQ_NONE && i > intro) after = i;
    }
    return after != SEQ_NONE ? after : first != SEQ_NONE ? first : intro;
}

uint8_t seq_slot_count(const seq_song_t *s)
{
    uint8_t n = 0;
    for (uint8_t i = 0; i < s->section_count; i++) {
        if (!seq_section_is_fill(s, i)) n++;
    }
    return n;
}

uint8_t seq_slot_section(const seq_song_t *s, uint8_t slot)
{
    for (uint8_t i = 0; i < s->section_count; i++) {
        if (!seq_section_is_fill(s, i) && slot-- == 0u) return i;
    }
    return SEQ_NONE;
}

uint8_t seq_section_slot(const seq_song_t *s, uint8_t section)
{
    uint8_t slot = 0;
    if (section >= s->section_count || seq_section_is_fill(s, section)) return SEQ_NONE;
    for (uint8_t i = 0; i < section; i++) {
        if (!seq_section_is_fill(s, i)) slot++;
    }
    return slot;
}

void seq_section_order(const seq_song_t *s, uint8_t order[SEQ_MAX_SECTIONS])
{
    uint8_t n = 0;
    for (int fills = 0; fills < 2; fills++) {
        for (uint8_t i = 0; i < s->section_count; i++) {
            if (seq_section_is_fill(s, i) == (fills != 0)) order[n++] = i;
        }
    }
    while (n < SEQ_MAX_SECTIONS) order[n++] = SEQ_NONE;
}

int seq_tempo_order(const seq_tempo_t *a, const seq_tempo_t *b)
{
    if (a->step != b->step) return (int)a->step - (int)b->step;
    if (a->pass != b->pass) return (int)a->pass - (int)b->pass;
    if (a->bar != b->bar)   return (int)a->bar - (int)b->bar;
    return (int)a->beat - (int)b->beat;
}

bool seq_tempo_reached(const seq_song_t *s, const seq_tempo_t *t)
{
    return t->step < s->chain_count && t->pass <= s->chain[t->step].repeats && t->bar < s->sections[s->chain[t->step].section].bars;
}

const seq_tempo_t *seq_tempo_at(const seq_song_t *s, const seq_tempo_t *at)
{
    const seq_tempo_t *found = NULL;
    for (uint8_t i = 0; i < s->tempo_count && seq_tempo_order(&s->tempos[i], at) <= 0; i++) {
        if (seq_tempo_reached(s, &s->tempos[i])) found = &s->tempos[i];
    }
    return found;
}

seq_tempo_t seq_init_place(const seq_init_t *c) { return (seq_tempo_t){ c->step, c->pass, c->bar, c->beat, 0u }; }

int seq_init_order(const seq_init_t *a, const seq_init_t *b)
{
    seq_tempo_t x = seq_init_place(a), y = seq_init_place(b);
    int d = seq_tempo_order(&x, &y);
    return d != 0 ? d : (int)a->part - (int)b->part;
}

seq_tempo_t seq_chord_place(const seq_chord_change_t *c) { return (seq_tempo_t){ c->step, c->pass, c->bar, c->beat, 0u }; }

int seq_chord_order(const seq_chord_change_t *a, const seq_chord_change_t *b)
{
    seq_tempo_t x = seq_chord_place(a), y = seq_chord_place(b);
    return seq_tempo_order(&x, &y);
}

const seq_chord_change_t *seq_chord_at(const seq_song_t *s, const seq_tempo_t *at)
{
    const seq_chord_change_t *found = NULL;
    for (uint16_t i = 0; i < s->chord_count; i++) {
        seq_tempo_t t = seq_chord_place(&s->chords[i]);
        if (seq_tempo_order(&t, at) > 0) break;
        if (seq_tempo_reached(s, &t)) found = &s->chords[i];
    }
    return found;
}

bool seq_init_at(const seq_song_t *s, const seq_tempo_t *at, uint8_t part, seq_part_t *v)
{
    bool any = false;
    for (uint8_t i = 0; i < s->init_count; i++) {
        const seq_init_t *c = &s->inits[i];
        seq_tempo_t t = seq_init_place(c);
        if (seq_tempo_order(&t, at) > 0) break;
        if (c->part != part || !seq_tempo_reached(s, &t)) continue;
        any = true;
        if (c->volume) v->volume = c->volume;
        if (c->pan)    v->pan = c->pan;
        if (c->reverb) v->reverb = c->reverb;
        if (c->chorus) v->chorus = c->chorus;
        if (c->sound) {
            v->sound = c->sound;
            v->msb = c->msb;
            v->lsb = c->lsb;
            v->program = c->program;
            memcpy(v->list, c->list, sizeof v->list);
            memcpy(v->sound_name, c->sound_name, sizeof v->sound_name);
        }
    }
    return any;
}

static bool clip_ok(const seq_song_t *s, const seq_clip_t *c)
{
    if (c->length == 0u || c->length > seq_song_bar_ticks(s) * SEQ_MAX_BARS) {
        return false;
    }
    if (c->count != 0u && c->events == NULL) {
        return false;
    }
    for (uint16_t i = 0; i < c->count; i++) {
        if (c->events[i].tick >= c->length) return false;
        if (i && c->events[i].tick < c->events[i - 1u].tick) return false;
    }
    return true;
}

seq_err_t seq_song_validate(const seq_song_t *s, uint8_t *where)
{
    uint8_t w = 0;
    seq_err_t e = SEQ_OK;

    if (s->meter_num < 1u || s->meter_num > 16u ||
        !(s->meter_den == 2u || s->meter_den == 4u || s->meter_den == 8u || s->meter_den == 16u)) {
        e = SEQ_ERR_METER;
        goto out;
    }
    if (s->part_count == 0u || s->part_count > SEQ_MAX_PARTS) {
        e = SEQ_ERR_PARTS;
        goto out;
    }
    for (w = 0; w < s->part_count; w++) {
        if (s->parts[w].port >= SEQ_INSTRUMENTS || s->parts[w].channel > 15u || s->parts[w].volume > 128u || s->parts[w].pan > 128u ||
            s->parts[w].reverb > 128u || s->parts[w].chorus > 128u || s->parts[w].sound > 7u ||
            s->parts[w].msb > 127u || s->parts[w].lsb > 127u || s->parts[w].program > 127u ||
            s->parts[w].transpose > SEQ_MAX_TRANSPOSE || s->parts[w].transpose < -SEQ_MAX_TRANSPOSE ||
            s->parts[w].quantize > SEQ_PPQN || s->parts[w].swing > 75u || (s->parts[w].swing != 0u && s->parts[w].swing < 50u)) {
            e = SEQ_ERR_PARTS;
            goto out;
        }
    }
    for (w = 0; w < s->part_count; w++) {
        if (!harm_rule_ok(&s->parts[w].harm)) {
            e = SEQ_ERR_HARMONY;
            goto out;
        }
    }
    for (w = 0; w < s->rule_count; w++) {
        if (s->rule_count > SEQ_MAX_RULES || s->rules == NULL || !harm_rule_ok(&s->rules[w])) {
            e = SEQ_ERR_HARMONY;
            goto out;
        }
    }
    if (s->section_count == 0u || s->section_count > SEQ_MAX_SECTIONS || s->sections == NULL) {
        w = 0;
        e = SEQ_ERR_SECTIONS;
        goto out;
    }
    for (w = 0; w < s->section_count; w++) {
        const seq_section_t *sec = &s->sections[w];
        if (sec->bars < 1u || sec->bars > SEQ_MAX_BARS) {
            e = SEQ_ERR_BARS;
            goto out;
        }
        if (sec->harmony >= SEQ_HARMONY_MODES || sec->chord_root > 11u || sec->chord_type > CHORD_TYPES) {
            e = SEQ_ERR_HARMONY;
            goto out;
        }
        if (sec->kind >= SEQ_TYPE_FILL || (sec->kind != SEQ_TYPE_SECTION && seq_section_is_fill(s, w)) ||
            (sec->kind == SEQ_TYPE_INTRO && sec->next != SEQ_NONE && (sec->next >= s->section_count || sec->next == w || seq_section_is_fill(s, sec->next)))) {
            e = SEQ_ERR_FILL;
            goto out;
        }
        if (sec->fill != SEQ_NONE) {
            if (sec->fill >= s->section_count || sec->fill == w ||
                s->sections[sec->fill].fill != SEQ_NONE) {      /* FR-023: no fill of a fill */
                e = SEQ_ERR_FILL;
                goto out;
            }
        }
        for (uint8_t p = 0; p < s->part_count; p++) {
            if (sec->rule[p] > s->rule_count) {
                e = SEQ_ERR_HARMONY;
                goto out;
            }
            if (sec->pattern[p] && !clip_ok(s, sec->pattern[p])) {
                e = SEQ_ERR_CLIP;
                goto out;
            }
        }
    }
    if (s->chain_count > SEQ_MAX_STEPS || (s->chain_count && s->chain == NULL)) {
        w = 0;
        e = SEQ_ERR_CHAIN;
        goto out;
    }
    for (w = 0; w < s->chain_count; w++) {
        const seq_step_t *st = &s->chain[w];
        if (st->section >= s->section_count || seq_section_is_fill(s, st->section) || st->repeats < 1u || st->repeats > SEQ_MAX_REPEATS) {
            e = SEQ_ERR_CHAIN;
            goto out;
        }
    }
    if (s->tempo_count > SEQ_MAX_TEMPOS || (s->tempo_count && s->tempos == NULL)) {
        w = 0;
        e = SEQ_ERR_TEMPO;
        goto out;
    }
    for (w = 0; w < s->tempo_count; w++) {
        const seq_tempo_t *t = &s->tempos[w];
        if (t->step >= s->chain_count || t->pass < 1u || t->pass > SEQ_MAX_REPEATS || t->bar >= SEQ_MAX_BARS || t->beat >= s->meter_num ||
            t->tempo_x100 < SEQ_TEMPO_MIN_X100 || t->tempo_x100 > SEQ_TEMPO_MAX_X100 || (w && seq_tempo_order(t - 1, t) >= 0)) {
            e = SEQ_ERR_TEMPO;
            goto out;
        }
    }
    if (s->init_count > SEQ_MAX_INITS || (s->init_count && s->inits == NULL)) {
        w = 0;
        e = SEQ_ERR_INIT;
        goto out;
    }
    for (w = 0; w < s->init_count; w++) {
        const seq_init_t *c = &s->inits[w];
        if (c->step >= s->chain_count || c->pass < 1u || c->pass > SEQ_MAX_REPEATS || c->bar >= SEQ_MAX_BARS || c->beat >= s->meter_num ||
            c->part >= s->part_count || c->volume > 128u || c->pan > 128u || c->reverb > 128u || c->chorus > 128u ||
            c->sound > 7u || c->msb > 127u || c->lsb > 127u || c->program > 127u || (w && seq_init_order(c - 1, c) >= 0)) {
            e = SEQ_ERR_INIT;
            goto out;
        }
    }
    w = 0;
    if (s->chord_count > SEQ_MAX_CHORDS || (s->chord_count && s->chords == NULL)) { e = SEQ_ERR_CHORDS; goto out; }
    for (uint16_t i = 0; i < s->chord_count; i++) {
        const seq_chord_change_t *c = &s->chords[i];
        if (c->step >= s->chain_count || c->pass < 1u || c->pass > SEQ_MAX_REPEATS || c->bar >= SEQ_MAX_BARS || c->beat >= s->meter_num ||
            c->root > 11u || c->type > CHORD_TYPES || (c->bass > 11u && c->bass != CHORD_NO_BASS) || (i && seq_chord_order(c - 1, c) >= 0)) {
            w = c->step;
            e = SEQ_ERR_CHORDS;
            goto out;
        }
    }
out:
    if (where) *where = w;
    return e;
}

const seq_rule_t *seq_rule_of(const seq_song_t *s, const seq_section_t *sec, uint8_t part)
{
    return sec->rule[part] != 0u ? &s->rules[sec->rule[part] - 1u] : &s->parts[part].harm;
}

seq_chord_t seq_source_chord(const seq_section_t *sec, const seq_rule_t *r)
{
    if (r->from_type != 0u) return (seq_chord_t){ r->from_root, (uint8_t)(r->from_type - 1u), CHORD_NO_BASS };
    return (seq_chord_t){ sec->chord_root, sec->chord_type != 0u ? (uint8_t)(sec->chord_type - 1u) : (uint8_t)CHORD_MAJ7, CHORD_NO_BASS };
}

const char *seq_err_name(seq_err_t e)
{
    switch (e) {
    case SEQ_OK:           return "OK";
    case SEQ_ERR_PARTS:    return "partie";
    case SEQ_ERR_SECTIONS: return "sekcje";
    case SEQ_ERR_METER:    return "metrum";
    case SEQ_ERR_BARS:     return "dlugosc sekcji";
    case SEQ_ERR_FILL:     return "fill-in";
    case SEQ_ERR_CLIP:     return "klip";
    case SEQ_ERR_CHAIN:    return "chain";
    case SEQ_ERR_TEMPO:    return "tempo";
    case SEQ_ERR_INIT:     return "INIT";
    case SEQ_ERR_HARMONY:  return "harmonia";
    case SEQ_ERR_CHORDS:   return "akordy";
    }
    return "?";
}
