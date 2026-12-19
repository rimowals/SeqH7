/*
 * ctl_map.c - HID keyboard and MIDI controller maps.
 *
 * Keyboard:
 *   Space       start / stop          Esc        stop
 *   F1..F12     section 1..12         Left/Right previous / next section
 *   Up/Down,    tempo +/-1 BPM        (with Shift: +/-10 BPM)
 *   = - and keypad + -
 *   1..9, 0     mute part 1..10       T  switch mode (bar / end)
 *   K           metronome on/off      L  metronome outputs
 *
 * nanoKONTROL, original (factory scene 1, CC on any channel, buttons act on press):
 *   PLAY 45 start      STOP 46 stop      LOOP 49 metronome on/off
 *   REC 44 metronome outputs
 *   REW 47 previous section              FF 48 next section
 *   upper buttons 23..31  section 1..9   lower buttons 33..41 mute part 1..9
 *   knob 1 (CC14)  tempo 60..187 BPM
 *
 * nanoKONTROL2 (factory scene, CC on any channel, buttons act on press):
 *   PLAY 41 start      STOP 42 stop      CYCLE 46 metronome on/off
 *   REC 45 metronome outputs             SET 60 switch mode
 *   << 43, TRACK< 58  previous section   >> 44, TRACK> 59 next section
 *   S 32..39  section 1..8               R 64..71 section 9..16
 *   M 48..55  mute part 1..8
 *   knob 1 (CC16)  tempo 60..187 BPM
 */
#include "ctl_map.h"

/* HID usage codes */
#define K_A        0x04u
#define K_K        0x0Eu
#define K_L        0x0Fu
#define K_T        0x17u
#define K_1        0x1Eu
#define K_0        0x27u
#define K_ESC      0x29u
#define K_SPACE    0x2Cu
#define K_MINUS    0x2Du
#define K_EQUAL    0x2Eu
#define K_F1       0x3Au
#define K_F12      0x45u
#define K_RIGHT    0x4Fu
#define K_LEFT     0x50u
#define K_DOWN     0x51u
#define K_UP       0x52u
#define K_KP_MINUS 0x56u
#define K_KP_PLUS  0x57u

static bool set(ctl_cmd_t *cmd, ctl_action_t a, int v)
{
    cmd->action = a;
    cmd->value = (int16_t)v;
    return true;
}

bool ctl_from_hid_key(uint8_t usage, uint8_t modifiers, ctl_cmd_t *cmd)
{
    int step = (modifiers & CTL_HID_MOD_SHIFT) ? 1000 : 100;

    if (usage >= K_F1 && usage <= K_F12) return set(cmd, CTL_SECTION, usage - K_F1);
    if (usage >= K_1 && usage <= K_0)    return set(cmd, CTL_MUTE_TOGGLE, usage - K_1);   /* '0' = part 10 */

    switch (usage) {
    case K_SPACE:                   return set(cmd, CTL_START_STOP, 0);
    case K_ESC:                     return set(cmd, CTL_STOP, 0);
    case K_LEFT:                    return set(cmd, CTL_SECTION_PREV, 0);
    case K_RIGHT:                   return set(cmd, CTL_SECTION_NEXT, 0);
    case K_UP: case K_EQUAL: case K_KP_PLUS:    return set(cmd, CTL_TEMPO_DELTA, step);
    case K_DOWN: case K_MINUS: case K_KP_MINUS: return set(cmd, CTL_TEMPO_DELTA, -step);
    case K_T:                       return set(cmd, CTL_SWITCH_MODE, 0);
    case K_K:                       return set(cmd, CTL_CLICK_TOGGLE, 0);
    case K_L:                       return set(cmd, CTL_CLICK_OUTPUT, 0);
    default:                        break;
    }
    cmd->action = CTL_NONE;
    cmd->value = 0;
    return false;
}

static ctl_midi_map_t midi_map = CTL_MIDI_NANOKONTROL2;

void           ctl_set_midi_map(ctl_midi_map_t map) { midi_map = map; }
ctl_midi_map_t ctl_midi_map(void)                   { return midi_map; }

ctl_midi_map_t ctl_midi_map_for_usb(uint16_t vid, uint16_t pid)
{
    if (vid == 0x0944u && pid != 0x0117u) {
        return CTL_MIDI_NANOKONTROL;
    }
    return CTL_MIDI_NANOKONTROL2;
}

static bool from_nanokontrol(uint8_t d1, uint8_t d2, ctl_cmd_t *cmd)
{
    if (d1 == 14u) {                                  /* knob 1: continuous */
        return set(cmd, CTL_TEMPO_SET, (60 + d2) * 100);
    }
    if (d2 < 64u) {                                   /* button released */
        return false;
    }
    if (d1 >= 23u && d1 <= 31u) return set(cmd, CTL_SECTION, d1 - 23u);
    if (d1 >= 33u && d1 <= 41u) return set(cmd, CTL_MUTE_TOGGLE, d1 - 33u);

    switch (d1) {
    case 45u: return set(cmd, CTL_START, 0);
    case 46u: return set(cmd, CTL_STOP, 0);
    case 47u: return set(cmd, CTL_SECTION_PREV, 0);
    case 48u: return set(cmd, CTL_SECTION_NEXT, 0);
    case 49u: return set(cmd, CTL_CLICK_TOGGLE, 0);
    case 44u: return set(cmd, CTL_CLICK_OUTPUT, 0);
    default:  break;
    }
    return false;
}

static bool from_nanokontrol2(uint8_t d1, uint8_t d2, ctl_cmd_t *cmd)
{
    if (d1 == 16u) {                                  /* knob 1: continuous */
        return set(cmd, CTL_TEMPO_SET, (60 + d2) * 100);
    }
    if (d2 < 64u) {                                   /* button released */
        return false;
    }
    if (d1 >= 32u && d1 <= 39u) return set(cmd, CTL_SECTION, d1 - 32u);
    if (d1 >= 64u && d1 <= 71u) return set(cmd, CTL_SECTION, d1 - 64u + 8u);
    if (d1 >= 48u && d1 <= 55u) return set(cmd, CTL_MUTE_TOGGLE, d1 - 48u);

    switch (d1) {
    case 41u:            return set(cmd, CTL_START, 0);
    case 42u:            return set(cmd, CTL_STOP, 0);
    case 43u: case 58u:  return set(cmd, CTL_SECTION_PREV, 0);
    case 44u: case 59u:  return set(cmd, CTL_SECTION_NEXT, 0);
    case 45u:            return set(cmd, CTL_CLICK_OUTPUT, 0);
    case 46u:            return set(cmd, CTL_CLICK_TOGGLE, 0);
    case 60u:            return set(cmd, CTL_SWITCH_MODE, 0);
    default:             break;
    }
    return false;
}

bool ctl_from_midi(uint8_t status, uint8_t d1, uint8_t d2, ctl_cmd_t *cmd)
{
    cmd->action = CTL_NONE;
    cmd->value = 0;
    if ((status & 0xF0u) != 0xB0u || d1 > 127u || d2 > 127u) {
        return false;
    }
    bool ok = midi_map == CTL_MIDI_NANOKONTROL ? from_nanokontrol(d1, d2, cmd)
                                                : from_nanokontrol2(d1, d2, cmd);
    if (!ok) {
        cmd->action = CTL_NONE;
        cmd->value = 0;
    }
    return ok;
}

const char *ctl_action_name(ctl_action_t a)
{
    switch (a) {
    case CTL_START_STOP:   return "START/STOP";
    case CTL_START:        return "START";
    case CTL_STOP:         return "STOP";
    case CTL_TEMPO_DELTA:  return "TEMPO +/-";
    case CTL_TEMPO_SET:    return "TEMPO";
    case CTL_SECTION:      return "SEKCJA";
    case CTL_SECTION_PREV: return "SEKCJA <";
    case CTL_SECTION_NEXT: return "SEKCJA >";
    case CTL_MUTE_TOGGLE:  return "MUTE";
    case CTL_SWITCH_MODE:  return "TRYB ZMIANY";
    case CTL_CLICK_TOGGLE: return "METRONOM";
    case CTL_CLICK_OUTPUT: return "METRONOM WYJ";
    default:               return "-";
    }
}
