/*
 * usb_host.c - USB host on connector CN18 (USB1 OTG HS) of the STM32H7S78-DK.
 *
 * What it does:
 *   1. Supplies 5 V VBUS on CN18. The board switches VBUS with a TCPP03
 *      protection chip (I2C1 PB6/PB9, address 0x34, enable PM9). We put it
 *      in normal mode and close the "provider" gate. No USB Power Delivery
 *      stack: a hub or a device on a C-to-A adapter only needs VBUS.
 *   2. Clocks the internal HS PHY from the 24 MHz HSE (Boot runs on HSI).
 *   3. Runs TinyUSB as host: hub, USB-MIDI and HID keyboard.
 *   4. Turns keys and MIDI CCs into sequencer commands (core/ctl_map.c).
 *
 * Everything runs from the main loop (usb_host_task), the USB interrupt only
 * queues events, so app_command() is never called from an interrupt.
 */
#include "usb_host.h"
#include "main.h"
#include "tusb.h"
#include "ctl_map.h"
#include "app.h"
#include <string.h>

/* ---- TCPP03 over I2C1, register level (HAL I2C module is not enabled) ---- */

#define TCPP_ADDR7          0x34u
#define TCPP_REG_CTRL       0x00u
#define TCPP_REG_ACK        0x01u
#define TCPP_GDP_CLOSED     0x04u   /* provider gate: VBUS out on    */
#define TCPP_GDC_OPEN       0x08u   /* consumer gate: VBUS in off    */
#define TCPP_MODE_NORMAL    0x10u

#define I2C_TIMEOUT_MS      5u

static bool i2c_wait(uint32_t flag)
{
    uint32_t t0 = HAL_GetTick();
    while ((I2C1->ISR & flag) == 0u) {
        if (I2C1->ISR & I2C_ISR_NACKF) {
            I2C1->ICR = I2C_ICR_NACKCF | I2C_ICR_STOPCF;
            return false;
        }
        if ((HAL_GetTick() - t0) > I2C_TIMEOUT_MS) {
            return false;
        }
    }
    return true;
}

static void i2c1_init(void)
{
    GPIO_InitTypeDef g = {0};
    __HAL_RCC_GPIOB_CLK_ENABLE();
    g.Pin = GPIO_PIN_6 | GPIO_PIN_9;
    g.Mode = GPIO_MODE_AF_OD;
    g.Pull = GPIO_NOPULL;
    g.Speed = GPIO_SPEED_FREQ_LOW;
    g.Alternate = GPIO_AF4_I2C1;
    HAL_GPIO_Init(GPIOB, &g);

    __HAL_RCC_I2C1_I3C1_CONFIG(RCC_I2C1_I3C1CLKSOURCE_HSI);   /* 64 MHz, independent of bus clocks */
    __HAL_RCC_I2C1_CLK_ENABLE();
    I2C1->CR1 = 0;
    /* 100 kHz from 64 MHz: PRESC 15 -> 4 MHz tick, SCLL 20 + SCLH 16 + edges */
    I2C1->TIMINGR = (15u << I2C_TIMINGR_PRESC_Pos) | (19u << I2C_TIMINGR_SCLL_Pos) |
                    (15u << I2C_TIMINGR_SCLH_Pos) | (2u << I2C_TIMINGR_SDADEL_Pos) |
                    (4u << I2C_TIMINGR_SCLDEL_Pos);
    I2C1->CR1 = I2C_CR1_PE;
}

static bool tcpp_write(uint8_t reg, uint8_t val)
{
    I2C1->ICR = 0xFFFFFFFFu;
    I2C1->CR2 = (TCPP_ADDR7 << 1) | (2u << I2C_CR2_NBYTES_Pos) | I2C_CR2_AUTOEND | I2C_CR2_START;
    if (!i2c_wait(I2C_ISR_TXIS)) return false;
    I2C1->TXDR = reg;
    if (!i2c_wait(I2C_ISR_TXIS)) return false;
    I2C1->TXDR = val;
    if (!i2c_wait(I2C_ISR_STOPF)) return false;
    I2C1->ICR = I2C_ICR_STOPCF;
    return true;
}

static bool tcpp_read(uint8_t reg, uint8_t *val)
{
    I2C1->ICR = 0xFFFFFFFFu;
    I2C1->CR2 = (TCPP_ADDR7 << 1) | (1u << I2C_CR2_NBYTES_Pos) | I2C_CR2_START;
    if (!i2c_wait(I2C_ISR_TXIS)) return false;
    I2C1->TXDR = reg;
    if (!i2c_wait(I2C_ISR_TC)) return false;
    I2C1->CR2 = (TCPP_ADDR7 << 1) | I2C_CR2_RD_WRN | (1u << I2C_CR2_NBYTES_Pos) |
                I2C_CR2_AUTOEND | I2C_CR2_START;
    if (!i2c_wait(I2C_ISR_RXNE)) return false;
    *val = (uint8_t)I2C1->RXDR;
    if (!i2c_wait(I2C_ISR_STOPF)) return false;
    I2C1->ICR = I2C_ICR_STOPCF;
    return true;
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

static bool vbus_on(void)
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
    return vbus_arm();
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
static uint8_t  dev_count;
static uint8_t  midi_count;
static uint8_t  kbd_count;

static void publish(void)
{
    uint8_t f = 0;
    if (vbus_ok)        f |= APP_USB_VBUS;
    if (dev_count)      f |= APP_USB_DEV;
    if (midi_count)     f |= APP_USB_MIDI;
    if (kbd_count)      f |= APP_USB_KBD;
    app_usb_status(f);
}

/* ---- public ------------------------------------------------------------- */

bool usb_host_init(void)
{
    vbus_ok = vbus_on();
    bool clk = phy_clock_init();
    publish();
    if (!clk) {
        return false;
    }
    HAL_NVIC_SetPriority(OTG_HS_IRQn, 5, 0);  /* below TIM2 / UART7 (0): timing first */
    const tusb_rhport_init_t rh = { .role = TUSB_ROLE_HOST, .speed = TUSB_SPEED_HIGH };
    tusb_init(BOARD_TUH_RHPORT, &rh);
    return vbus_ok;
}

/* Watch the TCPP03: re-arm after a fault, keep the red square honest. */
static void vbus_watch(void)
{
    static uint32_t last;
    uint32_t now = HAL_GetTick();
    if ((now - last) < VBUS_CHECK_MS) return;
    last = now;

    uint8_t ack = 0;
    bool fault = HAL_GPIO_ReadPin(GPIOM, GPIO_PIN_8) == GPIO_PIN_RESET;
    bool closed = tcpp_read(TCPP_REG_ACK, &ack) && (ack & TCPP_GDP_CLOSED) != 0u;
    if (fault || !closed) {
        vbus_rearms++;
        closed = vbus_arm();
    }
    if (closed != vbus_ok) {
        vbus_ok = closed;
        publish();
    }
}

void usb_host_task(void)
{
    vbus_watch();
    tuh_task();
}

void OTG_HS_IRQHandler(void)
{
    tuh_int_handler(BOARD_TUH_RHPORT, true);
}

uint32_t tusb_time_millis_api(void)
{
    return HAL_GetTick();
}

/* ---- TinyUSB callbacks: devices ----------------------------------------- */

void tuh_mount_cb(uint8_t daddr)
{
    (void)daddr;
    dev_count++;
    publish();
}

void tuh_umount_cb(uint8_t daddr)
{
    (void)daddr;
    if (dev_count) dev_count--;
    publish();
}

/* ---- HID keyboard (boot protocol) ---------------------------------------- */

#define KBD_SLOTS CFG_TUH_HID
static uint8_t kbd_prev[KBD_SLOTS][6];

void tuh_hid_mount_cb(uint8_t daddr, uint8_t idx, const uint8_t *desc, uint16_t len)
{
    (void)desc; (void)len;
    if (tuh_hid_interface_protocol(daddr, idx) == HID_ITF_PROTOCOL_KEYBOARD) {
        kbd_count++;
        if (idx < KBD_SLOTS) memset(kbd_prev[idx], 0, 6);
        publish();
        tuh_hid_receive_report(daddr, idx);
    }
}

void tuh_hid_umount_cb(uint8_t daddr, uint8_t idx)
{
    if (tuh_hid_interface_protocol(daddr, idx) == HID_ITF_PROTOCOL_KEYBOARD && kbd_count) {
        kbd_count--;
        publish();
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
                ctl_cmd_t c;
                if (keys[i] > 0x03u && !in_list(kbd_prev[idx], keys[i]) &&
                    ctl_from_hid_key(keys[i], mods, &c)) {
                    app_command(&c);
                }
            }
            memcpy(kbd_prev[idx], keys, 6);
        }
    }
    tuh_hid_receive_report(daddr, idx);
}

/* ---- USB-MIDI controller --------------------------------------------------- */

void tuh_midi_mount_cb(uint8_t idx, const tuh_midi_mount_cb_t *info)
{
    (void)idx;
    uint16_t vid = 0, pid = 0;
    if (tuh_vid_pid_get(info->daddr, &vid, &pid)) {
        ctl_set_midi_map(ctl_midi_map_for_usb(vid, pid));   /* nanoKONTROL vs nanoKONTROL2 */
    }
    midi_count++;
    publish();
}

void tuh_midi_umount_cb(uint8_t idx)
{
    (void)idx;
    if (midi_count) midi_count--;
    publish();
}

void tuh_midi_rx_cb(uint8_t idx, uint32_t xferred_bytes)
{
    (void)xferred_bytes;
    uint8_t pkt[64];
    uint32_t n;
    while ((n = tuh_midi_packet_read_n(idx, pkt, sizeof pkt)) > 0u) {
        for (uint32_t i = 0; i + 4u <= n; i += 4u) {
            uint8_t cin = pkt[i] & 0x0Fu;     /* code index number */
            if (cin >= 0x8u && cin <= 0xEu) { /* channel voice messages */
                ctl_cmd_t c;
                if (ctl_from_midi(pkt[i + 1], pkt[i + 2], pkt[i + 3], &c)) {
                    app_command(&c);
                }
            }
        }
    }
}
