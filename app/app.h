/*
 * app.h - sequencer application, hardware independent (uses board.h).
 */
#ifndef APP_H
#define APP_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "seq_model.h"

/* Set up MIDI, engine and demo song. The port starts the tick timer
 * afterwards with seq_engine_period_us().
 * Opens the project used last when there is a card with it (it waits for
 * start); otherwise the built-in song plays at once. */
void     app_init(void);
void     app_init_song(const seq_song_t *song);   /* the same with another song (tests, simulator) */

/* Show the picture with the version, before app_init(), which reads the card. app_poll()
 * ends it after 2.5 s; a finger, the encoder or a command ends it sooner. The music does not wait for it. */
void     app_splash(void);

/* Call often from the main loop (>= every 10 ms): button, LEDs, display. */
void     app_poll(void);

/* Commands from control devices (USB keyboard, MIDI controller), see
 * core/inc/ctl_map.h. Each gives a message on the screen. Call from the main
 * loop context, not an interrupt. */
struct ctl_cmd;
void     app_command(const struct ctl_cmd *cmd);
/* A key pressed on a keyboard (HID usage): a letter while a name is typed, else a command. */
void     app_key(uint8_t usage, uint8_t modifiers);

/* The message on the screen now, "" when there is none. */
const char *app_message(void);

/* USB host state for the top bar, set by the port (0 when there is no USB). */
/* A channel message of a USB-MIDI device, before the maps of ctl_map.h and the instruments:
 * true when it is taken (MIDI learn, or it does what was learned). `port` 0 = its first. */
bool app_midi(uint16_t vid, uint16_t pid, uint8_t port, uint8_t status, uint8_t d1, uint8_t d2);

#define APP_USB_VBUS  0x01u      /* host port powered                */
#define APP_USB_DEV   0x02u      /* at least one device enumerated   */
#define APP_USB_MIDI  0x04u      /* MIDI controller connected        */
#define APP_USB_KBD   0x08u      /* keyboard connected               */
#define APP_USB_KEYS  0x10u      /* a MIDI keyboard (notes) connected */
void     app_usb_status(uint8_t flags);

/* Board audio (metronome on the headphone jack) ready? Shown in the top bar. */
void     app_audio_status(bool ok);

/* State for the simulator's side panel. */
uint16_t app_tempo(void);
uint8_t  app_track_count(void);          /* number of parts */
bool     app_track_muted(uint8_t part);
void     app_section_text(char *buf, size_t n);   /* e.g. "A -> B (waits)  [BAR]" */
void     app_click_text(char *buf, size_t n);

#endif /* APP_H */
