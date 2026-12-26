/*
 * usb_out.c - see usb_out.h.
 */
#include "usb_out.h"

static bool packet(uint8_t pkt[4], uint8_t cable, uint8_t cin, uint8_t a, uint8_t b, uint8_t c)
{
    pkt[0] = (uint8_t)(cable << 4 | cin);
    pkt[1] = a;
    pkt[2] = b;
    pkt[3] = c;
    return true;
}

static uint8_t length(uint8_t status)       /* bytes with the status */
{
    uint8_t hi = status & 0xF0u;
    if (hi == 0xC0u || hi == 0xD0u || status == 0xF1u || status == 0xF3u) return 2u;
    return status < 0xF0u || status == 0xF2u ? 3u : 1u;
}

bool usb_out_byte(usb_out_t *s, uint8_t cable, uint8_t b, uint8_t pkt[4])
{
    if (b >= 0xF8u) return packet(pkt, cable, 0x0Fu, b, 0u, 0u);        /* clock: also inside a message */
    if (b == 0xF7u) {
        if (!s->sysex) return false;
        s->data[s->have++] = b;
        for (uint8_t i = s->have; i < 3u; i++) s->data[i] = 0u;
        uint8_t cin = (uint8_t)(0x04u + s->have);
        s->sysex = false;
        s->have = 0u;
        return packet(pkt, cable, cin, s->data[0], s->data[1], s->data[2]);
    }
    if (b >= 0x80u) {
        s->sysex = b == 0xF0u;
        s->status = b;
        s->data[0] = b;
        s->have = 1u;
        if (s->sysex || length(b) > 1u) return false;
        s->status = s->have = 0u;
        return packet(pkt, cable, 0x05u, b, 0u, 0u);
    }
    if (s->sysex) {
        s->data[s->have++] = b;
        if (s->have < 3u) return false;
        s->have = 0u;
        return packet(pkt, cable, 0x04u, s->data[0], s->data[1], s->data[2]);
    }
    if (s->status == 0u) return false;
    if (s->have == 0u) { s->data[0] = s->status; s->have = 1u; }        /* running status */
    s->data[s->have++] = b;
    uint8_t n = length(s->status);
    if (s->have < n) return false;
    s->have = 0u;
    uint8_t cin = s->status < 0xF0u ? (uint8_t)(s->status >> 4) : n;    /* system: 2 or 3 bytes */
    if (s->status >= 0xF0u) s->status = 0u;
    return packet(pkt, cable, cin, s->data[0], s->data[1], n == 3u ? s->data[2] : 0u);
}
