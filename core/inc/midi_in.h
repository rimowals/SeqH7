/*
 * midi_in.h - bytes of a MIDI cable to complete channel messages: running
 * status, real-time bytes in between, SysEx skipped. Portable C.
 */
#ifndef MIDI_IN_H
#define MIDI_IN_H

#include <stdint.h>
#include <stdbool.h>

typedef struct { uint8_t status, d1; bool second; } midi_parser_t;     /* zeros to start */

/* True when `byte` completes a message: m = status, data 1, data 2 (or 0). */
bool midi_parse(midi_parser_t *p, uint8_t byte, uint8_t m[3]);

#endif /* MIDI_IN_H */
