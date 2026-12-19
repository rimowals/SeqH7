/*
 * ctl_map.h - turns input from control devices into sequencer commands.
 *
 * Sources:
 *   - USB HID keyboard (boot protocol usage codes)
 *   - MIDI controller: Korg nanoKONTROL (original, factory scene 1) or
 *     nanoKONTROL2 (factory scene); the port picks the map by USB product ID
 *
 * Portable C, no hardware: the port feeds key presses and MIDI messages,
 * the application executes the returned command (app_command()).
 */
#ifndef CTL_MAP_H
#define CTL_MAP_H

#include <stdint.h>
#include <stdbool.h>

typedef enum {
    CTL_NONE = 0,
    CTL_START_STOP,       /* toggle                                   */
    CTL_START,
    CTL_STOP,
    CTL_TEMPO_DELTA,      /* value: BPM x100, signed                  */
    CTL_TEMPO_SET,        /* value: BPM x100                          */
    CTL_SECTION,          /* value: section index 0..                 */
    CTL_SECTION_PREV,
    CTL_SECTION_NEXT,
    CTL_MUTE_TOGGLE,      /* value: part index 0..                    */
    CTL_SWITCH_MODE,      /* bar line <-> end of section (FR-024)     */
    CTL_CLICK_TOGGLE,     /* metronome on/off (FR-034)                */
    CTL_CLICK_OUTPUT      /* cycle metronome outputs                  */
} ctl_action_t;

typedef struct ctl_cmd {
    ctl_action_t action;
    int16_t      value;
} ctl_cmd_t;

/* HID keyboard modifier bits (byte 0 of a boot report) */
#define CTL_HID_MOD_SHIFT  0x22u   /* left | right shift */

/* A key went down. usage = HID usage code (0x04 = 'A' ...).
 * Returns true and fills *cmd when the key has a function. */
bool ctl_from_hid_key(uint8_t usage, uint8_t modifiers, ctl_cmd_t *cmd);

/* Which map ctl_from_midi() uses. */
typedef enum {
    CTL_MIDI_NANOKONTROL2 = 0,   /* default */
    CTL_MIDI_NANOKONTROL         /* original model, with scenes */
} ctl_midi_map_t;

void           ctl_set_midi_map(ctl_midi_map_t map);
ctl_midi_map_t ctl_midi_map(void);

/* Map for a USB device (Korg VID 0x0944): PID 0x0117 = nanoKONTROL2,
 * other Korg PIDs = original nanoKONTROL. */
ctl_midi_map_t ctl_midi_map_for_usb(uint16_t vid, uint16_t pid);

/* One complete channel message (status, data1, data2).
 * Returns true and fills *cmd when it has a function. */
bool ctl_from_midi(uint8_t status, uint8_t d1, uint8_t d2, ctl_cmd_t *cmd);

/* Short label for the on-screen log, e.g. "START". */
const char *ctl_action_name(ctl_action_t a);

#endif /* CTL_MAP_H */
