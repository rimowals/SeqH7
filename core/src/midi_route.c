/*
 * midi_route.c - see midi_route.h.
 */
#include "midi_route.h"
#include "midi_out.h"
#include <stdio.h>
#include <string.h>

static route_instrument_t tables[2][SEQ_INSTRUMENTS];
static const route_instrument_t *volatile now = tables[0];
static volatile bool waiting;

/* how often a note sounds: two instruments may play the same key of one output */
static uint8_t sounds[SEQ_MIDI_PORTS][16][128];
static volatile uint8_t activity[SEQ_INSTRUMENTS][16], last_vel[SEQ_INSTRUMENTS][16];

void route_direct(route_instrument_t *i, const char *name, uint8_t out)
{
    static const route_zone_t whole = { 0u, ROUTE_CH_PART, 0u, 127u, 0, ROUTE_ALL };
    memset(i, 0, sizeof *i);
    snprintf(i->name, sizeof i->name, "%s", name);
    i->zones = 1u;
    i->zone[0] = whole;
    i->zone[0].out = out;
}

void route_init(void)
{
    memset(tables, 0, sizeof tables);
    route_direct(&tables[0][0], "OUT-A", SEQ_PORT_OUT_A);
    route_direct(&tables[0][1], "OUT-B", SEQ_PORT_OUT_B);
    now = tables[0];
    waiting = false;
    route_forget();
}

bool route_set(const route_instrument_t *table)
{
    if (waiting) return false;
    memcpy(now == tables[0] ? tables[1] : tables[0], table, sizeof tables[0]);
    waiting = true;
    return true;
}

bool route_waiting(void) { return waiting; }

void route_take(void)
{
    now = now == tables[0] ? tables[1] : tables[0];
    waiting = false;
}

void route_forget(void) { memset(sounds, 0, sizeof sounds); }

static bool note_on(uint8_t out, uint8_t ch, uint8_t note, uint8_t vel)
{
    uint8_t *n = &sounds[out][ch][note];
    if (!midi_out_connected(out)) { *n = 0u; return true; }
    if (*n != 0u && !midi_out_put3(out, (uint8_t)(0x80u | ch), note, 0u)) return false;     /* never two note-ons in a row */
    if (!midi_out_put3(out, (uint8_t)(0x90u | ch), note, vel)) { *n = 0u; return false; }
    if (*n < 255u) (*n)++;
    return true;
}

static void note_off(uint8_t out, uint8_t ch, uint8_t note)
{
    uint8_t *n = &sounds[out][ch][note];
    if (*n > 1u) { (*n)--; return; }                /* another instrument still holds it */
    *n = 0u;
    (void)midi_out_put3(out, (uint8_t)(0x80u | ch), note, 0u);
}

/* One message to the zones. *played: a zone took the note. */
static bool message(const route_instrument_t *k, const uint8_t *d, uint16_t len, bool *played)
{
    uint8_t hi = d[0] & 0xF0u, ch = d[0] & 0x0Fu;
    bool ok = true;
    for (uint8_t i = 0; i < k->zones; i++) {
        const route_zone_t *z = &k->zone[i];
        if (z->out >= SEQ_MIDI_PORTS) continue;
        uint8_t to = z->channel < 16u ? z->channel : ch;
        if (hi <= 0xA0u) {                          /* of one key */
            int note = d[1] + z->transpose;
            if (d[1] < z->low || d[1] > z->high || note < 0 || note > 127) continue;
            if (hi == 0x90u && d[2] != 0u) {
                if (note_on(z->out, to, (uint8_t)note, d[2])) *played = true;
                else                                          ok = false;
            } else if (hi != 0xA0u) {
                note_off(z->out, to, (uint8_t)note);
            } else if (!midi_out_put3(z->out, (uint8_t)(hi | to), (uint8_t)note, d[2])) {
                ok = false;
            }
            continue;
        }
        if (z->sends == ROUTE_NOTES) continue;
        if (z->sends == ROUTE_NO_PROGRAM && (hi == 0xC0u || (hi == 0xB0u && (d[1] == 0u || d[1] == 32u)))) continue;
        uint8_t m[3] = { (uint8_t)(hi | to), d[1], len > 2u ? d[2] : 0u };
        if (!midi_out_put(z->out, m, len)) ok = false;
    }
    return ok;
}

bool route_put(uint8_t instrument, const uint8_t *data, uint16_t len)
{
    if (instrument >= SEQ_INSTRUMENTS) return false;
    const route_instrument_t *k = &now[instrument];
    bool ok = true, played = false;
    for (uint16_t i = 0; i < len; ) {
        uint8_t hi = data[i] & 0xF0u, ch = data[i] & 0x0Fu;
        uint16_t n = hi == 0xC0u || hi == 0xD0u ? 2u : 3u;
        if (hi < 0x80u || hi == 0xF0u || (uint16_t)(len - i) < n) return false;
        if (!message(k, &data[i], n, &played)) ok = false;
        bool on = hi == 0x90u && data[i + 2u] != 0u;
        if (on) last_vel[instrument][ch] = data[i + 2u];
        if (on || hi > 0x90u) activity[instrument][ch] = (uint8_t)(activity[instrument][ch] + 1u);
        i = (uint16_t)(i + n);
    }
    return ok || played;                            /* a note that sounds somewhere has to be ended */
}

bool route_put3(uint8_t instrument, uint8_t b0, uint8_t b1, uint8_t b2)
{
    const uint8_t m[3] = { b0, b1, b2 };
    return route_put(instrument, m, 3u);
}

uint16_t route_pending(uint8_t instrument)
{
    uint16_t most = 0u;
    if (instrument >= SEQ_INSTRUMENTS) return 0u;
    const route_instrument_t *k = &now[instrument];
    for (uint8_t i = 0; i < k->zones; i++) {
        uint16_t n = midi_out_pending(k->zone[i].out);
        if (n > most) most = n;
    }
    return most;
}

uint8_t route_activity(uint8_t i, uint8_t ch)      { return i < SEQ_INSTRUMENTS && ch < 16u ? activity[i][ch] : 0u; }
uint8_t route_last_velocity(uint8_t i, uint8_t ch) { return i < SEQ_INSTRUMENTS && ch < 16u ? last_vel[i][ch] : 0u; }
