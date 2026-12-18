/*
 * seq_model.c - song model helpers and validation.
 */
#include "seq_model.h"
#include <stddef.h>

uint32_t seq_song_bar_ticks(const seq_song_t *s)
{
    return (4u * SEQ_PPQN * s->meter_num) / s->meter_den;
}

uint32_t seq_section_ticks(const seq_song_t *s, uint8_t section)
{
    return seq_song_bar_ticks(s) * s->sections[section].bars;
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
        if (s->parts[w].port >= SEQ_MIDI_PORTS || s->parts[w].channel > 15u) {
            e = SEQ_ERR_PARTS;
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
        if (sec->fill != SEQ_NONE) {
            if (sec->fill >= s->section_count || sec->fill == w ||
                s->sections[sec->fill].fill != SEQ_NONE) {      /* FR-023: no fill of a fill */
                e = SEQ_ERR_FILL;
                goto out;
            }
        }
        for (uint8_t p = 0; p < s->part_count; p++) {
            if (sec->pattern[p] && !clip_ok(s, sec->pattern[p])) {
                e = SEQ_ERR_CLIP;
                goto out;
            }
        }
    }
out:
    if (where) *where = w;
    return e;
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
    }
    return "?";
}
