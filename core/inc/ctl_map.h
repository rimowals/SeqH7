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
    CTL_START_STOP,       /* toggle                                           */
    CTL_START,
    CTL_STOP,             /* already stopped: all notes off                   */
    CTL_PANIC,            /* all notes off                                    */
    CTL_TEMPO_DELTA,      /* value: BPM x100, signed                          */
    CTL_VALUE_DELTA,      /* + and - keys: tempo on PLAY, else the chosen value */
    CTL_KNOB,             /* knob 1..8 was turned: value = steps, index 0..7  */
    CTL_FADER,            /* fader 1..8: value 0..127, index 0..7             */
    CTL_TEMPO_FADER,      /* value: 0..127 = whole range; only while stopped  */
    CTL_SECTION,          /* value: button 0..7 in the current section bank   */
    CTL_SECTION_PREV,
    CTL_SECTION_NEXT,
    CTL_SECTION_BANK,     /* value: -1 previous, +1 next bank with sections   */
    CTL_FILL,             /* fill-in of the current section, then back to it  */
    CTL_CANCEL,           /* drop the waiting request                         */
    CTL_MUTE_TOGGLE,      /* value: button 0..7 in the current part bank      */
    CTL_PART_BANK,        /* value: -1 previous, +1 next bank                 */
    CTL_PART_BANK_SET,    /* value: bank 0..3                                 */
    CTL_PAGE,             /* PgUp -1, PgDn +1: part bank on PLAY, else a page */
    CTL_FIRST,            /* Home: first bank / row                           */
    CTL_LAST,
    CTL_SWITCH_MODE,      /* bar line <-> end of section (FR-024)             */
    CTL_CLICK_TOGGLE,     /* metronome on/off (FR-034)                        */
    CTL_CLICK_OUTPUT,     /* cycle metronome outputs                          */
    CTL_TAB,              /* value: screen 0..5 (PLAY, SECTIONS, ... SYSTEM)  */
    CTL_UP,               /* arrow keys: tempo / previous section on PLAY,     */
    CTL_DOWN,             /* cursor elsewhere; value of up and down: BPM x100 */
    CTL_LEFT,             /* value of left and right: 1 with Shift            */
    CTL_RIGHT,
    CTL_ENTER,
    CTL_DELETE,           /* cancel the request on PLAY, delete elsewhere     */
    CTL_INSERT,           /* new section, pattern...                          */
    CTL_COPY,
    CTL_CUT,
    CTL_PASTE,
    CTL_UNDO,
    CTL_REDO,
    CTL_PARAM,            /* value: -1 previous, +1 next field to change      */
    CTL_MENU,
    CTL_SAVE,             /* save the project                                 */
    CTL_RECORD,           /* arm, start or end recording in the chosen pattern */
    CTL_PART_SELECT,      /* value: button 0..7 in the part bank: edit and record this part */
    CTL_BACK,             /* close the layer / back to PLAY                   */
    CTL_SELECT_ALL,       /* Ctrl+A: all notes of the pattern                 */
    CTL_HAND,             /* value 0..3: R1..R4 of the right hand on or off   */
    CTL_ONE_TOUCH,        /* value 0..3: the right hand as it is remembered   */
    CTL_CHORDS_TOGGLE,    /* the keys that choose the chord: all keys play, and back */
    CTL_MIXER,            /* the MIXER screen                                 */
    CTL_INIT              /* the INIT screen of the chosen part               */
} ctl_action_t;

typedef struct ctl_cmd {
    ctl_action_t action;
    int16_t      value;
    uint8_t      index;
} ctl_cmd_t;

#define CTL_BANK_SIZE      8u
#define CTL_HOLD_MS        600u    /* press-and-hold */

#define CTL_KNOBS          8u

/* HID keyboard modifier bits (byte 0 of a boot report), left | right */
#define CTL_HID_MOD_CTRL   0x11u
#define CTL_HID_MOD_SHIFT  0x22u

/* A key went down. usage = HID usage code (0x04 = 'A' ...).
 * Returns true and fills *cmd when the key has a function. */
bool ctl_from_hid_key(uint8_t usage, uint8_t modifiers, ctl_cmd_t *cmd);

/* Which map ctl_from_midi() uses. */
typedef enum {
    CTL_MIDI_NANOKONTROL2 = 0,   /* default */
    CTL_MIDI_NANOKONTROL         /* original model, with scenes */
} ctl_midi_map_t;

void           ctl_set_midi_map(ctl_midi_map_t map);    /* also forgets held buttons and knob positions */
ctl_midi_map_t ctl_midi_map(void);

/* Map for a USB device (Korg VID 0x0944): PID 0x0117 = nanoKONTROL2,
 * other Korg PIDs = original nanoKONTROL. */
ctl_midi_map_t ctl_midi_map_for_usb(uint16_t vid, uint16_t pid);

/* One complete channel message (status, data1, data2) received at now_ms.
 * Returns true and fills *cmd when it has a function.
 * Knobs send their position; they act by the difference from the
 * last position, so the first movement of each only tells where it stands. */
bool ctl_from_midi(uint8_t status, uint8_t d1, uint8_t d2, uint32_t now_ms, ctl_cmd_t *cmd);

/* ---- M-Audio Oxygen Pro (Mini) ----
 * A keyboard and a controller in one: port 1 has the keys, the pads and what
 * the controls send in Preset mode, port 3 the controls in DAW mode. The pads are for
 * MIDI learn (app/mapping.h). What the transport
 * sends depends on the DAW chosen on the device, so all of these are understood: Mackie
 * Control, the CCs of the DAW "User" and of Ableton, MMC, MIDI Start/Stop. */
#define CTL_OXYGEN_VID   0x0763u    /* M-Audio */
#define CTL_OXYGEN_PORTS 3u         /* with at least so many MIDI ports it is an Oxygen Pro */

typedef enum {
    CTL_OX_IGNORE,      /* e.g. a button let go */
    CTL_OX_KEYS,        /* a message of the keyboard, to play and record */
    CTL_OX_COMMAND      /* *cmd is filled */
} ctl_oxygen_t;

/* One USB-MIDI packet (cable and code index, 3 bytes) of it. */
ctl_oxygen_t ctl_from_oxygen(const uint8_t pkt[4], uint32_t now_ms, ctl_cmd_t *cmd);

/* Is this packet played, not a button? Changes nothing: also from an interrupt. */
bool ctl_oxygen_plays(const uint8_t pkt[4]);

/* Call every main loop pass: gives the command of a button that has just
 * been held for CTL_HOLD_MS. */
bool ctl_midi_hold(uint32_t now_ms, ctl_cmd_t *cmd);

/* Short name, e.g. for a log. */
const char *ctl_action_name(ctl_action_t a);

#endif /* CTL_MAP_H */
