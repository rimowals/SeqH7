/*
 * usb_in.h - messages of USB devices, from the interrupt that receives them.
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

#define USB_IN_DEVICES 2

typedef struct {
    uint16_t vid, pid;
    bool     keys;          /* a MIDI keyboard: its controllers are played too */
    bool     oxygen;        /* with the buttons of ctl_from_oxygen() */
} usb_in_device_t;

/* from the USB interrupt */
void usb_in_packet(uint8_t idx, const usb_in_device_t *d, const uint8_t pkt[4], uint32_t now);    /* a USB-MIDI packet */
void usb_in_command(const ctl_cmd_t *c);
void usb_in_map(ctl_midi_map_t map);        /* a controller has come */

/* from the main loop */
void usb_in_poll(void);

#endif /* USB_IN_H */
