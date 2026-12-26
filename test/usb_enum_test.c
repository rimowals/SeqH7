/*
 * usb_enum_test.c - how TinyUSB (usbh.c with our changes, see lib/tinyusb/VERSION.txt, and hub.c) recognizes devices
 * behind hubs, on a model that answers control requests. A device that is silent must not keep out the others.
 * Visual C++ only (the cmake target usb_enum_test), as usb_driver_test.c.
 */
#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#pragma warning(disable : 4068 4100 4127 4132 4146 4189 4200 4214 4244 4245 4267 4310 4311 4312 4324 4456 4505 4701 4706 4996)
#define __GNUC__ 4
#define __attribute__(x)
#define __BYTE_ORDER__ 1
#define __ORDER_LITTLE_ENDIAN__ 1
static uint16_t __builtin_bswap16(uint16_t v)   { return (uint16_t)(v << 8 | v >> 8); }
static uint32_t __builtin_bswap32(uint32_t v)   { return v << 24 | (v & 0xFF00u) << 8 | (v >> 8 & 0xFF00u) | v >> 24; }
static int __builtin_clz(unsigned v)            { int n = 0; while (n < 32 && !(v & 0x80000000u >> n)) n++; return n; }

#define CFG_TUSB_MCU               OPT_MCU_STM32H7RS
#define CFG_TUSB_OS                OPT_OS_NONE
#define CFG_TUSB_RHPORT1_MODE      (OPT_MODE_HOST | OPT_MODE_HIGH_SPEED)
#define CFG_TUH_ENABLED            1
#define CFG_TUH_MAX_SPEED          OPT_MODE_HIGH_SPEED
#define CFG_TUH_HUB                3
#define CFG_TUH_DEVICE_MAX         6
#define CFG_TUH_ENUMERATION_BUFSIZE 256
#define CFG_TUH_CONTROL_PENDING_QUEUE_SZ 12
#define CFG_TUH_MIDI               2
#define CFG_TUH_MIDI_STREAM_API    0

#pragma pack(push, 1)
#include "tusb_option.h"
#include "common/tusb_common.h"
#include "host/hcd.h"
#include "host/usbh.h"
#include "host/usbh_pvt.h"
#include "host/hub.h"
#include "class/audio/audio.h"
#include "class/midi/midi.h"
#pragma pack(pop)
#include "tusb.c"
#include "common/tusb_fifo.c"
#include "host/usbh.c"
#undef HUB_DEBUG
#include "host/hub.c"
#undef DRIVER_NAME
#include "class/midi/midi_host.c"

static int failed;
#define CHECK(c, ...) do { if (!(c)) { failed++; printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

/* ---- the devices: a tree by number, 0 = nothing ---- */
typedef enum { WELL, SILENT, SLEEPY } mood_t;       /* SLEEPY: answers from the second reset on */
typedef struct { int hub; mood_t mood; int midi, got, zeros, longest; int up, port; int addr, resets, enabled; uint8_t change; bool changed, reset_done; } node_t;
static node_t node[16];
static int nodes;
static uint32_t ms;
uint32_t tusb_time_millis_api(void) { return ms; }

static struct { bool on; uint32_t at; hcd_event_t e; } later[32];
static void reply(uint32_t wait, uint8_t a, uint8_t ep, xfer_result_t r, uint32_t len)
{
    for (int i = 0; i < 32; i++) if (!later[i].on) {
        later[i].on = true; later[i].at = ms + wait;
        memset(&later[i].e, 0, sizeof later[i].e);
        later[i].e.rhport = 1; later[i].e.event_id = HCD_EVENT_XFER_COMPLETE; later[i].e.dev_addr = a;
        later[i].e.xfer_complete.ep_addr = ep; later[i].e.xfer_complete.result = r; later[i].e.xfer_complete.len = len;
        return;
    }
    CHECK(0, "too many transfers");
}

static node_t *at_addr(int a) { for (int i = 1; i <= nodes; i++) if (node[i].enabled && node[i].addr == a) return &node[i]; return NULL; }
static node_t *below(node_t *h, int port) { for (int i = 1; i <= nodes; i++) if (node[i].up == h - node && node[i].port == port) return &node[i]; return NULL; }

static tusb_control_request_t rq;
static uint8_t *status_buf[16];
static bool status_wait[16];

static void hub_events(void)
{
    for (int i = 1; i <= nodes; i++) if (status_wait[i]) {
        uint8_t m = 0;
        for (int p = 1; p <= node[i].hub; p++) { node_t *n = below(&node[i], p); if (n && (n->changed || n->reset_done)) m |= (uint8_t)(1u << p); }
        if (m) { status_wait[i] = false; *status_buf[i] = m; reply(1, (uint8_t)node[i].addr, 0x81, XFER_RESULT_SUCCESS, 1); }
    }
}

static uint32_t answer(node_t *n, uint8_t *b)
{
    static uint8_t d[64];
    uint32_t len = 0;
    memset(d, 0, sizeof d);
    if (rq.bmRequestType == 0x80 && rq.bRequest == TUSB_REQ_GET_DESCRIPTOR) {
        if (rq.wValue >> 8 == TUSB_DESC_DEVICE) {
            const uint8_t v[18] = { 18, 1, 0, 2, n->hub ? 9 : 0, 0, n->hub ? 1 : 0, 64, 0x34, 0x12, (uint8_t)(n - node), 0, 0, 1, 0, 0, 0, 1 };
            memcpy(d, v, len = 18);
        } else if (n->midi) {                   /* a MIDI device with short packets */
            const uint8_t p = (uint8_t)n->midi;
            const uint8_t v[46] = { 9, 2, 46, 0, 1, 1, 0, 0x80, 50, 9, 4, 0, 0, 2, 1, 3, 0, 0,
                                    9, 5, 2, 2, p, 0, 0, 0, 0, 5, 0x25, 1, 1, 1, 9, 5, 0x83, 2, p, 0, 0, 0, 0, 5, 0x25, 1, 1, 1 };
            memcpy(d, v, len = 46);
        } else {
            const uint8_t v[25] = { 9, 2, 25, 0, 1, 1, 0, 0x80, 50, 9, 4, 0, 0, 1, n->hub ? 9 : 0xFF, 0, 0, 0, 7, 5, 0x81, 3, 1, 0, 12 };
            memcpy(d, v, len = 25);
        }
    } else if (rq.bmRequestType == 0xA0) {
        const uint8_t v[9] = { 9, 0x29, (uint8_t)n->hub, 0, 0, 1, 0, 0, 0xFF };
        memcpy(d, v, len = 9);
    } else if (rq.bmRequestType == 0xA3) {
        node_t *c = below(n, rq.wIndex);
        if (c) { d[0] = (uint8_t)(1 | c->enabled << 1); d[1] = 1 | (c->hub ? 4 : 0); d[2] = (uint8_t)(c->changed | c->reset_done << 4); }
        len = 4;
    }
    if (len > rq.wLength) len = rq.wLength;
    if (b) memcpy(b, d, len);
    return len;
}

static void request(node_t *n)
{
    if (rq.bmRequestType == 0x00 && rq.bRequest == TUSB_REQ_SET_ADDRESS) n->addr = rq.wValue;
    if (rq.bmRequestType == 0x23) {
        node_t *c = below(n, rq.wIndex);
        if (!c) return;
        if (rq.bRequest == 3 && rq.wValue == HUB_FEATURE_PORT_RESET) { c->resets++; c->addr = 0; c->enabled = 1; c->reset_done = true; }
        if (rq.bRequest == 1 && rq.wValue == HUB_FEATURE_PORT_ENABLE) c->enabled = 0;
        if (rq.bRequest == 1 && rq.wValue == HUB_FEATURE_PORT_RESET_CHANGE) c->reset_done = false;
        if (rq.bRequest == 1 && rq.wValue == HUB_FEATURE_PORT_CONNECTION_CHANGE) c->changed = false;
    }
}

bool hcd_init(uint8_t r, const tusb_rhport_init_t *i) { return true; }
void hcd_int_handler(uint8_t r, bool i) { }
void hcd_int_enable(uint8_t r) { }
void hcd_int_disable(uint8_t r) { }
uint32_t hcd_frame_number(uint8_t r) { return ms; }
bool hcd_port_connect_status(uint8_t r) { return nodes > 0; }
void hcd_port_reset(uint8_t r) { }
void hcd_port_reset_end(uint8_t r) { node[1].enabled = 1; node[1].addr = 0; node[1].resets++; }
tusb_speed_t hcd_port_speed_get(uint8_t r) { return TUSB_SPEED_HIGH; }
void hcd_device_close(uint8_t r, uint8_t a) { }
bool hcd_edpt_open(uint8_t r, uint8_t a, tusb_desc_endpoint_t const *e) { return true; }
bool hcd_edpt_close(uint8_t r, uint8_t a, uint8_t e) { return true; }
bool hcd_edpt_abort_xfer(uint8_t r, uint8_t a, uint8_t e) { return true; }
bool hcd_edpt_clear_stall(uint8_t r, uint8_t a, uint8_t e) { return true; }

bool hcd_setup_send(uint8_t r, uint8_t a, uint8_t const s[8])
{
    memcpy(&rq, s, 8);
    reply(1, a, 0, at_addr(a) ? XFER_RESULT_SUCCESS : XFER_RESULT_FAILED, 8);
    return true;
}

bool hcd_edpt_xfer(uint8_t r, uint8_t a, uint8_t ep, uint8_t *b, uint16_t len)
{
    node_t *n = at_addr(a);
    if (n && ep == 0x81) { status_buf[n - node] = b; status_wait[n - node] = true; return true; }
    if (n && ep == 0x83) return true;                   /* plays nothing */
    if (n && ep == 0x02) {
        n->got += len; n->zeros += len == 0;
        if (len > n->longest) n->longest = len;
        reply(1, a, ep, XFER_RESULT_SUCCESS, len);
        return true;
    }
    bool mute = !n || n->mood == SILENT || (n->mood == SLEEPY && n->resets < 2);
    if (mute) { reply(a ? 2000 : 500, a, ep, XFER_RESULT_FAILED, 0); return true; }            /* as hcd_dwc2.c does now */
    uint32_t got = 0;
    if (len) got = answer(n, b); 
    reply(1, a, ep, XFER_RESULT_SUCCESS, got);
    if (!len) request(n);
    return true;
}

static int mounted;                                 /* bit n = device n is ready */
static void look(void)
{
    mounted = 0;
    for (int i = 0; i < CFG_TUH_DEVICE_MAX; i++) if (_usbh_devices[i].configured) mounted |= 1 << _usbh_devices[i].desc_device.idProduct;
}

static void run(uint32_t t)
{
    for (uint32_t end = ms + t; ms < end; ms++) {
        for (int i = 0; i < 32; i++) if (later[i].on && ms >= later[i].at) { later[i].on = false; hcd_event_handler(&later[i].e, true); }
        hub_events();
        if (tuh_task_event_ready()) tuh_task();
    }
    look();
}

static int add(int up, int port, int hub, mood_t m)
{
    node_t *n = &node[++nodes];
    memset(n, 0, sizeof *n);
    n->up = up; n->port = port; n->hub = hub; n->mood = m; n->changed = true;
    return nodes;
}

static void start(void) { hcd_event_device_attach(1, true); }
static void clear(void)
{
    if (nodes) { nodes = 0; memset(status_wait, 0, sizeof status_wait); memset(later, 0, sizeof later); hcd_event_device_remove(1, true); run(20000); }
    memset(node, 0, sizeof node); mounted = 0; tuh_enum_given_up = 0;
}

int main(void)
{
    const tusb_rhport_init_t rh = { .role = TUSB_ROLE_HOST, .speed = TUSB_SPEED_HIGH };
    CHECK(tuh_rhport_init(1, &rh), "init");

    int h = add(0, 0, 4, WELL), a = add(h, 1, 0, WELL), b = add(h, 2, 0, WELL);
    start(); run(3000);
    CHECK(mounted == (1 << a | 1 << b), "two devices: %x", mounted);

    clear();
    h = add(0, 0, 4, WELL); int h2 = add(h, 2, 4, WELL), s = add(h2, 3, 0, SILENT);
    a = add(h, 3, 0, WELL); b = add(h2, 4, 0, WELL);
    start(); run(15000);
    CHECK(mounted == (1 << a | 1 << b), "one is silent, the others are there: %x", mounted);
    CHECK(node[s].resets == 3 && tuh_enum_given_up == 1 && tuh_enum_given_up_bus.hub_port == 3, "%d resets, %d given up", node[s].resets, (int)tuh_enum_given_up);

    clear();
    h = add(0, 0, 4, WELL); s = add(h, 1, 0, SLEEPY); a = add(h, 2, 0, WELL);
    start(); run(8000);
    CHECK(mounted == (1 << s | 1 << a), "answers after the second reset: %x", mounted);
    CHECK(tuh_enum_given_up == 0, "not given up");

    clear();                                    /* a Ketron SD1000 takes 8 bytes in a packet, and no empty ones */
    h = add(0, 0, 4, WELL); a = add(h, 3, 0, WELL); node[a].midi = 8;
    start(); run(2000);
    CHECK(mounted == 1 << a && tuh_midi_mounted(0), "a MIDI device: %x", mounted);
    int all = 0;
    for (int notes = 1; notes <= 8; notes++) {
        for (int k = 0; k < notes; k++) { const uint8_t on[4] = { 9, 0x90, (uint8_t)(60 + k), 100 }; CHECK(tuh_midi_packet_write_n(0, on, 4) == 4, "full"); }
        tuh_midi_write_flush(0); run(50);
        all += 4 * notes;
        CHECK(node[a].got == all && node[a].longest <= 8, "chord of %d: %d of %d bytes, %d in one", notes, node[a].got, all, node[a].longest);
    }
    CHECK(node[a].zeros == 0, "%d empty packets", node[a].zeros);

    clear();                                    /* one hub too many */
    h = add(0, 0, 4, WELL); add(h, 1, 2, WELL); add(h, 2, 2, WELL); add(h, 3, 2, WELL); a = add(h, 4, 0, WELL);
    start(); run(15000);
    CHECK(mounted == 1 << a, "a hub too many: %x", mounted);

    clear();                                    /* unplugged while one is silent, and in again */
    h = add(0, 0, 4, WELL); add(h, 1, 0, SILENT); a = add(h, 2, 0, WELL);
    for (int t = 100; t < 6000; t += 370) {
        start(); run((uint32_t)t);
        int n = nodes;
        nodes = 0; memset(status_wait, 0, sizeof status_wait);
        hcd_event_device_remove(1, true); run(3000);
        nodes = n;
        for (int i = 1; i <= n; i++) { node[i].enabled = node[i].addr = 0; node[i].changed = true; node[i].reset_done = false; }
        CHECK(mounted == 0, "gone after %d ms: %x", t, mounted);
        start(); run(12000);
        CHECK(mounted == 1 << a, "in again after %d ms: %x", t, mounted);
        nodes = 0; memset(status_wait, 0, sizeof status_wait);
        hcd_event_device_remove(1, true); run(3000);
        nodes = n;
        for (int i = 1; i <= n; i++) { node[i].enabled = node[i].addr = 0; node[i].changed = true; node[i].reset_done = false; }
    }
    printf(failed ? "%d FAILURE(S)\n" : "ALL USB RECOGNITION TESTS PASSED\n", failed);
    return failed != 0;
}
