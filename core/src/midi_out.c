/*
 * midi_out.c - per-port ring buffer feeding an asynchronous transmitter.
 */
#include "midi_out.h"
#include "seq_config.h"
#include "seq_port.h"

#define MASK (SEQ_MIDI_TXBUF - 1u)

typedef struct {
    uint8_t           buf[SEQ_MIDI_TXBUF];
    volatile uint16_t head;     /* write index (free-running)          */
    volatile uint16_t tail;     /* read index (free-running)           */
    volatile uint16_t inflight; /* bytes handed to the transmitter     */
    uint32_t          dropped;
} midi_port_t;

static midi_port_t ports[SEQ_MIDI_PORTS];

static void kick(uint8_t port)
{
    midi_port_t *p = &ports[port];
    if (p->inflight != 0u) {
        return;                         /* transmitter busy */
    }
    uint16_t used = (uint16_t)(p->head - p->tail);
    if (used == 0u) {
        return;
    }
    uint16_t start = (uint16_t)(p->tail & MASK);
    uint16_t contiguous = (uint16_t)(SEQ_MIDI_TXBUF - start);
    uint16_t n = (used < contiguous) ? used : contiguous;
    p->inflight = n;
    seq_port_midi_tx(port, &p->buf[start], n);
}

void midi_out_init(void)
{
    for (uint8_t i = 0; i < SEQ_MIDI_PORTS; i++) {
        ports[i].head = ports[i].tail = ports[i].inflight = 0u;
        ports[i].dropped = 0u;
    }
}

bool midi_out_put(uint8_t port, const uint8_t *data, uint16_t len)
{
    if (port >= SEQ_MIDI_PORTS || len == 0u) {
        return false;
    }
    midi_port_t *p = &ports[port];
    uint16_t used = (uint16_t)(p->head - p->tail);
    if ((uint16_t)(SEQ_MIDI_TXBUF - used) < len) {
        p->dropped += len;
        return false;
    }
    for (uint16_t i = 0; i < len; i++) {
        p->buf[(uint16_t)(p->head + i) & MASK] = data[i];
    }
    p->head = (uint16_t)(p->head + len);
    kick(port);
    return true;
}

bool midi_out_put1(uint8_t port, uint8_t b0)
{
    return midi_out_put(port, &b0, 1u);
}

bool midi_out_put3(uint8_t port, uint8_t b0, uint8_t b1, uint8_t b2)
{
    uint8_t m[3] = { b0, b1, b2 };
    return midi_out_put(port, m, 3u);
}

void midi_out_tx_done(uint8_t port)
{
    if (port >= SEQ_MIDI_PORTS) {
        return;
    }
    midi_port_t *p = &ports[port];
    p->tail = (uint16_t)(p->tail + p->inflight);
    p->inflight = 0u;
    kick(port);
}

uint32_t midi_out_dropped(uint8_t port)
{
    return (port < SEQ_MIDI_PORTS) ? ports[port].dropped : 0u;
}
