/*
 * usb_in.c - see usb_in.h. Each queue has one writer (its interrupt) and one reader (the main loop).
 */
#include "usb_in.h"
#include "app.h"
#include "inputs.h"
#include "mapping.h"
#include "seq_engine.h"

#define MAIN  0u                    /* sources of seq_engine_input() */
#define DIN   1u
#define USB   2u
#define QUEUE 256u
#define ROOM  32u                   /* of it kept free of packets: devices that come and go are never lost */

typedef enum { PACKET, COMMAND, KEY, MAP, ATTACH, DETACH } kind_t;
typedef struct {
    uint8_t         kind, idx, pkt[4];
    usb_in_device_t from;
    ctl_cmd_t       cmd;
    ctl_midi_map_t  map;
    uint32_t        at;
} item_t;

static volatile item_t   queue[QUEUE];
static volatile uint32_t head, tail;                /* free-running */
static uint32_t          behind[USB_IN_DEVICES];    /* the last packet of a device in the queue is before this */
static device_info_t     info[USB_IN_DEVICES];

#define DIN_QUEUE 128u
static volatile struct { uint8_t m[3]; } din[DIN_QUEUE];        /* learned controls, and what came after them */
static volatile uint32_t din_head, din_tail;        /* free-running */
static const mapping_source_t din_from = { 0u, MAPPING_DIN_PID, 0u };

void usb_in_din(uint8_t status, uint8_t d1, uint8_t d2)
{
    uint32_t n = din_head - din_tail;
    if (n == 0u && !mapping_wants(&din_from, status, d1)) {
        seq_engine_input_of(DIN, SEQ_DEVICE_DIN, status, d1, d2);
        return;
    }
    if (n >= DIN_QUEUE) return;
    din[din_head % DIN_QUEUE].m[0] = status;
    din[din_head % DIN_QUEUE].m[1] = d1;
    din[din_head % DIN_QUEUE].m[2] = d2;
    din_head = din_head + 1u;
}

static void din_poll(void)
{
    for (uint32_t n = din_head - din_tail; n > 0u; n--) {
        const uint8_t m[3] = { din[din_tail % DIN_QUEUE].m[0], din[din_tail % DIN_QUEUE].m[1], din[din_tail % DIN_QUEUE].m[2] };
        if (!app_midi(din_from.vid, din_from.pid, din_from.port, m[0], m[1], m[2])) seq_engine_input_of(MAIN, SEQ_DEVICE_DIN, m[0], m[1], m[2]);
        din_tail = din_tail + 1u;
    }
}

static bool put(const item_t *it)
{
    if (head - tail >= (it->kind == PACKET ? QUEUE - ROOM : QUEUE)) return false;
    queue[head % QUEUE] = *it;
    head = head + 1u;
    return true;
}

static bool plays(const usb_in_device_t *d, const uint8_t *p)
{
    const mapping_source_t from = { d->vid, d->pid, (uint8_t)(p[0] >> 4) };
    uint8_t cin = p[0] & 0x0Fu;
    if (cin < 0x8u || cin > 0xEu || mapping_wants(&from, p[1], p[2])) return false;
    return d->oxygen ? ctl_oxygen_plays(p) : cin != 0xBu || d->keys;
}

void usb_in_packet(uint8_t idx, const usb_in_device_t *d, const uint8_t pkt[4], uint32_t now)
{
    if (idx >= USB_IN_DEVICES) return;
    bool waits = (int32_t)(behind[idx] - tail) > 0;         /* a key let go never overtakes the key pressed */
    if (!waits && plays(d, pkt)) {
        seq_engine_input_of(USB, (uint8_t)(SEQ_DEVICE_USB + idx), pkt[1], pkt[2], pkt[3]);
        return;
    }
    item_t it = { .kind = PACKET, .idx = idx, .pkt = { pkt[0], pkt[1], pkt[2], pkt[3] }, .from = *d, .at = now };
    if (put(&it)) behind[idx] = head;
}

void usb_in_command(const ctl_cmd_t *c)
{
    item_t it = { .kind = COMMAND, .cmd = *c };
    (void)put(&it);
}

void usb_in_key(uint8_t usage, uint8_t modifiers)
{
    item_t it = { .kind = KEY, .pkt = { usage, modifiers } };
    (void)put(&it);
}

void usb_in_attach(uint8_t idx, const device_info_t *d)
{
    item_t it = { .kind = ATTACH, .idx = idx };
    if (idx >= USB_IN_DEVICES) return;
    info[idx] = *d;
    (void)put(&it);
}

void usb_in_detach(uint8_t idx)
{
    item_t it = { .kind = DETACH, .idx = idx };
    if (idx < USB_IN_DEVICES) (void)put(&it);
}

void usb_in_map(ctl_midi_map_t map)
{
    item_t it = { .kind = MAP, .map = map };
    (void)put(&it);
}

static void packet(const item_t *it)
{
    const uint8_t *p = it->pkt;
    uint8_t cin = p[0] & 0x0Fu;
    bool channel = cin >= 0x8u && cin <= 0xEu;
    ctl_cmd_t c;
    if (channel && app_midi(it->from.vid, it->from.pid, p[0] >> 4, p[1], p[2], p[3])) return;     /* MIDI learn */
    if (it->from.oxygen) {
        switch (ctl_from_oxygen(p, it->at, &c)) {
        case CTL_OX_COMMAND: app_command(&c); break;
        case CTL_OX_KEYS:    seq_engine_input_of(MAIN, (uint8_t)(SEQ_DEVICE_USB + it->idx), p[1], p[2], p[3]); break;
        default:             break;
        }
    } else if (channel && (cin != 0xBu || it->from.keys)) {
        seq_engine_input_of(MAIN, (uint8_t)(SEQ_DEVICE_USB + it->idx), p[1], p[2], p[3]);
    } else if (channel && ctl_from_midi(p[1], p[2], p[3], it->at, &c)) {
        app_command(&c);
    }
}

void usb_in_poll(void)
{
    din_poll();
    for (uint32_t n = head - tail; n > 0u; n--) {           /* what comes meanwhile waits for the next pass */
        item_t it = queue[tail % QUEUE];
        switch ((kind_t)it.kind) {
        case PACKET:  packet(&it); break;
        case COMMAND: app_command(&it.cmd); break;
        case KEY:     app_key(it.pkt[0], it.pkt[1]); break;
        case ATTACH:  devices_attach(it.idx, &info[it.idx]); inputs_attach(it.idx, &info[it.idx]); break;
        case DETACH:  devices_detach(it.idx); inputs_detach(it.idx); break;
        case MAP:     ctl_set_midi_map(it.map); break;
        }
        tail = tail + 1u;
    }
}
