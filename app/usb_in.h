/*
 * usb_in.h - messages of USB devices and of the DIN MIDI IN, from the interrupts that receive them.
 *
 * What a MIDI keyboard plays goes to the sequencer at once, however long the
 * main loop draws. All the rest (buttons, learned pads, the USB keyboard) waits
 * in a queue for the main loop.
 */
#ifndef USB_IN_H
#define USB_IN_H

#include <stdint.h>
#include <stdbool.h>
#include "ctl_map.h"
#include "devices.h"

#define USB_IN_DEVICES 8

typedef struct {
    uint16_t vid, pid;
    bool     keys;          /* a MIDI keyboard: its controllers are played too */
    bool     oxygen;        /* with the buttons of ctl_from_oxygen() */
} usb_in_device_t;

/* from the USB interrupt */
void usb_in_packet(uint8_t idx, const usb_in_device_t *d, const uint8_t pkt[4], uint32_t now);    /* a USB-MIDI packet */
void usb_in_command(const ctl_cmd_t *c);
void usb_in_key(uint8_t usage, uint8_t modifiers);     /* pressed on a USB keyboard */
void usb_in_map(ctl_midi_map_t map);        /* a controller has come */
void usb_in_attach(uint8_t idx, const device_info_t *d);       /* a device that plays: devices.h */
void usb_in_detach(uint8_t idx);

/* from the interrupt of MIDI IN (DIN): one channel message */
void usb_in_din(uint8_t status, uint8_t d1, uint8_t d2);

/* from the main loop */
void usb_in_poll(void);

#endif /* USB_IN_H */
