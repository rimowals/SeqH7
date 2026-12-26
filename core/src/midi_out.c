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
static volatile bool connected[SEQ_MIDI_PORTS] = { true, true };
static volatile uint8_t activity[SEQ_MIDI_PORTS][16];
static volatile uint8_t last_vel[SEQ_MIDI_PORTS][16];

static void note_activity(uint8_t port, const uint8_t *data, uint16_t len)
{
    uint8_t s = data[0];
    if (s < 0x80u || s >= 0xF0u) {
        return;                             /* only channel messages */
    }
    uint8_t ch = s & 0x0Fu;
    if ((s & 0xF0u) == 0x90u && len >= 3u && data[2] != 0u) {
        last_vel[port][ch] = data[2];
    } else if ((s & 0xF0u) == 0x80u || (s & 0xF0u) == 0x90u) {
        return;                             /* note-off is not activity */
    }
    activity[port][ch] = (uint8_t)(activity[port][ch] + 1u);
}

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
        for (uint8_t c = 0; c < 16u; c++) {
            activity[i][c] = 0u;
            last_vel[i][c] = 0u;
        }
    }
}

void midi_out_connect(uint8_t port, bool on) { if (port >= 2u && port < SEQ_MIDI_PORTS) connected[port] = on; }
bool midi_out_connected(uint8_t port)        { return port < SEQ_MIDI_PORTS && connected[port]; }

bool midi_out_put(uint8_t port, const uint8_t *data, uint16_t len)
{
    if (port >= SEQ_MIDI_PORTS || len == 0u) {
        return false;
    }
    if (!connected[port]) return true;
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
    note_activity(port, data, len);
    kick(port);
    return true;
}

uint16_t midi_out_pending(uint8_t port)
{
    return port < SEQ_MIDI_PORTS ? (uint16_t)(ports[port].head - ports[port].tail) : 0u;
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

uint8_t midi_out_activity(uint8_t port, uint8_t channel)
{
    return (port < SEQ_MIDI_PORTS && channel < 16u) ? activity[port][channel] : 0u;
}

uint8_t midi_out_last_velocity(uint8_t port, uint8_t channel)
{
    return (port < SEQ_MIDI_PORTS && channel < 16u) ? last_vel[port][channel] : 0u;
}
