/*
 * app.h - sequencer application, hardware independent (uses board.h).
 */
#ifndef APP_H
#define APP_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

/* Set up MIDI, engine and demo song. The port starts the tick timer
 * afterwards with seq_engine_period_us(). */
void     app_init(void);

/* Call often from the main loop (>= every 10 ms): button, LEDs, display. */
void     app_poll(void);

/* Controls that will later come from encoders / touch / key matrix. */
void     app_start_stop(void);
void     app_tempo_nudge(int delta_x100);
uint16_t app_tempo(void);
void     app_toggle_mute(uint8_t part);
uint8_t  app_track_count(void);          /* number of parts */
bool     app_track_muted(uint8_t part);

/* Sections (FR-017: UI / hardware key source). */
void     app_request_section(uint8_t section);
uint8_t  app_section_count(void);
void     app_toggle_switch_mode(void);   /* bar line <-> end of section (FR-024) */

/* Metronome on/off (FR-034). */
void     app_toggle_click(void);
bool     app_click_on(void);
void     app_cycle_click_output(void);   /* MIDI+device -> MIDI -> device -> ... */
void     app_click_text(char *buf, size_t n);

/* Commands from control devices (USB keyboard, MIDI controller), see
 * core/inc/ctl_map.h. Call from the main loop context, not an interrupt. */
struct ctl_cmd;
void     app_command(const struct ctl_cmd *cmd);
void     app_tempo_set(uint16_t bpm_x100);

/* USB host state for the top bar, set by the port (0 when there is no USB). */
#define APP_USB_VBUS  0x01u      /* host port powered                */
#define APP_USB_DEV   0x02u      /* at least one device enumerated   */
#define APP_USB_MIDI  0x04u      /* MIDI controller connected        */
#define APP_USB_KBD   0x08u      /* keyboard connected               */
void     app_usb_status(uint8_t flags);

/* Board audio (metronome "device" output) ready? Shown in the top bar. */
void     app_audio_status(bool ok);

/* One-line state for a status bar, e.g. "A  -> B (czeka)  [takt]". */
void     app_section_text(char *buf, size_t n);

#endif /* APP_H */
