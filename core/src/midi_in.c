/*
 * midi_in.c - see midi_in.h.
 */
#include "midi_in.h"

bool midi_parse(midi_parser_t *p, uint8_t byte, uint8_t m[3])
{
    if (byte >= 0xF8u) return false;                /* clock, active sensing: anywhere */
    if (byte >= 0x80u) {
        p->status = byte < 0xF0u ? byte : 0u;       /* SysEx and system common end running status */
        p->second = false;
        return false;
    }
    if (p->status == 0u) return false;
    uint8_t hi = p->status & 0xF0u;
    if (hi != 0xC0u && hi != 0xD0u && !p->second) {
        p->d1 = byte;
        p->second = true;
        return false;
    }
    m[0] = p->status;
    m[1] = p->second ? p->d1 : byte;
    m[2] = p->second ? byte : 0u;
    p->second = false;
    return true;
}
