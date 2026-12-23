/*
 * tusb_config.h - TinyUSB configuration for SeqH7 (USB host only).
 *
 * Host on USB1 OTG HS (connector CN18, internal HS PHY), TinyUSB rhport 1.
 * Behind a hub: a USB-MIDI controller (nanoKONTROL) and a HID keyboard.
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

#define CFG_TUH_MEM_SECTION
#define CFG_TUH_MEM_ALIGN          __attribute__((aligned(4)))

#define CFG_TUH_ENUMERATION_BUFSIZE 1024     /* a keyboard with 4 MIDI ports has long descriptors */
#define CFG_TUH_HUB                1
#define CFG_TUH_DEVICE_MAX         6          /* hub + 5 devices */

#define CFG_TUH_HID                4          /* interfaces: keyboard may have 2-3 */
#define CFG_TUH_HID_EPIN_BUFSIZE   64
#define CFG_TUH_HID_EPOUT_BUFSIZE  64

#define CFG_TUH_MIDI               2
#define CFG_TUH_MIDI_STREAM_API    0          /* we read 4-byte USB-MIDI packets */

#endif /* TUSB_CONFIG_H */
