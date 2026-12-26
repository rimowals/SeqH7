/*
 * usb_driver_test.c - the host driver of TinyUSB (hcd_dwc2.c with our changes, see lib/tinyusb/VERSION.txt)
 * on a small model of the USB core, a high speed hub and full speed MIDI devices behind it.
 *
 * It counts interrupts: a device that has nothing, takes nothing or does not answer must not keep the CPU busy,
 * and must go on when it is well again. The model knows only what the driver uses in slave mode.
 * Visual C++ only (the cmake target usb_driver_test), GCC words are defined away.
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
static int __builtin_clz(unsigned v)            { int n = 0; while (n < 32 && !(v & 0x80000000u >> n)) n++; return n; }
static uint16_t __builtin_bswap16(uint16_t v)   { return (uint16_t)(v << 8 | v >> 8); }
static uint32_t __builtin_bswap32(uint32_t v)   { return v << 24 | (v & 0xFF00u) << 8 | (v >> 8 & 0xFF00u) | v >> 24; }

#define CFG_TUSB_MCU               OPT_MCU_STM32H7RS
#define CFG_TUSB_OS                OPT_OS_NONE
#define CFG_TUSB_RHPORT1_MODE      (OPT_MODE_HOST | OPT_MODE_HIGH_SPEED)
#define CFG_TUH_ENABLED            1
#define CFG_TUH_MAX_SPEED          OPT_MODE_HIGH_SPEED
#define CFG_TUH_HUB                1
#define CFG_TUH_DEVICE_MAX         8
#define CFG_TUH_MIDI               8
#define CFG_TUH_DWC2_ENDPOINT_MAX  40
#ifndef OLD
#define CFG_TUH_DWC2_BULK_NAK_UFRAMES 8
#endif

#pragma pack(push, 1)                           /* TU_ATTR_PACKED does nothing here */
#include "tusb_option.h"
#include "common/tusb_common.h"
#include "host/hcd.h"
#include "host/usbh.h"
#pragma pack(pop)
#include "portable/synopsys/dwc2/dwc2_type.h"

/* in place of dwc2_common.h */
#define TUSB_DWC2_COMMON_H
static dwc2_regs_t regs;
static const struct { uint32_t ep_fifo_size; } _dwc2_controller[2] = { { 4096 }, { 4096 } };
static void dwc2_clock_init(uint8_t r, tusb_role_t role) { (void)r; (void)role; }
#define dwc2_stm32_gccfg_cfg(...) (void)0
static dwc2_regs_t *DWC2_REG(uint8_t rhport) { (void)rhport; return &regs; }
static void dwc2_int_set(uint8_t rhport, tusb_role_t role, bool on) { (void)rhport; (void)role; (void)on; }
static bool dwc2_core_is_highspeed_phy(dwc2_regs_t *d, bool hs) { (void)d; return hs; }
static bool dwc2_core_init(uint8_t r, bool hs, bool dma) { (void)r; (void)hs; (void)dma; return true; }
static void dwc2_core_deinit(uint8_t r) { (void)r; }
static void dfifo_flush_tx(dwc2_regs_t *d, uint8_t n) { (void)d; (void)n; }
static void dfifo_flush_rx(dwc2_regs_t *d) { (void)d; }
#include "portable/synopsys/dwc2/hcd_dwc2.c"

/* ---- devices ---- */

typedef enum { WELL, BUSY, DEAD, STALLS } mood_t;
typedef struct { mood_t mood; int got; int gives; int left; int toggle_out, toggle_in, lost; } dev_t;
static dev_t dev[9];                            /* by address; 1..8 */
static int   done_out[9], done_in[9], in_len[9];
static int   failed;
static long  irqs;

#define CHECK(c, ...) do { if (!(c)) { failed++; printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

bool tuh_bus_info_get(uint8_t daddr, tuh_bus_info_t *b)
{
    memset(b, 0, sizeof *b);
    b->rhport = 1; b->hub_addr = 9; b->hub_port = daddr; b->speed = TUSB_SPEED_FULL;
    return true;
}

static uint8_t buf_in[9][64], buf_out[9][64];
static int done_control, control_result;

void hcd_event_handler(hcd_event_t const *e, bool in_isr)
{
    (void)in_isr;
    if (e->event_id != HCD_EVENT_XFER_COMPLETE) return;
    int d = e->dev_addr;
    if ((e->xfer_complete.ep_addr & 0x7F) == 0) { done_control++; control_result = e->xfer_complete.result; return; }
    if (e->xfer_complete.ep_addr & 0x80) {
        done_in[d]++;
        in_len[d] += (int)e->xfer_complete.len;
        hcd_edpt_xfer(1, (uint8_t)d, 0x81, buf_in[d], 64);       /* as midi_host.c does */
    } else {
        done_out[d]++;
    }
}

void tu_hwfifo_write(volatile void *f, const uint8_t *src, uint16_t len, const tu_hwfifo_access_t *m) { (void)f; (void)src; (void)len; (void)m; }
void tu_hwfifo_read(const volatile void *f, uint8_t *dst, uint16_t len, const tu_hwfifo_access_t *m)   { (void)f; (void)m; memset(dst, 0x5A, len); }

/* ---- the core and the hub; one step = 2 us ---- */

static struct { int state; int ready; int answer; int len; } tt[16];       /* the hub: 0 nothing, 1 on its way */
static uint32_t pend[16];
static int  halting[16];
static long now;
uint32_t tusb_time_millis_api(void) { return (uint32_t)(now / 500); }
enum { A_ACK, A_NAK, A_STALL, A_NONE };

static void irq(void)
{
    regs.haint = 0;
    for (int c = 0; c < 16; c++) { regs.channel[c].hcint = pend[c]; if (pend[c] & regs.channel[c].hcintmsk && (regs.haintmsk >> c & 1)) regs.haint |= 1u << c; }
    regs.gintsts &= ~GINTSTS_HCINT;
    if (regs.haint) regs.gintsts |= GINTSTS_HCINT;
    regs.gintsts |= GINTSTS_NPTX_FIFO_EMPTY;
    if (!(regs.gintsts & regs.gintmsk)) return;
    uint32_t mine = regs.haint;
    irqs++;
    for (int c = 0; c < 16; c++) if (mine >> c & 1) pend[c] = 0;            /* the driver clears what it read */
    hcd_int_handler(1, true);
    regs.gintsts = 0;
}

static void step(void)
{
    now++;
    if (now % 62 == 0) { regs.hfnum++; regs.gintsts |= GINTSTS_SOF; }
    for (int c = 0; c < 16; c++) {
        dwc2_channel_t *ch = &regs.channel[c];
        dwc2_channel_char_t cc = { .value = ch->hcchar };
        dwc2_channel_split_t sp = { .value = ch->hcsplt };
        dwc2_channel_tsize_t ts = { .value = ch->hctsiz };
        if (halting[c]) { halting[c] = 0; pend[c] |= HCINT_HALTED; continue; }
        if (!(ch->hcchar & HCCHAR_CHENA)) continue;
        if (ch->hcchar & HCCHAR_CHDIS) { ch->hcchar &= ~(HCCHAR_CHENA | HCCHAR_CHDIS); halting[c] = 1; continue; }
        dev_t *d = &dev[cc.dev_addr];
        bool out = cc.ep_dir == TUSB_DIR_OUT;
        hcd_xfer_t *x = &_hcd_data.xfer[c];
        if (!sp.split_compl) {
            if (out && x->fifo_bytes == 0) continue;                        /* waits for its data */
            ch->hcchar &= ~HCCHAR_CHENA;
            int data = ts.pid == HCTSIZ_PID_DATA1;
            tt[c].state = 1;
            tt[c].ready = (int)now + (out ? 8 + ts.xfer_size / 2 : 8);
            tt[c].len = 0;
            if (d->mood == DEAD)        tt[c].answer = A_NONE;
            else if (d->mood == STALLS) tt[c].answer = A_STALL;
            else if (out) {
                tt[c].answer = d->mood == BUSY ? A_NAK : A_ACK;
                if (d->mood == WELL) { if (data == d->toggle_out) { d->got += (int)ts.xfer_size; d->toggle_out ^= 1; } else d->lost++; }
            } else {
                tt[c].answer = d->gives > 0 ? A_ACK : A_NAK;
                if (d->gives > 0) { if (data != d->toggle_in) d->lost++; tt[c].len = d->gives; d->gives = 0; d->toggle_in ^= 1; }
            }
            pend[c] |= HCINT_ACK;
        } else {
            ch->hcchar &= ~HCCHAR_CHENA;
            if (!tt[c].state || now < tt[c].ready) { pend[c] |= HCINT_NYET; continue; }        /* a hub that lost it says so for ever */
            tt[c].state = 0;
            if (tt[c].answer == A_ACK) {
                if (!out) {
                    x->xferred_bytes += (uint16_t)tt[c].len;               /* as handle_rxflvl_irq() */
                    x->fifo_bytes = (uint16_t)tt[c].len;
                }
                ts.packet_count = 0;
                ts.pid ^= 2u;
                ch->hctsiz = ts.value;
                pend[c] |= HCINT_XFER_COMPLETE | HCINT_ACK;
            } else pend[c] |= tt[c].answer == A_NAK ? HCINT_NAK : tt[c].answer == A_STALL ? HCINT_STALL : HCINT_XACT_ERR;
        }
    }
    for (int k = 0; k < 4; k++) irq();
}

static long run_ms(int ms) { long a = irqs; for (long n = 0; n < 500L * ms; n++) step(); return (irqs - a) / ms; }

static void plug(int d)
{
    tusb_desc_endpoint_t e = { .bLength = 7, .bDescriptorType = TUSB_DESC_ENDPOINT, .bEndpointAddress = 0x81, .wMaxPacketSize = 64 };
    e.bmAttributes.xfer = TUSB_XFER_BULK;
    memset(&dev[d], 0, sizeof dev[d]);
    done_in[d] = done_out[d] = in_len[d] = 0;
    hcd_edpt_open(1, (uint8_t)d, &e);
    e.bEndpointAddress = 0x02;
    hcd_edpt_open(1, (uint8_t)d, &e);
    hcd_edpt_xfer(1, (uint8_t)d, 0x81, buf_in[d], 64);
}

static void fresh(int devices)
{
    memset(&_hcd_data, 0, sizeof _hcd_data); memset(&regs, 0, sizeof regs); memset(tt, 0, sizeof tt); memset(pend, 0, sizeof pend); memset(halting, 0, sizeof halting);
    regs.ghwcfg2 = 15u << 14;
    regs.hnptxsts = 8u << 16 | 0x200u;
    regs.hptxsts = 8u << 16 | 0x200u;
    regs.gintmsk = GINTMSK_HCIM;
    for (int d = 1; d <= devices; d++) plug(d);
}

static void out(int d, int n) { CHECK(hcd_edpt_xfer(1, (uint8_t)d, 0x02, buf_out[d], (uint16_t)n), "device %d: cannot send", d); }

int main(void)
{
#ifdef OLD
    const long calm = 1000000;                  /* the original: only shows the numbers */
#else
    const long calm = 120;                      /* interrupts in a ms, 8 of them are SOF */
#endif
    long n;
    fresh(4);
    n = run_ms(200); printf("4 idle devices:       %5ld interrupts per ms\n", n); CHECK(n < calm, "idle");
    out(1, 12); run_ms(5); CHECK(dev[1].got == 12 && done_out[1] == 1, "sent %d", dev[1].got);
    for (int k = 0; k < 9; k++) { dev[2].gives = 8; run_ms(3); }
    CHECK(in_len[2] == 72 && dev[2].lost == 0, "received %d, %d lost", in_len[2], dev[2].lost);

    fresh(2); dev[1].mood = BUSY; out(1, 48);
    n = run_ms(200); printf("takes nothing:        %5ld interrupts per ms\n", n); CHECK(n < calm, "busy");
    CHECK(done_out[1] == 0, "waits");
    dev[1].mood = WELL; run_ms(5); CHECK(dev[1].got == 48 && done_out[1] == 1, "went on: %d", dev[1].got);
    out(1, 8); out(2, 8); run_ms(5); CHECK(dev[1].got == 56 && dev[2].got == 8 && !dev[1].lost, "and plays");

    fresh(2); run_ms(5); dev[1].mood = DEAD; out(1, 16);
    n = run_ms(200); printf("does not answer:      %5ld interrupts per ms\n", n); CHECK(n < calm, "dead");
#ifndef OLD
    CHECK(done_out[1] == 1, "given up: %d", done_out[1]);
    dev[1].mood = WELL; run_ms(5); out(1, 16); dev[1].gives = 4; run_ms(5);
    CHECK(dev[1].got == 16 && in_len[1] == 4 && !dev[1].lost, "alive again: %d %d", dev[1].got, in_len[1]);
#endif

    fresh(2); run_ms(5); dev[1].mood = STALLS; out(1, 16);
    n = run_ms(200); printf("answers STALL:        %5ld interrupts per ms\n", n); CHECK(n < calm, "stall");
#ifndef OLD
    uint8_t at = 0, da = 0, ep = 0;
    int cleared = 0;
    dev[1].mood = WELL; dev[1].toggle_in = dev[1].toggle_out = 0;       /* CLEAR_FEATURE */
    while (hcd_dwc2_stalled(&at, &da, &ep)) { CHECK(da == 1, "device %d", da); hcd_dwc2_resume(1, da, ep); cleared++; }
    dev[1].gives = 8; run_ms(5);
    CHECK(cleared == 2 && dev[1].got == 16 && done_out[1] == 1 && in_len[1] == 8 && !dev[1].lost, "%d cleared, %d sent, %d received", cleared, dev[1].got, in_len[1]);
#endif

    /* the hub forgets what it was asked */
    fresh(1); out(1, 16);
    for (int k = 0; k < 6; k++) { step(); memset(tt, 0, sizeof tt); }
    n = run_ms(200); printf("lost in the hub:      %5ld interrupts per ms\n", n); CHECK(n < calm, "lost");
#ifndef OLD
    CHECK(done_out[1] == 1, "sent anew");
    dev[1].gives = 4; run_ms(20); CHECK(in_len[1] == 4, "received");
#endif

    /* asked for its descriptor, a device says NAK for ever; so does a hub that forgets */
#ifndef OLD
    for (int k = 0; k < 2; k++) {
        static const uint8_t setup[8] = { 0x80, 6, 0, 1, 0, 0, 8, 0 };
        tusb_desc_endpoint_t e = { .bLength = 7, .bDescriptorType = TUSB_DESC_ENDPOINT, .bEndpointAddress = 0, .wMaxPacketSize = 8 };
        fresh(1); done_control = 0;
        hcd_edpt_open(1, 2, &e);
        hcd_setup_send(1, 2, setup); run_ms(5);
        CHECK(done_control == 1 && control_result == XFER_RESULT_SUCCESS, "setup: %d", done_control);
        hcd_edpt_xfer(1, 2, 0x80, buf_in[2], 8);
        for (int m = 0; m < 1900; m++) { run_ms(1); if (k) memset(tt, 0, sizeof tt); }
        CHECK(done_control == 1, "too early");
        run_ms(200);
        CHECK(done_control == 2 && control_result == XFER_RESULT_FAILED, "a silent device keeps the control pipe: %d", done_control);
        hcd_setup_send(1, 2, setup); run_ms(5); hcd_edpt_xfer(1, 2, 0x80, buf_in[2], 8); run_ms(5);
        dev[2].gives = 8; dev[2].toggle_in = 1; run_ms(5);
        CHECK(done_control == 4 && control_result == XFER_RESULT_SUCCESS, "and answers later: %d", done_control);
    }
#endif

    /* everything changes at random, then all are well: all goes through */
#ifndef OLD
    uint32_t seed = 7;
    fresh(8);
    for (int k = 0; k < 3000; k++) {
        seed = seed * 1103515245u + 12345u;
        int d = 1 + (int)(seed >> 16) % 8;
        switch (seed >> 20 & 7) {
        case 0: dev[d].mood = BUSY; break;
        case 1: dev[d].mood = DEAD; break;
        case 2: dev[d].gives = 4; break;
        case 3: tt[seed >> 24 & 15].state = 0; break;
        default: dev[d].mood = WELL; if (_hcd_data.edpt[2 * d - 1].uframe_countdown == 0 && channel_find_enabled(&regs, (uint8_t)d, 2, 0) == TUSB_INDEX_INVALID_8) out(d, 4 + 4 * (int)(seed >> 25 & 15)); break;
        }
        run_ms(1);
    }
    for (int d = 1; d <= 8; d++) dev[d].mood = WELL;
    run_ms(20);
    for (int d = 1; d <= 8; d++) {
        int got = dev[d].got, in = in_len[d];
        dev[d].lost = 0;
        out(d, 20); run_ms(5); out(d, 24); dev[d].gives = 12; run_ms(5);
        CHECK(dev[d].got >= got + 24 && in_len[d] == in + 12, "device %d after all that: %d, %d", d, dev[d].got - got, in_len[d] - in);
    }
#endif
    printf(failed ? "%d FAILURE(S)\n" : "ALL USB DRIVER TESTS PASSED\n", failed);
    return failed != 0;
}
