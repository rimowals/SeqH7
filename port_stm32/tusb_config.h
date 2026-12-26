/*
 * tusb_config.h - TinyUSB configuration for SeqH7 (USB host only).
 *
 * Host on USB1 OTG HS (connector CN18, internal HS PHY), TinyUSB rhport 1.
 * Behind a hub: USB-MIDI controllers, keyboards and synthesizers, and a HID keyboard.
 * No RTOS, no DMA (slave mode: the CPU moves FIFO data, no cache trouble).
 */
#ifndef TUSB_CONFIG_H
#define TUSB_CONFIG_H

#define CFG_TUSB_MCU               OPT_MCU_STM32H7RS
#define CFG_TUSB_OS                OPT_OS_NONE
#define CFG_TUSB_DEBUG             0

#define BOARD_TUH_RHPORT           1
#define CFG_TUSB_RHPORT1_MODE      (OPT_MODE_HOST | OPT_MODE_HIGH_SPEED)

#define CFG_TUH_ENABLED            1
#define CFG_TUH_MAX_SPEED          OPT_MODE_HIGH_SPEED
#define CFG_TUH_DWC2_DMA_ENABLE    0
/* Ours, see lib/tinyusb/VERSION.txt: a MIDI device with nothing to say, or with no room for what we send, is asked
 * every 1 ms (8 x 125 us). Asked again at once it interrupts every few us, and touch and drawing get no time. */
#define CFG_TUH_DWC2_BULK_NAK_UFRAMES 8
#define CFG_TUH_TASK_QUEUE_SZ      64         /* a transfer whose end finds no room here never ends */

#define CFG_TUH_MEM_SECTION
#define CFG_TUH_MEM_ALIGN          __attribute__((aligned(4)))

#define CFG_TUH_ENUMERATION_BUFSIZE 1024     /* a keyboard with 4 MIDI ports has long descriptors */
#define CFG_TUH_HUB                6          /* one with 7 sockets often is two inside, a USB-C dock three */
#define CFG_TUH_DEVICE_MAX         10         /* without the hubs */
#define CFG_TUH_DWC2_ENDPOINT_MAX  64         /* 2 control + 2 or 3 more for each of them */

#define CFG_TUH_HID                4          /* interfaces: keyboard may have 2-3 */
#define CFG_TUH_HID_EPIN_BUFSIZE   64
#define CFG_TUH_HID_EPOUT_BUFSIZE  64

#define CFG_TUH_CONTROL_PENDING_QUEUE_SZ 12  /* names of devices wait for the hub and for each other */

#define CFG_TUH_MIDI               8
#define CFG_TUH_MIDI_STREAM_API    0          /* we read 4-byte USB-MIDI packets */

#endif /* TUSB_CONFIG_H */
