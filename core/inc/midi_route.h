/*
 * midi_route.h - logical instruments: what a part plays on, apart from where it
 * is plugged in.
 *
 * A part names an instrument. An instrument has zones; each zone is a physical
 * output (midi_out.h), a channel, a range of keys and a transposition. A message
 * of the part goes to every zone it fits in, e.g. drums: keys up to C1 to
 * channel 10 of one module, the rest two octaves lower to channel 1 of another.
 *
 * The engine calls all of this from its tick, except route_set().
 */
#ifndef MIDI_ROUTE_H
#define MIDI_ROUTE_H

#include <stdint.h>
#include <stdbool.h>
#include "seq_config.h"

#define ROUTE_ZONES       6u
#define ROUTE_NAME_BYTES  20u       /* with the terminating zero */
#define ROUTE_CH_PART     16u       /* the channel of the part */
#define ROUTE_NO_OUT      0xFFu

typedef enum { ROUTE_ALL = 0, ROUTE_NO_PROGRAM, ROUTE_NOTES } route_sends_t;    /* NO_PROGRAM: without the choice of a sound */

typedef struct {
    uint8_t out;                    /* 0..SEQ_MIDI_PORTS-1 or ROUTE_NO_OUT */
    uint8_t channel;                /* 0..15 or ROUTE_CH_PART */
    uint8_t low, high;              /* keys, both included */
    int8_t  transpose;              /* semitones, after the range */
    uint8_t sends;                  /* route_sends_t */
} route_zone_t;

typedef struct {
    char         name[ROUTE_NAME_BYTES];    /* "" = a free place */
    uint8_t      zones;
    route_zone_t zone[ROUTE_ZONES];
} route_instrument_t;

/* OUT-A and OUT-B, each an instrument of its own: 0 and 1. */
void route_init(void);
void route_direct(route_instrument_t *i, const char *name, uint8_t out);    /* one zone, all of the part */

/* Main loop: another table of SEQ_INSTRUMENTS, copied. The next tick takes it, all
 * notes end first. false = the one before still waits, try again. */
bool route_set(const route_instrument_t *table);
bool route_waiting(void);
void route_take(void);

/* One or more complete channel messages. false = no room in an output; nothing hangs then. */
bool route_put(uint8_t instrument, const uint8_t *data, uint16_t len);
bool route_put3(uint8_t instrument, uint8_t b0, uint8_t b1, uint8_t b2);
uint16_t route_pending(uint8_t instrument);     /* bytes that wait, of the fullest of its outputs */
void route_forget(void);                        /* all notes have been ended */

/* As midi_out_activity(), for what parts send to an instrument. */
uint8_t route_activity(uint8_t instrument, uint8_t channel);
uint8_t route_last_velocity(uint8_t instrument, uint8_t channel);

#endif /* MIDI_ROUTE_H */
