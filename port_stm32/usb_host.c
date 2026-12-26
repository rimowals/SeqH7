/*
 * usb_host.c - USB host on connector CN18 (USB1 OTG HS) of the STM32H7S78-DK.
 *
 * What it does:
 *   1. Supplies 5 V VBUS on CN18. The board switches VBUS with a TCPP03
 *      protection chip (I2C1 PB6/PB9, address 0x34, enable PM9). We put it
 *      in normal mode and close the "provider" gate. The CC lines (UCPD1) say
 *      "I am a host" as USB-C wants it: a dock starts only then. No USB Power
 *      Delivery stack: 5 V only, no agreement about who feeds whom.
 *   2. Clocks the internal HS PHY from the 24 MHz HSE (Boot runs on HSI).
 *   3. Runs TinyUSB as host: hub, USB-MIDI and HID keyboard.
 *   4. Turns keys and MIDI CCs into sequencer commands (core/ctl_map.c).
 *   5. Sends the MIDI outputs from 2 on to USB devices (devices.h knows which).
 *
 * TinyUSB runs in PendSV, the lowest interrupt: it breaks into the main loop,
 * which may draw for tens of ms, and never delays the sequencer. A key played
 * goes from there to the sequencer, the rest waits for the main loop (usb_in.h),
 * so app_command() is never called from an interrupt. What the sequencer sends
 * waits at most for the USB work that goes on in PendSV, never for the drawing.
 */
#include "usb_host.h"
#include "main.h"
#include "tusb.h"
#include "ctl_map.h"
#include "seq_engine.h"
#include "app.h"
#include "app_priv.h"
#include "usb_in.h"
#include "usb_out.h"
#include "board.h"
#include "midi_out.h"
#include "seq_config.h"
#include "i2c1.h"
#include <string.h>

/* ---- TCPP03 over I2C1 (shared with the audio codec, see i2c1.c) ---------- */

#define TCPP_ADDR7          0x34u
#define TCPP_REG_CTRL       0x00u
#define TCPP_REG_ACK        0x01u
#define TCPP_GDP_CLOSED     0x04u   /* provider gate: VBUS out on    */
#define TCPP_GDC_OPEN       0x08u   /* consumer gate: VBUS in off    */
#define TCPP_MODE_NORMAL    0x10u

static bool tcpp_write(uint8_t reg, uint8_t val)
{
    const uint8_t b[2] = { reg, val };
    return i2c1_write(TCPP_ADDR7, b, 2u);
}

static bool tcpp_read(uint8_t reg, uint8_t *val)
{
    return i2c1_read_reg(TCPP_ADDR7, reg, val, 1u);
}

#define TCPP_REG_FLAG       0x02u
#define TCPP_CTRL_SOURCE    (TCPP_MODE_NORMAL | TCPP_GDC_OPEN | TCPP_GDP_CLOSED)
#define VBUS_CHECK_MS       50u

static uint32_t vbus_rearms;              /* how often the TCPP03 had to be re-armed */
static uint8_t  vbus_last_flags;          /* last fault flags read (for the debugger) */

/* (Re)arm the source path. After a fault (over-current at plug-in from the
 * hub's capacitors, over-voltage) the TCPP03 opens the gate and pulls FLGn
 * (PM8) low; reading the flag register clears it, then we close it again. */
static bool vbus_arm(void)
{
    uint8_t ack = 0;
    (void)tcpp_read(TCPP_REG_FLAG, &vbus_last_flags);
    if (!tcpp_write(TCPP_REG_CTRL, TCPP_MODE_NORMAL | TCPP_GDC_OPEN)) return false;
    HAL_Delay(2);
    if (!tcpp_write(TCPP_REG_CTRL, TCPP_CTRL_SOURCE)) return false;
    HAL_Delay(2);
    return tcpp_read(TCPP_REG_ACK, &ack) && (ack & TCPP_GDP_CLOSED) != 0u;
}

/* What the USB-C connector does. Not static: read with the debugger when a dock is silent. */
typedef enum { C_EMPTY, C_WAIT, C_ON, C_FED } usbc_state_t;
volatile struct {
    uint8_t  state;                       /* usbc_state_t */
    uint8_t  cc1, cc2;                    /* 0 = Ra (cable), 1 = Rd (a device), 2 = open */
    uint8_t  attached;                    /* a device was seen on CC */
    uint8_t  flags;                       /* of the TCPP03, before our 5 V */
    uint8_t  detached;                    /* how often it went away */
    uint32_t since;
    uint16_t mv, mv_min;                  /* 5 V at the connector now, and the lowest since it is on */
    uint8_t  strong;                      /* CC promises 1.5 A instead of the default current */
    uint8_t  said;                        /* bit 0: silent, bit 1: weak 5 V */
    uint16_t connects;                    /* how often D+ came up */
} usbc;

#define TCPP_DISCHARGE      0x40u
#define TCPP_FLAG_VBUS_OK   0x20u
#define EMPTY_MS     300u                 /* VBUS off and discharged: a dock starts anew */
#define ATTACH_MS    120u                 /* USB-C: 100..200 ms the same on CC */
#define DETACH_MS    300u
#define NO_CC_MS     1500u                /* an adapter without the resistor on CC: 5 V as ever */
#define SILENT_MS    3000u                /* on CC, has 5 V, but D+ stays down */
#define WEAK_MV      4400u
#define FED_MS       3000u                /* the dock feeds the connector, but no device shows up */

/* The 5 V of CN18 on PF14 = ADC2 INP6, divider 3.3k / 499 ohm. One conversion per call, read by the next. */
static bool adc_ok;
static void vsense_init(void)
{
    GPIO_InitTypeDef g = {0};
    __HAL_RCC_GPIOF_CLK_ENABLE();
    g.Pin = GPIO_PIN_14;
    g.Mode = GPIO_MODE_ANALOG;
    g.Pull = GPIO_NOPULL;
    HAL_GPIO_Init(GPIOF, &g);
    __HAL_RCC_ADC_CONFIG(RCC_ADCCLKSOURCE_CLKP);             /* HSI, 64 MHz */
    __HAL_RCC_ADC12_CLK_ENABLE();
    ADC12_COMMON->CCR = ADC_CCR_PRESC_1;                     /* / 4 */
    ADC2->CR = 0u;                                           /* out of deep power down */
    ADC2->CR = ADC_CR_ADVREGEN;
    HAL_Delay(1);
    ADC2->CR = ADC_CR_ADVREGEN | ADC_CR_ADCAL;
    HAL_Delay(2);
    if ((ADC2->CR & ADC_CR_ADCAL) != 0u) return;
    ADC2->ISR = ADC_ISR_ADRDY;
    ADC2->CR = ADC_CR_ADVREGEN | ADC_CR_ADEN;
    HAL_Delay(1);
    if ((ADC2->ISR & ADC_ISR_ADRDY) == 0u) return;
    ADC2->CFGR |= ADC_CFGR_OVRMOD;
    ADC2->SMPR1 = 6u << ADC_SMPR1_SMP6_Pos;                  /* 247.5 cycles */
    ADC2->SQR1 = 6u << ADC_SQR1_SQ1_Pos;
    ADC2->CR = ADC_CR_ADVREGEN | ADC_CR_ADEN | ADC_CR_ADSTART;
    adc_ok = true;
}

static void vsense_read(void)
{
    if (!adc_ok || (ADC2->ISR & ADC_ISR_EOC) == 0u) return;
    usbc.mv = (uint16_t)((ADC2->DR & 0xFFFu) * 3300u / 4095u * (3300u + 499u) / 499u);
    ADC2->CR = ADC_CR_ADVREGEN | ADC_CR_ADEN | ADC_CR_ADSTART;
}

/* What we promise on CC: the default USB current, or 1.5 A for a dock that does not start with less. */
static void cc_strength(bool strong)
{
    usbc.strong = strong;
    if (HAL_GetDEVID() == 0x485u && (HAL_GetREVID() == 0x1000u || HAL_GetREVID() == 0x1001u)) {
        const uint32_t t = strong ? *(const volatile uint32_t *)0x52002830u : *(const volatile uint32_t *)0x52002834u;
        const uint32_t rp1 = strong ? t & 0xFu : t >> 4 & 0xFu, rp2 = strong ? t >> 4 & 0xFu : t >> 20 & 0xFu;
        MODIFY_REG(UCPD1->CFG3, UCPD_CFG3_TRIM_CC1_RP | UCPD_CFG3_TRIM_CC2_RP,
                   (rp1 << UCPD_CFG3_TRIM_CC1_RP_Pos) | (rp2 << UCPD_CFG3_TRIM_CC2_RP_Pos));
    }
    UCPD1->CR = (strong ? UCPD_CR_ANASUBMODE_1 : UCPD_CR_ANASUBMODE_0) | UCPD_CR_CCENABLE;
}

/* CC1 = PM0, CC2 = PM1: pull-ups of a source with the default USB current (as in the USBPD library of ST) */
static void cc_init(void)
{
    GPIO_InitTypeDef g = {0};
    __HAL_RCC_GPIOM_CLK_ENABLE();
    g.Pin = GPIO_PIN_0 | GPIO_PIN_1;
    g.Mode = GPIO_MODE_ANALOG;
    g.Pull = GPIO_NOPULL;
    HAL_GPIO_Init(GPIOM, &g);
    __HAL_RCC_UCPD1_CLK_ENABLE();
    UCPD1->CFG1 = 0x0Du | (0x10u << UCPD_CFG1_IFRGAP_Pos) | (7u << UCPD_CFG1_TRANSWIN_Pos) | UCPD_CFG1_PSC_UCPDCLK_0;
    if (HAL_GetDEVID() == 0x485u && (HAL_GetREVID() == 0x1000u || HAL_GetREVID() == 0x1001u)) {
        const uint32_t t = *(const volatile uint32_t *)0x52002834u;             /* factory trimming */
        UCPD1->CFG3 = ((t >> 4 & 0xFu) << UCPD_CFG3_TRIM_CC1_RP_Pos) | ((t >> 20 & 0xFu) << UCPD_CFG3_TRIM_CC2_RP_Pos) |
                      ((t & 0xFu) << UCPD_CFG3_TRIM_CC1_RD_Pos) | ((t >> 16 & 0xFu) << UCPD_CFG3_TRIM_CC2_RD_Pos);
    }
    UCPD1->CFG1 |= UCPD_CFG1_UCPDEN;
    UCPD1->CR = UCPD_CR_ANASUBMODE_0;                       /* source, default current */
    UCPD1->CR = UCPD_CR_ANASUBMODE_0 | UCPD_CR_CCENABLE;    /* on both lines */
    HAL_PWREx_DisableUCPDDeadBattery();                     /* else we look like a device that wants power */
}

static bool cc_device(void)
{
    uint32_t sr = UCPD1->SR;
    usbc.cc1 = (uint8_t)((sr & UCPD_SR_TYPEC_VSTATE_CC1) >> UCPD_SR_TYPEC_VSTATE_CC1_Pos);
    usbc.cc2 = (uint8_t)((sr & UCPD_SR_TYPEC_VSTATE_CC2) >> UCPD_SR_TYPEC_VSTATE_CC2_Pos);
    return usbc.cc1 == 1u || usbc.cc2 == 1u;
}

static void usbc_go(usbc_state_t s)
{
    usbc.state = (uint8_t)s;
    usbc.since = HAL_GetTick();
}

static bool vbus_off(void)
{
    usbc_go(C_EMPTY);
    return tcpp_write(TCPP_REG_CTRL, TCPP_MODE_NORMAL | TCPP_GDC_OPEN | TCPP_DISCHARGE);
}

static bool port_connected(void)          /* something pulls up D+ */
{
    return (*(const volatile uint32_t *)(USB_OTG_HS_PERIPH_BASE + 0x440u) & 1u) != 0u;
}

static void vbus_init(void)
{
    GPIO_InitTypeDef g = {0};
    __HAL_RCC_GPIOM_CLK_ENABLE();
    g.Pin = GPIO_PIN_9;                       /* TCPP03 EN */
    g.Mode = GPIO_MODE_OUTPUT_PP;
    g.Pull = GPIO_NOPULL;
    g.Speed = GPIO_SPEED_FREQ_LOW;
    HAL_GPIO_Init(GPIOM, &g);
    HAL_GPIO_WritePin(GPIOM, GPIO_PIN_9, GPIO_PIN_SET);
    g.Pin = GPIO_PIN_8;                       /* TCPP03 FLGn, open drain, low = fault */
    g.Mode = GPIO_MODE_INPUT;
    g.Pull = GPIO_PULLUP;
    HAL_GPIO_Init(GPIOM, &g);
    HAL_Delay(5);

    i2c1_init();
    (void)vbus_off();
    cc_init();
    vsense_init();
}

/* ---- clocks and power of the HS PHY ------------------------------------- */

/* The USB HS PHY needs an accurate 24 MHz reference: the HSE (X3, a 24 MHz
 * oscillator on this board). Boot runs everything on HSI and leaves the XSPI
 * clock protection (RCC_CKPROTR.XSPICKP) set, which blocks HSEON - writes to
 * it are silently ignored. We drop the protection only for the moment of
 * starting HSE (XSPI clocks are not touched) and put it back. */
static bool hse_start(void)
{
    if ((RCC->CR & RCC_CR_HSERDY) != 0u) {
        return true;
    }
    uint32_t prot = RCC->CKPROTR & RCC_CKPROTR_XSPICKP;
    RCC->CKPROTR &= ~RCC_CKPROTR_XSPICKP;
    RCC->CR |= RCC_CR_HSEON;
    uint32_t t0 = HAL_GetTick();
    bool ok = true;
    while ((RCC->CR & RCC_CR_HSERDY) == 0u) {
        if ((HAL_GetTick() - t0) > HSE_STARTUP_TIMEOUT) {
            ok = false;
            break;
        }
    }
    RCC->CKPROTR |= prot;
    return ok;
}

static bool phy_clock_init(void)
{
    if (!hse_start()) {
        return false;
    }
    __HAL_RCC_USBPHYC_CONFIG(RCC_USBPHYCCLKSOURCE_HSE);   /* 24 MHz reference (USBREFCKSEL = 24 MHz, reset value) */
    __HAL_RCC_USB_OTG_HS_CLK_ENABLE();
    __HAL_RCC_USBPHYC_CLK_ENABLE();
    HAL_PWREx_EnableUSBVoltageDetector();     /* already on (port M LEDs), harmless */
    HAL_PWREx_EnableUSBHSregulator();
    return true;
}

/* ---- state for the display ---------------------------------------------- */

static bool     vbus_ok;
/* changed in PendSV: */
static volatile uint8_t dev_count;
static volatile uint8_t midi_count;
static volatile uint8_t kbd_count;
static volatile uint8_t keys_count;                   /* MIDI keyboards: every device that is not from Korg */
static struct {
    usb_in_device_t in;
    bool            ready;              /* its name is known: it plays */
    uint8_t         gen;                /* another device = another number */
    uint8_t         daddr;
    uint16_t        text[33];           /* string descriptor, the first field is the header */
    device_info_t   info;
} midi_dev[CFG_TUH_MIDI];

/* MIDI outputs of the sequencer, from 2 on */
typedef struct {
    volatile int8_t   idx;              /* -1 = no device */
    volatile uint8_t  cable;
    const uint8_t    *volatile data;
    volatile uint16_t len;              /* 0 = nothing to send */
    uint16_t          pos;
    usb_out_t         made;
    bool              full;             /* pkt found no room */
    uint8_t           pkt[4];
    uint32_t          moved_at;
} tx_t;
static tx_t tx[SEQ_MIDI_PORTS];
#define TX_STUCK_MS 500u                /* a device that takes nothing for so long loses what waits */
static volatile bool started;                 /* tusb_init() is done */

/* our additions to lib/tinyusb, see VERSION.txt there */
extern volatile uint32_t hcd_dwc2_counts[5];
bool hcd_dwc2_stalled(uint8_t *ep_id, uint8_t *dev_addr, uint8_t *ep_addr);
void hcd_dwc2_resume(uint8_t rhport, uint8_t dev_addr, uint8_t ep_addr);

static volatile int8_t   stuck = -1;          /* a device that takes nothing, for the main loop */
static volatile uint32_t received[CFG_TUH_MIDI];
#define FLOOD 1500u                           /* messages in a second: more than any player, a MIDI cable brings 1000 */

_Static_assert(CFG_TUH_MIDI <= USB_IN_DEVICES, "usb_in.h");

/* Main loop only. */
static void publish(void)
{
    static int shown = -1;
    uint8_t f = 0;
    if (vbus_ok)        f |= APP_USB_VBUS;
    if (dev_count)      f |= APP_USB_DEV;
    if (midi_count)     f |= APP_USB_MIDI;
    if (kbd_count)      f |= APP_USB_KBD;
    if (keys_count)     f |= APP_USB_KEYS;
    if (f == shown) return;
    shown = f;
    app_usb_status(f);
}

/* ---- public ------------------------------------------------------------- */

bool usb_host_init(void)
{
    vbus_init();                              /* vbus_watch() switches the 5 V on */
    bool clk = phy_clock_init();
    publish();
    if (!clk) {
        return false;
    }
    for (uint8_t p = 0; p < SEQ_MIDI_PORTS; p++) tx[p].idx = -1;
    (void)HAL_InitTick(14u);                  /* the time goes on while PendSV runs */
    HAL_NVIC_SetPriority(PendSV_IRQn, 15, 0);
    HAL_NVIC_SetPriority(OTG_HS_IRQn, 5, 0);  /* below TIM2 / UART7 (0): timing first */
    const tusb_rhport_init_t rh = { .role = TUSB_ROLE_HOST, .speed = TUSB_SPEED_HIGH };
    tusb_init(BOARD_TUH_RHPORT, &rh);
    started = true;
    return true;
}

/* 5 V on and off with what is on the CC lines. Then watch the TCPP03: re-arm
 * after a fault, keep the red square honest. */
static void vbus_watch(void)
{
    static uint32_t last, same_since;
    static bool device;
    uint32_t now = HAL_GetTick();
    static bool up;
    bool d = cc_device();
    bool c = port_connected();
    if (c && !up) usbc.connects++;
    up = c;
    if (d != device) { device = d; same_since = now; }
    uint32_t same = now - same_since, here = now - usbc.since;

    switch ((usbc_state_t)usbc.state) {
    case C_EMPTY:
        vbus_ok = false;
        if (here < EMPTY_MS) return;
        (void)tcpp_write(TCPP_REG_CTRL, TCPP_MODE_NORMAL | TCPP_GDC_OPEN);       /* the discharge ends */
        usbc.attached = 0u;
        usbc.mv_min = 0xFFFFu;
        usbc_go(C_WAIT);
        return;
    case C_WAIT:
        if (!(device && same >= ATTACH_MS && here >= ATTACH_MS) && here < NO_CC_MS) return;
        usbc.attached = device;
        uint8_t flags = 0u;
        (void)tcpp_read(TCPP_REG_FLAG, &flags);             /* reading clears old ones */
        (void)tcpp_read(TCPP_REG_FLAG, &flags);
        usbc.flags = flags;
        if ((flags & TCPP_FLAG_VBUS_OK) != 0u) {            /* 5 V from outside: not two supplies on one wire */
            vbus_ok = true;
            usbc_go(C_FED);
            return;
        }
        vbus_ok = vbus_arm();
        usbc_go(C_ON);
        return;
    case C_FED:
        if (here < FED_MS || port_connected()) {
            uint8_t f = 0u;
            if ((now - last) < VBUS_CHECK_MS) return;
            last = now;
            if (tcpp_read(TCPP_REG_FLAG, &f) && (f & TCPP_FLAG_VBUS_OK) == 0u) usbc_go(C_WAIT);     /* it stopped */
            return;
        }
        vbus_ok = vbus_arm();
        usbc_go(C_ON);
        return;
    case C_ON:
        if (device) usbc.attached = 1u;
        if (usbc.attached != 0u && !device && same >= DETACH_MS && !port_connected()) {
            usbc.detached++;
            usbc.said = 0u;
            (void)vbus_off();
            cc_strength(false);
            return;
        }
        if (usbc.attached != 0u && device && !c && here >= SILENT_MS) {
            if (!usbc.strong) {                             /* once more from no power, with 1.5 A on CC */
                (void)vbus_off();
                cc_strength(true);
                return;
            }
            if ((usbc.said & 1u) == 0u) {
                usbc.said |= 1u;
                app_say("CN18: dock is silent, it gets %u.%u V", usbc.mv / 1000u, usbc.mv % 1000u / 100u);
            }
        }
        break;
    }
    if ((now - last) < VBUS_CHECK_MS) return;
    last = now;
    vsense_read();
    if (here >= 500u && adc_ok) {
        if (usbc.mv < usbc.mv_min) usbc.mv_min = usbc.mv;
        if (usbc.mv < WEAK_MV && (usbc.said & 2u) == 0u) {
            usbc.said |= 2u;
            app_say("CN18: 5 V is weak: %u.%u V", usbc.mv / 1000u, usbc.mv % 1000u / 100u);
        }
    }

    uint8_t ack = 0;
    bool fault = HAL_GPIO_ReadPin(GPIOM, GPIO_PIN_8) == GPIO_PIN_RESET;
    bool closed = tcpp_read(TCPP_REG_ACK, &ack) && (ack & TCPP_GDP_CLOSED) != 0u;
    if (fault || !closed) {
        vbus_rearms++;
        closed = vbus_arm();
    }
    vbus_ok = closed;
}

/* What is wrong with a device goes to the screen: NAK = no room, ERR = no answer, HUB = lost in the hub, STALL = refused. */
/* usbh.c, changed for us: devices that did not let themselves be recognized */
extern volatile uint32_t       tuh_enum_given_up;
extern volatile tuh_bus_info_t tuh_enum_given_up_bus;

static void report(void)
{
    static uint32_t last, said, before[CFG_TUH_MIDI];
    static bool quiet = true;
    static uint32_t given_up;
    uint32_t now = HAL_GetTick();
    if ((uint32_t)(now - last) < 1000u) return;
    last = now;
    if (given_up != tuh_enum_given_up) {
        given_up = tuh_enum_given_up;
        app_say("USB: a device does not answer (hub %u, socket %u)", tuh_enum_given_up_bus.hub_addr > CFG_TUH_DEVICE_MAX ?
                (unsigned)(tuh_enum_given_up_bus.hub_addr - CFG_TUH_DEVICE_MAX) : 0u, (unsigned)tuh_enum_given_up_bus.hub_port);
    }
    int idx = stuck;
    stuck = -1;
    int flood = -1;
    uint32_t most = 0u;
    for (int i = 0; i < CFG_TUH_MIDI; i++) {
        uint32_t n = received[i] - before[i];
        before[i] += n;
        if (n > FLOOD && n > most) { flood = i; most = n; }
    }
    if (idx < 0 && flood < 0) return;
    if (!quiet && (uint32_t)(now - said) < 5000u) return;
    quiet = false;
    said = now;
    if (idx >= 0) app_say("%s takes no MIDI: NAK %lu ERR %lu HUB %lu STALL %lu", midi_dev[idx].info.name, (unsigned long)hcd_dwc2_counts[0],
                          (unsigned long)hcd_dwc2_counts[1], (unsigned long)hcd_dwc2_counts[2], (unsigned long)hcd_dwc2_counts[4]);
    else          app_say("%s sends %lu messages a second", midi_dev[flood].info.name, (unsigned long)most);
}

void usb_host_task(void)
{
    vbus_watch();
    report();
    publish();
    usb_in_poll();
}

/* PendSV as soon as TinyUSB has something to do: after each USB interrupt, and
 * every ms for its timed steps. */
static void wake(void)
{
    if (started && tuh_task_event_ready()) SCB->ICSR = SCB_ICSR_PENDSVSET_Msk;
}

/* ---- sending ---- */

void board_midi_out(uint8_t port, int device, uint8_t cable)
{
    if (port >= SEQ_MIDI_PORTS) return;
    __disable_irq();
    tx[port].idx = (int8_t)(device < CFG_TUH_MIDI ? device : -1);
    tx[port].cable = cable;
    memset(&tx[port].made, 0, sizeof tx[port].made);
    tx[port].full = false;
    __enable_irq();
}

/* From the sequencer: only notes it down. Not called again before midi_out_tx_done(). */
void usb_host_midi_tx(uint8_t port, const uint8_t *data, uint16_t len)
{
    tx[port].data = data;
    tx[port].len = len;
    SCB->ICSR = SCB_ICSR_PENDSVSET_Msk;
}

static void send(uint8_t p)
{
    tx_t *t = &tx[p];
    bool some = false;
    while (t->len != 0u) {
        int idx = t->idx;
        bool gone = idx < 0 || !tuh_midi_mounted((uint8_t)idx);
        while (!gone && (t->full || t->pos < t->len)) {
            if (!t->full && !usb_out_byte(&t->made, t->cable, t->data[t->pos++], t->pkt)) continue;
            t->full = tuh_midi_packet_write_n((uint8_t)idx, t->pkt, 4u) != 4u;
            if (t->full) break;
            t->moved_at = HAL_GetTick();
            some = true;
        }
        if (!gone && t->full && (uint32_t)(HAL_GetTick() - t->moved_at) < TX_STUCK_MS) break;     /* goes on in a ms */
        if (!gone && t->full) stuck = (int8_t)idx;
        if (gone || t->full) memset(&t->made, 0, sizeof t->made);
        t->full = false;
        t->pos = 0u;
        __disable_irq();                        /* the sequencer must not queue meanwhile (midi_out.h) */
        t->len = 0u;
        midi_out_tx_done(p);                    /* may bring the next piece */
        __enable_irq();
    }
    if (some) (void)tuh_midi_write_flush((uint8_t)t->idx);
}

/* An endpoint that answered STALL is silent until the device is told to go on. */
static volatile bool    clearing;
static uint8_t          stall_at;

static void stall_cleared(tuh_xfer_t *x)
{
    if (x->result == XFER_RESULT_SUCCESS) hcd_dwc2_resume(BOARD_TUH_RHPORT, x->daddr, (uint8_t)x->user_data);
    clearing = false;                           /* else again in a while */
}

static void clear_stall(void)
{
    static uint32_t last;
    uint8_t daddr, ep;
    uint32_t now = HAL_GetTick();
    if ((uint32_t)(now - last) < (clearing ? 3000u : 20u)) return;     /* unplugged meanwhile: no answer comes */
    last = now;
    if (!hcd_dwc2_stalled(&stall_at, &daddr, &ep)) return;
    const tusb_control_request_t r = {
        .bmRequestType_bit = { .recipient = TUSB_REQ_RCPT_ENDPOINT, .type = TUSB_REQ_TYPE_STANDARD, .direction = TUSB_DIR_OUT },
        .bRequest = TUSB_REQ_CLEAR_FEATURE, .wValue = TUSB_REQ_FEATURE_EDPT_HALT, .wIndex = ep, .wLength = 0
    };
    tuh_xfer_t x = { .daddr = daddr, .ep_addr = 0, .setup = &r, .buffer = NULL, .complete_cb = stall_cleared, .user_data = ep };
    clearing = true;
    if (!tuh_control_xfer(&x)) clearing = false;
}

void usb_host_tick(void)
{
    static uint8_t ms;
    wake();
    if (started && ++ms % 32u == 0u) SCB->ICSR = SCB_ICSR_PENDSVSET_Msk;       /* clear_stall() */
    for (uint8_t p = 2; p < SEQ_MIDI_PORTS; p++) if (started && tx[p].len != 0u) SCB->ICSR = SCB_ICSR_PENDSVSET_Msk;
}

void usb_host_pendsv(void)
{
    if (started) { tuh_task(); clear_stall(); }
    for (uint8_t p = 2; p < SEQ_MIDI_PORTS; p++) send(p);
}

void OTG_HS_IRQHandler(void)
{
    tuh_int_handler(BOARD_TUH_RHPORT, true);
    wake();
}

uint32_t tusb_time_millis_api(void)
{
    return HAL_GetTick();
}

/* ---- TinyUSB callbacks: devices ----------------------------------------- */

static void ask_name(uint8_t daddr);

void tuh_mount_cb(uint8_t daddr)
{
    dev_count++;
    ask_name(daddr);
}

void tuh_umount_cb(uint8_t daddr)
{
    (void)daddr;
    if (dev_count) dev_count--;
}

uint8_t  usb_host_devices(void) { return dev_count; }
uint16_t usb_host_mv(void)      { return usbc.mv; }

/* ---- HID keyboard (boot protocol) ---------------------------------------- */

#define KBD_SLOTS CFG_TUH_HID
static uint8_t kbd_prev[KBD_SLOTS][6];

void tuh_hid_mount_cb(uint8_t daddr, uint8_t idx, const uint8_t *desc, uint16_t len)
{
    (void)desc; (void)len;
    if (tuh_hid_interface_protocol(daddr, idx) == HID_ITF_PROTOCOL_KEYBOARD) {
        kbd_count++;
        if (idx < KBD_SLOTS) memset(kbd_prev[idx], 0, 6);
        tuh_hid_receive_report(daddr, idx);
    }
}

void tuh_hid_umount_cb(uint8_t daddr, uint8_t idx)
{
    if (tuh_hid_interface_protocol(daddr, idx) == HID_ITF_PROTOCOL_KEYBOARD && kbd_count) {
        kbd_count--;
    }
}

static bool in_list(const uint8_t *list, uint8_t key)
{
    for (int i = 0; i < 6; i++) {
        if (list[i] == key) return true;
    }
    return false;
}

void tuh_hid_report_received_cb(uint8_t daddr, uint8_t idx, const uint8_t *r, uint16_t len)
{
    if (len >= 8u && idx < KBD_SLOTS) {
        const uint8_t mods = r[0];
        const uint8_t *keys = &r[2];
        if (keys[0] != 0x01u) {               /* 0x01 = too many keys (rollover) */
            for (int i = 0; i < 6; i++) {
                if (keys[i] > 0x03u && !in_list(kbd_prev[idx], keys[i])) usb_in_key(keys[i], mods);
            }
            memcpy(kbd_prev[idx], keys, 6);
        }
    }
    tuh_hid_receive_report(daddr, idx);
}

/* ---- USB-MIDI controllers, keyboards, synthesizers ------------------------ */

#define KORG 0x0944u

/* Its strings are read: what it is. */
static void midi_ready(uint8_t idx)
{
    usb_in_device_t *in = &midi_dev[idx].in;
    device_info_t *d = &midi_dev[idx].info;
    bool controller = in->vid == KORG && (d->name[0] == 0 || strstr(d->name, "nanoKONTROL") != NULL);
    in->keys = !controller;
    midi_dev[idx].ready = true;
    if (controller) {
        usb_in_map(ctl_midi_map_for_usb(in->vid, in->pid));       /* nanoKONTROL vs nanoKONTROL2 */
        midi_count++;
        return;
    }
    keys_count++;
    usb_in_attach(idx, d);
}

/* UTF-16 to ASCII, what is not in it as '?' */
static void text_from(char *to, size_t size, const tuh_xfer_t *x, const uint16_t *text)
{
    size_t n = 0u, chars = x->result == XFER_RESULT_SUCCESS && x->actual_len >= 2u ? (x->actual_len < (text[0] & 0xFFu) ? x->actual_len : (text[0] & 0xFFu)) / 2u : 1u;
    for (size_t i = 1u; i < chars && n + 1u < size && text[i] != 0u; i++) to[n++] = text[i] >= 0x20u && text[i] < 0x7Fu ? (char)text[i] : '?';
    while (n > 0u && to[n - 1u] == ' ') n--;
    to[n] = 0;
}

#define ENGLISH 0x0409u
#define TAG(idx) ((uintptr_t)(idx) | (uintptr_t)midi_dev[idx].gen << 8)

static void serial_read(tuh_xfer_t *x)
{
    uint8_t idx = (uint8_t)x->user_data;
    if (x->user_data != TAG(idx) || midi_dev[idx].daddr == 0u) return;       /* unplugged meanwhile */
    text_from(midi_dev[idx].info.serial, sizeof midi_dev[idx].info.serial, x, midi_dev[idx].text);
    midi_ready(idx);
}

static void name_read(tuh_xfer_t *x)
{
    uint8_t idx = (uint8_t)x->user_data;
    if (x->user_data != TAG(idx) || midi_dev[idx].daddr == 0u) return;
    text_from(midi_dev[idx].info.name, sizeof midi_dev[idx].info.name, x, midi_dev[idx].text);
    if (!tuh_descriptor_get_serial_string(midi_dev[idx].daddr, ENGLISH, midi_dev[idx].text, sizeof midi_dev[idx].text - 2u, serial_read, TAG(idx))) midi_ready(idx);
}

/* the device is configured: reads its name, then its serial number */
static void ask_name(uint8_t daddr)
{
    for (uint8_t idx = 0; idx < CFG_TUH_MIDI; idx++) {
        if (midi_dev[idx].daddr != daddr || midi_dev[idx].ready) continue;
        if (!tuh_descriptor_get_product_string(daddr, ENGLISH, midi_dev[idx].text, sizeof midi_dev[idx].text - 2u, name_read, TAG(idx))) midi_ready(idx);
    }
}

void tuh_midi_mount_cb(uint8_t idx, const tuh_midi_mount_cb_t *info)
{
    uint16_t vid = 0, pid = 0;
    if (idx >= CFG_TUH_MIDI) return;
    (void)tuh_vid_pid_get(info->daddr, &vid, &pid);
    tuh_bus_info_t bus = { 0 };
    (void)tuh_bus_info_get(info->daddr, &bus);
    midi_dev[idx].in = (usb_in_device_t){ .vid = vid, .pid = pid, .oxygen = vid == CTL_OXYGEN_VID && info->rx_cable_count >= CTL_OXYGEN_PORTS };
    midi_dev[idx].info = (device_info_t){ .vid = vid, .pid = pid, .outputs = info->tx_cable_count, .inputs = info->rx_cable_count };
    /* the hub by its own socket: its address changes with the order of plugging in */
    uint8_t place = bus.hub_port;
    if (bus.hub_addr != 0u) {
        tuh_bus_info_t hub = { 0 };
        if (tuh_bus_info_get(bus.hub_addr, &hub)) place = (uint8_t)(hub.hub_port << 4 | bus.hub_port);
    }
    midi_dev[idx].info.place = place;
    midi_dev[idx].ready = false;
    midi_dev[idx].gen++;
    midi_dev[idx].daddr = info->daddr;
}

void tuh_midi_umount_cb(uint8_t idx)
{
    if (idx >= CFG_TUH_MIDI) return;
    midi_dev[idx].daddr = 0u;
    if (!midi_dev[idx].ready) return;
    midi_dev[idx].ready = false;
    if (midi_dev[idx].in.keys) {
        if (keys_count) keys_count--;
        usb_in_detach(idx);
        seq_engine_release_input();           /* also when it is back before the main loop looks */
    } else if (midi_count) {
        midi_count--;
    }
}

void tuh_midi_rx_cb(uint8_t idx, uint32_t xferred_bytes)
{
    (void)xferred_bytes;
    if (idx >= CFG_TUH_MIDI) return;
    uint8_t pkt[64];
    uint32_t n;
    while ((n = tuh_midi_packet_read_n(idx, pkt, sizeof pkt)) > 0u) {
        received[idx] += n / 4u;
        for (uint32_t i = 0; midi_dev[idx].ready && i + 4u <= n; i += 4u) usb_in_packet(idx, &midi_dev[idx].in, &pkt[i], HAL_GetTick());
    }
}
