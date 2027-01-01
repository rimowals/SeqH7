/*
 * ctl_map.c - HID keyboard and MIDI controller maps (UX design, chapter 6).
 *
 * The keyboard repeats the layout of the controller: F keys = upper buttons,
 * digits = lower buttons.
 *
 * Keyboard:
 *   Space       start / stop          Ctrl+Space  all notes off
 *   F1..F8      section 1..8 in bank  F9 / F10    previous / next section bank
 *   F11         fill                  F12         PLAY screen
 *   1..8        mute part 1..8 in bank
 *   9 / 0, PgUp / PgDn  previous / next part bank    Home / End  first / last
 *               (PgUp, PgDn, Home and End: pages and rows on other screens)
 *   Left/Right  previous / next section              Delete      cancel request
 *   Up/Down     tempo (these five and Enter move and act on lists on other screens)
 *   + -         tempo +/-1 BPM (Shift 10, Ctrl 0.01), the chosen value on other screens
 *   [ ]         previous / next value                Insert      new section or pattern
 *   Ctrl+S      save     Ctrl+Z / Ctrl+Y  undo / redo     Ctrl+C / X / V  copy, cut, paste
 *   M           menu
 *   T  switch mode   K  metronome on/off   L  metronome outputs
 *   Ctrl+1..6   screens               Esc         back
 *
 * nanoKONTROL, original (factory scene 1, CC on any channel):
 *   upper 1..8 (23..30) section 1..8 in bank    upper 9 (31) next section bank
 *   lower 1..8 (33..40) mute part 1..8 in bank  lower 9 (41) next part bank
 *   REW 47 / FF 48  previous / next section     PLAY 45, STOP 46
 *   REC 44  record
 *   LOOP 49  switch mode on release; held 0.6 s: metronome on/off
 *   knob 9 (22)  tempo, 1 BPM per step          fader 9 (13) tempo, whole range
 *
 * nanoKONTROL2 (factory scene, CC on any channel):
 *   S (32..39) section 1..8 in bank             M (48..55) mute 1..8 in bank
 *   TRACK < > (58, 59) part bank                MARKER < > (61, 62) section bank
 *   REW 43 / FF 44, PLAY 41, STOP 42            CYCLE 46 switch mode
 *   R (64..71) choose part 1..8 in bank         REC 45 record
 *   MARKER SET 60 metronome on/off on release; SET + knob 8 (23) tempo
 *
 * Knobs 1..8 (CC 14..21, on nanoKONTROL2 16..23) change the row of values on
 * the screens where things are edited.
 *
 * Faders 1..8 (CC 2..6, 8, 9, 12, on nanoKONTROL2 0..7): velocities on PATTERN.
 */
#include "ctl_map.h"

/* HID usage codes */
#define K_A        0x04u
#define K_C        0x06u
#define K_I        0x0Cu
#define K_K        0x0Eu
#define K_L        0x0Fu
#define K_M        0x10u
#define K_R        0x15u
#define K_S        0x16u
#define K_T        0x17u
#define K_V        0x19u
#define K_X        0x1Bu
#define K_Y        0x1Cu
#define K_Z        0x1Du
#define K_1        0x1Eu
#define K_6        0x23u
#define K_8        0x25u
#define K_9        0x26u
#define K_0        0x27u
#define K_ENTER    0x28u
#define K_ESC      0x29u
#define K_SPACE    0x2Cu
#define K_MINUS    0x2Du
#define K_EQUAL    0x2Eu
#define K_LBRACKET 0x2Fu
#define K_RBRACKET 0x30u
#define K_F1       0x3Au
#define K_F8       0x41u
#define K_F9       0x42u
#define K_F10      0x43u
#define K_F11      0x44u
#define K_F12      0x45u
#define K_INSERT   0x49u
#define K_HOME     0x4Au
#define K_PGUP     0x4Bu
#define K_DELETE   0x4Cu
#define K_END      0x4Du
#define K_PGDN     0x4Eu
#define K_RIGHT    0x4Fu
#define K_LEFT     0x50u
#define K_DOWN     0x51u
#define K_UP       0x52u
#define K_KP_MINUS 0x56u
#define K_KP_PLUS  0x57u
#define K_KP_ENTER 0x58u

static bool set(ctl_cmd_t *cmd, ctl_action_t a, int v)
{
    cmd->action = a;
    cmd->value = (int16_t)v;
    cmd->index = 0u;
    return true;
}

static bool none(ctl_cmd_t *cmd)
{
    cmd->action = CTL_NONE;
    cmd->value = 0;
    cmd->index = 0u;
    return false;
}

bool ctl_from_hid_key(uint8_t usage, uint8_t modifiers, ctl_cmd_t *cmd)
{
    bool ctrl = (modifiers & CTL_HID_MOD_CTRL) != 0u;
    int step = ctrl ? 1 : (modifiers & CTL_HID_MOD_SHIFT) ? 1000 : 100;

    switch (usage) {
    case K_UP:                                  return set(cmd, CTL_UP, step);
    case K_DOWN:                                return set(cmd, CTL_DOWN, -step);
    case K_EQUAL: case K_KP_PLUS:    return set(cmd, CTL_VALUE_DELTA, step);
    case K_MINUS: case K_KP_MINUS: return set(cmd, CTL_VALUE_DELTA, -step);
    default: break;
    }
    if (ctrl) {
        if (usage == K_SPACE)              return set(cmd, CTL_PANIC, 0);
        if (usage == K_S)                  return set(cmd, CTL_SAVE, 0);
        if (usage == K_Z)                  return set(cmd, CTL_UNDO, 0);
        if (usage == K_Y)                  return set(cmd, CTL_REDO, 0);
        if (usage == K_A)                  return set(cmd, CTL_SELECT_ALL, 0);
        if (usage == K_C)                  return set(cmd, CTL_COPY, 0);
        if (usage == K_X)                  return set(cmd, CTL_CUT, 0);
        if (usage == K_V)                  return set(cmd, CTL_PASTE, 0);
        if (usage >= K_1 && usage <= K_6)  return set(cmd, CTL_TAB, usage - K_1);
        return none(cmd);                  /* the other Ctrl combinations come later */
    }
    if (usage >= K_F1 && usage <= K_F8) return set(cmd, CTL_SECTION, usage - K_F1);
    if ((modifiers & CTL_HID_MOD_SHIFT) != 0u && usage >= K_1 && usage < K_1 + 4u) return set(cmd, CTL_HAND, usage - K_1);
    if ((modifiers & CTL_HID_MOD_SHIFT) != 0u && usage >= K_1 + 4u && usage <= K_8) return set(cmd, CTL_ONE_TOUCH, usage - K_1 - 4);
    if (usage >= K_1 && usage <= K_8)   return set(cmd, CTL_MUTE_TOGGLE, usage - K_1);

    switch (usage) {
    case K_SPACE:          return set(cmd, CTL_START_STOP, 0);
    case K_F9:             return set(cmd, CTL_SECTION_BANK, -1);
    case K_F10:            return set(cmd, CTL_SECTION_BANK, 1);
    case K_F11:            return set(cmd, CTL_FILL, 0);
    case K_F12:            return set(cmd, CTL_TAB, 0);
    case K_9:              return set(cmd, CTL_PART_BANK, -1);
    case K_0:              return set(cmd, CTL_PART_BANK, 1);
    case K_PGUP:           return set(cmd, CTL_PAGE, -1);
    case K_PGDN:           return set(cmd, CTL_PAGE, 1);
    case K_HOME:           return set(cmd, CTL_FIRST, 0);
    case K_END:            return set(cmd, CTL_LAST, 0);
    case K_LBRACKET:       return set(cmd, CTL_PARAM, -1);
    case K_RBRACKET:       return set(cmd, CTL_PARAM, 1);
    case K_INSERT:         return set(cmd, CTL_INSERT, 0);
    case K_M:              return set(cmd, CTL_MENU, 0);
    case K_LEFT:           return set(cmd, CTL_LEFT, (modifiers & CTL_HID_MOD_SHIFT) != 0u);
    case K_RIGHT:          return set(cmd, CTL_RIGHT, (modifiers & CTL_HID_MOD_SHIFT) != 0u);
    case K_ENTER: case K_KP_ENTER: return set(cmd, CTL_ENTER, 0);
    case K_DELETE:         return set(cmd, CTL_DELETE, 0);
    case K_R:              return set(cmd, CTL_RECORD, 0);
    case K_T:              return set(cmd, CTL_SWITCH_MODE, 0);
    case K_K:              return set(cmd, CTL_CLICK_TOGGLE, 0);
    case K_C:              return set(cmd, CTL_CHORDS_TOGGLE, 0);
    case K_L:              return set(cmd, CTL_CLICK_OUTPUT, 0);
    case K_X:              return set(cmd, CTL_MIXER, 0);
    case K_I:              return set(cmd, CTL_INIT, 0);
    case K_ESC:            return set(cmd, CTL_BACK, 0);
    default:               return none(cmd);
    }
}

/* ---- MIDI controllers ------------------------------------------------------- */

static ctl_midi_map_t midi_map = CTL_MIDI_NANOKONTROL2;

/* LOOP (nanoKONTROL) / SET (nanoKONTROL2): acts on release unless it was
 * used for something else while down */
static bool     held, held_used;
static uint32_t held_since;
static int16_t  knob_pos[CTL_KNOBS + 1u] = { -1, -1, -1, -1, -1, -1, -1, -1, -1 };  /* -1 = not known; [8] = tempo */
#define TEMPO_KNOB CTL_KNOBS

void ctl_set_midi_map(ctl_midi_map_t map)
{
    midi_map = map;
    held = held_used = false;
    for (unsigned i = 0; i <= CTL_KNOBS; i++) knob_pos[i] = -1;
}

ctl_midi_map_t ctl_midi_map(void) { return midi_map; }

ctl_midi_map_t ctl_midi_map_for_usb(uint16_t vid, uint16_t pid)
{
    if (vid == 0x0944u && pid != 0x0117u) {
        return CTL_MIDI_NANOKONTROL;
    }
    return CTL_MIDI_NANOKONTROL2;
}

static bool turn(unsigned knob, uint8_t pos, bool tempo, ctl_cmd_t *cmd)
{
    int d = knob_pos[knob] < 0 ? 0 : (int)pos - knob_pos[knob];
    knob_pos[knob] = pos;
    if (d == 0) return false;
    (void)(tempo ? set(cmd, CTL_TEMPO_DELTA, d * 100) : set(cmd, CTL_KNOB, d));
    cmd->index = (uint8_t)knob;
    return true;
}

/* returns true when the button was released without having been used */
static bool held_button(bool down, uint32_t now_ms)
{
    if (down) {
        if (!held) {
            held = true;
            held_used = false;
            held_since = now_ms;
        }
        return false;
    }
    bool click = held && !held_used;
    held = false;
    return click;
}

static bool fader(unsigned i, uint8_t v, ctl_cmd_t *cmd)
{
    (void)set(cmd, CTL_FADER, v);
    cmd->index = (uint8_t)i;
    return true;
}

static bool from_nanokontrol(uint8_t d1, uint8_t d2, uint32_t now_ms, ctl_cmd_t *cmd)
{
    bool down = d2 >= 64u;

    if (d1 == 22u) return turn(TEMPO_KNOB, d2, true, cmd);
    if (d1 >= 14u && d1 <= 21u) return turn(d1 - 14u, d2, false, cmd);
    static const uint8_t faders[8] = { 2, 3, 4, 5, 6, 8, 9, 12 };
    for (unsigned i = 0; i < 8u; i++) if (d1 == faders[i]) return fader(i, d2, cmd);
    if (d1 == 13u) return set(cmd, CTL_TEMPO_FADER, d2);
    if (d1 == 49u) return held_button(down, now_ms) && set(cmd, CTL_SWITCH_MODE, 0);   /* held: ctl_midi_hold() */
    if (!down) return false;
    if (d1 >= 23u && d1 <= 30u) return set(cmd, CTL_SECTION, d1 - 23u);
    if (d1 >= 33u && d1 <= 40u) return set(cmd, CTL_MUTE_TOGGLE, d1 - 33u);

    switch (d1) {
    case 31u: return set(cmd, CTL_SECTION_BANK, 1);
    case 41u: return set(cmd, CTL_PART_BANK, 1);
    case 44u: return set(cmd, CTL_RECORD, 0);
    case 45u: return set(cmd, CTL_START, 0);
    case 46u: return set(cmd, CTL_STOP, 0);
    case 47u: return set(cmd, CTL_SECTION_PREV, 0);
    case 48u: return set(cmd, CTL_SECTION_NEXT, 0);
    default:  return false;
    }
}

static bool from_nanokontrol2(uint8_t d1, uint8_t d2, uint32_t now_ms, ctl_cmd_t *cmd)
{
    bool down = d2 >= 64u;

    if (d1 == 23u) {
        if (held) held_used = true;
        return turn(7u, d2, held, cmd);
    }
    if (d1 >= 16u && d1 <= 22u) return turn(d1 - 16u, d2, false, cmd);
    if (d1 <= 7u) return fader(d1, d2, cmd);
    if (d1 == 60u) return held_button(down, now_ms) && set(cmd, CTL_CLICK_TOGGLE, 0);
    if (!down) return false;
    if (d1 >= 32u && d1 <= 39u) return set(cmd, CTL_SECTION, d1 - 32u);
    if (d1 >= 48u && d1 <= 55u) return set(cmd, CTL_MUTE_TOGGLE, d1 - 48u);
    if (d1 >= 64u && d1 <= 71u) return set(cmd, CTL_PART_SELECT, d1 - 64u);

    switch (d1) {
    case 41u: return set(cmd, CTL_START, 0);
    case 42u: return set(cmd, CTL_STOP, 0);
    case 45u: return set(cmd, CTL_RECORD, 0);
    case 43u: return set(cmd, CTL_SECTION_PREV, 0);
    case 44u: return set(cmd, CTL_SECTION_NEXT, 0);
    case 46u: return set(cmd, CTL_SWITCH_MODE, 0);
    case 58u: return set(cmd, CTL_PART_BANK, -1);
    case 59u: return set(cmd, CTL_PART_BANK, 1);
    case 61u: return set(cmd, CTL_SECTION_BANK, -1);
    case 62u: return set(cmd, CTL_SECTION_BANK, 1);
    default:  return false;
    }
}

bool ctl_from_midi(uint8_t status, uint8_t d1, uint8_t d2, uint32_t now_ms, ctl_cmd_t *cmd)
{
    if ((status & 0xF0u) != 0xB0u || d1 > 127u || d2 > 127u) {
        return none(cmd);
    }
    bool ok = midi_map == CTL_MIDI_NANOKONTROL ? from_nanokontrol(d1, d2, now_ms, cmd)
                                                : from_nanokontrol2(d1, d2, now_ms, cmd);
    return ok || none(cmd);
}

bool ctl_midi_hold(uint32_t now_ms, ctl_cmd_t *cmd)
{
    if (midi_map == CTL_MIDI_NANOKONTROL && held && !held_used &&
        (uint32_t)(now_ms - held_since) >= CTL_HOLD_MS) {
        held_used = true;                     /* nothing more on release */
        return set(cmd, CTL_CLICK_TOGGLE, 0);
    }
    return none(cmd);
}

/* ---- M-Audio Oxygen Pro (Mini) ---- */

typedef struct { uint8_t status, d1, action; int8_t value; } button_t;

static const button_t oxygen_buttons[] = {
    /* Mackie Control */
    { 0x90, 94, CTL_START, 0 },         { 0x90, 93, CTL_STOP, 0 },          { 0x90, 95, CTL_RECORD, 0 },
    { 0x90, 91, CTL_SECTION_PREV, 0 },  { 0x90, 92, CTL_SECTION_NEXT, 0 },  { 0x90, 86, CTL_SWITCH_MODE, 0 },
    { 0x90, 46, CTL_SECTION_BANK, -1 }, { 0x90, 47, CTL_SECTION_BANK, 1 },
    /* DAW "User" of the Mini, channel 16 */
    { 0xBF, 115, CTL_START, 0 },        { 0xBF, 114, CTL_STOP, 0 },         { 0xBF, 116, CTL_RECORD, 0 },
    { 0xBF, 112, CTL_SECTION_PREV, 0 }, { 0xBF, 113, CTL_SECTION_NEXT, 0 }, { 0xBF, 117, CTL_SWITCH_MODE, 0 },
    /* Ableton */
    { 0xB0, 118, CTL_START, 0 },        { 0xB0, 117, CTL_STOP, 0 },         { 0xB0, 119, CTL_RECORD, 0 },
    { 0xB0, 115, CTL_SECTION_PREV, 0 }, { 0xB0, 116, CTL_SECTION_NEXT, 0 }, { 0xB0, 114, CTL_SWITCH_MODE, 0 },
    { 0xB0, 110, CTL_SECTION_BANK, -1 }, { 0xB0, 111, CTL_SECTION_BANK, 1 },
};

/* One press may come twice, e.g. as a CC and as MIDI Start: a second STOP would be "all notes off". */
#define OXYGEN_TWICE_MS 50u
static ctl_action_t oxygen_last;
static uint32_t     oxygen_at;
static bool         oxygen_mmc;             /* F0 7F <device> has come */

static ctl_oxygen_t oxygen_do(ctl_action_t a, int v, uint32_t now_ms, ctl_cmd_t *cmd)
{
    bool twice = a == oxygen_last && (uint32_t)(now_ms - oxygen_at) < OXYGEN_TWICE_MS;
    oxygen_last = a;
    oxygen_at = now_ms;
    if (twice) return CTL_OX_IGNORE;
    (void)set(cmd, a, v);
    return CTL_OX_COMMAND;
}

static const button_t *oxygen_button(const uint8_t pkt[4])
{
    uint8_t cable = pkt[0] >> 4, hi = pkt[1] & 0xF0u;
    for (unsigned i = 0; i < sizeof oxygen_buttons / sizeof oxygen_buttons[0]; i++) {
        const button_t *b = &oxygen_buttons[i];
        bool same = b->status == pkt[1] || (b->status == 0x90u && pkt[1] == 0x80u);
        if (same && b->d1 == pkt[2] && (hi == 0xB0u || cable != 0u)) return b;      /* notes of port 1 are keys */
    }
    return 0;
}

bool ctl_oxygen_plays(const uint8_t pkt[4])
{
    uint8_t cin = pkt[0] & 0x0Fu;
    return (pkt[0] >> 4) == 0u && cin >= 0x8u && cin <= 0xEu && oxygen_button(pkt) == 0;
}

ctl_oxygen_t ctl_from_oxygen(const uint8_t pkt[4], uint32_t now_ms, ctl_cmd_t *cmd)
{
    uint8_t cable = pkt[0] >> 4, cin = pkt[0] & 0x0Fu, hi = pkt[1] & 0xF0u;
    (void)none(cmd);

    if (cin == 0x4u) {                                  /* SysEx: begins or goes on */
        oxygen_mmc = pkt[1] == 0xF0u && pkt[2] == 0x7Fu;
        return CTL_OX_IGNORE;
    }
    if (cin == 0x7u) {                                  /* MMC: F0 7F dd | 06 command F7 */
        bool mmc = oxygen_mmc && pkt[1] == 0x06u;
        oxygen_mmc = false;
        switch (mmc ? pkt[2] : 0u) {
        case 1u:          return oxygen_do(CTL_STOP, 0, now_ms, cmd);
        case 2u: case 3u: return oxygen_do(CTL_START, 0, now_ms, cmd);
        case 4u:          return oxygen_do(CTL_SECTION_NEXT, 0, now_ms, cmd);
        case 5u:          return oxygen_do(CTL_SECTION_PREV, 0, now_ms, cmd);
        case 6u:          return oxygen_do(CTL_RECORD, 0, now_ms, cmd);
        default:          return CTL_OX_IGNORE;
        }
    }
    if (cin == 0xFu) {
        if (pkt[1] == 0xFAu || pkt[1] == 0xFBu) return oxygen_do(CTL_START, 0, now_ms, cmd);
        if (pkt[1] == 0xFCu)                    return oxygen_do(CTL_STOP, 0, now_ms, cmd);
        return CTL_OX_IGNORE;
    }
    if (cin < 0x8u || cin > 0xEu) return CTL_OX_IGNORE;

    bool down = (hi == 0x90u && pkt[3] != 0u) || (hi == 0xB0u && pkt[3] >= 64u);
    const button_t *b = oxygen_button(pkt);
    if (b != 0) {
        return down ? oxygen_do((ctl_action_t)b->action, b->value, now_ms, cmd) : CTL_OX_IGNORE;
    }
    return cable == 0u ? CTL_OX_KEYS : CTL_OX_IGNORE;
}

const char *ctl_action_name(ctl_action_t a)
{
    switch (a) {
    case CTL_START_STOP:    return "START/STOP";
    case CTL_START:         return "START";
    case CTL_STOP:          return "STOP";
    case CTL_PANIC:         return "PANIC";
    case CTL_TEMPO_DELTA:   return "TEMPO +/-";
    case CTL_VALUE_DELTA:   return "VALUE +/-";
    case CTL_KNOB:          return "KNOB";
    case CTL_FADER:         return "FADER";
    case CTL_TEMPO_FADER:   return "TEMPO";
    case CTL_SECTION:       return "SECTION";
    case CTL_SECTION_PREV:  return "SECTION <";
    case CTL_SECTION_NEXT:  return "SECTION >";
    case CTL_SECTION_BANK:  return "SECTION BANK";
    case CTL_FILL:          return "FILL";
    case CTL_CANCEL:        return "CANCEL";
    case CTL_MUTE_TOGGLE:   return "MUTE";
    case CTL_PART_BANK:     return "PART BANK";
    case CTL_PART_BANK_SET: return "PART BANK";
    case CTL_SWITCH_MODE:   return "SWITCH MODE";
    case CTL_CLICK_TOGGLE:  return "METRONOME";
    case CTL_CLICK_OUTPUT:  return "METRONOME OUT";
    case CTL_TAB:           return "SCREEN";
    case CTL_RECORD:        return "REC";
    case CTL_PART_SELECT:   return "PART SELECT";
    case CTL_BACK:          return "BACK";
    case CTL_SELECT_ALL:    return "SELECT ALL";
    case CTL_HAND:          return "RIGHT HAND";
    case CTL_ONE_TOUCH:     return "ONE TOUCH";
    case CTL_CHORDS_TOGGLE: return "CHORDS";
    case CTL_MIXER:         return "MIXER";
    case CTL_INIT:          return "INIT";
    default:                return "-";
    }
}
