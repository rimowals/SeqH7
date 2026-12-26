/*
 * usb_host.h - USB host on CN18: hub, MIDI controller, HID keyboard.
 */
#ifndef USB_HOST_H
#define USB_HOST_H

#include <stdint.h>
#include <stdbool.h>

/* Power VBUS on CN18, start the HS PHY and TinyUSB. Returns false when
 * VBUS could not be switched on (TCPP03 did not answer). */
bool usb_host_init(void);

/* Call from the main loop. */
void usb_host_task(void);

/* seq_port_midi_tx() for the outputs from 2 on. */
void usb_host_midi_tx(uint8_t port, const uint8_t *data, uint16_t len);

/* From SysTick_Handler and PendSV_Handler (stm32h7rsxx_it.c). */
void usb_host_tick(void);
void usb_host_pendsv(void);

#endif /* USB_HOST_H */
