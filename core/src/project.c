/*
 * project.c - see project.h.
 */
#include "project.h"
#include <stdio.h>
#include <string.h>

#define HEADER_BYTES 20u
#define EVENT_BYTES  11u
#define NO_CLIP      0xFFFFu

static const char magic[8] = { 'S', 'E', 'Q', 'H', '7', 'P', 'R', 'J' };

static uint32_t crc32(const uint8_t *p, size_t n)
{
    static uint32_t table[256];
    if (table[1] == 0u) {
        for (uint32_t i = 0; i < 256u; i++) {
            uint32_t c = i;
            for (int k = 0; k < 8; k++) c = (c & 1u) ? (c >> 1) ^ 0xEDB88320u : c >> 1;
            table[i] = c;
        }
    }
    uint32_t c = 0xFFFFFFFFu;
    while (n--) c = table[(c ^ *p++) & 0xFFu] ^ (c >> 8);
    return ~c;
}

/* ---- writing ---------------------------------------------------------------- */

typedef struct { uint8_t *buf; size_t cap, at; bool full; } out_t;

static void w8(out_t *o, uint32_t v)
{
    if (o->at >= o->cap) { o->full = true; return; }
    o->buf[o->at++] = (uint8_t)v;
}
static void w16(out_t *o, uint32_t v) { w8(o, v); w8(o, v >> 8); }
static void w32(out_t *o, uint32_t v) { w16(o, v); w16(o, v >> 16); }

/* Bytes that fit in a name field without cutting a UTF-8 character. */
static size_t name_bytes(const char *s)
{
    size_t n = s ? strlen(s) : 0u;
    if (n > PROJECT_NAME_BYTES - 1u) {
        n = PROJECT_NAME_BYTES - 1u;
        while (n > 0u && ((uint8_t)s[n] & 0xC0u) == 0x80u) n--;
    }
    return n;
}

static void wstr(out_t *o, const char *s)
{
    size_t n = name_bytes(s);
    w8(o, (uint32_t)n);
    for (size_t i = 0; i < n; i++) w8(o, (uint8_t)s[i]);
}

static void wtag(out_t *o, const char *tag) { for (int i = 0; i < 4; i++) w8(o, (uint8_t)tag[i]); }

/* a length is written as 0 first and filled in by end() */
static size_t begin(out_t *o) { size_t at = o->at; w32(o, 0u); return at; }
static void end(out_t *o, size_t at)
{
    if (o->full) return;
    uint32_t n = (uint32_t)(o->at - at - 4u);
    for (int i = 0; i < 4; i++) o->buf[at + (size_t)i] = (uint8_t)(n >> (8 * i));
}

static void write_rule(out_t *o, const seq_rule_t *k)
{
    size_t r = begin(o);
    w8(o, k->rule);
    w8(o, k->high_root);
    w8(o, k->low);
    w8(o, k->high);
    w8(o, k->held);
    w8(o, k->from_root);
    w8(o, k->from_type);
    w8(o, k->skip_hi);
    w16(o, k->skip_roots);
    w32(o, k->skip);
    end(o, r);
}

bool (*project_instrument)(uint8_t instrument, project_instrument_t *i);

static void write_hands(out_t *o, const seq_hand_t *h, uint32_t n)
{
    w16(o, n);
    for (uint32_t i = 0; i < n; i++) {
        size_t r = begin(o);
        w8(o, h[i].part);
        w8(o, h[i].on ? 1u : 0u);
        w8(o, (uint8_t)h[i].octave);
        w8(o, h[i].low);
        w8(o, h[i].high);
        end(o, r);
    }
}

size_t project_write(const seq_song_t *g, const project_settings_t *set, uint8_t *buf, size_t cap)
{
    /* a clip used in several places is stored once */
    static const seq_clip_t *clip[PROJECT_MAX_CLIPS];
    static uint16_t number[SEQ_MAX_SECTIONS][SEQ_MAX_PARTS];
    out_t o = { buf, cap, 0u, false };
    static project_instrument_t inst;
    uint8_t used[SEQ_MAX_PARTS + 1u], n_used = 0u, plays_on[SEQ_MAX_PARTS + 1u];       /* the last one is the metronome */
    uint32_t clips = 0u, events = 0u;

    if (seq_song_validate(g, NULL) != SEQ_OK) return 0u;
    for (uint8_t s = 0; s < g->section_count; s++) {
        for (uint8_t p = 0; p < g->part_count; p++) {
            const seq_clip_t *c = g->sections[s].pattern[p];
            number[s][p] = NO_CLIP;
            if (c == NULL) continue;
            uint32_t e = 0u;
            while (e < clips && clip[e] != c) e++;
            if (e == clips) {
                clip[clips++] = c;
                events += c->count;
            }
            number[s][p] = (uint16_t)e;
        }
    }
    if (events > PROJECT_MAX_EVENTS) return 0u;

    for (uint8_t p = 0; p <= g->part_count; p++) {
        uint8_t k = 0u, port = p < g->part_count ? g->parts[p].port : set->click.port;
        while (k < n_used && used[k] != port) k++;
        if (k == n_used) {
            if (project_instrument == NULL || !project_instrument(port, &inst)) { plays_on[p] = 0u; continue; }
            used[n_used++] = port;
        }
        plays_on[p] = (uint8_t)(k + 1u);
    }

    for (int i = 0; i < 8; i++) w8(&o, (uint8_t)magic[i]);
    w16(&o, PROJECT_VERSION);
    w16(&o, 0u);
    w32(&o, 0u);
    w32(&o, 0u);

    wtag(&o, "SONG");
    size_t c0 = begin(&o);
    w8(&o, g->meter_num);
    w8(&o, g->meter_den);
    w16(&o, set->tempo_x100);
    w8(&o, set->switch_mode == SEQ_SWITCH_END ? 1u : 0u);
    w8(&o, set->click.enabled ? 1u : 0u);
    w8(&o, set->click.outputs);
    w8(&o, set->click.audio_level);
    w8(&o, set->click.port < 2u ? set->click.port : 0u);
    w8(&o, set->click.channel);
    w8(&o, set->click.note_accent);
    w8(&o, set->click.note_beat);
    w8(&o, set->click.vel_accent);
    w8(&o, set->click.vel_beat);
    wstr(&o, g->name);
    end(&o, c0);

    wtag(&o, "PART");
    c0 = begin(&o);
    w16(&o, g->part_count);
    for (uint8_t p = 0; p < g->part_count; p++) {
        size_t r = begin(&o);
        w8(&o, g->parts[p].port < 2u ? g->parts[p].port : 0u);
        w8(&o, g->parts[p].channel);
        w8(&o, g->parts[p].mute ? 1u : 0u);
        wstr(&o, g->parts[p].name);
        w8(&o, g->parts[p].volume);
        w8(&o, g->parts[p].pan);
        w8(&o, (uint8_t)g->parts[p].transpose);
        w8(&o, g->parts[p].reverb);
        w8(&o, g->parts[p].chorus);
        w8(&o, g->parts[p].sound);
        w8(&o, g->parts[p].msb);
        w8(&o, g->parts[p].lsb);
        w8(&o, g->parts[p].program);
        wstr(&o, g->parts[p].list);
        wstr(&o, g->parts[p].sound_name);
        w16(&o, g->parts[p].quantize);
        w8(&o, g->parts[p].swing);
        w8(&o, plays_on[p]);
        w8(&o, g->parts[p].lock ? 1u : 0u);
        end(&o, r);
    }
    end(&o, c0);

    wtag(&o, "CLIP");
    c0 = begin(&o);
    w16(&o, clips);
    for (uint32_t k = 0; k < clips; k++) {
        const seq_clip_t *c = clip[k];
        size_t r = begin(&o);
        w32(&o, c->length);
        w16(&o, c->count);
        for (uint16_t i = 0; i < c->count; i++) {
            const seq_event_t *e = &c->events[i];
            w32(&o, e->tick);
            w32(&o, e->gate);
            w8(&o, e->status);
            w8(&o, e->d1);
            w8(&o, e->d2);
        }
        end(&o, r);
    }
    end(&o, c0);

    wtag(&o, "SECT");
    c0 = begin(&o);
    w16(&o, g->section_count);
    for (uint8_t s = 0; s < g->section_count; s++) {
        size_t r = begin(&o);
        w8(&o, g->sections[s].bars);
        w8(&o, g->sections[s].fill);
        wstr(&o, g->sections[s].name);
        w8(&o, g->part_count);
        for (uint8_t p = 0; p < g->part_count; p++) w16(&o, number[s][p]);
        w8(&o, g->sections[s].is_fill ? 1u : 0u);
        w8(&o, g->sections[s].kind);
        w8(&o, g->sections[s].next);
        end(&o, r);
    }
    end(&o, c0);

    wtag(&o, "CHAN");
    c0 = begin(&o);
    w16(&o, g->chain_count);
    w8(&o, g->chain_loop ? 1u : 0u);
    for (uint8_t i = 0; i < g->chain_count; i++) {
        w8(&o, g->chain[i].section);
        w8(&o, g->chain[i].repeats);
    }
    end(&o, c0);

    wtag(&o, "TEMP");
    c0 = begin(&o);
    w16(&o, g->tempo_count);
    for (uint8_t i = 0; i < g->tempo_count; i++) {
        w8(&o, g->tempos[i].step);
        w8(&o, g->tempos[i].pass);
        w8(&o, g->tempos[i].bar);
        w8(&o, g->tempos[i].beat);
        w16(&o, g->tempos[i].tempo_x100);
    }
    end(&o, c0);

    wtag(&o, "INIT");
    c0 = begin(&o);
    w16(&o, g->init_count);
    for (uint8_t i = 0; i < g->init_count; i++) {
        const seq_init_t *k = &g->inits[i];
        const uint8_t v[13] = { k->step, k->pass, k->bar, k->beat, k->part, k->volume, k->pan, k->reverb, k->chorus, k->sound, k->msb, k->lsb, k->program };
        size_t r = begin(&o);
        for (int b = 0; b < 13; b++) w8(&o, v[b]);
        wstr(&o, k->list);
        wstr(&o, k->sound_name);
        end(&o, r);
    }
    end(&o, c0);

    wtag(&o, "INST");
    c0 = begin(&o);
    w16(&o, n_used);
    for (uint8_t i = 0; i < n_used; i++) {
        size_t r = begin(&o);
        (void)project_instrument(used[i], &inst);
        wstr(&o, inst.def.name);
        w8(&o, inst.direct ? 1u : 0u);
        w8(&o, inst.def.zones);
        for (uint8_t z = 0; z < inst.def.zones; z++) {
            const route_zone_t *v = &inst.def.zone[z];
            wstr(&o, inst.out[z].key);
            wstr(&o, inst.out[z].name);
            w8(&o, v->channel);
            w8(&o, v->low);
            w8(&o, v->high);
            w8(&o, (uint8_t)v->transpose);
            w8(&o, v->sends);
        }
        end(&o, r);
    }
    end(&o, c0);

    wtag(&o, "HAND");
    c0 = begin(&o);
    write_hands(&o, set->hands, SEQ_HANDS);
    end(&o, c0);

    wtag(&o, "OTS1");
    c0 = begin(&o);
    w8(&o, set->set_link ? 1u : 0u);
    write_hands(&o, set->sets[0], PROJECT_SETS * SEQ_HANDS);
    end(&o, c0);

    wtag(&o, "HARM");
    c0 = begin(&o);
    w16(&o, g->part_count);
    for (uint8_t p = 0; p < g->part_count; p++) write_rule(&o, &g->parts[p].harm);
    w16(&o, g->rule_count);
    for (uint8_t i = 0; i < g->rule_count; i++) write_rule(&o, &g->rules[i]);
    w16(&o, g->section_count);
    for (uint8_t s = 0; s < g->section_count; s++) {
        size_t r = begin(&o);
        w8(&o, g->sections[s].harmony);
        w8(&o, g->sections[s].chord_root);
        w8(&o, g->sections[s].chord_type);
        w8(&o, g->part_count);
        for (uint8_t p = 0; p < g->part_count; p++) w8(&o, g->sections[s].rule[p]);
        end(&o, r);
    }
    end(&o, c0);

    wtag(&o, "CHRD");
    c0 = begin(&o);
    w16(&o, g->chord_count);
    for (uint16_t i = 0; i < g->chord_count; i++) {
        const seq_chord_change_t *k = &g->chords[i];
        const uint8_t v[7] = { k->step, k->pass, k->bar, k->beat, k->root, k->type, k->bass };
        for (int b = 0; b < 7; b++) w8(&o, v[b]);
    }
    end(&o, c0);

    wtag(&o, "CLIK");
    c0 = begin(&o);
    w8(&o, plays_on[g->part_count]);
    w8(&o, set->count_in);
    w8(&o, set->rec_click ? 1u : 0u);
    end(&o, c0);

    if (o.full) return 0u;
    size_t total = o.at;
    o.at = 12u;
    w32(&o, (uint32_t)(total - HEADER_BYTES));
    w32(&o, crc32(buf + HEADER_BYTES, total - HEADER_BYTES));
    return total;
}

/* ---- reading ------------------------------------------------------------------ */

/* A window into the file. Reading past its end gives zeros and sets bad. */
typedef struct { const uint8_t *p; size_t n; bool bad; } in_t;

static uint32_t r8(in_t *i)
{
    if (i->n == 0u) { i->bad = true; return 0u; }
    i->n--;
    return *i->p++;
}
static uint32_t r16(in_t *i) { uint32_t a = r8(i); return a | r8(i) << 8; }
static uint32_t r32(in_t *i) { uint32_t a = r16(i); return a | r16(i) << 16; }

/* A length and that many bytes as a window of their own. */
static in_t window(in_t *i)
{
    uint32_t n = r32(i);
    in_t w = { i->p, n, false };
    if (i->bad || n > i->n) {
        i->bad = true;
        w.n = 0u;
        w.bad = true;
        return w;
    }
    i->p += n;
    i->n -= n;
    return w;
}

static void rstr(in_t *i, char dst[PROJECT_NAME_BYTES])
{
    uint32_t n = r8(i), k = 0u;
    while (n--) {
        uint32_t c = r8(i);
        if (k < PROJECT_NAME_BYTES - 1u) dst[k++] = (char)(c < 0x20u ? ' ' : c);
    }
    dst[k] = 0;
}

static project_err_t read_song(in_t c, project_pool_t *m, project_settings_t *s)
{
    m->song.meter_num = (uint8_t)r8(&c);
    m->song.meter_den = (uint8_t)r8(&c);
    s->tempo_x100 = (uint16_t)r16(&c);
    s->switch_mode = r8(&c) ? SEQ_SWITCH_END : SEQ_SWITCH_BAR;
    s->click.enabled = r8(&c) != 0u;
    s->click.outputs = (uint8_t)(r8(&c) & (SEQ_CLICK_OUT_MIDI | SEQ_CLICK_OUT_AUDIO));
    s->click.audio_level = (uint8_t)(r8(&c) & 0x7Fu);
    s->click.port = (uint8_t)r8(&c);
    s->click.channel = (uint8_t)(r8(&c) & 0x0Fu);
    s->click.note_accent = (uint8_t)(r8(&c) & 0x7Fu);
    s->click.note_beat = (uint8_t)(r8(&c) & 0x7Fu);
    s->click.vel_accent = (uint8_t)(r8(&c) & 0x7Fu);
    s->click.vel_beat = (uint8_t)(r8(&c) & 0x7Fu);
    rstr(&c, m->name);
    m->song.name = m->name;
    if (c.bad || s->click.port >= 2u ||
        s->tempo_x100 < SEQ_TEMPO_MIN_X100 || s->tempo_x100 > SEQ_TEMPO_MAX_X100) return PROJECT_DAMAGED;
    return PROJECT_OK;
}

static project_err_t read_hands(in_t c, uint8_t parts, seq_hand_t *to, uint32_t max)
{
    uint32_t n = r16(&c);
    for (uint32_t i = 0; i < n && !c.bad; i++) {
        in_t r = window(&c);
        seq_hand_t h;
        h.part = (uint8_t)r8(&r);
        h.on = r8(&r) != 0u;
        h.octave = (int8_t)r8(&r);
        h.low = (uint8_t)r8(&r);
        h.high = (uint8_t)r8(&r);
        if (r.bad) return PROJECT_DAMAGED;
        if (i >= max || h.part == 0u || h.part > parts) continue;
        if (h.octave < -SEQ_HAND_OCTAVES || h.octave > SEQ_HAND_OCTAVES || h.low > h.high || h.high > 127u) return PROJECT_DAMAGED;
        to[i] = h;
    }
    return c.bad ? PROJECT_DAMAGED : PROJECT_OK;
}

static project_err_t read_sets(in_t c, uint8_t parts, project_settings_t *s)
{
    s->set_link = r8(&c) != 0u;
    return read_hands(c, parts, s->sets[0], PROJECT_SETS * SEQ_HANDS);
}

static project_err_t read_rule(in_t *c, seq_rule_t *k)
{
    in_t r = window(c);
    k->rule = (uint8_t)r8(&r);
    k->high_root = (uint8_t)r8(&r);
    k->low = (uint8_t)r8(&r);
    k->high = (uint8_t)r8(&r);
    k->held = (uint8_t)r8(&r);
    k->from_root = (uint8_t)r8(&r);
    k->from_type = (uint8_t)r8(&r);
    k->skip_hi = (uint8_t)r8(&r);
    k->skip_roots = (uint16_t)r16(&r);
    k->skip = r32(&r);
    return r.bad ? PROJECT_DAMAGED : PROJECT_OK;
}

/* after the parts and the sections */
static project_err_t read_harmony(in_t c, project_pool_t *m)
{
    uint32_t n = r16(&c);
    if (n > m->song.part_count) return PROJECT_DAMAGED;
    for (uint32_t p = 0; p < n; p++) if (read_rule(&c, &m->song.parts[p].harm) != PROJECT_OK) return PROJECT_DAMAGED;
    n = r16(&c);
    if (n > SEQ_MAX_RULES) return PROJECT_TOO_BIG;
    for (uint32_t i = 0; i < n; i++) if (read_rule(&c, &m->rules[i]) != PROJECT_OK) return PROJECT_DAMAGED;
    m->song.rules = m->rules;
    m->song.rule_count = (uint8_t)n;
    n = r16(&c);
    if (n > m->song.section_count) return PROJECT_DAMAGED;
    for (uint32_t s = 0; s < n; s++) {
        in_t r = window(&c);
        m->sections[s].harmony = (uint8_t)r8(&r);
        m->sections[s].chord_root = (uint8_t)r8(&r);
        m->sections[s].chord_type = (uint8_t)r8(&r);
        uint32_t parts = r8(&r);
        if (parts > m->song.part_count) return PROJECT_DAMAGED;
        for (uint32_t p = 0; p < parts; p++) m->sections[s].rule[p] = (uint8_t)r8(&r);
        if (r.bad) return PROJECT_DAMAGED;
    }
    return c.bad ? PROJECT_DAMAGED : PROJECT_OK;
}

static project_err_t read_parts(in_t c, project_pool_t *m)
{
    uint32_t n = r16(&c);
    if (n > SEQ_MAX_PARTS) return PROJECT_TOO_BIG;
    for (uint32_t p = 0; p < n; p++) {
        in_t r = window(&c);
        seq_part_t *part = &m->song.parts[p];
        part->port = (uint8_t)r8(&r);
        part->channel = (uint8_t)r8(&r);
        part->mute = r8(&r) != 0u;
        rstr(&r, m->part_name[p]);
        part->name = m->part_name[p];
        part->volume = part->pan = 0u;
        part->transpose = 0;
        part->reverb = part->chorus = part->sound = part->msb = part->lsb = part->program = 0u;
        part->list[0] = part->sound_name[0] = 0;
        part->quantize = 0u;
        part->swing = 0u;
        if (r.n > 0u) {
            part->volume = (uint8_t)r8(&r);
            part->pan = (uint8_t)r8(&r);
            part->transpose = (int8_t)r8(&r);
        }
        if (r.n > 0u) {
            char name[PROJECT_NAME_BYTES];
            part->reverb = (uint8_t)r8(&r);
            part->chorus = (uint8_t)r8(&r);
            part->sound = (uint8_t)r8(&r);
            part->msb = (uint8_t)r8(&r);
            part->lsb = (uint8_t)r8(&r);
            part->program = (uint8_t)r8(&r);
            rstr(&r, name);
            snprintf(part->list, sizeof part->list, "%.*s", (int)sizeof part->list - 1, name);
            rstr(&r, name);
            snprintf(part->sound_name, sizeof part->sound_name, "%.*s", (int)sizeof part->sound_name - 1, name);
        }
        if (r.n > 0u) {
            part->quantize = (uint16_t)r16(&r);
            part->swing = (uint8_t)r8(&r);
        }
        m->plays_on[p] = r.n > 0u ? (uint8_t)(r8(&r) - 1u) : SEQ_NONE;
        part->lock = r.n > 0u && r8(&r) != 0u;
        if (part->port > 1u) return PROJECT_DAMAGED;
        if (r.bad) return PROJECT_DAMAGED;
    }
    m->song.part_count = (uint8_t)n;
    return c.bad ? PROJECT_DAMAGED : PROJECT_OK;
}

static project_err_t read_clips(in_t c, project_pool_t *m, uint32_t *clips)
{
    uint32_t n = r16(&c), used = 0u;
    if (n > PROJECT_MAX_CLIPS) return PROJECT_TOO_BIG;
    for (uint32_t k = 0; k < n; k++) {
        in_t r = window(&c);
        seq_clip_t *clip = &m->clips[k];
        clip->length = r32(&r);
        clip->count = (uint16_t)r16(&r);
        clip->events = &m->events[used];
        if (r.bad || (uint32_t)clip->count * EVENT_BYTES > r.n) return PROJECT_DAMAGED;
        if (used + clip->count > PROJECT_MAX_EVENTS) return PROJECT_TOO_BIG;
        for (uint16_t i = 0; i < clip->count; i++) {
            seq_event_t *e = &m->events[used++];
            e->tick = r32(&r);
            e->gate = r32(&r);
            e->status = (uint8_t)r8(&r);
            e->d1 = (uint8_t)r8(&r);
            e->d2 = (uint8_t)r8(&r);
            if (e->status < 0x80u || e->d1 > 127u || e->d2 > 127u) return PROJECT_DAMAGED;
        }
    }
    *clips = n;
    return c.bad ? PROJECT_DAMAGED : PROJECT_OK;
}

static project_err_t read_sections(in_t c, project_pool_t *m, uint32_t clips)
{
    uint32_t n = r16(&c);
    if (n > SEQ_MAX_SECTIONS) return PROJECT_TOO_BIG;
    for (uint32_t s = 0; s < n; s++) {
        in_t r = window(&c);
        seq_section_t *sec = &m->sections[s];
        sec->bars = (uint8_t)r8(&r);
        sec->fill = (uint8_t)r8(&r);
        rstr(&r, m->section_name[s]);
        sec->name = m->section_name[s];
        uint32_t parts = r8(&r);
        if (parts > m->song.part_count) return PROJECT_DAMAGED;
        for (uint32_t p = 0; p < parts; p++) {
            uint32_t k = r16(&r);
            if (k != NO_CLIP && k >= clips) return PROJECT_DAMAGED;
            sec->pattern[p] = k == NO_CLIP ? NULL : &m->clips[k];
        }
        if (r.n > 0u) sec->is_fill = r8(&r) != 0u;
        if (r.n > 0u) { sec->kind = (uint8_t)r8(&r); sec->next = (uint8_t)r8(&r); }
        if (r.bad) return PROJECT_DAMAGED;
    }
    m->song.sections = m->sections;
    m->song.section_count = (uint8_t)n;
    return c.bad ? PROJECT_DAMAGED : PROJECT_OK;
}

static project_err_t read_chain(in_t c, project_pool_t *m)
{
    uint32_t n = r16(&c);
    if (n > SEQ_MAX_STEPS) return PROJECT_TOO_BIG;
    m->song.chain_loop = r8(&c) != 0u;
    for (uint32_t i = 0; i < n; i++) {
        m->chain[i].section = (uint8_t)r8(&c);
        m->chain[i].repeats = (uint8_t)r8(&c);
    }
    m->song.chain = m->chain;
    m->song.chain_count = (uint8_t)n;
    return c.bad ? PROJECT_DAMAGED : PROJECT_OK;
}

static project_err_t read_tempos(in_t c, project_pool_t *m)
{
    uint32_t n = r16(&c);
    if (n > SEQ_MAX_TEMPOS) return PROJECT_TOO_BIG;
    for (uint32_t i = 0; i < n; i++) {
        m->tempos[i].step = (uint8_t)r8(&c);
        m->tempos[i].pass = (uint8_t)r8(&c);
        m->tempos[i].bar = (uint8_t)r8(&c);
        m->tempos[i].beat = (uint8_t)r8(&c);
        m->tempos[i].tempo_x100 = (uint16_t)r16(&c);
    }
    m->song.tempos = m->tempos;
    m->song.tempo_count = (uint8_t)n;
    return c.bad ? PROJECT_DAMAGED : PROJECT_OK;
}

static project_err_t read_chords(in_t c, project_pool_t *m)
{
    uint32_t n = r16(&c);
    if (n > SEQ_MAX_CHORDS) return PROJECT_TOO_BIG;
    for (uint32_t i = 0; i < n; i++) {
        seq_chord_change_t *k = &m->chords[i];
        uint8_t *const v[7] = { &k->step, &k->pass, &k->bar, &k->beat, &k->root, &k->type, &k->bass };
        for (int b = 0; b < 7; b++) *v[b] = (uint8_t)r8(&c);
    }
    m->song.chords = m->chords;
    m->song.chord_count = (uint16_t)n;
    return c.bad ? PROJECT_DAMAGED : PROJECT_OK;
}

static project_err_t read_inits(in_t c, project_pool_t *m)
{
    uint32_t n = r16(&c);
    if (n > SEQ_MAX_INITS) return PROJECT_TOO_BIG;
    for (uint32_t i = 0; i < n; i++) {
        in_t r = window(&c);
        seq_init_t *k = &m->inits[i];
        uint8_t *const v[13] = { &k->step, &k->pass, &k->bar, &k->beat, &k->part, &k->volume, &k->pan, &k->reverb, &k->chorus, &k->sound, &k->msb, &k->lsb, &k->program };
        char name[PROJECT_NAME_BYTES];
        memset(k, 0, sizeof *k);
        for (int b = 0; b < 13; b++) *v[b] = (uint8_t)r8(&r);
        rstr(&r, name);
        snprintf(k->list, sizeof k->list, "%.*s", (int)sizeof k->list - 1, name);
        rstr(&r, name);
        snprintf(k->sound_name, sizeof k->sound_name, "%.*s", (int)sizeof k->sound_name - 1, name);
        if (r.bad) return PROJECT_DAMAGED;
    }
    m->song.inits = m->inits;
    m->song.init_count = (uint8_t)n;
    return c.bad ? PROJECT_DAMAGED : PROJECT_OK;
}

static project_err_t read_instruments(in_t c, project_pool_t *m)
{
    char name[PROJECT_NAME_BYTES];
    uint32_t n = r16(&c);
    if (n > SEQ_MAX_PARTS + 1u) return PROJECT_TOO_BIG;
    for (uint32_t i = 0; i < n; i++) {
        in_t r = window(&c);
        project_instrument_t *k = &m->instruments[i];
        memset(k, 0, sizeof *k);
        rstr(&r, name);
        snprintf(k->def.name, sizeof k->def.name, "%.*s", (int)sizeof k->def.name - 1, name);
        k->direct = r8(&r) != 0u;
        k->def.zones = (uint8_t)r8(&r);
        if (k->def.zones > ROUTE_ZONES || k->def.name[0] == 0) return PROJECT_DAMAGED;
        for (uint8_t z = 0; z < k->def.zones; z++) {
            route_zone_t *v = &k->def.zone[z];
            v->out = ROUTE_NO_OUT;
            rstr(&r, name);
            snprintf(k->out[z].key, sizeof k->out[z].key, "%s", name);
            rstr(&r, name);
            snprintf(k->out[z].name, sizeof k->out[z].name, "%.*s", (int)sizeof k->out[z].name - 1, name);
            v->channel = (uint8_t)r8(&r);
            v->low = (uint8_t)r8(&r);
            v->high = (uint8_t)r8(&r);
            v->transpose = (int8_t)r8(&r);
            v->sends = (uint8_t)r8(&r);
            if (v->channel > ROUTE_CH_PART || v->low > 127u || v->high > 127u || v->sends > ROUTE_NOTES) return PROJECT_DAMAGED;
        }
        if (r.bad) return PROJECT_DAMAGED;
    }
    m->instrument_count = (uint8_t)n;
    return c.bad ? PROJECT_DAMAGED : PROJECT_OK;
}

project_err_t project_read(const uint8_t *buf, size_t n, project_pool_t *m, project_settings_t *set)
{
    in_t f = { buf, n, false };
    in_t chunk[13];
    static const char tags[13][5] = { "SONG", "PART", "CLIP", "SECT", "CHAN", "TEMP", "INIT", "INST", "HAND", "HARM", "CHRD", "OTS1", "CLIK" };
    bool have[13] = { false };                          /* the last nine may be missing */
    project_settings_t s;
    uint32_t clips = 0u;

    if (n < HEADER_BYTES || memcmp(buf, magic, 8) != 0) return PROJECT_NOT_A_PROJECT;
    f.p += 8;
    f.n -= 8u;
    if (r16(&f) > PROJECT_VERSION) return PROJECT_TOO_NEW;
    (void)r16(&f);
    uint32_t len = r32(&f), crc = r32(&f);
    if (len != f.n || crc != crc32(f.p, f.n)) return PROJECT_DAMAGED;

    while (f.n > 0u) {
        if (f.n < 8u) return PROJECT_DAMAGED;
        const uint8_t *tag = f.p;
        f.p += 4;
        f.n -= 4u;
        in_t w = window(&f);
        if (f.bad) return PROJECT_DAMAGED;
        for (int i = 0; i < 13; i++) {
            if (memcmp(tag, tags[i], 4) == 0) { chunk[i] = w; have[i] = true; }
        }
    }
    if (!have[0] || !have[1] || !have[2] || !have[3]) return PROJECT_DAMAGED;

    memset(&m->song, 0, sizeof m->song);
    memset(m->sections, 0, sizeof m->sections);
    memset(&s, 0, sizeof s);
    project_err_t e = read_song(chunk[0], m, &s);
    if (e == PROJECT_OK) e = read_parts(chunk[1], m);
    if (e == PROJECT_OK) e = read_clips(chunk[2], m, &clips);
    if (e == PROJECT_OK) e = read_sections(chunk[3], m, clips);
    if (e == PROJECT_OK && have[4]) e = read_chain(chunk[4], m);
    if (e == PROJECT_OK && have[5]) e = read_tempos(chunk[5], m);
    if (e == PROJECT_OK && have[6]) e = read_inits(chunk[6], m);
    if (e == PROJECT_OK && have[8]) e = read_hands(chunk[8], m->song.part_count, s.hands, SEQ_HANDS);
    if (e == PROJECT_OK && have[11]) e = read_sets(chunk[11], m->song.part_count, &s);
    if (e == PROJECT_OK && have[9]) e = read_harmony(chunk[9], m);
    if (e == PROJECT_OK && have[10]) e = read_chords(chunk[10], m);
    m->instrument_count = 0u;
    m->click_on = SEQ_NONE;
    s.count_in = 1u;
    s.rec_click = true;
    if (e == PROJECT_OK && have[12]) {
        uint32_t on = r8(&chunk[12]);
        s.count_in = (uint8_t)r8(&chunk[12]);
        s.rec_click = r8(&chunk[12]) != 0u;
        s.click_set = true;
        if (chunk[12].bad || s.count_in > 2u) e = PROJECT_DAMAGED;
        if (on != 0u) m->click_on = (uint8_t)(on - 1u);
    }
    if (e == PROJECT_OK && have[7]) e = read_instruments(chunk[7], m);
    for (uint8_t p = 0; p < m->song.part_count && e == PROJECT_OK; p++) if (m->plays_on[p] >= m->instrument_count) m->plays_on[p] = SEQ_NONE;
    if (m->click_on >= m->instrument_count) m->click_on = SEQ_NONE;
    if (e == PROJECT_OK && seq_song_validate(&m->song, NULL) != SEQ_OK) e = PROJECT_DAMAGED;
    if (e == PROJECT_OK) *set = s;
    return e;
}

const char *project_err_text(project_err_t e)
{
    switch (e) {
    case PROJECT_OK:            return "OK";
    case PROJECT_NOT_A_PROJECT: return "not a project file";
    case PROJECT_TOO_NEW:       return "made by a newer version";
    case PROJECT_DAMAGED:       return "file is damaged";
    case PROJECT_TOO_BIG:       return "too big";
    }
    return "?";
}
