/*
 * app.c - controls, messages, LEDs and the state shown on the display.
 * Drawing itself is in ui.c.
 *
 * LED map: LD1 green  = playing
 *          LD2 orange = every beat
 *          LD3 red    = blinks fast for 2 s after MIDI bytes were dropped
 *          LD4 blue   = every bar; blinks fast while a section waits; on = fill
 */
#include "app.h"
#include "board.h"
#include "seq_config.h"
#include "seq_engine.h"
#include "midi_out.h"
#include "demo_pattern.h"
#include "ctl_map.h"
#include "ui.h"
#include "touch.h"
#include <stdio.h>
#include <stdarg.h>

#define DEBOUNCE_MS   20u
#define FLASH_TICKS   (SEQ_PPQN / 8u)
#define UI_PERIOD_MS  8u          /* state is compared with the screen this often */
#define ACT_PERIOD_MS 50u         /* MIDI activity: at most 20 times a second */
#define MESSAGE_MS    2000u
#define NOTICE_MS     5000u
#define PART_BANKS    (SEQ_MAX_PARTS / CTL_BANK_SIZE)

static const seq_song_t *song;
static uint16_t     tempo = 12000u;
static uint8_t      section_bank, part_bank;

static bool         btn_raw_last, btn_stable;
static uint32_t     btn_changed_ms;

static char         message[96];
static uint32_t     message_at;
static const char  *notice, *notice2;
static uint32_t     notice_at;

/* MIDI activity, followed per port and channel (stage 1: two parts on the
 * same channel show the same) */
static uint8_t      act_seen[SEQ_MIDI_PORTS][16];
static uint8_t      act_level[SEQ_MIDI_PORTS][16];   /* 0..UI_LEVEL_MAX, fades out */
static uint32_t     act_at;

static uint8_t      usb_flags;
static bool         audio_failed, touch_panel;
static uint32_t     dropped_seen, dropped_at;
static bool         dropped_recent;

static ui_model_t   model;
static uint32_t     ui_at;

/* ---- messages ------------------------------------------------------------- */

static void say(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(message, sizeof message, fmt, ap);
    va_end(ap);
    message_at = board_millis();
}

const char *app_message(void) { return message; }

static const char *sec_name(uint8_t s) { return seq_section_name(song, s); }

static unsigned long bar_of(uint32_t pos) { return pos / seq_song_bar_ticks(song) + 1u; }

/* ---- controls ------------------------------------------------------------ */

static void transport(bool start)
{
    if (start) {
        seq_status_t st;
        seq_engine_status(&st);
        if (!st.running) seq_engine_request_start();
        say("Play: %s", sec_name(st.section));
    } else if (seq_engine_running()) {
        seq_engine_request_stop();
        say("Stop");
    } else {
        seq_engine_request_panic();
        say("Stopped: all notes off");
    }
}

static void nudge_tempo(int delta_x100)
{
    int t = (int)tempo + delta_x100;
    if (t < (int)SEQ_TEMPO_MIN_X100) t = (int)SEQ_TEMPO_MIN_X100;
    if (t > (int)SEQ_TEMPO_MAX_X100) t = (int)SEQ_TEMPO_MAX_X100;
    tempo = (uint16_t)t;
    seq_engine_set_tempo(tempo);
    say("Tempo: %u.%02u", tempo / 100u, tempo % 100u);
}

static void tempo_fader(int pos)
{
    if (seq_engine_running()) {             /* a bump must not spoil the song */
        say("Tempo fader works only when stopped");
        return;
    }
    nudge_tempo((int)SEQ_TEMPO_MIN_X100 + pos * 27500 / 127 - (int)tempo);
}

static void request_section(uint8_t s)
{
    seq_change_t c;
    section_bank = (uint8_t)(seq_section_slot(song, s) / CTL_BANK_SIZE);
    bool playing = seq_engine_preview(s, &c);
    seq_engine_request_section(s);
    if (playing) say("%s: enters at bar %lu", sec_name(s), bar_of(c.target_pos));
    else         say("Start section: %s", sec_name(s));
}

static void section_button(int button)          /* 0..7 in the bank */
{
    uint8_t slot = (uint8_t)(section_bank * CTL_BANK_SIZE + (unsigned)button);
    uint8_t s = seq_slot_section(song, slot);
    if (s == SEQ_NONE) say("Section %u is empty", slot + 1u);
    else               request_section(s);
}

/* previous / next section, counted from the one already requested */
static void step_section(int dir)
{
    seq_status_t st;
    seq_engine_status(&st);
    uint8_t n = seq_slot_count(song);
    uint8_t from = seq_section_slot(song, st.in_fill ? st.fill_target : st.pending != SEQ_NONE ? st.pending : st.section);
    if (n == 0u) return;
    if (from == SEQ_NONE) from = 0u;
    request_section(seq_slot_section(song, (uint8_t)((from + n + dir) % n)));
}

static void step_section_bank(int dir)
{
    int used = (seq_slot_count(song) + (int)CTL_BANK_SIZE - 1) / (int)CTL_BANK_SIZE;   /* the rest is empty */
    if (used < 1) used = 1;
    section_bank = (uint8_t)((section_bank + used + dir) % used);
    unsigned from = section_bank * CTL_BANK_SIZE + 1u;
    say("Sections %u–%u", from, from + CTL_BANK_SIZE - 1u);
}

static void set_part_bank(int bank)
{
    part_bank = (uint8_t)((unsigned)(bank + (int)PART_BANKS) % PART_BANKS);
    unsigned from = part_bank * CTL_BANK_SIZE + 1u;
    say("Keys and controller: parts %u–%u", from, from + CTL_BANK_SIZE - 1u);
}

static void request_fill(void)
{
    seq_status_t st;
    seq_change_t c;
    seq_engine_status(&st);
    if (!st.running)     { say("Fill works only while playing"); return; }
    if (st.in_fill)      { say("Fill: already playing"); return; }
    if (song->sections[st.section].fill == SEQ_NONE) { say("%s has no fill", sec_name(st.section)); return; }
    if (!seq_engine_preview(st.section, &c)) return;
    seq_engine_request_fill();
    say("%s: bar %lu, then %s", sec_name(c.fill), bar_of(c.change_pos), sec_name(st.section));
}

static void cancel_request(void)
{
    seq_status_t st;
    seq_engine_status(&st);
    if (st.in_fill && st.fill_target != st.fill_from) {
        say("Cancelled: %s, back to %s", sec_name(st.fill_target), sec_name(st.fill_from));
    } else if (!st.in_fill && st.pending != SEQ_NONE) {
        say("Cancelled: %s", sec_name(st.pending));
    } else {
        say("Nothing to cancel");
        return;
    }
    seq_engine_cancel_request();
}

static void mute_part(uint8_t p)
{
    if (p >= song->part_count) {
        say("Part %u is empty", p + 1u);
        return;
    }
    bool on = !seq_engine_muted(p);
    seq_engine_set_mute(p, on);
    say("%s: %u %s", on ? "Mute" : "Unmute", p + 1u, seq_part_name(song, p));
}

static void toggle_switch_mode(void)
{
    bool bar = seq_engine_switch_mode() != SEQ_SWITCH_BAR;
    seq_engine_set_switch_mode(bar ? SEQ_SWITCH_BAR : SEQ_SWITCH_END);
    say("Switch: at %s", bar ? "next bar" : "section end");
}

static const char *click_outputs(const seq_click_t *c)
{
    return c->outputs == (SEQ_CLICK_OUT_MIDI | SEQ_CLICK_OUT_AUDIO) ? "MIDI + headphones"
         : c->outputs == SEQ_CLICK_OUT_MIDI ? "MIDI only" : "headphones only";
}

static void toggle_click(void)
{
    seq_click_t c;
    seq_engine_get_click(&c);
    c.enabled = !c.enabled;
    seq_engine_set_click(&c);
    if (c.enabled) say("Metronome: on, %s", click_outputs(&c));
    else           say("Metronome: off");
}

static void cycle_click_output(void)
{
    seq_click_t c;
    seq_engine_get_click(&c);
    if (c.outputs == (SEQ_CLICK_OUT_MIDI | SEQ_CLICK_OUT_AUDIO)) c.outputs = SEQ_CLICK_OUT_MIDI;
    else if (c.outputs == SEQ_CLICK_OUT_MIDI)                     c.outputs = SEQ_CLICK_OUT_AUDIO;
    else                                                          c.outputs = SEQ_CLICK_OUT_MIDI | SEQ_CLICK_OUT_AUDIO;
    seq_engine_set_click(&c);
    say("Metronome: %s%s", click_outputs(&c), c.enabled ? "" : "  (K = on)");
}

static void show_tab(int tab)
{
    static const char *name[6] = { "PLAY", "SECTIONS", "PATTERN", "SONG", "PARTS", "SYSTEM" };
    if (tab > 0 && tab < 6) say("%s: Coming soon", name[tab]);   /* PLAY is always open in stage 1 */
}

void app_command(const struct ctl_cmd *cmd)
{
    switch (cmd->action) {
    case CTL_START_STOP:    transport(!seq_engine_running()); break;
    case CTL_START:         transport(true); break;
    case CTL_STOP:          transport(false); break;
    case CTL_PANIC:         seq_engine_request_panic(); say("PANIC: all notes off"); break;
    case CTL_TEMPO_DELTA:   nudge_tempo(cmd->value); break;
    case CTL_TEMPO_FADER:   tempo_fader(cmd->value); break;
    case CTL_SECTION:       section_button(cmd->value); break;
    case CTL_SECTION_PREV:  step_section(-1); break;
    case CTL_SECTION_NEXT:  step_section(1); break;
    case CTL_SECTION_BANK:  step_section_bank(cmd->value); break;
    case CTL_FILL:          request_fill(); break;
    case CTL_CANCEL:        cancel_request(); break;
    case CTL_MUTE_TOGGLE:   mute_part((uint8_t)(part_bank * CTL_BANK_SIZE + (unsigned)cmd->value)); break;
    case CTL_PART_BANK:     set_part_bank(part_bank + cmd->value); break;
    case CTL_PART_BANK_SET: set_part_bank(cmd->value); break;
    case CTL_SWITCH_MODE:   toggle_switch_mode(); break;
    case CTL_CLICK_TOGGLE:  toggle_click(); break;
    case CTL_CLICK_OUTPUT:  cycle_click_output(); break;
    case CTL_TAB:           show_tab(cmd->value); break;
    case CTL_BACK:          break;             /* no layers yet and PLAY is open: nothing to close */
    default:                break;
    }
}

/* ---- touch ------------------------------------------------------------------ */

static bool on_down(ui_target_t target, int arg)
{
    /* These act at once. While stopped, sections and parts wait for the finger
     * to go up, because holding them means something else. */
    if (target == UI_TRANSPORT) {
        transport(!seq_engine_running());
        return true;
    }
    if (!seq_engine_running()) return false;
    if (target == UI_SECTION) { section_button(arg); return true; }
    if (target == UI_PART)    { mute_part((uint8_t)arg); return true; }
    return false;
}

static void on_tap(ui_target_t target, int arg)
{
    switch (target) {
    case UI_POSITION:     say("Go to position: Coming soon"); break;
    case UI_TEMPO:        say("Tempo: drag up or right = faster, down or left = slower"); break;
    case UI_PROJECT:      say("FILES: Coming soon"); break;
    case UI_SWITCH:       toggle_switch_mode(); break;
    case UI_CLICK:        toggle_click(); break;
    case UI_DEVICES:      say("DEVICES: Coming soon"); break;
    case UI_NEXT:         cancel_request(); break;
    case UI_FILL:         request_fill(); break;
    case UI_SECTION:      section_button(arg); break;
    case UI_SECTION_BANK: step_section_bank(1); break;
    case UI_PART:         mute_part((uint8_t)arg); break;
    case UI_PART_BANK:    set_part_bank(arg); break;
    case UI_TAB:
        if (arg < 6)       show_tab(arg);
        else if (arg == 6) say("UNDO: Coming soon");
        else if (arg == 7) say("MENU: Coming soon");
        break;                                  /* BACK: nothing to close on PLAY */
    default:              break;
    }
}

static bool on_hold(ui_target_t target)
{
    switch (target) {
    case UI_CLICK:        cycle_click_output(); return true;
    case UI_SECTION_BANK: step_section_bank(-1); return true;
    case UI_SECTION:      show_tab(1); return true;
    case UI_PART:         show_tab(4); return true;
    default:              return false;         /* still a tap when the finger goes up */
    }
}

static bool on_touch(touch_event_t e, ui_target_t target, int arg, int steps)
{
    switch (e) {
    case TOUCH_DOWN: return on_down(target, arg);
    case TOUCH_TAP:  on_tap(target, arg); return true;
    case TOUCH_HOLD: return on_hold(target);
    case TOUCH_DRAG:
        if (target != UI_TEMPO) return false;
        nudge_tempo(steps * 100);
        return true;
    }
    return false;
}

void app_usb_status(uint8_t flags)
{
    uint8_t gone = usb_flags & (uint8_t)~flags;
    uint8_t come = flags & (uint8_t)~usb_flags;
    usb_flags = flags;
    if ((gone & APP_USB_MIDI) != 0u) {
        ctl_set_midi_map(ctl_midi_map());      /* forget held buttons and knob positions */
        notice = "NK DISCONNECTED";
        notice2 = !touch_panel ? "control: keyboard" : (flags & APP_USB_KBD) != 0u ? "control: touch, keyboard" : "control: touch";
        notice_at = board_millis();
    } else if ((gone & APP_USB_KBD) != 0u) {
        notice = "KEYBOARD DISCONNECTED";
        notice2 = !touch_panel ? "control: nanoKONTROL, USER button"
                : (flags & APP_USB_MIDI) != 0u ? "control: touch, nanoKONTROL" : "control: touch";
        notice_at = board_millis();
    } else if ((come & (APP_USB_MIDI | APP_USB_KBD)) != 0u) {
        notice = 0;
    }
}

void app_audio_status(bool ok) { audio_failed = !ok; }

uint16_t app_tempo(void)            { return tempo; }
uint8_t  app_track_count(void)      { return song->part_count; }
bool     app_track_muted(uint8_t p) { return seq_engine_muted(p); }

void app_click_text(char *buf, size_t n)
{
    seq_click_t c;
    seq_engine_get_click(&c);
    snprintf(buf, n, "%s (%s)", c.enabled ? "on" : "off", click_outputs(&c));
}

void app_section_text(char *buf, size_t n)
{
    seq_status_t st;
    seq_engine_status(&st);
    const char *mode = seq_engine_switch_mode() == SEQ_SWITCH_BAR ? "BAR" : "END";
    if (st.in_fill)                  snprintf(buf, n, "%s -> %s  [%s]", sec_name(st.section), sec_name(st.fill_target), mode);
    else if (st.pending != SEQ_NONE) snprintf(buf, n, "%s -> %s (waits)  [%s]", sec_name(st.section), sec_name(st.pending), mode);
    else                             snprintf(buf, n, "%s  [%s]", sec_name(st.section), mode);
}

/* ---- display ---------------------------------------------------------------- */

static void update_activity(uint32_t now)
{
    if ((uint32_t)(now - act_at) < ACT_PERIOD_MS) return;
    act_at = now;
    for (uint8_t p = 0; p < SEQ_MIDI_PORTS; p++) {
        for (uint8_t ch = 0; ch < 16u; ch++) {
            uint8_t seen = midi_out_activity(p, ch);
            uint32_t l = act_level[p][ch];
            l = l > 8u ? l * 3u / 4u : 0u;
            if (seen != act_seen[p][ch]) {
                uint32_t hit = 10u + midi_out_last_velocity(p, ch) * (UI_LEVEL_MAX - 10u) / 127u;
                act_seen[p][ch] = seen;
                if (hit > l) l = hit;
            }
            act_level[p][ch] = (uint8_t)l;
        }
    }
}

static void draw(uint32_t now)
{
    if ((uint32_t)(now - ui_at) < UI_PERIOD_MS) return;
    ui_at = now;
    if (message[0] && (uint32_t)(now - message_at) >= MESSAGE_MS) message[0] = 0;
    if (notice && (uint32_t)(now - notice_at) >= NOTICE_MS) notice = 0;

    model.song = song;
    seq_engine_status(&model.st);
    model.has_change = seq_engine_change(&model.change);
    model.switch_mode = seq_engine_switch_mode();
    seq_engine_get_click(&model.click);
    model.tempo_x100 = tempo;
    model.mute_mask = 0u;
    for (uint8_t p = 0; p < song->part_count; p++) {
        const seq_part_t *part = &song->parts[p];
        if (seq_engine_muted(p)) model.mute_mask |= 1ul << p;
        model.level[p] = act_level[part->port][part->channel];
    }
    model.section_bank = section_bank;
    model.part_bank = part_bank;
    model.touch = touch_panel;
    model.keyboard = (usb_flags & APP_USB_KBD) != 0u;
    model.controller = (usb_flags & APP_USB_MIDI) != 0u;
    model.controller2 = ctl_midi_map() == CTL_MIDI_NANOKONTROL2;
    model.audio_failed = audio_failed;
    model.message = message;
    model.notice = notice;
    model.notice2 = notice2;
    ui_draw(&model);
}

/* ---- main ------------------------------------------------------------------ */

void app_init_song(const seq_song_t *s)
{
    song = s;
    section_bank = part_bank = 0u;
    message[0] = 0;
    notice = 0;
    midi_out_init();
    seq_engine_init();
    seq_engine_set_tempo(tempo);
    seq_engine_set_clock_out(SEQ_PORT_OUT_B, false);   /* clock on OUT-A only for now */
    seq_engine_set_song(song);
    for (uint8_t i = 0; i < BOARD_LED_COUNT; i++) {
        board_led(i, false);
    }
    touch_reset();
    ui_invalidate();
    seq_engine_request_start();             /* play at power-up */
}

void app_init(void) { app_init_song(demo_song()); }

static void leds(uint32_t now)
{
    seq_status_t st;
    seq_engine_status(&st);
    uint32_t tick = st.position ? st.position - 1u : 0u;    /* last processed tick */
    bool fast = ((now / 100u) & 1u) != 0u;

    uint32_t dropped = midi_out_dropped(0) + midi_out_dropped(1);
    if (dropped != dropped_seen) {
        dropped_seen = dropped;
        dropped_at = now;
        dropped_recent = true;
    } else if (dropped_recent && (uint32_t)(now - dropped_at) >= 2000u) {
        dropped_recent = false;
    }
    board_led(0, st.running);
    board_led(1, st.running && (tick % st.beat_len) < FLASH_TICKS);
    board_led(2, dropped_recent && fast);
    board_led(3, st.in_fill || (st.pending != SEQ_NONE ? fast : st.running && (tick % st.bar_len) < FLASH_TICKS));
}

void app_poll(void)
{
    uint32_t now = board_millis();
    ctl_cmd_t cmd;

    bool raw = board_button();
    if (raw != btn_raw_last) {
        btn_raw_last = raw;
        btn_changed_ms = now;
    } else if (raw != btn_stable && (uint32_t)(now - btn_changed_ms) >= DEBOUNCE_MS) {
        btn_stable = raw;
        if (raw) transport(!seq_engine_running());
    }
    if (ctl_midi_hold(now, &cmd)) app_command(&cmd);

    board_touch_t fingers[BOARD_TOUCH_MAX];
    int n = board_touch(fingers);
    if (n < 0) touch_reset();                   /* a panel that stops answering is not a tap */
    touch_panel = n >= 0;
    touch_update(fingers, n > 0 ? n : 0, now, on_touch);

    leds(now);
    update_activity(now);
    draw(now);
}
