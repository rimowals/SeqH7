/*
 * usb_out.h - MIDI bytes as USB-MIDI packets of 4 bytes.
 */
#ifndef USB_OUT_H
#define USB_OUT_H

#include <stdint.h>
#include <stdbool.h>

/* what came of the message so far; all zeros = nothing */
typedef struct { uint8_t status, have, data[3]; bool sysex; } usb_out_t;

/* The next byte for one port of a device (cable 0 = its first). true: a packet is complete. */
bool usb_out_byte(usb_out_t *s, uint8_t cable, uint8_t b, uint8_t pkt[4]);

#endif /* USB_OUT_H */
