/*
 * app.c - demo song, USER button = start/stop, LEDs as a metronome,
 * section view on the display (if there is one).
 *
 * LED map: LD1 green  = playing
 *          LD2 orange = every beat
 *          LD3 red    = MIDI bytes dropped (buffer overflow)
 *          LD4 blue   = every bar; blinks fast while a section is pending
 */
#include "app.h"
#include "board.h"
#include "seq_config.h"
#include "seq_engine.h"
#include "midi_out.h"
#include "demo_pattern.h"
#include "ctl_map.h"
#include <stdio.h>

#define STEP_TICKS   (SEQ_PPQN / 4u)
#define DEBOUNCE_MS  20u
#define FLASH_TICKS  (SEQ_PPQN / 8u)

#define RGB565(r, g, b) (uint16_t)((((r) & 0xF8u) << 8) | (((g) & 0xFCu) << 3) | ((b) >> 3))

static const seq_song_t *song;
static uint16_t     tempo = 12000u;

static bool         btn_raw_last, btn_stable;
static uint32_t     btn_changed_ms;

static uint32_t     drawn_key = 0xFFFFFFFFu;

/* MIDI activity per channel of OUT-A: lit for ACT_MS after a message */
#define ACT_MS 120u
static uint8_t      act_seen[16];
static uint32_t     act_until[16];
static uint8_t      act_vel[16];
static uint16_t     act_lit;           /* bit per channel, recomputed every poll */
static uint16_t     act_used;          /* bit per channel that ever had activity */

/* USB host / control devices */
#define CTL_FLASH_MS 150u
static uint8_t      usb_flags;
static int8_t       audio_ok = -1;      /* -1 unknown (simulator), 0 failed, 1 ok */
static uint32_t     ctl_flash_until;

static void update_activity(uint32_t now)
{
    uint16_t lit = 0;
    for (uint8_t ch = 0; ch < 16u; ch++) {
        uint8_t c = midi_out_activity(SEQ_PORT_OUT_A, ch);
        if (c != act_seen[ch]) {
            act_seen[ch] = c;
            act_until[ch] = now + ACT_MS;
            act_vel[ch] = midi_out_last_velocity(SEQ_PORT_OUT_A, ch);
            act_used |= (uint16_t)(1u << ch);
        }
        if ((int32_t)(act_until[ch] - now) > 0) lit |= (uint16_t)(1u << ch);
    }
    act_lit = lit;
}

/* ---- controls ------------------------------------------------------------ */

void app_start_stop(void)
{
    if (seq_engine_running()) {
        seq_engine_request_stop();
    } else {
        seq_engine_request_start();
    }
}

void app_tempo_nudge(int delta_x100)
{
    int t = (int)tempo + delta_x100;
    if (t < (int)SEQ_TEMPO_MIN_X100) t = (int)SEQ_TEMPO_MIN_X100;
    if (t > (int)SEQ_TEMPO_MAX_X100) t = (int)SEQ_TEMPO_MAX_X100;
    app_tempo_set((uint16_t)t);
}

void app_tempo_set(uint16_t bpm_x100)
{
    if (bpm_x100 < SEQ_TEMPO_MIN_X100) bpm_x100 = SEQ_TEMPO_MIN_X100;
    if (bpm_x100 > SEQ_TEMPO_MAX_X100) bpm_x100 = SEQ_TEMPO_MAX_X100;
    tempo = bpm_x100;
    seq_engine_set_tempo(tempo);
}

uint16_t app_tempo(void)            { return tempo; }
uint8_t  app_track_count(void)      { return song->part_count; }
bool     app_track_muted(uint8_t p) { return seq_engine_muted(p); }
uint8_t  app_section_count(void)    { return song->section_count; }

void app_toggle_mute(uint8_t p)
{
    if (p < song->part_count) {
        seq_engine_set_mute(p, !seq_engine_muted(p));
        drawn_key = 0xFFFFFFFFu;            /* force redraw */
    }
}

void app_request_section(uint8_t s)
{
    seq_engine_request_section(s);
    drawn_key = 0xFFFFFFFFu;
}

void app_toggle_switch_mode(void)
{
    seq_engine_set_switch_mode(seq_engine_switch_mode() == SEQ_SWITCH_BAR ? SEQ_SWITCH_END : SEQ_SWITCH_BAR);
    drawn_key = 0xFFFFFFFFu;
}

void app_toggle_click(void)
{
    seq_click_t c;
    seq_engine_get_click(&c);
    c.enabled = !c.enabled;
    seq_engine_set_click(&c);
}

bool app_click_on(void)
{
    seq_click_t c;
    seq_engine_get_click(&c);
    return c.enabled;
}

void app_cycle_click_output(void)
{
    seq_click_t c;
    seq_engine_get_click(&c);
    if (c.outputs == (SEQ_CLICK_OUT_MIDI | SEQ_CLICK_OUT_AUDIO)) c.outputs = SEQ_CLICK_OUT_MIDI;
    else if (c.outputs == SEQ_CLICK_OUT_MIDI)                     c.outputs = SEQ_CLICK_OUT_AUDIO;
    else                                                          c.outputs = SEQ_CLICK_OUT_MIDI | SEQ_CLICK_OUT_AUDIO;
    seq_engine_set_click(&c);
}

void app_click_text(char *buf, size_t n)
{
    seq_click_t c;
    seq_engine_get_click(&c);
    const char *out = c.outputs == (SEQ_CLICK_OUT_MIDI | SEQ_CLICK_OUT_AUDIO) ? "MIDI + urzadzenie"
                    : c.outputs == SEQ_CLICK_OUT_MIDI ? "MIDI" : "urzadzenie";
    snprintf(buf, n, "%s (%s)", c.enabled ? "wl" : "wyl", out);
}

/* previous / next section, counted from the one already requested */
static void step_section(int dir)
{
    uint8_t n = song->section_count;
    if (n == 0u) return;
    seq_status_t st;
    seq_engine_status(&st);
    uint8_t base = st.pending != SEQ_NONE ? st.pending : st.section;
    app_request_section((uint8_t)((base + n + dir) % n));
}

void app_command(const struct ctl_cmd *cmd)
{
    switch (cmd->action) {
    case CTL_START_STOP:   app_start_stop(); break;
    case CTL_START:        if (!seq_engine_running()) seq_engine_request_start(); break;
    case CTL_STOP:         if (seq_engine_running()) seq_engine_request_stop(); break;
    case CTL_TEMPO_DELTA:  app_tempo_nudge(cmd->value); break;
    case CTL_TEMPO_SET:    app_tempo_set((uint16_t)cmd->value); break;
    case CTL_SECTION:      if ((uint8_t)cmd->value < song->section_count) app_request_section((uint8_t)cmd->value); break;
    case CTL_SECTION_PREV: step_section(-1); break;
    case CTL_SECTION_NEXT: step_section(1); break;
    case CTL_MUTE_TOGGLE:  app_toggle_mute((uint8_t)cmd->value); break;
    case CTL_SWITCH_MODE:  app_toggle_switch_mode(); break;
    case CTL_CLICK_TOGGLE: app_toggle_click(); break;
    case CTL_CLICK_OUTPUT: app_cycle_click_output(); break;
    default:               return;
    }
    ctl_flash_until = board_millis() + CTL_FLASH_MS;
    drawn_key = 0xFFFFFFFFu;
}

void app_usb_status(uint8_t flags)
{
    if (flags != usb_flags) {
        usb_flags = flags;
        drawn_key = 0xFFFFFFFFu;
    }
}

void app_audio_status(bool ok)
{
    audio_ok = ok ? 1 : 0;
    drawn_key = 0xFFFFFFFFu;
}

static const char *sec_name(uint8_t s)
{
    return (s < song->section_count && song->sections[s].name) ? song->sections[s].name : "?";
}

void app_section_text(char *buf, size_t n)
{
    seq_status_t st;
    seq_engine_status(&st);
    const char *mode = seq_engine_switch_mode() == SEQ_SWITCH_BAR ? "takt" : "koniec sekcji";
    if (st.in_fill) {
        snprintf(buf, n, "%s -> %s  [%s]", sec_name(st.section), sec_name(st.fill_target), mode);
    } else if (st.pending != SEQ_NONE) {
        snprintf(buf, n, "%s -> %s (czeka)  [%s]", sec_name(st.section), sec_name(st.pending), mode);
    } else {
        snprintf(buf, n, "%s  [%s]", sec_name(st.section), mode);
    }
}

/* ---- display --------------------------------------------------------------- */

static void fill(uint16_t *fb, int x, int y, int w, int h, uint16_t c)
{
    for (int j = y; j < y + h; j++) {
        if (j < 0 || j >= (int)BOARD_FB_H) continue;
        uint16_t *row = fb + (uint32_t)j * BOARD_FB_W;
        for (int i = x; i < x + w; i++) {
            if (i >= 0 && i < (int)BOARD_FB_W) row[i] = c;
        }
    }
}

static bool step_has_note(const seq_clip_t *c, uint32_t step)
{
    uint32_t from = step * STEP_TICKS, to = from + STEP_TICKS;
    for (uint16_t i = 0; i < c->count; i++) {
        uint32_t t = c->events[i].tick;
        if (t >= to) break;
        if (t >= from && (c->events[i].status & 0xF0u) == 0x90u && c->events[i].d2) return true;
    }
    return false;
}

/* Section blocks across the top: current = bright, pending = blinking. */
static void draw_sections(uint16_t *fb, const seq_status_t *st, bool blink)
{
    for (uint8_t s = 0; s < song->section_count && s < 8u; s++) {
        bool is_fill_sec = false;
        for (uint8_t k = 0; k < song->section_count; k++) {
            if (song->sections[k].fill == s) is_fill_sec = true;
        }
        uint16_t c = is_fill_sec ? RGB565(60, 50, 80) : RGB565(50, 60, 80);
        if (s == st->section) c = st->in_fill ? RGB565(200, 90, 255) : RGB565(60, 200, 255);
        bool waiting = (st->pending == s) || (st->in_fill && st->fill_target == s);
        if (waiting && blink) c = RGB565(255, 200, 40);
        fill(fb, 10 + (int)s * 98, 50, 90, 18, c);
    }
}

/* 16 boxes along the bottom: one per MIDI channel of OUT-A. A box flashes
 * on every message of that channel, brighter for louder notes; channel 10
 * (drums) is orange, the others cyan. A thin bar marks used channels. */
static void draw_activity(uint16_t *fb)
{
    const int y = 410, h = 50, w = 44, gap = 5, x0 = 12;
    for (uint8_t ch = 0; ch < 16u; ch++) {
        int x = x0 + ch * (w + gap);
        bool lit = (act_lit >> ch) & 1u;
        uint32_t v = act_vel[ch] ? act_vel[ch] : 100u;      /* CC/PC: medium */
        uint32_t k = 80u + (v * 175u) / 127u;               /* 80..255 */
        uint16_t c;
        if (!lit)            c = RGB565(34, 36, 44);
        else if (ch == 9u)   c = RGB565(k, (k * 140u) / 255u, 20);
        else                 c = RGB565(20, (k * 200u) / 255u, k);
        fill(fb, x, y, w, h, c);
        if ((act_used >> ch) & 1u) fill(fb, x, y + h + 3, w, 3, RGB565(90, 90, 110));
        /* channel number as 1..16 tick marks: groups of 4 */
        for (uint8_t t = 0; t <= (ch % 4u); t++) fill(fb, x + 4 + t * 6, y + 4, 3, 6, RGB565(200, 200, 210));
        if (ch % 4u == 0u) fill(fb, x, y - 6, 3, 4, RGB565(140, 140, 160));
    }
}

/* top bar, left: USB power, device, MIDI controller, keyboard; white
 * frame flashes when a control command arrived */
static void draw_usb(uint16_t *fb, bool flash)
{
    static const uint8_t bit[4] = { APP_USB_VBUS, APP_USB_DEV, APP_USB_MIDI, APP_USB_KBD };
    static const uint16_t on[4] = { RGB565(230, 60, 60), RGB565(200, 200, 210),
                                    RGB565(60, 220, 120), RGB565(60, 160, 255) };
    if (usb_flags == 0u) return;
    for (int i = 0; i < 4; i++) {
        int x = 10 + i * 32;
        if (flash) fill(fb, x - 2, 6, 28, 28, RGB565(255, 255, 255));
        fill(fb, x, 8, 24, 24, (usb_flags & bit[i]) ? on[i] : RGB565(40, 40, 48));
    }
}

/* top bar, next to USB: metronome. Two boxes, MIDI (orange) and device
 * (green), lit when the metronome is on and that output is selected; the
 * device box has a red frame when the board audio failed to start. */
static void draw_click(uint16_t *fb)
{
    seq_click_t c;
    seq_engine_get_click(&c);
    const int x = 160;
    bool midi = c.enabled && (c.outputs & SEQ_CLICK_OUT_MIDI);
    bool dev  = c.enabled && (c.outputs & SEQ_CLICK_OUT_AUDIO);
    fill(fb, x, 8, 24, 24, midi ? RGB565(255, 150, 30) : RGB565(40, 40, 48));
    if (audio_ok == 0) fill(fb, x + 30, 6, 28, 28, RGB565(230, 40, 40));
    fill(fb, x + 32, 8, 24, 24, dev ? RGB565(60, 220, 120) : RGB565(40, 40, 48));
}

static void draw(uint32_t now_tick, bool running)
{
    uint16_t *fb = board_fb();
    if (fb == 0) {
        return;
    }
    seq_status_t st;
    seq_engine_status(&st);
    bool blink = ((board_millis() / 200u) & 1u) != 0u;
    uint32_t mute_mask = 0;
    for (uint8_t p = 0; p < song->part_count && p < 24u; p++) {
        if (seq_engine_muted(p)) mute_mask |= 1u << p;
    }
    uint32_t key = (running ? st.section_pos / STEP_TICKS : 0x00FFFFu) ^ (mute_mask << 8) ^
                   ((uint32_t)st.section << 26) ^ ((uint32_t)(st.pending & 0x1Fu) << 20) ^
                   ((uint32_t)st.in_fill << 31) ^ ((st.pending != SEQ_NONE && blink) ? 0x40000000u : 0u) ^
                   ((uint32_t)act_lit * 2654435761u);
    bool flash = (int32_t)(ctl_flash_until - board_millis()) > 0;
    seq_click_t ck;
    seq_engine_get_click(&ck);
    key ^= ((uint32_t)usb_flags << 12) ^ (flash ? 0x00800000u : 0u) ^
           ((uint32_t)(ck.enabled ? 1u + ck.outputs : 0u) << 16) ^ ((uint32_t)(audio_ok + 1) << 24);
    if (key == drawn_key) {
        return;                             /* nothing changed */
    }
    drawn_key = key;

    const uint16_t bg = RGB565(16, 18, 24);
    fill(fb, 0, 0, (int)BOARD_FB_W, (int)BOARD_FB_H, bg);
    fill(fb, 0, 0, (int)BOARD_FB_W, 40, running ? RGB565(20, 110, 60) : RGB565(70, 70, 80));

    uint32_t beat = (now_tick / SEQ_PPQN) % 4u;
    for (uint32_t b = 0; b < 4u; b++) {
        uint16_t c = (running && b == beat) ? RGB565(255, 200, 40) : RGB565(40, 40, 48);
        fill(fb, 600 + (int)b * 46, 8, 38, 24, c);
    }
    draw_usb(fb, flash);
    draw_click(fb);
    draw_sections(fb, &st, blink);
    draw_activity(fb);

    /* section progress bar */
    if (st.section_len) {
        int w = (int)((uint64_t)(BOARD_FB_W - 20u) * st.section_pos / st.section_len);
        fill(fb, 10, 74, (int)BOARD_FB_W - 20, 4, RGB565(40, 40, 48));
        fill(fb, 10, 74, w, 4, st.in_fill ? RGB565(200, 90, 255) : RGB565(60, 200, 255));
    }

    /* per part: 16 steps of the pattern bar that is playing now */
    const seq_section_t *sec = &song->sections[st.section];
    for (uint8_t p = 0; p < song->part_count && p < 3u; p++) {   /* rows above the MIDI strip */
        const seq_clip_t *c = sec->pattern[p];
        bool m = seq_engine_muted(p);
        int y = 100 + p * 95;
        fill(fb, 10, y, 14, 60, m ? RGB565(90, 40, 40) : RGB565(60, 160, 255));
        if (c == 0) continue;
        uint32_t ppos = running ? st.section_pos % c->length : 0u;
        uint32_t bar_steps = 16u;
        uint32_t base = (ppos / STEP_TICKS) / bar_steps * bar_steps;
        uint32_t steps = c->length / STEP_TICKS;
        for (uint32_t s = 0; s < bar_steps; s++) {
            uint32_t step = base + s;
            uint16_t col;
            if (step >= steps)                                  col = RGB565(25, 25, 30);
            else if (running && step == ppos / STEP_TICKS)       col = m ? RGB565(140, 140, 140) : RGB565(255, 255, 255);
            else if (step_has_note(c, step))                     col = m ? RGB565(60, 60, 70) : RGB565(255, 120, 30);
            else                                                 col = RGB565(45, 45, 55);
            if (s % 4u == 0u) fill(fb, 40 + (int)s * 47, y - 6, 42, 3, RGB565(110, 110, 130));
            fill(fb, 40 + (int)s * 47, y, 42, 60, col);
        }
    }
    board_fb_flush();
}

/* ---- main ------------------------------------------------------------------ */

void app_init(void)
{
    song = demo_song();
    midi_out_init();
    seq_engine_init();
    seq_engine_set_tempo(tempo);
    seq_engine_set_clock_out(SEQ_PORT_OUT_B, false);   /* clock on OUT-A only for now */
    seq_engine_set_song(song);
    for (uint8_t i = 0; i < BOARD_LED_COUNT; i++) {
        board_led(i, false);
    }
    seq_engine_request_start();             /* play at power-up */
}

void app_poll(void)
{
    uint32_t now = board_millis();

    bool raw = board_button();
    if (raw != btn_raw_last) {
        btn_raw_last = raw;
        btn_changed_ms = now;
    } else if (raw != btn_stable && (uint32_t)(now - btn_changed_ms) >= DEBOUNCE_MS) {
        btn_stable = raw;
        if (raw) {
            app_start_stop();
        }
    }

    bool running = seq_engine_running();
    uint32_t pos = seq_engine_position();
    uint32_t tick = pos ? pos - 1u : 0u;    /* last processed tick */
    seq_status_t st;
    seq_engine_status(&st);
    bool waiting = st.pending != SEQ_NONE || st.in_fill;

    board_led(0, running);
    board_led(1, running && (tick % SEQ_PPQN) < FLASH_TICKS);
    board_led(2, (midi_out_dropped(0) | midi_out_dropped(1)) != 0u);
    board_led(3, waiting ? ((now / 100u) & 1u) != 0u
                         : running && (tick % (4u * SEQ_PPQN)) < FLASH_TICKS);

    update_activity(now);
    draw(tick, running);
}
