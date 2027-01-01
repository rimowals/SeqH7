/*
 * ui.c - see ui.h. Coordinates follow makiety/strefy.csv of the UX design.
 *
 * The screen is a list of zones. Each has a drawing function that always
 * draws the whole zone. ui_draw() first runs them all in hash mode (gfx.h)
 * and then draws only the zones whose hash differs from what the back buffer
 * holds. Hashes are kept per frame buffer, so double buffering needs no
 * bookkeeping: a buffer catches up with the changes it missed.
 */
#include "ui.h"
#include "sections.h"
#include "sounds.h"
#include "devices.h"
#include "hands.h"
#include "inputs.h"
#include "metronome.h"
#include "harms.h"
#include "chords.h"
#include "import.h"
#include "typing.h"
#include "version.h"
#include "gfx.h"
#include "board.h"
#include <stdio.h>
#include <string.h>

#define DRAW_BUDGET_MS 10u         /* past this, activity bars wait for the next frame */

static const ui_model_t *m;
static const char *why_silent(int p) { return m->solo_mask ? "NO SOLO" : (m->own_mute >> p) & 1u ? "MUTE" : ""; }
static uint32_t tick;               /* the tick sounding now */
static uint8_t  order[SEQ_MAX_SECTIONS];    /* SECTIONS: the list, fills at the end */
static int      sel_row;                    /* the chosen section in it */

static int col(int c) { return 4 + 88 * c; }       /* c = 0..8 */

/* ---- top bar ------------------------------------------------------------------ */

static void z_transport(int arg)
{
    (void)arg;
    bool on = m->st.running;
    if (m->rec == 2 || m->st.count_in) {
        gfx_rect(4, 2, 84, 48, m->rec == 2 || m->rec_blink ? C_RED : C_PANEL2);
        uint16_t c = m->rec == 2 || m->rec_blink ? C_BLACK : C_RED;
        gfx_rect(36, 8, 20, 20, c);
        gfx_text(46, 32, 16, c, GFX_CENTER, 0, m->rec == 2 ? "REC" : "COUNT");
        return;
    }
    gfx_rect(4, 2, 84, 48, on ? C_GREEN : C_PANEL2);
    if (m->rec == 1 && m->rec_blink) gfx_frame(4, 2, 84, 48, 4, C_RED);
    if (on) gfx_play(38, 8, 20, C_BLACK);
    else    gfx_rect(36, 8, 20, 20, C_WHITE);
    gfx_text(46, 32, 16, on ? C_BLACK : C_WHITE, GFX_CENTER, 0, !on ? "STOP" : m->st.chain ? "SONG" : "PLAY");
}

static void z_position(int arg)
{
    (void)arg;
    char b[24];
    uint32_t bar = tick / m->st.bar_len + 1u;
    uint32_t beat = (tick % m->st.bar_len) / m->st.beat_len;
    uint32_t n = m->song->meter_num;
    bool count = m->st.count_in != 0u;
    gfx_rect(92, 2, 172, 48, C_PANEL1);
    snprintf(b, sizeof b, "%03lu.%lu", (unsigned long)(bar % 1000u), (unsigned long)(beat + 1u));
    if (count) {                                    /* "-1.3": the third beat of the last bar before the start */
        uint32_t left = (m->st.count_in + m->st.bar_len - 1u) / m->st.bar_len;
        beat = (left * m->st.bar_len - m->st.count_in) / m->st.beat_len;
        snprintf(b, sizeof b, " -%lu.%lu", (unsigned long)left, (unsigned long)(beat + 1u));
    }
    gfx_text(beat >= 9u ? 94 : 100, 10, 32, count ? C_RED : C_WHITE, GFX_LEFT, 0, b);
    if (n > 8u) {                                   /* a number instead of fields */
        snprintf(b, sizeof b, "/%lu", (unsigned long)n);
        gfx_text(258, 14, 24, C_DIM, GFX_RIGHT, 0, b);
        return;
    }
    int w = n <= 4u ? 14 : 8, step = n <= 4u ? 18 : 9;
    for (uint32_t i = 0; i < n; i++) {
        gfx_rect(190 + (int)i * step, 18, w, 16, (m->st.running || count) && i == beat ? C_WHITE : C_LINE);
    }
}

static void z_tempo(int arg)
{
    (void)arg;
    char b[24];
    gfx_rect(268, 2, 84, 48, C_PANEL1);
    if (m->screen == UI_SCREEN_PLAY) gfx_frame(268, 2, 84, 48, 2, C_CYAN);      /* tempo is the active parameter */
    snprintf(b, sizeof b, "%u.%02u", m->tempo_x100 / 100u, m->tempo_x100 % 100u);
    gfx_text(310, 4, 24, C_WHITE, GFX_CENTER, 0, b);
    snprintf(b, sizeof b, m->st.tempo_own ? "%u/%u CHAIN" : "%u/%u INT", m->song->meter_num, m->song->meter_den);
    gfx_text(310, 30, 16, C_DIM, GFX_CENTER, 0, b);
}

/* the chord the patterns follow, in the top bar of every screen */
static void chord_name_right(void)
{
    if (m->chord[0]) gfx_text(526, 30, 16, m->chord_waits ? C_AMBER : C_WHITE, GFX_RIGHT, 0, m->chord);
}

static void z_project(int arg)
{
    (void)arg;
    char b[80];
    gfx_rect(356, 2, 172, 48, C_PANEL1);
    if (m->screen == UI_SCREEN_PLAY) {
        gfx_text(364, 6, 24, C_WHITE, GFX_LEFT, 13, m->project);
        gfx_text(364, 30, 16, C_DIM, GFX_LEFT, 0,
                 m->unsaved ? "not saved" : m->saved ? "saved" : "not a file yet");
        chord_name_right();
        return;
    }
    gfx_text(364, 6, 24, !m->st.running ? C_WHITE : m->st.in_fill ? C_VIOLET : C_GREEN, GFX_LEFT, 13,
             seq_section_name(m->song, m->st.section));
    if (!m->has_change) {
        gfx_text(364, 30, 16, C_DIM, GFX_LEFT, 20, !m->st.running ? "stopped" : m->song->sections[m->st.section].kind == SEQ_TYPE_ENDING && !m->st.chain ? "then stop" : "playing");
        chord_name_right();
        return;
    }
    char left[24];
    bool bars = m->change.beats_left > 8u;
    unsigned long n = bars ? (m->change.ticks_left + m->st.bar_len - 1u) / m->st.bar_len : m->change.beats_left;
    snprintf(left, sizeof left, " in %lu %s%s", n, bars ? "bar" : "beat", n == 1u ? "" : "s");
    snprintf(b, sizeof b, "→%s", seq_section_name(m->song, m->change.target));
    int room = 20 - gfx_len(left), len = gfx_len(b) < room ? gfx_len(b) : room;
    gfx_text(364, 30, 16, C_AMBER, GFX_LEFT, room, b);
    gfx_text(364 + 8 * len, 30, 16, C_AMBER, GFX_LEFT, 0, left);
}

static void z_switch(int arg)
{
    (void)arg;
    gfx_rect(532, 2, 84, 48, C_PANEL1);
    gfx_text(574, 6, 16, C_DIM, GFX_CENTER, 0, "SWITCH");
    gfx_text(574, 28, 16, C_WHITE, GFX_CENTER, 0, m->switch_mode == SEQ_SWITCH_BAR ? "BAR" : "END");
}

static void z_click(int arg)
{
    (void)arg;
    bool midi = (m->click.outputs & SEQ_CLICK_OUT_MIDI) != 0u, hp = (m->click.outputs & SEQ_CLICK_OUT_AUDIO) != 0u;
    const char *t = !m->click.enabled ? "OFF" : midi && hp ? "MIDI+HP" : midi ? "MIDI" : hp ? "HP" : "OFF";
    uint16_t c = m->click.enabled ? C_WHITE : C_DIM;
    if (m->click.enabled && hp && m->audio_failed) { t = "HP ERROR"; c = C_RED; }
    gfx_rect(620, 2, 84, 48, C_PANEL1);
    gfx_text(662, 6, 16, C_DIM, GFX_CENTER, 0, "CLICK");
    gfx_text(662, 28, 16, c, GFX_CENTER, 0, t);
}

static void z_devices(int arg)
{
    (void)arg;
    static const char *letter[4] = { "K", "N", "I", "S" };   /* keyboard, nanoKONTROL, MIDI IN, card */
    const bool on[4] = { m->keyboard, m->controller, m->midi_in, m->card == STORAGE_READY };
    gfx_rect(708, 2, 84, 48, C_PANEL1);
    for (int i = 0; i < 4; i++) {
        int x = 711 + i * 20;
        if (on[i]) gfx_rect(x, 16, 18, 20, C_DIM);
        else       gfx_frame(x, 16, 18, 20, 1, C_EMPTY);
        uint16_t c = on[i] ? C_BLACK : i == 3 && m->card == STORAGE_ERROR ? C_RED : C_DIM;
        gfx_text(x + 5, 18, 16, c, GFX_LEFT, 0, letter[i]);
    }
}

/* ---- NOW / NEXT / FILL ----------------------------------------------------------- */

static void z_now(int arg)
{
    (void)arg;
    char b[24];
    const seq_status_t *st = &m->st;
    const char *name = seq_section_name(m->song, st->section);
    uint16_t c = !st->running ? C_LINE : st->in_fill ? C_VIOLET : C_GREEN;
    uint32_t bars = st->section_len / st->bar_len, bar = st->section_pos / st->bar_len;

    gfx_rect(4, 56, 348, 82, C_PANEL1);
    gfx_rect(4, 56, 10, 82, c);
    if (st->running) snprintf(b, sizeof b, "%lu/%lu", (unsigned long)bar + 1u, (unsigned long)bars);
    else             snprintf(b, sizeof b, "-/%lu", (unsigned long)bars);
    gfx_text(344, 70, 32, C_WHITE, GFX_RIGHT, 0, b);

    int room = 344 - gfx_len(b) * 16 - 8 - 22;
    bool big = gfx_len(name) * 24 <= room;
    gfx_text(22, big ? 62 : 70, big ? 48 : 32, !st->running ? C_DIM : st->in_fill ? C_VIOLET : C_WHITE,
             GFX_LEFT, room / (big ? 24 : 16), name);

    /* one field per bar; a one-bar section shows its beats */
    uint32_t n = bars, at = bar;
    if (bars == 1u) {
        n = st->bar_len / st->beat_len;
        at = st->section_pos / st->beat_len;
    }
    int w = (322 - ((int)n - 1) * 2) / (int)n;
    for (uint32_t i = 0; i < n; i++) {
        uint16_t f = C_PANEL2;
        if (st->running && i < at)       f = c;
        else if (st->running && i == at) f = st->in_fill ? c : C_WHITE;
        gfx_rect(22 + (int)i * (w + 2), 118, w, 12, f);
    }
}

static void z_next(int arg)
{
    (void)arg;
    char b[80];
    if (m->has_change) {
        const seq_change_t *ch = &m->change;
        const char *name = seq_section_name(m->song, ch->target);
        uint32_t bar_len = m->st.bar_len;
        unsigned long target_bar = ch->target_pos / bar_len + 1u, change_bar = ch->change_pos / bar_len + 1u;
        bool in_bars = ch->beats_left > 8u;
        unsigned long left = in_bars ? (ch->ticks_left + bar_len - 1u) / bar_len : ch->beats_left;

        gfx_rect(356, 56, 348, 82, C_AMBER);
        snprintf(b, sizeof b, "%lu", left);
        gfx_text(694, 60, 48, C_BLACK, GFX_RIGHT, 0, b);
        gfx_text(694, 114, 16, C_BLACK, GFX_RIGHT, 0, in_bars ? (left == 1u ? "bar" : "bars") : (left == 1u ? "beat" : "beats"));

        int room = 694 - gfx_len(b) * 24 - 8 - 368;
        snprintf(b, sizeof b, "→%s", name);
        bool big = gfx_len(b) * 24 <= room;
        gfx_text(368, big ? 62 : 70, big ? 48 : 32, C_BLACK, GFX_LEFT, room / (big ? 24 : 16), b);

        if (ch->fill != SEQ_NONE) {
            snprintf(b, sizeof b, "%s: bar %lu · %s: bar %lu", seq_section_name(m->song, ch->fill), change_bar, name, target_bar);
            if (gfx_len(b) > 35) snprintf(b, sizeof b, "fill: bar %lu · section: bar %lu", change_bar, target_bar);
        } else {
            snprintf(b, sizeof b, "enters at bar %lu", target_bar);
        }
        gfx_text(368, 114, 16, C_BLACK, GFX_LEFT, 35, b);
    } else if (m->notice) {
        gfx_rect(356, 56, 348, 82, C_PANEL1);
        gfx_frame(356, 56, 348, 82, 2, C_LINE);
        gfx_text(368, 68, 24, C_WHITE, GFX_LEFT, 27, m->notice);
        gfx_text(368, 106, 16, C_DIM, GFX_LEFT, 41, m->notice2 ? m->notice2 : "");
    } else {
        gfx_frame(356, 56, 348, 82, 2, C_PANEL2);
        if (m->chord[0]) {
            gfx_text(368, 62, 48, C_WHITE, GFX_LEFT, 0, m->chord);
            gfx_text(694, 110, 16, C_DIM, GFX_RIGHT, 0, "CHORD");
        } else gfx_text(368, 68, 32, C_EMPTY, GFX_LEFT, 0, "—");
        gfx_text(368, 110, 16, C_DIM, GFX_LEFT, 0, m->touch ? (m->keyboard ? "tap a section or F1–F8" : "tap a section") : "choose a section: F1–F8");
    }
}

static void z_fill(int arg)
{
    (void)arg;
    bool has = m->song->sections[m->st.section].fill != SEQ_NONE;
    if (m->st.in_fill) {
        gfx_rect(708, 56, 84, 82, C_VIOLET);
        gfx_text(750, 86, 24, C_BLACK, GFX_CENTER, 0, "FILL");
    } else {
        gfx_frame(708, 56, 84, 82, 2, has ? C_VIOLET : C_PANEL2);
        gfx_text(750, 86, 24, has ? C_VIOLET : C_EMPTY, GFX_CENTER, 0, "FILL");
    }
}

/* ---- sections ---------------------------------------------------------------------- */

static void z_section(int i)
{
    char b[16];
    int x = col(i % 8), y = 142 + 64 * (i / 8);
    uint8_t slot = (uint8_t)(m->section_bank / 2u * 16u + (unsigned)i);
    uint8_t s = seq_slot_section(m->song, slot);
    snprintf(b, sizeof b, "%u", slot + 1u);
    if (s == SEQ_NONE) {
        gfx_frame(x, y, 84, 60, 1, C_PANEL1);
        gfx_text(x + 4, y + 2, 16, C_EMPTY, GFX_LEFT, 0, b);
        return;
    }
    const char *name = seq_section_name(m->song, s);
    const seq_section_t *sec = &m->song->sections[s];
    bool playing = m->st.running && !m->st.in_fill && m->st.section == s;
    bool waiting = m->has_change && m->change.target == s;
    /* waiting: blinks twice a beat, the amber frame stays */
    bool phase = ((tick % m->st.beat_len) / (m->st.beat_len / 4u) & 1u) == 0u;
    uint16_t bg = waiting && phase ? C_AMBER : playing ? C_GREEN : C_PANEL2;
    bool lit = bg != C_PANEL2;

    gfx_rect(x, y, 84, 60, bg);
    if (waiting)             gfx_frame(x, y, 84, 60, 2, C_AMBER);
    else if (!m->st.running && m->st.section == s) gfx_frame(x, y, 84, 60, 2, C_CYAN);   /* start section */
    gfx_text(x + 4, y + 2, 16, lit ? C_BLACK : C_DIM, GFX_LEFT, 0, b);
    if (gfx_len(name) <= 6) gfx_text(x + 42, y + 17, 24, lit ? C_BLACK : C_WHITE, GFX_CENTER, 0, name);
    else                    gfx_text(x + 42, y + 21, 16, lit ? C_BLACK : C_WHITE, GFX_CENTER, 10, name);
    snprintf(b, sizeof b, "%u bar", sec->bars);
    gfx_text(x + 80, y + 42, 16, lit ? C_BLACK : C_DIM, GFX_RIGHT, 0, b);
    if (sec->kind != SEQ_TYPE_SECTION) gfx_text(x + 4, y + 42, 16, lit ? C_BLACK : C_DIM, GFX_LEFT, 0, sec->kind == SEQ_TYPE_INTRO ? "→" : "END");
    else if (sec->fill != SEQ_NONE)    gfx_text(x + 4, y + 42, 16, lit ? C_BLACK : C_VIOLET, GFX_LEFT, 0, "F");
}

/* one for each row; cyan: the keys and the controller play this one */
static void z_section_bank(int row)
{
    char b[16];
    int y = 142 + 64 * row;
    unsigned bank = m->section_bank / 2u * 2u + (unsigned)row, from = bank * 8u + 1u;
    unsigned used = (seq_slot_count(m->song) + 7u) / 8u;
    bool on = bank == m->section_bank;
    if (on) gfx_frame(708, y, 84, 60, 2, C_CYAN);
    else    gfx_rect(708, y, 84, 60, C_PANEL1);
    gfx_text(750, y + 6, 16, on ? C_CYAN : C_DIM, GFX_CENTER, 0, "SECTIONS");
    snprintf(b, sizeof b, "%u–%u", from, from + 7u);
    gfx_text(750, y + 26, 16, on ? C_CYAN : bank < used ? C_WHITE : C_EMPTY, GFX_CENTER, 0, b);
    if (used <= 2u) return;                         /* all of them are on the screen */
    for (unsigned i = 0; i < 8u; i++) {
        gfx_rect(715 + (int)i * 9, y + 48, 7, 6, i == m->section_bank ? C_WHITE : i < used ? C_EMPTY : C_PANEL2);
    }
}

/* ---- parts --------------------------------------------------------------------------- */

static void z_part(int i)
{
    char b[12];
    int x = col(i % 8), y = 278 + UI_PART_H * (i / 8);
    int p = m->part_bank / 2 * UI_PLAY_ITEMS + i;
    bool sel = p == m->sel_part;                /* the one that is edited, recorded and played on the keyboard */
    snprintf(b, sizeof b, "%d", p + 1);
    if (p >= m->song->part_count) {
        gfx_frame(x, y, 84, 32, sel ? 2 : 1, sel ? C_CYAN : C_PANEL1);
        gfx_text(x + 6, y + 4, 16, sel ? C_CYAN : C_EMPTY, GFX_LEFT, 0, b);
        return;
    }
    bool mute = (m->mute_mask >> p) & 1u;
    if (mute) gfx_frame(x, y, 84, 32, 2, C_EMPTY);
    else      gfx_rect(x, y, 84, 32, C_PANEL2);
    if (sel) {
        gfx_frame(x, y, 84, 32, 2, C_CYAN);
        gfx_rect(x, y, 84, 17, C_CYAN);
    }
    gfx_text(x + 4, y + 1, 16, sel ? C_BLACK : C_DIM, GFX_LEFT, 0, b);
    int nx = x + 4 + (p >= 9 ? 18 : 10);
    gfx_text(nx, y + 1, 16, sel ? C_BLACK : mute ? C_DIM : C_WHITE, GFX_LEFT, (x + 82 - nx) / 8, seq_part_name(m->song, (uint8_t)p));
    if (mute) {
        gfx_text(x + 42, y + 14, 16, C_DIM, GFX_CENTER, 0, why_silent(p));
    } else {
        gfx_rect(x + 4, y + 19, 76, 6, C_PANEL1);
        gfx_rect(x + 4, y + 19, m->level[p], 6, C_DATA);
    }

    /* loop: one field per bar of the pattern, green = where the part is now */
    const seq_clip_t *c = m->song->sections[m->st.section].pattern[p];
    if (c == 0) return;
    uint16_t off = mute ? C_PANEL2 : C_LINE;
    uint32_t pos = m->st.section_pos % c->length;
    int bars = (int)((c->length + m->st.bar_len - 1u) / m->st.bar_len);
    if (bars > 16) {
        gfx_rect(x + 4, y + 27, 76, 3, off);
        if (m->st.running) gfx_rect(x + 4, y + 27, (int)((uint64_t)76u * pos / c->length) + 1, 3, C_GREEN);
        return;
    }
    int w = (76 - (bars - 1) * 2) / bars;
    for (int k = 0; k < bars; k++) {
        bool here = m->st.running && (uint32_t)k == pos / m->st.bar_len;
        gfx_rect(x + 4 + k * (w + 2), y + 27, w, 3, here ? C_GREEN : off);
    }
}

static void z_part_bank(int i)
{
    static const char *t[4] = { "1–8", "9–16", "17–24", "25–32" };
    int bank = m->part_bank / 2 * 2 + i;
    bool on = bank == m->part_bank;
    int y = 278 + UI_PART_H * i;
    if (on) gfx_frame(708, y, 84, 32, 2, C_CYAN);
    else    gfx_rect(708, y, 84, 32, C_PANEL1);
    gfx_text(750, y + 8, 16, on ? C_CYAN : C_DIM, GFX_CENTER, 0, t[bank]);
}

/* ---- RIGHT HAND ------------------------------------------------------------------------- */

static void z_hand(int i)
{
    char b[16];
    int x = col(i);
    if (i == (int)SEQ_HANDS) {
        gfx_frame(708, 356, 84, 44, 2, C_DIM);
        gfx_text(750, 362, 16, C_WHITE, GFX_CENTER, 0, "RIGHT");
        gfx_text(750, 380, 16, C_WHITE, GFX_CENTER, 0, "HAND");
        return;
    }
    snprintf(b, sizeof b, "R%d", i + 1);
    if (!hands_has(i)) {
        gfx_frame(x, 356, 84, 44, 1, C_PANEL2);
        gfx_text(x + 42, 361, 16, C_EMPTY, GFX_CENTER, 0, b);
        gfx_text(x + 42, 379, 16, C_DIM, GFX_CENTER, 0, "+ part");
        return;
    }
    const seq_hand_t *h = hands_at(i);
    gfx_rect(x, 356, 84, 44, h->on ? C_WHITE : C_PANEL2);
    gfx_text(x + 42, 361, 16, h->on ? C_BLACK : C_DIM, GFX_CENTER, 0, b);
    gfx_text(x + 42, 379, 16, h->on ? C_BLACK : C_DIM, GFX_CENTER, 10, seq_part_name(m->song, (uint8_t)(h->part - 1u)));
}

/* One Touch: white = R1..R4 are this set, a white frame = they were and one of them is different now */
static void z_one_touch(int i)
{
    char b[48];
    int x = col(4 + i);
    hands_set_state_t s = hands_set_state(i);
    bool now = s == HANDS_SET_NOW;
    if (s == HANDS_SET_EMPTY) gfx_frame(x, 356, 84, 44, 1, C_PANEL2);
    else                      gfx_rect(x, 356, 84, 44, now ? C_WHITE : C_PANEL2);
    if (s == HANDS_SET_CHANGED) gfx_frame(x, 356, 84, 44, 2, C_WHITE);
    snprintf(b, sizeof b, "OTS %d", i + 1);
    gfx_text(x + 42, 361, 16, now ? C_BLACK : s == HANDS_SET_EMPTY ? C_EMPTY : C_DIM, GFX_CENTER, 0, b);
    hands_set_text(i, b, sizeof b);
    gfx_text(x + 42, 379, 16, now ? C_BLACK : s == HANDS_SET_EMPTY ? C_EMPTY : C_WHITE, GFX_CENTER, 10, b);
}

static void z_hand_card(int i)
{
    char b[48];
    int y = 112 + 72 * i;
    bool sel = i == hands_selected();
    snprintf(b, sizeof b, "R%d", i + 1);
    if (!hands_has(i)) {
        gfx_frame(4, y, 700, 68, sel ? 2 : 1, sel ? C_CYAN : C_PANEL2);
        gfx_text(16, y + 22, 24, sel ? C_CYAN : C_EMPTY, GFX_LEFT, 0, b);
        gfx_text(64, y + 22, 24, C_DIM, GFX_LEFT, 0, "+ choose a part");
        return;
    }
    const seq_hand_t *h = hands_at(i);
    const seq_part_t *part = &m->song->parts[h->part - 1u];
    gfx_rect(4, y, 700, 68, sel ? C_CYAN : C_PANEL2);
    uint16_t c = sel ? C_BLACK : h->on ? C_WHITE : C_DIM, d = sel ? C_BLACK : C_DIM;
    gfx_text(16, y + 22, 24, c, GFX_LEFT, 0, b);
    gfx_text(64, y + 10, 24, c, GFX_LEFT, 14, seq_part_name(m->song, (uint8_t)(h->part - 1u)));
    gfx_text(64, y + 42, 16, sel || devices_ready(part->port) ? d : C_RED, GFX_LEFT, 22, devices_name(part->port));
    if (h->on) gfx_rect(256, y + 12, 60, 44, C_WHITE);
    else       gfx_frame(256, y + 12, 60, 44, 2, d);
    gfx_text(286, y + 26, 16, h->on ? C_BLACK : c, GFX_CENTER, 0, h->on ? "ON" : "OFF");

    /* all 128 keys, those it plays on */
    snprintf(b, sizeof b, "%s", ui_note_name(h->low));
    gfx_text(332, y + 10, 16, c, GFX_LEFT, 0, b);
    gfx_text(692, y + 10, 16, c, GFX_RIGHT, 0, ui_note_name(h->high));
    if (h->octave) {
        snprintf(b, sizeof b, "octave %+d", h->octave);
        gfx_text(512, y + 10, 16, c, GFX_CENTER, 0, b);
    }
    gfx_rect(332, y + 38, 360, 14, C_BG);
    int from = h->low * 360 / 128, to = (h->high + 1) * 360 / 128;
    gfx_rect(332 + from, y + 38, to - from, 14, h->on ? C_WHITE : C_LINE);
    for (int k = 12; k < 128; k += 12) gfx_rect(332 + k * 360 / 128, y + 52, 1, 4, d);     /* every C */
}

static void z_hand_op(int i)
{
    int y = 112 + 48 * i;
    bool has = hands_has(hands_selected()), off = i > 0 && !has;
    gfx_frame(708, y, 84, 44, 2, off ? C_PANEL2 : C_DIM);
    gfx_text(750, y + 14, 16, off ? C_EMPTY : C_WHITE, GFX_CENTER, 0, i == 0 ? "PART" : i == 2 ? "CLEAR" : has && hands_at(hands_selected())->on ? "OFF" : "ON");
}

/* ---- SYSTEM / FILES ------------------------------------------------------------------- */

const char *const ui_file_action_name[UI_FILE_ACTIONS] = {
    "OPEN", "SAVE", "SAVE AS…", "NEW", "IMPORT…", "EXPORT…", "RENAME…", "COPY", "DELETE…"
};
const char *const ui_view_name[6] = { "FILES", "METRONOME", "INPUTS", "MAPPING", "DEVICES", "INFO" };

static void param_color(int c, const char *label, const char *value, bool big, uint16_t bg, uint16_t fg)
{
    int x = col(c);
    gfx_rect(x, 56, 84, 48, bg);
    gfx_text(x + 42, 60, 16, bg == C_CYAN ? C_BLACK : C_DIM, GFX_CENTER, 0, label);
    gfx_text(x + 42, big ? 78 : 82, big ? 24 : 16, fg, GFX_CENTER, big ? 6 : 10, value);
}

static void param(int c, const char *label, const char *value, bool big)
{
    param_color(c, label, value, big, C_PANEL2, C_WHITE);
}

static void z_file_params(int arg)
{
    (void)arg;
    char b[24];
    param(0, "TYPE", m->midi ? m->styles ? "style" : "MIDI" : "project", false);
    const char *last = strrchr(m->folder, '/');
    param(1, "FOLDER", last ? last + 1 : m->folder, false);
    if (last) {                                         /* all of it, or the end when it is long */
        char path[48];
        const char *t = m->folder;
        size_t n = strlen(t);
        if (n > 41u) {
            t += n - 38u;
            while (((uint8_t)*t & 0xC0u) == 0x80u) t++;
        }
        snprintf(path, sizeof path, "%s%s", t == m->folder ? "" : "...", t);
        gfx_rect(col(4), 56, 348, 48, C_PANEL2);
        gfx_text(col(4) + 8, 60, 16, C_DIM, GFX_LEFT, 0, "PATH");
        gfx_text(col(4) + 8, 82, 16, C_WHITE, GFX_LEFT, 42, path);
    } else gfx_rect(col(4), 56, 348, 48, C_BG);
    param(2, "SORT", "name", false);
    if (m->card != STORAGE_READY)  snprintf(b, sizeof b, "-");
    else if (m->free_mb >= 102400u) snprintf(b, sizeof b, "%lu GB", (unsigned long)(m->free_mb / 1024u));
    else if (m->free_mb >= 1024u)  snprintf(b, sizeof b, "%lu.%lu GB", (unsigned long)(m->free_mb / 1024u),
                                            (unsigned long)(m->free_mb % 1024u * 10u / 1024u));
    else                           snprintf(b, sizeof b, "%lu MB", (unsigned long)m->free_mb);
    param(3, "FREE", b, gfx_len(b) <= 6);
}

static void z_file_page(int arg)
{
    (void)arg;
    char b[24];
    int pages = ((m->midi ? import_count() : projects_count()) + UI_FILE_ROWS - 1) / UI_FILE_ROWS;
    snprintf(b, sizeof b, "%d of %d", m->file / UI_FILE_ROWS + 1, pages > 0 ? pages : 1);
    param(8, "PAGE", b, false);
}

static void z_file(int row)
{
    char b[24];
    int i = m->file / UI_FILE_ROWS * UI_FILE_ROWS + row, y = 112 + 48 * row;
    const projects_entry_t *e = m->card == STORAGE_READY && !m->midi ? projects_entry(i) : 0;
    const storage_file_t *f = m->card == STORAGE_READY && m->midi ? import_file(i) : 0;
    if (e == 0 && f == 0) {
        gfx_frame(4, y, 524, 44, 1, C_PANEL1);
        if (i == 1 && strchr(m->folder, '/') && m->card == STORAGE_READY) gfx_text(12, y + 14, 16, C_DIM, GFX_LEFT, 0, "Nothing in this folder");
        if (row != 0) return;
        gfx_text(12, y + 14, 16, m->card == STORAGE_ERROR ? C_RED : C_DIM, GFX_LEFT, 0,
                 m->card == STORAGE_READY && m->midi && m->styles ? "No styles: copy .sty to seqh7/ymstyle on the card"
                 : m->card == STORAGE_READY && m->midi ? "No MIDI files: copy .mid to seqh7/midi on the card"
                 : m->card == STORAGE_READY ? "No projects yet: SAVE makes the first one"
                 : m->card == STORAGE_ERROR ? "The card cannot be read (FAT32 or exFAT needed)" : "No card: insert a microSD card");
        return;
    }
    if (e ? e->folder : f->folder) {
        const char *name = e ? e->name : f->name;
        bool up = strcmp(name, "..") == 0;
        uint16_t t = i == m->file ? C_BLACK : C_WHITE;
        gfx_rect(4, y, 524, 44, i == m->file ? C_CYAN : C_PANEL1);
        gfx_rect(14, y + 12, 12, 4, t);
        gfx_rect(14, y + 16, 26, 16, t);
        gfx_text(52, y + 10, 24, t, GFX_LEFT, 32, name);
        gfx_text(520, y + 14, 16, t, GFX_RIGHT, 0, up ? "one up" : "folder");
        return;
    }
    bool sel = i == m->file, open = e && m->saved && m->here && strcmp(e->name, m->project) == 0;
    uint16_t c = sel ? C_BLACK : C_WHITE;
    gfx_rect(4, y, 524, 44, sel ? C_CYAN : C_PANEL1);
    gfx_text(12, y + 10, 24, c, GFX_LEFT, open ? 28 : 35, e ? e->name : f->name);
    if (open) gfx_text(432, y + 14, 16, sel ? C_BLACK : C_DIM, GFX_RIGHT, 0, "open now");
    snprintf(b, sizeof b, "%lu KB", (unsigned long)(((e ? e->size : f->size) + 1023u) / 1024u));
    gfx_text(520, y + 14, 16, c, GFX_RIGHT, 0, b);
}

static void z_file_action(int i)
{
    int x = 532 + 88 * (i % 2), y = 112 + 56 * (i / 2);
    const projects_entry_t *e = m->midi ? 0 : projects_entry(m->file);
    const storage_file_t *f = m->midi ? import_file(m->file) : 0;
    bool folder = (e && e->folder) || (f && f->folder);
    bool file = m->card == STORAGE_READY && (e || f) && (!folder || i == UI_OPEN);
    if (i == UI_IMPORT && m->midi) {                    /* the other list is open */
        gfx_rect(x, y, 84, 52, C_WHITE);
        gfx_text(x + 42, y + 18, 16, C_BLACK, GFX_CENTER, 0, m->styles ? "STYLES" : "MIDI");
        return;
    }
    bool on = i == UI_NEW || i == UI_IMPORT ? i == UI_NEW || m->card == STORAGE_READY : (i == UI_DELETE || i == UI_RENAME || i == UI_COPY) && m->midi ? false : i == UI_OPEN || i == UI_DELETE || i == UI_RENAME || i == UI_COPY ? file : (i == UI_SAVE || i == UI_SAVE_AS) && m->card == STORAGE_READY;
    uint16_t c = !on ? C_EMPTY : i == UI_DELETE ? C_RED : C_WHITE;
    gfx_frame(x, y, 84, 52, 2, !on ? C_PANEL2 : i == UI_DELETE ? C_RED : C_DIM);
    gfx_text(x + 42, y + 18, 16, c, GFX_CENTER, 0, i == UI_OPEN && m->midi && !folder ? "LOOK IN" : ui_file_action_name[i]);
}

static void z_view(int i)
{
    int y = 112 + 48 * i, now = m->screen == UI_SCREEN_MAPPING ? 3 : m->screen == UI_SCREEN_DEVICES ? 4 : m->screen == UI_SCREEN_INFO ? 5 : m->screen == UI_SCREEN_INPUTS ? 2 : m->screen == UI_SCREEN_METRONOME ? 1 : 0;
    gfx_rect(708, y, 84, 44, i == now ? C_WHITE : C_PANEL1);
    gfx_text(750, y + 14, 16, i == now ? C_BLACK : C_WHITE, GFX_CENTER, 0, ui_view_name[i]);
}

/* ---- SYSTEM / MAPPING ------------------------------------------------------------------ */

static void z_map_info(int arg)
{
    (void)arg;
    char port[24], channel[8], type[12], number[8], used[12];
    int i = mapping_selected();
    mapping_info(i, port, channel, type, number);
    snprintf(used, sizeof used, "%d", mapping_used());
    param(0, "FUNCTION", mapping_name(i), false);
    param(1, "DEVICE", port, false);
    param(2, "TYPE", type, false);
    param(3, "NUMBER", number, true);
    param(4, "CHANNEL", channel, true);
    param(5, "LEARNED", used, true);
    param(6, "SAVED", !mapping_unsaved() ? "yes" : m->card == STORAGE_READY ? "soon" : "no card", false);
}

static int map_x(int i) { return col(i % MAPPING_COLUMNS + (i >= MAPPING_GRID ? MAPPING_ASIDE : 0)); }

static void z_map(int i)
{
    char b[24];
    int x = map_x(i), y = 112 + 40 * (i / MAPPING_COLUMNS);
    bool sel = i == mapping_selected(), used = mapping_text(i, b, sizeof b);
    gfx_rect(x, y, 84, 36, !sel ? used ? C_PANEL2 : C_PANEL1 : mapping_learning() ? C_AMBER : C_CYAN);
    gfx_text(x + 42, y + 2, 16, sel ? C_BLACK : C_WHITE, GFX_CENTER, 10, mapping_name(i));
    gfx_text(x + 42, y + 18, 16, sel ? C_BLACK : C_DIM, GFX_CENTER, 10, sel && mapping_learning() ? "press it" : b);
}

static void z_map_action(int i)
{
    static const char *const name[3] = { "LEARN", "CLEAR", "CLEAR ALL" };
    int x = 4 + 176 * i;
    bool on = i == 0 || (i == 1 ? mapping_text(mapping_selected(), (char[24]){ 0 }, 24) : mapping_used() > 0);
    if (i == 0 && mapping_learning()) {
        gfx_rect(x, 352, 172, 48, C_AMBER);
        gfx_text(x + 86, 368, 16, C_BLACK, GFX_CENTER, 0, "STOP LEARNING");
        return;
    }
    gfx_frame(x, 352, 172, 48, 2, !on ? C_PANEL2 : i == 2 ? C_RED : C_DIM);
    gfx_text(x + 86, 368, 16, !on ? C_EMPTY : i == 2 ? C_RED : C_WHITE, GFX_CENTER, 0, name[i]);
}

/* ---- SECTIONS ---------------------------------------------------------------------------- */

static const char *const bank_name[4] = { "1–8", "9–16", "17–24", "25–32" };

static bool part_muted(int p) { return (m->mute_mask >> p) & 1u; }

/* "4 bar", "3 beat"; other lengths in sixteenths or ticks */
static void length_text(char *b, size_t n, uint32_t ticks)
{
    uint32_t bar = m->st.bar_len, beat = m->st.beat_len, step = SEQ_PPQN / 4u;
    if (ticks % bar == 0u)       snprintf(b, n, "%lu bar", (unsigned long)(ticks / bar));
    else if (ticks % beat == 0u) snprintf(b, n, "%lu beat", (unsigned long)(ticks / beat));
    else if (ticks % step == 0u) snprintf(b, n, "%lu/16", (unsigned long)(ticks / step));
    else                         snprintf(b, n, "%lu tick", (unsigned long)ticks);
}

/* the length of the section divided into repeats of the pattern */
static void repeats_bar(int x, int y, int h, uint32_t section, uint32_t clip, uint16_t c)
{
    uint32_t n = (section + clip - 1u) / clip;
    if (n > 19u) {                              /* too many to see */
        gfx_rect(x, y, 76, h, c);
        return;
    }
    for (uint32_t i = 0; i < n; i++) {
        int from = (int)((uint64_t)78u * i * clip / section);
        int to = i + 1u == n ? 78 : (int)((uint64_t)78u * (i + 1u) * clip / section);
        gfx_rect(x + from, y, to - from > 2 ? to - from - 2 : 1, h, c);
    }
}

const char *const ui_part_param_name[UI_PP_COUNT] = {
    "NAME", "OUTPUT", "CHANNEL", "VOLUME", "PAN", "TRANSP.", "MUTE", "INPUT", "REVERB", "CHORUS", "LIST", "SOUND"
};
const uint8_t ui_init_row[UI_PARAMS] = {
    UI_PP_LIST, UI_PP_SOUND, UI_PP_VOLUME, UI_PP_PAN, UI_PP_REVERB, UI_PP_CHORUS, UI_PP_CHANNEL, UI_PP_TRANSP
};

const char *ui_pan_text(char *b, size_t n, int value)
{
    if (value == 64) snprintf(b, n, "0");
    else             snprintf(b, n, "%c%d", value < 64 ? 'L' : 'R', value < 64 ? 64 - value : value - 64);
    return b;
}

static void part_param(int c, int i)
{
    char b[80] = "—";
    bool dim = true, away = false, on = i == m->part_param;
    if (m->part < m->song->part_count) {
        const seq_part_t *p = &m->song->parts[m->part];
        dim = false;
        switch (i) {
        case UI_PP_NAME:    snprintf(b, sizeof b, "%s", seq_part_name(m->song, m->part)); break;
        case UI_PP_PORT:    snprintf(b, sizeof b, "%s", devices_name(p->port)); away = !devices_ready(p->port); break;
        case UI_PP_CHANNEL: snprintf(b, sizeof b, "%u", p->channel + 1u); dim = !devices_part_channel(p->port); break;
        case UI_PP_VOLUME:  if (p->volume) snprintf(b, sizeof b, "%u", p->volume - 1u); else dim = true; break;
        case UI_PP_PAN:     if (p->pan) ui_pan_text(b, sizeof b, p->pan - 1); else dim = true; break;
        case UI_PP_TRANSP:  snprintf(b, sizeof b, p->transpose ? "%+d" : "%d", p->transpose); break;
        case UI_PP_MUTE:    snprintf(b, sizeof b, "%s", (m->own_mute >> m->part) & 1u ? "yes" : "no"); break;
        case UI_PP_REVERB:  if (p->reverb) snprintf(b, sizeof b, "%u", p->reverb - 1u); else dim = true; break;
        case UI_PP_CHORUS:  if (p->chorus) snprintf(b, sizeof b, "%u", p->chorus - 1u); else dim = true; break;
        case UI_PP_LIST:    snprintf(b, sizeof b, "%s", sounds_list_name(sounds_opened())); break;
        case UI_PP_SOUND:   if (p->sound) snprintf(b, sizeof b, "%s", p->sound_name); else dim = true; break;
        default:            dim = true; break;
        }
    }
    param_color(c, ui_part_param_name[i], b, gfx_len(b) <= 6, on ? C_CYAN : C_PANEL2, on ? C_BLACK : away ? C_RED : dim ? C_DIM : C_WHITE);
}

static void pattern_param(int i)
{
    bool on = i == m->pat_column, later = m->pat_later[i];
    param_color(i, m->pat_label[i], m->pat_value[i], gfx_len(m->pat_value[i]) <= 6,
                on ? C_CYAN : later ? C_PANEL1 : C_PANEL2, on ? C_BLACK : later ? C_DIM : C_WHITE);
}

static void device_param(int i)
{
    char b[40];
    bool on = i == devices_param_now(), fixed = devices_direct() && i != DEV_P_INSTRUMENT && i != DEV_P_CLOCK;
    devices_value(i, b, sizeof b);
    param_color(i, devices_param_name[i], b, gfx_len(b) <= 6, on ? C_CYAN : fixed ? C_PANEL1 : C_PANEL2, on ? C_BLACK : fixed ? C_DIM : C_WHITE);
}

static void import_field(int i)
{
    char b[40];
    bool on = i == import_param_now(), fixed = i >= IMPORT_CHANGE;
    import_value(i, b, sizeof b);
    param_color(i, import_param_name[i], b, gfx_len(b) <= 6, on ? C_CYAN : fixed ? C_PANEL1 : C_PANEL2, on ? C_BLACK : C_WHITE);
}

static void mix_param(int i)
{
    char b[24] = "—", t[24];
    int p = m->part_bank * 8 + i;
    bool on = p == m->part && m->mix_param == m->mix_knobs, set = false;
    snprintf(t, sizeof t, "%s %d", ui_part_param_name[m->mix_knobs], p + 1);
    if (p < m->song->part_count) {
        uint8_t v = m->mix_value[i];
        set = v != 0u;
        if (set && m->mix_knobs == UI_PP_PAN) ui_pan_text(b, sizeof b, v - 1);
        else if (set)                         snprintf(b, sizeof b, "%u", v - 1u);
    }
    param_color(i, t, b, true, on ? C_CYAN : p < m->song->part_count ? C_PANEL2 : C_PANEL1, on ? C_BLACK : set ? C_WHITE : C_DIM);
}

static void hands_field(int i)
{
    char b[80];
    if (i >= HANDS_PARAMS) return;
    bool on = i == hands_param_now(), has = i == HANDS_P_HAND || i == HANDS_P_SET || i == HANDS_P_LINK || hands_has(hands_selected());
    hands_value(i, b, sizeof b);
    param_color(i, hands_param_name[i], b, gfx_len(b) <= 6, on ? C_CYAN : C_PANEL2, on ? C_BLACK : has ? C_WHITE : C_DIM);
    if (on && m->hands_pick == 2u) gfx_frame(col(i), 56, 84, 48, 4, C_AMBER);
}

static void inputs_field(int i)
{
    char b[80];
    if (i >= INPUTS_PARAMS) return;
    bool on = i == inputs_param_now(), used = i <= INPUTS_P_CHORDS || inputs_at(inputs_selected())->chords;
    inputs_value(i, b, sizeof b);
    param_color(i, inputs_param_name[i], b, gfx_len(b) <= 6, on ? C_CYAN : C_PANEL2, on ? C_BLACK : used ? C_WHITE : C_DIM);
    if (on && m->hands_pick == 2u) gfx_frame(col(i), 56, 84, 48, 4, C_AMBER);
}

static void metronome_field(int i)
{
    char b[80];
    if (i >= METRO_PARAMS) return;
    bool on = i == metronome_param_now(), used = metronome_used(i), away = i == METRO_P_SYNTH && used && !metronome_there();
    metronome_value(i, b, sizeof b);
    param_color(i, metronome_param_name[i], b, gfx_len(b) <= 6, on ? C_CYAN : C_PANEL2, on ? C_BLACK : away ? C_RED : used ? C_WHITE : C_DIM);
}

static void harms_field(int i)
{
    char b[80];
    bool on = i == harms_param_now();
    harms_value(i, m->part, b, sizeof b);
    param_color(i, harms_param_name[i], b, gfx_len(b) <= 6, on ? C_CYAN : C_PANEL2, on ? C_BLACK : i == HARMS_P_SECTION || (m->part < m->song->part_count && harms_rule(m->part)->rule != HARM_OFF) || i == HARMS_P_CHORDS ? C_WHITE : C_DIM);
    if (on && m->hands_pick == 2u) gfx_frame(col(i), 56, 84, 48, 4, C_AMBER);
}

static void chords_field(int i)
{
    char b[24];
    bool on = i == chords_param_now(), rec = i == CHORDS_P_REC && chords_recording();
    chords_value(i, b, sizeof b);
    param_color(i, chords_param_name[i], b, gfx_len(b) <= 6, rec ? C_RED : on ? C_CYAN : C_PANEL2, rec ? C_WHITE : on ? C_BLACK : b[0] == '(' ? C_DIM : C_WHITE);
    if (rec && on) gfx_frame(col(i), 56, 84, 48, 3, C_CYAN);
}

static void z_param(int i)
{
    if (m->screen == UI_SCREEN_CHORDS) { chords_field(i); return; }
    if (m->screen == UI_SCREEN_HARMONY) { harms_field(i); return; }
    if (m->screen == UI_SCREEN_HANDS) { hands_field(i); return; }
    if (m->screen == UI_SCREEN_INPUTS) { inputs_field(i); return; }
    if (m->screen == UI_SCREEN_METRONOME) { metronome_field(i); return; }
    if (m->screen == UI_SCREEN_MIXER) { mix_param(i); return; }
    if (m->screen == UI_SCREEN_IMPORT) { import_field(i); return; }
    if (m->screen == UI_SCREEN_DEVICES) { device_param(i); return; }
    if (m->screen == UI_SCREEN_PATTERN) { pattern_param(i); return; }
    if (m->screen == UI_SCREEN_SONG || m->screen == UI_SCREEN_TRACKS || m->screen == UI_SCREEN_CONTROL || (m->screen == UI_SCREEN_SECTIONS && m->on_bar)) {
        bool on = i == m->song_param, later = m->song_later[i];
        param_color(i, m->song_label[i], m->song_value[i], gfx_len(m->song_value[i]) <= 6,
                    on ? C_CYAN : later ? C_PANEL1 : C_PANEL2, on ? C_BLACK : later ? C_DIM : C_WHITE);
        return;
    }
    if (m->screen == UI_SCREEN_PARTS) { part_param(i, i); return; }
    if (m->screen == UI_SCREEN_INIT)  { part_param(i, ui_init_row[i]); return; }
    static const char *const label[UI_PARAMS] = { "NAME", "LENGTH", "FILL", "HARMONY", "CHORD", "POSITION", "TYPE", "HOTKEY" };
    char b[80];
    uint8_t s = m->sel_section;
    const seq_section_t *sec = &m->song->sections[s];
    bool fill = seq_section_is_fill(m->song, s), dim = false;
    int slots = seq_slot_count(m->song);
    switch (i) {
    case UI_P_NAME:     snprintf(b, sizeof b, "%s", seq_section_name(m->song, s)); break;
    case UI_P_LENGTH:   snprintf(b, sizeof b, "%u bar", sec->bars); break;
    case UI_P_FILL:     snprintf(b, sizeof b, "%s", sec->kind == SEQ_TYPE_INTRO ? seq_section_name(m->song, seq_section_next(m->song, s)) : fill ? "—" : sec->fill == SEQ_NONE ? "none" : seq_section_name(m->song, sec->fill)); break;
    case UI_P_HARMONY:  snprintf(b, sizeof b, "%s", sec->harmony == SEQ_HARMONY_OFF ? "off" : sec->harmony == SEQ_HARMONY_ROOT ? "root" : "on"); dim = sec->harmony == SEQ_HARMONY_OFF; break;
    case UI_P_CHORD: {
        static const seq_rule_t none = { 0 };
        char name[CHORD_NAME_BYTES];
        seq_chord_t c = seq_source_chord(sec, &none);
        snprintf(b, sizeof b, "%s", chord_name(&c, name));
        dim = sec->harmony == SEQ_HARMONY_OFF;
        break;
    }
    case UI_P_POSITION: snprintf(b, sizeof b, "%d", fill ? sel_row - slots + 1 : sel_row + 1); break;
    case UI_P_TYPE:     snprintf(b, sizeof b, "%s", sections_type_name[seq_section_type(m->song, s)]); break;
    default:
        dim = true;
        if (fill)             snprintf(b, sizeof b, "—");
        else if (sel_row < 8) snprintf(b, sizeof b, "F%d", sel_row + 1);
        else                  snprintf(b, sizeof b, "%d: F%d", sel_row / 8 + 1, sel_row % 8 + 1);      /* bank, key */
        break;
    }
    bool on = i == m->param;
    param_color(i, i == UI_P_FILL && sec->kind == SEQ_TYPE_INTRO ? "NEXT" : label[i], b, i != UI_P_TYPE && gfx_len(b) <= 6, on ? C_CYAN : C_PANEL2, on ? C_BLACK : dim ? C_DIM : C_WHITE);
}

static void z_corner(int arg)
{
    (void)arg;
    char b[80];
    if (m->screen == UI_SCREEN_IMPORT) {
        snprintf(b, sizeof b, "%d of %d", import_taken(), import_parts());
        param_color(8, "PARTS", b, false, C_PANEL1, C_WHITE);
        return;
    }
    if (m->screen == UI_SCREEN_PATTERN) {
        snprintf(b, sizeof b, "%u %s", m->sel_part + 1u, m->sel_part < m->song->part_count ? seq_part_name(m->song, m->sel_part) : "+ NEW");
        gfx_rect(708, 56, 84, 48, C_PANEL1);
        gfx_text(750, 60, 16, C_DIM, GFX_CENTER, 10, b);
        gfx_text(750, 82, 16, C_WHITE, GFX_CENTER, 10, seq_section_name(m->song, m->sel_section));
        return;
    }
    if (m->screen == UI_SCREEN_HANDS) {
        int n = 0;
        for (int i = 0; i < (int)SEQ_HANDS; i++) n += hands_has(i) && hands_at(i)->on;
        snprintf(b, sizeof b, "%d play%s", n, n == 1 ? "s" : "");
        param_color(8, "RIGHT", b, false, C_PANEL1, C_WHITE);
        return;
    }
    if (m->screen == UI_SCREEN_METRONOME) {
        snprintf(b, sizeof b, "%u/%u", m->song->meter_num, m->song->meter_den);
        param_color(8, "METER", b, true, C_PANEL1, C_WHITE);
        return;
    }
    if (m->screen == UI_SCREEN_INPUTS) {
        int first = inputs_first(), n = inputs_count();
        snprintf(b, sizeof b, "%d–%d of %d", first + 1, first + INPUTS_ROWS < n ? first + INPUTS_ROWS : n, n);
        param_color(8, "LIST", b, false, C_PANEL1, C_WHITE);
        return;
    }
    if (m->screen == UI_SCREEN_DEVICES) {
        int first = devices_first(), n = devices_count();
        snprintf(b, sizeof b, "%d–%d of %d", first + 1, first + DEVICES_ROWS < n ? first + DEVICES_ROWS : n, n);
        param_color(8, "LIST", b, false, C_PANEL1, C_WHITE);
        return;
    }
    if (m->screen == UI_SCREEN_INIT) {
        snprintf(b, sizeof b, "%u %s", m->part + 1u, m->part < m->song->part_count ? seq_part_name(m->song, m->part) : "—");
        param_color(8, "PART", b, false, C_PANEL1, C_WHITE);
        return;
    }
    if (m->screen == UI_SCREEN_TRACKS || m->screen == UI_SCREEN_CONTROL) {
        snprintf(b, sizeof b, "%d–%d", m->track_first + 1, m->track_first + m->track_bars);
        param_color(8, "BARS", b, false, C_PANEL1, C_WHITE);
        return;
    }
    if (m->screen == UI_SCREEN_CHORDS) {
        int first = chords_first(), n = chords_bars();
        snprintf(b, sizeof b, "%d–%d", first + 1, first + CHORDS_CELLS < n ? first + CHORDS_CELLS : n);
        param_color(8, "BARS", n ? b : "none", false, C_PANEL1, C_WHITE);
        return;
    }
    if (m->screen == UI_SCREEN_SONG) {
        int n = m->song->chain_count;
        if (n + 1 > UI_CHAIN_TILES) snprintf(b, sizeof b, "%d–%d of %d", m->chain_first + 1, m->chain_first + UI_CHAIN_TILES < n ? m->chain_first + UI_CHAIN_TILES : n, n);
        else                         snprintf(b, sizeof b, n == 1 ? "%d step" : "%d steps", n);
        param_color(8, "CHAIN", b, false, C_PANEL1, C_WHITE);
        return;
    }
    if (m->screen != UI_SCREEN_SECTION) {
        param_color(8, "PARTS", bank_name[m->part_bank], false, C_PANEL1, C_WHITE);
        return;
    }
    snprintf(b, sizeof b, "%d of %u", sel_row + 1, m->song->section_count);
    param_color(8, "SECTION", b, false, C_PANEL1, C_WHITE);
}

static int table_rows = UI_SECTION_ROWS;    /* fewer with the bar CHAIN */

static void z_head(int c)
{
    char b[80];
    int p = m->part_bank * 8 + c;
    if (c == 8) {
        gfx_text(750, 116, 16, C_DIM, GFX_CENTER, 0, "SECTION");
        return;
    }
    gfx_rect(col(c), 112, 84, 24, C_PANEL1);
    if (p < m->song->part_count) snprintf(b, sizeof b, "%d %s", p + 1, seq_part_name(m->song, (uint8_t)p));
    else                         snprintf(b, sizeof b, "%d", p + 1);
    gfx_text(col(c) + 4, 116, 16, p >= m->song->part_count || part_muted(p) ? C_EMPTY : C_WHITE, GFX_LEFT, 10, b);
}

static void section_name_cell(int y, int i)
{
    char b[80];
    if (i == m->song->section_count) {
        gfx_frame(708, y, 84, 48, 1, C_PANEL2);
        gfx_text(750, y + 16, 16, C_DIM, GFX_CENTER, 0, "+ NEW");
        return;
    }
    if (i > m->song->section_count) return;
    uint8_t s = order[i];
    bool fill = seq_section_is_fill(m->song, s), sel = i == sel_row;
    bool playing = m->st.running && m->st.section == s, waits = m->has_change && m->change.target == s;
    uint16_t bg = sel && m->on_name && !m->on_bar ? C_CYAN : playing ? (m->st.in_fill ? C_VIOLET : C_GREEN) : C_PANEL1;
    uint16_t fg = bg != C_PANEL1 ? C_BLACK : waits ? C_AMBER : fill ? C_VIOLET : C_WHITE;
    gfx_rect(708, y, 84, 48, bg);
    if (sel)        gfx_frame(708, y, 84, 48, 2, C_CYAN);
    else if (waits) gfx_frame(708, y, 84, 48, 2, C_AMBER);
    if (fill) snprintf(b, sizeof b, "%s", seq_section_name(m->song, s));
    else      snprintf(b, sizeof b, "%d %s", i + 1, seq_section_name(m->song, s));
    gfx_text(713, y + 5, 16, fg, GFX_LEFT, 9, b);
    snprintf(b, sizeof b, "%u bar", m->song->sections[s].bars);
    gfx_text(786, y + 27, 16, bg != C_PANEL1 ? C_BLACK : C_DIM, GFX_RIGHT, 0, b);
    uint8_t kind = m->song->sections[s].kind;
    if (kind != SEQ_TYPE_SECTION && !(sel && m->on_name && !m->on_bar && playing)) gfx_text(713, y + 27, 16, bg != C_PANEL1 ? C_BLACK : C_DIM, GFX_LEFT, 0, kind == SEQ_TYPE_INTRO ? "→" : "END");
    if (sel && m->on_name && !m->on_bar && playing) gfx_play(713, y + 27, 14, C_BLACK);       /* the cyan hides the green */
}

static void z_cell(int arg)
{
    char b[24];
    int row = arg / 9, c = arg % 9, y = 140 + 52 * row, i = sel_row / table_rows * table_rows + row;
    if (c == 8) {
        section_name_cell(y, i);
        return;
    }
    if (i >= m->song->section_count) return;
    int x = col(c), p = m->part_bank * 8 + c;
    uint8_t s = order[i];
    const seq_clip_t *clip = m->song->sections[s].pattern[p];
    bool here = i == sel_row && !m->on_name && p == m->sel_part, mute = part_muted(p);
    bool sel = here && !m->on_bar;                  /* a step of the bar is chosen: only a frame */
    if (clip == 0) {
        if (sel) gfx_rect(x, y, 84, 48, C_CYAN);
        else     gfx_frame(x, y, 84, 48, here ? 2 : 1, here ? C_CYAN : C_PANEL1);
        if (p < m->song->part_count) gfx_text(x + 42, y + 16, 16, sel ? C_BLACK : C_EMPTY, GFX_CENTER, 0, "+");
        return;
    }
    uint32_t len = seq_section_ticks(m->song, s);
    uint16_t fg = sel ? C_BLACK : mute ? C_EMPTY : C_WHITE;
    gfx_rect(x, y, 84, 48, sel ? C_CYAN : mute ? C_PANEL1 : C_PANEL2);
    if (here && !sel) gfx_frame(x, y, 84, 48, 2, C_CYAN);
    length_text(b, sizeof b, clip->length);
    gfx_text(x + 4, y + 5, 16, fg, GFX_LEFT, 0, b);
    if (len % clip->length != 0u) gfx_text(x + 80, y + 5, 16, fg, GFX_RIGHT, 0, "≠");
    repeats_bar(x + 4, y + 30, 10, len, clip->length, sel ? C_BLACK : mute ? C_LINE : C_DATA);
}

/* one section, all 32 parts */
static void z_layer_part(int p)
{
    char b[80];
    int x = col(p % 8), y = 112 + 60 * (p / 8);
    const seq_clip_t *clip = m->song->sections[m->sel_section].pattern[p];
    bool sel = p == m->sel_part, exists = p < m->song->part_count, off = part_muted(p) || !exists;
    uint16_t fg = sel ? C_BLACK : off ? C_EMPTY : C_WHITE, dim = sel ? C_BLACK : off ? C_EMPTY : C_DIM;
    if (sel)       gfx_rect(x, y, 84, 56, C_CYAN);
    else if (clip) gfx_rect(x, y, 84, 56, off ? C_PANEL1 : C_PANEL2);
    else           gfx_frame(x, y, 84, 56, 1, C_PANEL1);
    snprintf(b, sizeof b, "%d", p + 1);
    gfx_text(x + 4, y + 3, 16, dim, GFX_LEFT, 0, b);
    if (exists) gfx_text(x + 4 + (p >= 9 ? 18 : 10), y + 3, 16, clip ? fg : dim, GFX_LEFT, p >= 9 ? 7 : 8, seq_part_name(m->song, (uint8_t)p));
    if (clip == 0) {
        if (exists) gfx_text(x + 42, y + 26, 16, dim, GFX_CENTER, 0, "+");
        return;
    }
    uint32_t len = seq_section_ticks(m->song, m->sel_section);
    length_text(b, sizeof b, clip->length);
    gfx_text(x + 4, y + 21, 16, fg, GFX_LEFT, 0, b);
    if (len % clip->length != 0u) snprintf(b, sizeof b, "≠");
    else                          snprintf(b, sizeof b, "×%lu", (unsigned long)(len / clip->length));
    gfx_text(x + 80, y + 21, 16, fg, GFX_RIGHT, 0, b);
    repeats_bar(x + 4, y + 42, 10, len, clip->length, sel ? C_BLACK : off ? C_LINE : C_DATA);
}

static void z_layer_bank(int i)
{
    bool on = i == m->part_bank;
    int y = 112 + 60 * i;
    if (on) gfx_frame(708, y, 84, 56, 2, C_CYAN);
    else    gfx_rect(708, y, 84, 56, C_PANEL1);
    gfx_text(750, y + 20, 16, on ? C_CYAN : C_DIM, GFX_CENTER, 0, bank_name[i]);
}

static void z_section_op(int i)
{
    static const char *const t[4] = { "START", "DUPLICATE", "CLEAR", "DELETE" };
    int x = 4 + 176 * i;
    gfx_frame(x, 352, 172, 48, 2, i == 3 ? C_RED : C_DIM);
    gfx_text(x + 86, 368, 16, i == 3 ? C_RED : C_WHITE, GFX_CENTER, 0, t[i]);
}

/* ---- PARTS ------------------------------------------------------------------------------- */

const char *const ui_part_view_name[4] = { "PARTS", "MIXER", "INIT", "HARMONY" };
const char *const ui_song_view_name[4] = { "CHAIN", "CONTROL", "TRACKS", "CHORDS" };

/* ---- SONG / CHAIN ------------------------------------------------------------------------ */

static void chain_tile(int x, int y, int k, bool chosen, const char *add)
{
    char b[24];
    const seq_song_t *g = m->song;
    int n = g->chain_count;
    if (k > n || k >= (int)SEQ_MAX_STEPS) {
        gfx_frame(x, y, 84, 54, 1, C_PANEL1);
        return;
    }
    if (k == n) {                                   /* the free place after the last step */
        gfx_frame(x, y, 84, 54, 2, chosen ? C_CYAN : C_DIM);
        gfx_text(x + 42, y + 18, 16, chosen ? C_CYAN : C_DIM, GFX_CENTER, 0, n ? "+" : add);
        return;
    }
    unsigned bar = 1u;
    for (int j = 0; j < k; j++) bar += (unsigned)g->sections[g->chain[j].section].bars * g->chain[j].repeats;
    const seq_step_t *st = &g->chain[k];
    bool playing = m->st.chain && m->st.running && m->st.song == g && k == m->st.chain_step;
    uint16_t bg = playing ? C_GREEN : chosen ? C_CYAN : C_PANEL2;
    uint16_t fg = playing || chosen ? C_BLACK : C_WHITE, dim = playing || chosen ? C_BLACK : C_DIM;
    gfx_rect(x, y, 84, 54, bg);
    if (playing && chosen) gfx_frame(x, y, 84, 54, 3, C_CYAN);
    snprintf(b, sizeof b, "%d", k + 1);
    gfx_text(x + 4, y + 2, 16, dim, GFX_LEFT, 0, b);
    if (playing) snprintf(b, sizeof b, "%u/%u", m->st.chain_pass, st->repeats);
    else         snprintf(b, sizeof b, "x%u", st->repeats);
    gfx_text(x + 80, y + 2, 16, st->repeats > 1u || playing ? fg : dim, GFX_RIGHT, 0, b);
    gfx_text(x + 42, y + 18, 16, fg, GFX_CENTER, 10, seq_section_name(g, st->section));
    snprintf(b, sizeof b, "bar %u", bar);
    gfx_text(x + 42, y + 36, 16, dim, GFX_CENTER, 0, b);
}

static void z_chain_step(int i)
{
    int k = m->chain_first + i;
    chain_tile(4 + 88 * (i % 8), 112 + 58 * (i / 8), k, k == m->chain_sel, "+ ADD");
}

/* the same steps under the table of SECTIONS */
static void z_bar_step(int i)
{
    int k = m->bar_first + i;
    chain_tile(4 + 88 * i, 348, k, m->on_bar && k == m->chain_sel, "+ CHAIN");
}

static void z_bar_page(int arg)
{
    (void)arg;
    char b[32];
    gfx_rect(708, 348, 84, 54, C_PANEL1);
    gfx_text(750, 354, 16, C_DIM, GFX_CENTER, 0, "CHAIN");
    snprintf(b, sizeof b, "%d–%d", m->bar_first + 1, m->bar_first + 8);
    gfx_text(750, 378, 16, C_WHITE, GFX_CENTER, 0, b);
}

static void z_song_view(int i)
{
    int y = 112 + 48 * i;
    bool on = i == (m->screen == UI_SCREEN_CHORDS ? 3 : m->screen == UI_SCREEN_TRACKS ? 2 : m->screen == UI_SCREEN_CONTROL ? 1 : 0);
    gfx_rect(708, y, 84, 44, on ? C_WHITE : C_PANEL1);
    gfx_text(750, y + 14, 16, on ? C_BLACK : C_WHITE, GFX_CENTER, 0, ui_song_view_name[i]);
}

/* ADD, DELETE or JOB; PLAY in the corner starts the chain */
static void z_song_op(int i)
{
    int y = 304 + 48 * i;
    gfx_rect(708, y, 84, 44, C_PANEL2);
    bool gone = ((m->screen == UI_SCREEN_CONTROL && m->control_has) || (m->screen == UI_SCREEN_CHORDS && chords_has()));
    gfx_text(750, y + 14, 16, gone ? C_RED : C_WHITE, GFX_CENTER, 0, m->screen == UI_SCREEN_TRACKS ? "JOB" : gone ? "DELETE" : "ADD");
}

/* ---- SONG / TRACKS ------------------------------------------------------------------------ */

static int track_x(int b) { return UI_TRACK_X + (b - m->track_first) * (UI_TRACK_WIDTH / m->track_bars); }

/* bar number and section where each step begins, the bar that plays */
static void z_track_ruler(int arg)
{
    (void)arg;
    const seq_song_t *g = m->song;
    char b[80];
    int w = UI_TRACK_WIDTH / m->track_bars, end = m->track_first + m->track_bars, bar = 0;
    gfx_text(8, 118, 16, C_DIM, GFX_LEFT, 0, "BAR");
    if (m->track_total < end) end = m->track_total;
    for (int k = 0; k < g->chain_count; k++) {
        int n = g->sections[g->chain[k].section].bars * g->chain[k].repeats, from = bar, to = bar + n;
        bar += n;
        if (to <= m->track_first || from >= end) continue;
        if (from < m->track_first) from = m->track_first;       /* it began on the page before */
        if (to > end) to = end;
        int x = track_x(from), room = ((to - from) * w - 4) / 8;
        gfx_rect(x, 114, (to - from) * w - 1, 24, C_PANEL1);
        snprintf(b, sizeof b, "%d %s", from + 1, seq_section_name(g, g->chain[k].section));
        if (room > 0) gfx_text(x + 3, 118, 16, C_WHITE, GFX_LEFT, room, b);
    }
    if (m->track_play >= m->track_first && m->track_play < end) gfx_rect(track_x(m->track_play), 134, w - 1, 6, C_GREEN);
}

static void z_track(int r)
{
    char b[80];
    int p = m->part_bank * 8 + r, y = 140 + 33 * r, w = UI_TRACK_WIDTH / m->track_bars;
    bool there = p < m->song->part_count, chosen = there && p == m->track_part, mute = there && part_muted(p);
    if (!there) {
        snprintf(b, sizeof b, "%d", p + 1);
        gfx_text(8, y + 8, 16, C_EMPTY, GFX_LEFT, 0, b);
        return;
    }
    snprintf(b, sizeof b, "%d %s", p + 1, seq_part_name(m->song, (uint8_t)p));
    gfx_rect(4, y + 1, 84, 31, mute ? C_PANEL1 : C_PANEL2);
    if (chosen) gfx_frame(4, y + 1, 84, 31, 2, C_CYAN);
    gfx_text(10, y + 9, 16, mute ? C_DIM : C_WHITE, GFX_LEFT, 9, b);
    if (m->track_total == 0) {
        if (r == 3) gfx_text(400, y + 9, 16, C_DIM, GFX_CENTER, 0, "The chain is empty: add steps in CHAIN");
        return;
    }
    for (int i = 0; i < m->track_bars && m->track_first + i < m->track_total; i++) {
        const ui_track_bar_t *c = &m->tracks[r][i];
        int bar = m->track_first + i, x = track_x(bar);
        bool in = chosen && bar >= m->track_from && bar <= m->track_to;
        if (c->pattern || in) gfx_rect(x, y + 1, w - 1, 31, in ? C_CYAN : mute ? C_PANEL1 : C_PANEL2);
        uint16_t color = in ? C_BLACK : mute ? C_EMPTY : bar == m->track_play ? C_GREEN : C_DATA;
        for (int q = 0; q < 4; q++) {
            int a = (w - 1) * q / 4, e = (w - 1) * (q + 1) / 4;
            if ((c->hits >> q) & 1u) gfx_rect(x + a, y + 9, e - a > 3 ? e - a - 1 : e - a, 15, color);
        }
        if (c->step && bar > 0) gfx_rect(x - 1, y, 1, 33, C_EMPTY);
    }
}

/* ---- SONG / CONTROL ----------------------------------------------------------------------- */

const char *const ui_control_name[UI_CONTROL_ROWS] = { "TEMPO", "METER", "SECTIONS", "CHORDS", "INIT" };

/* x of a place, kept on the page */
static int control_x(int bar, int beat)
{
    int w = UI_TRACK_WIDTH / m->track_bars, x = track_x(bar) + beat * w / m->song->meter_num, end = m->track_total;
    if (end > m->track_first + m->track_bars) end = m->track_first + m->track_bars;
    if (bar < m->track_first) return UI_TRACK_X;
    return x < track_x(end) ? x : track_x(end);
}

/* a block with its text when there is room for all of it, `less` when there is not */
static void control_block(int x, int end, int y, const char *text, const char *less, uint16_t color)
{
    int room = (end - x - 6) / 8;
    if (gfx_len(text) > room) text = less;
    if (gfx_len(text) <= room) gfx_text(x + 4, y + 5, 16, color, GFX_LEFT, 0, text);
}

static void control_cursor(int y)
{
    int w = UI_TRACK_WIDTH / m->track_bars, bar = m->track_from;
    if (bar < m->track_first || bar >= m->track_first + m->track_bars) return;
    int beat = w / m->song->meter_num > 3 ? w / m->song->meter_num : 3;
    gfx_frame(track_x(bar), y, w - 1, 48, w > 12 ? 2 : 1, C_CYAN);
    gfx_rect(control_x(bar, m->control_beat), y + 40, beat, 8, C_CYAN);
}

static void control_tempo_row(int y)
{
    char b[24], less[24];
    int lo = m->tempo_first, hi = lo, play = -1;
    for (int i = 0; i < m->tempo_changes; i++) {
        if (m->tempos[i].tempo_x100 < lo) lo = m->tempos[i].tempo_x100;
        if (m->tempos[i].tempo_x100 > hi) hi = m->tempos[i].tempo_x100;
    }
    if (m->track_play >= 0) {                       /* the one that rules now */
        int beat = (int)(m->st.section_pos % m->st.bar_len / m->st.beat_len);
        while (play + 1 < m->tempo_changes && (m->tempos[play + 1].bar < m->track_play || (m->tempos[play + 1].bar == m->track_play && m->tempos[play + 1].beat <= beat))) play++;
    }
    /* the levels, the cursor, then the values over it */
    for (int i = -1, texts = 0; i < m->tempo_changes || !texts; i++) {
        if (i == m->tempo_changes) { if (m->control_row == UI_CONTROL_TEMPO) control_cursor(y); texts = 1; i = -1; }
        int x = i < 0 ? control_x(0, 0) : control_x(m->tempos[i].bar, m->tempos[i].beat), v = i < 0 ? m->tempo_first : m->tempos[i].tempo_x100;
        int end = i + 1 < m->tempo_changes ? control_x(m->tempos[i + 1].bar, m->tempos[i + 1].beat) : control_x(m->track_total, 0);
        if (end <= x) continue;                     /* on another page */
        int h = hi > lo ? 6 + (v - lo) * 18 / (hi - lo) : 6;
        bool now = m->track_play >= 0 && i == play;
        if (!texts) {
            gfx_rect(x, y + 48 - h, end - x, h, C_LINE);
            if (i >= 0 && m->tempos[i].bar >= m->track_first) gfx_rect(x, y, 2, 48, now ? C_GREEN : C_DATA);
            continue;
        }
        snprintf(b, sizeof b, "%d.%02d", v / 100, v % 100);
        snprintf(less, sizeof less, "%d", v / 100);
        control_block(x, end, y, b, less, now ? C_GREEN : i < 0 ? C_DIM : C_WHITE);
    }
}

/* "vol 90, pan L20" */
static void init_text(char *b, size_t n, const seq_init_t *c)
{
    char pan[8];
    size_t at = 0;
    b[0] = 0;
#define ADD(...) do { if (at < n) at += (size_t)snprintf(b + at, n - at, __VA_ARGS__); } while (0)
    if (c->volume) ADD("vol %u", c->volume - 1u);
    if (c->pan)    ADD("%span %s", at ? ", " : "", ui_pan_text(pan, sizeof pan, c->pan - 1));
    if (c->reverb) ADD("%srev %u", at ? ", " : "", c->reverb - 1u);
    if (c->chorus) ADD("%scho %u", at ? ", " : "", c->chorus - 1u);
    if (at == 0 && !c->sound) ADD("nothing set");
#undef ADD
}

/* the changes of the chosen part with what they set; of the others only short marks */
static void control_init_row(int y)
{
    char b[96];
    int beat = m->track_play >= 0 ? (int)(m->st.section_pos % m->st.bar_len / m->st.beat_len) : 0, play = -1;
    for (int i = 0; i < m->init_changes; i++) {
        const ui_init_t *c = &m->inits[i];
        bool past = c->bar < m->track_play || (c->bar == m->track_play && c->beat <= beat);
        if (c->c->part == m->control_part && past) play = i;
    }
    for (int i = 0; i < m->init_changes; i++) {
        const ui_init_t *c = &m->inits[i];
        int x = control_x(c->bar, c->beat);
        if (c->bar < m->track_first || c->bar >= m->track_first + m->track_bars) continue;
        if (c->c->part == m->control_part) gfx_rect(x, y, 2, 48, i == play ? C_GREEN : C_DATA);
        else                               gfx_rect(x, y + 40, 2, 8, C_DIM);
    }
    if (m->control_row == UI_CONTROL_INIT) control_cursor(y);
    for (int i = 0; i < m->init_changes; i++) {
        const ui_init_t *c = &m->inits[i];
        if (c->c->part != m->control_part) continue;
        int next = i + 1;
        while (next < m->init_changes && m->inits[next].c->part != m->control_part) next++;
        int x = control_x(c->bar, c->beat), end = next < m->init_changes ? control_x(m->inits[next].bar, m->inits[next].beat) : control_x(m->track_total, 0);
        if (end <= x) continue;                     /* on another page */
        init_text(b, sizeof b, c->c);
        int room = (end - x - 6) / 8;               /* the sound, the levels under it, cut when there is no room */
        if (room < 3) continue;
        if (c->c->sound) gfx_text(x + 4, y + 4, 16, i == play ? C_GREEN : C_WHITE, GFX_LEFT, room, c->c->sound_name);
        gfx_text(x + 4, c->c->sound ? y + 22 : y + 4, 16, i == play ? C_GREEN : C_WHITE, GFX_LEFT, room, b);
    }
}

/* the chords, they are changed in CHORDS */
static void control_chord_row(int y)
{
    char b[CHORD_NAME_BYTES];
    int n = chords_count();
    for (int i = 0; i < n; i++) {
        const chords_place_t *c = chords_get(i);
        int x = control_x(c->bar, c->beat), end = i + 1 < n ? control_x(chords_get(i + 1)->bar, chords_get(i + 1)->beat) : control_x(m->track_total, 0);
        if (end <= x) continue;
        gfx_rect(x, y, 2, 48, C_DATA);
        control_block(x, end, y, chords_text(c->c, b), "", C_WHITE);
    }
    if (n == 0) gfx_text(UI_TRACK_X + 4, y + 16, 16, C_DIM, GFX_LEFT, 0, "none, CHORDS adds them");
}

static void z_control(int r)
{
    char b[80], less[24];
    int y = 142 + 52 * r;
    gfx_rect(4, y, 84, 48, C_PANEL2);
    if (r == m->control_row) gfx_frame(4, y, 84, 48, 2, C_CYAN);
    gfx_text(12, r == UI_CONTROL_INIT ? y + 6 : y + 16, 16, C_WHITE, GFX_LEFT, 0, ui_control_name[r]);
    if (r == UI_CONTROL_INIT) gfx_text(12, y + 26, 16, C_DIM, GFX_LEFT, 9, seq_part_name(m->song, (uint8_t)m->control_part));
    if (m->track_total == 0) {
        if (r == 0) gfx_text(400, y + 16, 16, C_DIM, GFX_CENTER, 0, "The chain is empty: add steps in CHAIN");
        return;
    }
    int end = control_x(m->track_total, 0);
    gfx_rect(UI_TRACK_X, y, end - UI_TRACK_X, 48, C_PANEL1);
    if (r == 0) { control_tempo_row(y); return; }
    if (r == UI_CONTROL_INIT) { control_init_row(y); return; }
    if (r == 3) { control_chord_row(y); return; }
    if (r == 1) {
        snprintf(b, sizeof b, "%u/%u", m->song->meter_num, m->song->meter_den);
        control_block(UI_TRACK_X, end, y, b, "", C_DIM);
        return;
    }
    const seq_song_t *g = m->song;
    for (int k = 0, bar = 0; k < g->chain_count; k++) {
        const seq_step_t *st = &g->chain[k];
        int to = bar + g->sections[st->section].bars * st->repeats, x = control_x(bar, 0), x1 = control_x(to, 0);
        bool plays = m->track_play >= bar && m->track_play < to;
        bar = to;
        if (x1 <= x || to <= m->track_first) continue;
        gfx_rect(x, y, x1 - x - 1, 48, C_PANEL2);
        snprintf(b, sizeof b, "%s x%u", seq_section_name(g, st->section), st->repeats);
        snprintf(less, sizeof less, "%d", k + 1);
        control_block(x, x1, y, b, less, plays ? C_GREEN : C_WHITE);
    }
}

/* ---- SONG / CHORDS: a chart, 4 bars in a row ------------------------------------------------ */

static void z_chord_bar(int i)
{
    char b[80];
    const seq_song_t *g = m->song;
    int x = 4 + 176 * (i % CHORDS_IN_ROW), y = 112 + 58 * (i / CHORDS_IN_ROW), bar = chords_first() + i, beats = g->meter_num, cb, cq;
    if (bar >= chords_bars()) {
        gfx_frame(x, y, 172, 54, 1, C_PANEL1);
        if (i == 0) gfx_text(x + 8, y + 18, 16, C_DIM, GFX_LEFT, 0, "empty: see CHAIN");
        return;
    }
    bool plays = bar == chords_play_bar(), starts = false;
    int start = 0, k = 0;
    for (; k < g->chain_count; k++) {
        int n = g->sections[g->chain[k].section].bars * g->chain[k].repeats;
        if (bar < start + n) break;
        start += n;
    }
    starts = bar == start;
    chords_cursor(&cb, &cq);
    gfx_rect(x, y, 172, 54, C_PANEL2);
    snprintf(b, sizeof b, starts ? "%d %s" : "%d", bar + 1, seq_section_name(g, g->chain[k].section));
    gfx_text(x + 6, y + 2, 16, plays ? C_GREEN : starts ? C_WHITE : C_DIM, GFX_LEFT, 20, b);
    int now = plays ? (int)(m->st.section_pos % m->st.bar_len / m->st.beat_len) : -1;
    for (int q = 0; q < beats; q++) {
        int bx = x + 4 + q * 164 / beats, bw = (q + 1) * 164 / beats - q * 164 / beats;
        gfx_rect(bx, y + 48, bw - 2, 3, q == now ? C_GREEN : C_EMPTY);
        if (bar == cb && q == cq) gfx_rect(bx, y + 21, bw - 2, 26, C_CYAN);
    }
    if (bar == cb) gfx_frame(x, y, 172, 54, 2, C_CYAN);
    int n = chords_count();
    for (int j = 0; j < n; j++) {
        const chords_place_t *c = chords_get(j);
        if (c->bar != bar) continue;
        int from = c->beat, to = j + 1 < n && chords_get(j + 1)->bar == bar ? chords_get(j + 1)->beat : beats;
        int bx = x + 6 + from * 164 / beats, room = (to - from) * 164 / beats - 2;
        char t[CHORD_NAME_BYTES];
        (void)chords_text(c->c, t);
        int size = gfx_len(t) * 12 <= room ? 24 : 16, chars = room / (size == 24 ? 12 : 8);
        /* on the cursor black, what runs out of it once more in white */
        bool on = bar == cb && cq == from;
        int edge = (from + 1) * 164 / beats - from * 164 / beats - 4;
        if (on && gfx_len(t) * (size / 2) > edge) gfx_rect(bx - 2, y + 21, gfx_len(t) * (size / 2) + 4 < room ? gfx_len(t) * (size / 2) + 4 : room, 26, C_CYAN);
        gfx_text(bx, size == 24 ? y + 22 : y + 27, size, on ? C_BLACK : C_WHITE, GFX_LEFT, chars, t);
    }
}

static void z_part_cell(int i)
{
    char b[80];
    int p = m->part_bank * 8 + i, x = 4 + 176 * (i % 2), y = 112 + 72 * (i / 2);
    bool sel = p == m->part;
    if (p >= m->song->part_count) {
        if (sel) gfx_rect(x, y, 172, 68, C_CYAN);
        else     gfx_frame(x, y, 172, 68, 1, C_PANEL2);
        snprintf(b, sizeof b, "%d", p + 1);
        gfx_text(x + 8, y + 6, 24, sel ? C_BLACK : C_EMPTY, GFX_LEFT, 0, b);
        if (p == m->song->part_count) gfx_text(x + 86, y + 22, 24, sel ? C_BLACK : C_DIM, GFX_CENTER, 0, "+ NEW");
        return;
    }
    const seq_part_t *part = &m->song->parts[p];
    bool mute = part_muted(p);
    gfx_rect(x, y, 172, 68, sel ? C_CYAN : mute ? C_PANEL1 : C_PANEL2);
    snprintf(b, sizeof b, "%d %s", p + 1, seq_part_name(m->song, (uint8_t)p));
    gfx_text(x + 8, y + 6, 24, sel ? C_BLACK : mute ? C_DIM : C_WHITE, GFX_LEFT, 13, b);
    snprintf(b, sizeof b, " ch. %u", part->channel + 1u);
    bool own = !devices_part_channel(part->port);
    int room = (mute ? m->solo_mask ? 11 : 14 : 19) - (own ? 0 : gfx_len(b)), len = gfx_len(devices_name(part->port));
    uint16_t c = sel ? C_BLACK : devices_ready(part->port) ? C_DIM : C_RED;
    gfx_text(x + 8, y + 36, 16, c, GFX_LEFT, room, devices_name(part->port));
    if (!own) gfx_text(x + 8 + 8 * (len < room ? len : room), y + 36, 16, c, GFX_LEFT, 0, b);
    if (mute) {
        gfx_text(x + 164, y + 36, 16, sel ? C_BLACK : C_WHITE, GFX_RIGHT, 0, why_silent(p));
    } else {
        gfx_rect(x + 8, y + 58, 152, 4, sel ? C_BG : C_PANEL1);
        gfx_rect(x + 8, y + 58, m->level[p] * 2, 4, C_DATA);
    }
}

static void z_part_info(int arg)
{
    (void)arg;
    char b[160], more[24] = "";
    const int x = 364;
    if (m->part >= m->song->part_count) {
        gfx_text(x, 118, 24, C_DIM, GFX_LEFT, 28, "Empty place");
        gfx_text(x, 152, 16, C_DIM, GFX_LEFT, 42, "+ NEW makes a part here");
        return;
    }
    const seq_part_t *part = &m->song->parts[m->part];
    snprintf(b, sizeof b, "%u %s", m->part + 1u, seq_part_name(m->song, m->part));
    gfx_text(x, 118, 24, C_WHITE, GFX_LEFT, 28, b);

    /* which sections have a pattern for it */
    int n = 0, slots = seq_slot_count(m->song), fills = 0, found = 0;
    b[0] = 0;
    for (uint8_t s = 0; s < m->song->section_count; s++) {
        if (m->song->sections[s].pattern[m->part] == 0) continue;
        uint8_t slot = seq_section_slot(m->song, s);
        if (slot == SEQ_NONE) { fills++; continue; }
        n += n < 60 ? snprintf(b + n, sizeof b - (size_t)n, "%s%u", n ? " " : "", slot + 1u) : 0;
        found++;
    }
    if (found == slots && slots > 1) snprintf(b, sizeof b, "all");
    else if (found == 0)             snprintf(b, sizeof b, "none");
    if (fills) snprintf(more, sizeof more, " + %d fill%s", fills, fills == 1 ? "" : "s");
    int room = 42 - gfx_len(more), len = gfx_len(b) < room ? gfx_len(b) : room;
    gfx_text(x, 154, 16, C_DIM, GFX_LEFT, 0, "Plays in sections:");
    gfx_text(x, 172, 16, C_WHITE, GFX_LEFT, room, b);
    gfx_text(x + 8 * len, 172, 16, C_WHITE, GFX_LEFT, 0, more);

    /* two parts on one channel are often a mistake */
    n = 0;
    b[0] = 0;
    bool any = !devices_part_channel(part->port);
    for (uint8_t p = 0; p < m->song->part_count && n < 60; p++) {
        if (p == m->part || m->song->parts[p].port != part->port || (!any && m->song->parts[p].channel != part->channel)) continue;
        n += snprintf(b + n, sizeof b - (size_t)n, "%s%u %.47s", n ? ", " : "", p + 1u, seq_part_name(m->song, p));
    }
    gfx_text(x, 200, 16, C_DIM, GFX_LEFT, 0, any ? "Also on this output:" : "Also on this output and channel:");
    gfx_text(x, 218, 16, n ? C_WHITE : C_DIM, GFX_LEFT, 42, n ? b : "nobody");
    gfx_text(x, 246, 16, C_DIM, GFX_LEFT, 0, "Sound:");
    if (part->sound) snprintf(b, sizeof b, "%s  (%s %u)", part->sound_name, part->list, part->program + 1u);
    else             snprintf(b, sizeof b, "not set, INIT chooses it");
    gfx_text(x, 264, 16, part->sound ? C_WHITE : C_DIM, GFX_LEFT, 42, b);
}

static void z_part_op(int i)
{
    static const char *const t[4] = { "NEW PART", "DELETE PART", "SEND INIT", "UNMUTE ALL" };
    int x = 356 + 176 * (i % 2), y = 296 + 52 * (i / 2);
    bool off = i == 0 ? m->song->part_count >= SEQ_MAX_PARTS : i < 3 && m->part >= m->song->part_count;
    uint16_t c = off ? C_EMPTY : i == 1 ? C_RED : C_WHITE;
    gfx_frame(x, y, 172, 48, 2, off ? C_PANEL2 : i == 1 ? C_RED : C_DIM);
    gfx_text(x + 86, y + 16, 16, c, GFX_CENTER, 0, t[i]);
}

static void z_part_view(int i)
{
    int y = 112 + 48 * i;
    bool on = i == (m->screen == UI_SCREEN_HARMONY ? 3 : m->screen == UI_SCREEN_INIT ? 2 : m->screen == UI_SCREEN_MIXER ? 1 : 0);
    gfx_rect(708, y, 84, 44, on ? C_WHITE : C_PANEL2);
    gfx_text(750, y + 14, 16, on ? C_BLACK : C_WHITE, GFX_CENTER, 0, ui_part_view_name[i]);
}

/* ---- MIXER ------------------------------------------------------------------------------- */

#define MIX_Y 140                   /* where the way of a fader begins */

static void z_mix(int i)
{
    char b[16];
    int p = m->part_bank * 8 + i, x = col(i);
    bool sel = p == m->part, mute = part_muted(p);
    if (p >= m->song->part_count) {
        gfx_frame(x, 112, 84, 204, 1, C_PANEL1);
        snprintf(b, sizeof b, "%d", p + 1);
        gfx_text(x + 6, 116, 16, sel ? C_CYAN : C_EMPTY, GFX_LEFT, 0, b);
        return;
    }
    int volume = m->mix_volume[i];
    gfx_rect(x, 112, 84, 204, C_PANEL1);
    if (sel) gfx_rect(x, 112, 84, 22, C_CYAN);
    snprintf(b, sizeof b, "%d", p + 1);
    gfx_text(x + 3, 115, 16, sel ? C_BLACK : C_DIM, GFX_LEFT, 0, b);
    int nx = x + 5 + 8 * gfx_len(b);
    gfx_text(nx, 115, 16, sel ? C_BLACK : mute ? C_DIM : C_WHITE, GFX_LEFT, (x + 72 - nx) / 8, seq_part_name(m->song, (uint8_t)p));

    /* the scale, the way, the fader; hollow = not sent, 100 is only what it would start from */
    int v = volume ? volume - 1 : 100, y = MIX_Y + UI_MIX_TRACK - v * UI_MIX_TRACK / 127;
    for (int k = 0; k <= 4; k++) gfx_rect(x + 14, MIX_Y + 7 + k * UI_MIX_TRACK / 4, 44, 1, C_LINE);
    gfx_rect(x + 34, MIX_Y + 7, 4, UI_MIX_TRACK, C_BG);
    bool on = sel && m->mix_param == UI_PP_VOLUME;
    if (volume) {
        gfx_rect(x + 34, y + 7, 4, MIX_Y + UI_MIX_TRACK - y, mute ? C_EMPTY : C_DATA);
        gfx_rect(x + 14, y, 44, 14, on ? C_CYAN : mute ? C_DIM : C_WHITE);
        gfx_rect(x + 14, y + 6, 44, 2, C_BLACK);
    } else {
        gfx_rect(x + 14, y, 44, 14, C_PANEL1);
        gfx_frame(x + 14, y, 44, 14, 2, on ? C_CYAN : C_DIM);
    }
    if (m->mix_fader[i]) {                              /* the real one is here */
        int f = MIX_Y + 7 + UI_MIX_TRACK - (m->mix_fader[i] - 1) * UI_MIX_TRACK / 127;
        for (int k = 0; k < 8; k++) gfx_rect(x + 2 + k, f - 7 + k, 1, 15 - 2 * k, C_CYAN);
    }
    if (volume) snprintf(b, sizeof b, "%d", v);
    else        snprintf(b, sizeof b, "—");
    gfx_text(x + 36, 288, 24, !volume || mute ? C_DIM : C_WHITE, GFX_CENTER, 0, b);
}

/* a strip of its own: it changes 20 times a second */
static void z_mix_level(int i)
{
    int p = m->part_bank * 8 + i, x = col(i);
    z_mix(i);
    if (p >= m->song->part_count) return;
    int h = part_muted(p) ? 0 : m->level[p] * UI_MIX_TRACK / (int)UI_LEVEL_MAX;
    gfx_rect(x + 74, MIX_Y + 7, 6, UI_MIX_TRACK, C_BG);
    gfx_rect(x + 74, MIX_Y + 7 + UI_MIX_TRACK - h, 6, h, C_DATA);
}

static void mix_button(int x, bool there, bool on, const char *name)
{
    if (!there) { gfx_frame(x, 360, 40, 40, 1, C_PANEL1); return; }
    gfx_rect(x, 360, 40, 40, on ? C_WHITE : C_PANEL2);
    gfx_text(x + 20, 372, 16, on ? C_BLACK : C_DIM, GFX_CENTER, 0, name);
}

static void z_mix_init(int i)
{
    int x = col(i);
    if (m->part_bank * 8 + i >= m->song->part_count) { gfx_frame(x, 320, 84, 36, 1, C_PANEL1); return; }
    gfx_rect(x, 320, 84, 36, C_PANEL2);
    gfx_text(x + 42, 330, 16, C_WHITE, GFX_CENTER, 0, "INIT");
}

static void z_mix_mute(int i)
{
    int p = m->part_bank * 8 + i;
    mix_button(col(i), p < m->song->part_count, ((m->mix_solos ? m->solo_mask : m->own_mute) >> p) & 1u, m->mix_solos ? "SOLO" : "MUTE");
}

static void z_mix_lock(int i)
{
    int p = m->part_bank * 8 + i;
    bool there = p < m->song->part_count;
    mix_button(col(i) + 44, there, there && m->song->parts[p].lock, "LOCK");
}

static void z_mix_op(int i)
{
    bool off = i == 2 && m->part >= m->song->part_count, on = i == 1 && m->mix_solos;
    int y = 304 + 32 * i;
    if (on) gfx_rect(708, y, 84, 28, C_WHITE);
    else    gfx_frame(708, y, 84, 28, 2, off ? C_PANEL2 : C_DIM);
    gfx_text(750, y + 6, 16, on ? C_BLACK : off ? C_EMPTY : C_WHITE, GFX_CENTER, 0, i == 0 ? ui_part_param_name[m->mix_knobs] : i == 2 ? "RESET" : on ? "SOLO" : "MUTE");
}

/* ---- HARMONY ----------------------------------------------------------------------------- */

static void z_harm(int i)
{
    char b[96];
    int p = m->part_bank * 8 + i, y = 112 + 36 * i;
    bool sel = p == m->part;
    if (p >= m->song->part_count) {
        gfx_frame(4, y, 700, 32, 1, sel ? C_CYAN : C_PANEL1);
        snprintf(b, sizeof b, "%d", p + 1);
        gfx_text(12, y + 8, 16, C_EMPTY, GFX_LEFT, 0, b);
        return;
    }
    uint8_t part = (uint8_t)p;
    bool on = harms_rule(part)->rule != HARM_OFF, here = harms_section() < 0 || m->song->sections[harms_section()].pattern[part] != 0;
    uint16_t c = sel ? C_BLACK : here ? C_WHITE : C_DIM, d = sel ? C_BLACK : C_DIM;
    gfx_rect(4, y, 700, 32, sel ? C_CYAN : C_PANEL2);
    snprintf(b, sizeof b, "%d %s", p + 1, seq_part_name(m->song, part));
    gfx_text(12, y + 8, 16, c, GFX_LEFT, 17, b);
    harms_value(HARMS_P_RULE, part, b, sizeof b);
    if (on) gfx_rect(156, y + 4, 92, 24, here ? C_WHITE : C_DIM);
    else    gfx_frame(156, y + 4, 92, 24, 1, d);
    gfx_text(202, y + 8, 16, on ? C_BLACK : d, GFX_CENTER, 0, b);
    harms_text(part, b, sizeof b);
    gfx_text(260, y + 8, 16, on ? c : d, GFX_LEFT, 42, b);
    harms_where(part, b, sizeof b);
    gfx_text(696, y + 8, 16, d, GFX_RIGHT, 0, b);
}

static void z_harm_op(int i)
{
    char b[16] = "RULES";
    int y = 304 + 48 * i, on = i == 0 ? harms_on(b, sizeof b) : 0;
    if (on == 2) gfx_rect(708, y, 84, 44, C_WHITE);
    else         gfx_frame(708, y, 84, 44, 2, C_DIM);
    gfx_text(750, y + 5, 16, on == 2 ? C_BLACK : C_WHITE, GFX_CENTER, 0, i ? "USUAL" : "FOLLOW");
    gfx_text(750, y + 23, 16, on == 2 ? C_BLACK : on || i ? C_WHITE : C_DIM, GFX_CENTER, 0, b);
}

/* ---- INIT -------------------------------------------------------------------------------- */

static void z_sound_group(int i)
{
    int x = 4 + 88 * (i % 3), y = 112 + 48 * (i / 3);
    int rows = UI_GROUP_ROWS(sounds_groups());
    if (i >= rows) {
        gfx_frame(x, y, 84, 44, 2, C_DIM);
        gfx_text(x + 42, y + 14, 16, C_WHITE, GFX_CENTER, 0, "More…");
        return;
    }
    i += m->sound_group_page * rows;
    if (i >= sounds_groups()) return;
    bool on = i == m->sound_group;
    bool has = m->sound >= 0 && sounds_at(m->sound)->group == i;        /* the part's sound is there */
    gfx_rect(x, y, 84, 44, on ? C_WHITE : C_PANEL2);
    gfx_text(x + 42, y + 14, 16, on ? C_BLACK : C_WHITE, GFX_CENTER, 10, sounds_group_name(i));
    if (has) gfx_rect(x, y + 40, 84, 4, C_CYAN);
}

static void z_sound(int i)
{
    char b[32];
    int x = 268 + 220 * (i % 2), y = 112 + 48 * (i / 2);
    int first = sounds_group_first(m->sound_group), n = sounds_group_first(m->sound_group + 1) - first;
    int rows = UI_SOUND_ROWS(n);
    if (i >= rows) {
        gfx_frame(x, y, 216, 44, 2, C_DIM);
        snprintf(b, sizeof b, "%d of %d", m->sound_page + 1, (n + rows - 1) / rows);
        gfx_text(x + 10, y + 14, 16, C_WHITE, GFX_LEFT, 0, "More…");
        gfx_text(x + 206, y + 14, 16, C_DIM, GFX_RIGHT, 0, b);
        return;
    }
    int k = m->sound_page * rows + i;
    if (k >= n) return;
    const sound_t *s = sounds_at(first + k);
    bool on = first + k == m->sound;
    int bank = s->msb ? s->msb : s->lsb;
    gfx_rect(x, y, 216, 44, on ? C_CYAN : C_PANEL2);
    if (s->msb && s->lsb) snprintf(b, sizeof b, "%u·%u/%u", s->program + 1u, s->msb, s->lsb);
    else if (bank)        snprintf(b, sizeof b, "%u·%d", s->program + 1u, bank);
    else      snprintf(b, sizeof b, "%u", s->program + 1u);
    gfx_text(x + 10, y + 14, 16, on ? C_BLACK : C_WHITE, GFX_LEFT, 24 - gfx_len(b), s->name);
    gfx_text(x + 208, y + 14, 16, on ? C_BLACK : C_DIM, GFX_RIGHT, 0, b);
}

static void z_init_op(int i)
{
    int y = 304 + 48 * i;
    bool off = m->part >= m->song->part_count || (i == 1 && m->song->parts[m->part].sound == 0u);
    gfx_frame(708, y, 84, 44, 2, off ? C_PANEL2 : C_DIM);
    gfx_text(750, y + 14, 16, off ? C_EMPTY : C_WHITE, GFX_CENTER, 0, i == 0 ? "SEND" : "NO SOUND");
}

/* ---- MENU -------------------------------------------------------------------------------- */

static void z_menu_item(int i)
{
    if (i >= m->menu_count) return;
    const ui_menu_item_t *it = &m->menu[i];
    int x = i % 2 ? 356 : 4, y = 56 + 58 * (i / 2);
    bool sel = i == m->menu_sel, red = it->red;
    if (sel)      gfx_rect(x, y, 348, 54, C_CYAN);
    else if (red) gfx_frame(x, y, 348, 54, 2, C_RED);
    else          gfx_rect(x, y, 348, 54, it->off ? C_PANEL1 : C_PANEL2);
    gfx_text(x + 16, y + 15, 24, sel ? C_BLACK : red ? C_RED : it->off ? C_EMPTY : C_WHITE, GFX_LEFT, it->now ? 22 : 27, it->name);
    if (it->now) gfx_text(x + 336, y + 19, 16, sel ? C_BLACK : C_CYAN, GFX_RIGHT, 0, "now");
}

/* ---- PATTERN ---------------------------------------------------------------------------- */

const char *const ui_pattern_view_name[UI_PV_COUNT] = { "ROLL", "STEPS", "LIST", "JOB", "RECORD", "REC" };


/* The notes of the page, found again only when something has changed. */
static struct { int16_t x0, x1; uint8_t note, velocity; uint16_t event; } seen[1024];
static int seen_count;

static int roll_x(uint32_t ticks) { return UI_ROLL_X + (int)((uint64_t)ticks * (UI_ROLL_WIDTH) / m->pat_span); }

static void find_seen(void)
{
    static const seq_clip_t *clip;
    static uint32_t serial, from, span;
    if (clip == m->pat_clip && serial == m->pat_serial && from == m->pat_from && span == m->pat_span) return;
    clip = m->pat_clip;
    serial = m->pat_serial;
    from = m->pat_from;
    span = m->pat_span;
    seen_count = 0;
    for (uint32_t i = 0; clip && i < clip->count && seen_count < (int)(sizeof seen / sizeof seen[0]); i++) {
        const seq_event_t *e = &clip->events[i];
        if (e->tick >= from + span) break;
        if ((e->status & 0xF0u) != 0x90u || e->d2 == 0u || e->tick + e->gate <= from) continue;
        uint32_t end = e->tick + e->gate < from + span ? e->tick + e->gate - from : span;
        seen[seen_count].x0 = (int16_t)(e->tick >= from ? roll_x(e->tick - from) : -1);      /* -1: began before */
        seen[seen_count].x1 = (int16_t)roll_x(end);
        seen[seen_count].note = e->d1;
        seen[seen_count].velocity = e->d2;
        seen[seen_count].event = (uint16_t)i;
        seen_count++;
    }
}

static bool black_key(int note) { return (0x54Au >> (note % 12) & 1u) != 0u; }

/* lines of beats and their parts; the end of the pattern */
static void roll_lines(int y, int h)
{
    uint32_t beat = m->st.beat_len, step = m->pat_span > 2u * m->st.bar_len ? beat : m->pat_span > m->st.bar_len ? beat / 2u : beat / 4u;
    for (uint32_t t = 0; t < m->pat_span; t += step) {
        uint32_t at = m->pat_from + t;
        bool is_bar = at % m->st.bar_len == 0u, is_beat = at % beat == 0u;
        gfx_rect(roll_x(t), y, is_beat ? 2 : 1, h, is_bar ? C_EMPTY : is_beat ? C_LINE : C_PANEL2);
    }
    if (m->pat_from + m->pat_span > m->pat_length) {
        int x = roll_x(m->pat_length - m->pat_from);
        gfx_rect(x, y, UI_ROLL_X + UI_ROLL_WIDTH - x, h, C_BG);
        gfx_rect(x, y, 2, h, C_EMPTY);
    }
}

static void z_ruler(int c)
{
    char b[24];
    gfx_rect(UI_ROLL_X + UI_ROLL_W * c, 112, UI_ROLL_W, 18, C_PANEL1);
    if (c == m->pat_cell) gfx_rect(UI_ROLL_X + UI_ROLL_W * c, 112, UI_ROLL_W, 18, m->rec == 2 ? C_RED : C_GREEN);
    uint32_t step = m->pat_span > m->st.bar_len ? m->st.bar_len : m->st.beat_len;
    for (uint32_t t = 0; t < m->pat_span && m->pat_from + t < m->pat_length; t += step) {
        uint32_t at = m->pat_from + t;
        int x = roll_x(t);
        snprintf(b, sizeof b, "%lu.%lu", (unsigned long)(at / m->st.bar_len + 1u), (unsigned long)(at % m->st.bar_len / m->st.beat_len + 1u));
        bool lit = (x - UI_ROLL_X) / UI_ROLL_W == m->pat_cell && c == m->pat_cell;
        gfx_text(x + 6, 113, 16, lit ? C_BLACK : C_DIM, GFX_LEFT, 0, b);
    }
    if (m->pat_punch_to > m->pat_from && m->pat_punch_from < m->pat_from + m->pat_span) {     /* PUNCH: what REC takes */
        uint32_t from = m->pat_punch_from > m->pat_from ? m->pat_punch_from - m->pat_from : 0u;
        uint32_t to = m->pat_punch_to - m->pat_from < m->pat_span ? m->pat_punch_to - m->pat_from : m->pat_span;
        int left = UI_ROLL_X + UI_ROLL_W * c, x0 = roll_x(from), x1 = roll_x(to);
        if (x0 < left) x0 = left;
        if (x1 > left + UI_ROLL_W) x1 = left + UI_ROLL_W;
        if (x1 > x0) gfx_rect(x0, 126, x1 - x0, 4, c == m->pat_cell && m->rec == 2 ? C_BLACK : C_RED);
    }
}

const char *ui_note_name(int note)
{
    static const char *const name[12] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
    static char b[12];
    snprintf(b, sizeof b, "%s%d", name[note % 12], note / 12 - 1);
    return b;
}

static void z_key(int r)
{
    int note = m->pat_top - r, y = UI_ROLL_Y + UI_ROLL_H * r;
    bool black = black_key(note), held = (m->pat_held >> r & 1u) != 0u;
    gfx_rect(4, y, 58, UI_ROLL_H - 1, held ? C_CYAN : black ? C_BLACK : C_DATA);
    gfx_text(8, y, 16, !held && black ? C_DIM : C_BLACK, GFX_LEFT, 0, ui_note_name(note));
}

static bool marked(int event) { return m->pat_marked && event >= 0 && (m->pat_marked[event / 32] >> (event % 32) & 1u) != 0u; }

static void z_roll(int c)
{
    int x = UI_ROLL_X + UI_ROLL_W * c, bottom = m->pat_top - (UI_ROLL_ROWS - 1);
    for (int r = 0; r < UI_ROLL_ROWS; r++) {
        gfx_rect(x, UI_ROLL_Y + UI_ROLL_H * r, UI_ROLL_W, UI_ROLL_H - 1, black_key(m->pat_top - r) ? C_BG : C_PANEL1);
    }
    roll_lines(UI_ROLL_Y, UI_ROLL_H * UI_ROLL_ROWS);
    for (int i = 0; i < seen_count; i++) {
        int from = seen[i].x0 < 0 ? UI_ROLL_X : seen[i].x0, to = seen[i].x1 - 1;
        if (seen[i].note > m->pat_top || seen[i].note < bottom || from >= x + UI_ROLL_W || to < x - 3) continue;
        if (to < from + 3) to = from + 3;
        gfx_rect(from, UI_ROLL_Y + UI_ROLL_H * (m->pat_top - seen[i].note) + 1, to - from, UI_ROLL_H - 3, (int)seen[i].event == m->pat_sel || marked((int)seen[i].event) ? C_CYAN : C_DATA);
        gfx_rect(from, UI_ROLL_Y + UI_ROLL_H * (m->pat_top - seen[i].note) + 1, 2, UI_ROLL_H - 3, C_WHITE);
    }
    if (m->pat_cursor && m->pat_cur_note <= m->pat_top && m->pat_cur_note >= bottom
        && m->pat_cur_tick >= m->pat_from && m->pat_cur_tick < m->pat_from + m->pat_span) {
        int from = roll_x(m->pat_cur_tick - m->pat_from), to = roll_x(m->pat_cur_tick + m->pat_cur_len - m->pat_from);
        if (to > UI_ROLL_X + UI_ROLL_WIDTH) to = UI_ROLL_X + UI_ROLL_WIDTH;
        gfx_frame(from, UI_ROLL_Y + UI_ROLL_H * (m->pat_top - m->pat_cur_note), to - from, UI_ROLL_H - 1, 2, m->pat_sel >= 0 ? C_WHITE : C_CYAN);
    }
    if (m->pat_box) {                           /* the frame of the finger, the part in this column */
        int xa = m->pat_box_x0 < m->pat_box_x1 ? m->pat_box_x0 : m->pat_box_x1, xb = m->pat_box_x0 ^ m->pat_box_x1 ^ xa;
        int ya = m->pat_box_y0 < m->pat_box_y1 ? m->pat_box_y0 : m->pat_box_y1, yb = m->pat_box_y0 ^ m->pat_box_y1 ^ ya;
        int top_y = UI_ROLL_Y, bottom_y = UI_ROLL_Y + UI_ROLL_H * UI_ROLL_ROWS - 2;
        ya = ya < top_y ? top_y : ya > bottom_y ? bottom_y : ya;
        yb = yb < top_y ? top_y : yb > bottom_y ? bottom_y : yb;
        int l = xa > x ? xa : x, r = xb < x + UI_ROLL_W ? xb : x + UI_ROLL_W;
        if (r > l) { gfx_rect(l, ya, r - l, 2, C_WHITE); gfx_rect(l, yb, r - l, 2, C_WHITE); }
        if (xa >= x && xa < x + UI_ROLL_W) gfx_rect(xa, ya, 2, yb - ya + 2, C_WHITE);
        if (xb >= x && xb < x + UI_ROLL_W) gfx_rect(xb - 2 < x ? x : xb - 2, ya, 2, yb - ya + 2, C_WHITE);
    }
    if (m->pat_clip == 0) {
        x = UI_ROLL_X + UI_ROLL_WIDTH / 2;
        bool part = m->sel_part < m->song->part_count;
        gfx_rect(UI_NEW_X, UI_NEW_Y, UI_NEW_W, UI_NEW_H, C_PANEL2);
        gfx_frame(UI_NEW_X, UI_NEW_Y, UI_NEW_W, UI_NEW_H, 2, C_WHITE);
        gfx_text(x, UI_NEW_Y + 14, 24, C_WHITE, GFX_CENTER, 0, part ? "+ NEW PATTERN" : "+ NEW PART");
    }
}

static void z_lane(int c)
{
    int x = UI_ROLL_X + UI_ROLL_W * c;
    gfx_rect(x, UI_LANE_Y, UI_ROLL_W, UI_LANE_H, C_PANEL1);
    roll_lines(UI_LANE_Y, UI_LANE_H);
    for (int i = 0; i < seen_count; i++) {
        if (seen[i].x0 < x - 6 || seen[i].x0 >= x + UI_ROLL_W) continue;
        int h = 2 + seen[i].velocity * (UI_LANE_H - 4) / 127;
        gfx_rect(seen[i].x0, UI_LANE_Y + UI_LANE_H - h, 5, h, (int)seen[i].event == m->pat_sel || marked((int)seen[i].event) ? C_CYAN : C_DATA);
    }
}

static void z_lane_name(int arg)
{
    (void)arg;
    gfx_text(4, UI_LANE_Y, 16, C_DIM, GFX_LEFT, 0, "VELOC.");
    gfx_text(4, UI_LANE_Y + UI_LANE_H - 18, 16, C_DIM, GFX_LEFT, 0, "0–127");
}

/* JOB: 12 tiles, what the chosen one does, EXECUTE */
const char *const ui_job_name[UI_JOBS] = {
    "QUANTIZE", "HUMANIZE", "TRANSPOSE", "VELOCITY", "GATE TIME", "COPY", "INSERT", "DELETE", "SHIFT", "CLEAR", "CRESCENDO", "EXTRACT"
};

static void z_job(int i)
{
    int x = 4 + 176 * (i % 4), y = 112 + 48 * (i / 4);
    bool on = i == m->job;
    gfx_rect(x, y, 172, 44, on ? C_CYAN : C_PANEL2);
    gfx_text(x + 86, y + 14, 16, on ? C_BLACK : C_WHITE, GFX_CENTER, 0, ui_job_name[i]);
}

static void z_job_info(int arg)
{
    (void)arg;
    gfx_rect(4, 260, 700, 84, C_PANEL1);
    gfx_text(16, 270, 24, C_WHITE, GFX_LEFT, 0, ui_job_name[m->job]);
    gfx_text(692, 274, 16, C_DIM, GFX_RIGHT, 0, m->job_scope);
    gfx_text(16, 312, 16, C_WHITE, GFX_LEFT, 84, m->job_help);
}

static void z_job_count(int arg)
{
    (void)arg;
    gfx_rect(4, 352, 348, 48, C_PANEL1);
    gfx_text(16, 368, 16, C_DIM, GFX_LEFT, 41, m->job_count);
}

static void z_execute(int arg)
{
    (void)arg;
    if (m->job_flash) {                             /* a blink: also a job that takes no time is seen */
        gfx_rect(356, 352, 348, 48, C_PANEL1);
        gfx_frame(356, 352, 348, 48, 2, m->job_flash == 1 ? C_WHITE : C_DIM);
        gfx_text(530, 364, 24, m->job_flash == 1 ? C_WHITE : C_DIM, GFX_CENTER, 0, m->job_flash == 1 ? "DONE" : "NOT DONE");
        return;
    }
    gfx_rect(356, 352, 348, 48, C_WHITE);
    gfx_text(530, 364, 24, C_BLACK, GFX_CENTER, 0, "EXECUTE");
}

/* STEPS: the velocity of the first note of each step, and how many there are */
static struct { uint8_t velocity, count; } hits[UI_STEP_ROWS][UI_STEPS];

static void find_hits(void)
{
    static struct { const seq_clip_t *clip; uint32_t serial, from, len; int steps, rows; uint8_t voice[UI_STEP_ROWS]; } had, now;
    memset(&now, 0, sizeof now);
    now.clip = m->pat_clip;
    now.serial = m->pat_serial;
    now.from = m->pat_from;
    now.len = m->pat_cur_len;
    now.steps = m->pat_steps;
    now.rows = m->pat_voices;
    memcpy(now.voice, m->pat_voice, (size_t)now.rows);
    if (memcmp(&now, &had, sizeof now) == 0) return;
    had = now;
    int8_t row[128];
    memset(row, -1, sizeof row);
    memset(hits, 0, sizeof hits);
    for (int r = 0; r < now.rows; r++) row[now.voice[r] & 127u] = (int8_t)r;
    for (uint32_t i = 0; now.clip && i < now.clip->count; i++) {
        const seq_event_t *e = &now.clip->events[i];
        if (e->tick >= now.from + (uint32_t)now.steps * now.len) break;
        if (e->tick < now.from || (e->status & 0xF0u) != 0x90u || e->d2 == 0u || row[e->d1 & 127u] < 0) continue;
        int r = row[e->d1 & 127u], k = (int)((e->tick - now.from) / now.len);
        if (hits[r][k].count == 0u) hits[r][k].velocity = e->d2;
        if (hits[r][k].count < 9u) hits[r][k].count++;
    }
}

static uint32_t step_tick(int k) { return m->pat_from + (uint32_t)k * m->pat_cur_len; }
static bool step_there(int k) { return k < m->pat_steps && step_tick(k) < m->pat_length; }

static void z_step(int k)
{
    char b[16];
    int x = col(k % 8), y = 112 + 60 * (k / 8);
    if (!step_there(k)) {
        if (k < m->pat_steps) gfx_frame(x, y, 84, 56, 1, C_PANEL1);
        return;
    }
    int v = hits[m->pat_voice_row][k].velocity, n = hits[m->pat_voice_row][k].count;
    bool beat = step_tick(k) % m->st.beat_len == 0u;
    gfx_rect(x, y, 84, 56, v ? C_PANEL2 : C_PANEL1);
    if (k == m->pat_cell) gfx_frame(x, y, 84, 56, 2, m->rec == 2 ? C_RED : C_GREEN);
    if (m->pat_cursor && step_tick(k) == m->pat_cur_tick) gfx_frame(x + (k == m->pat_cell ? 2 : 0), y + (k == m->pat_cell ? 2 : 0), k == m->pat_cell ? 80 : 84, k == m->pat_cell ? 52 : 56, 2, C_CYAN);
    snprintf(b, sizeof b, "%d", k + 1);
    gfx_text(x + 6, y + 5, 16, beat ? C_WHITE : C_DIM, GFX_LEFT, 0, b);
    if (v == 0) return;
    if (n > 1) {
        snprintf(b, sizeof b, "×%d", n);
        gfx_text(x + 40, y + 5, 16, C_DIM, GFX_CENTER, 0, b);
    }
    snprintf(b, sizeof b, "%d", v);
    gfx_text(x + 78, y + 5, 16, C_WHITE, GFX_RIGHT, 0, b);
    int h = 2 + v * 24 / 127;
    gfx_rect(x + 8, y + 50 - h, 68, h, C_DATA);
}

static void z_voice(int r)
{
    int y = UI_STEP_Y + UI_STEP_H * r;
    if (r >= m->pat_voices) return;
    bool held = (m->pat_held >> r & 1u) != 0u, on = r == m->pat_voice_row;
    gfx_rect(4, y, 84, UI_STEP_H - 1, held ? C_CYAN : on ? C_PANEL2 : C_BG);
    gfx_text(8, y, 16, held ? C_BLACK : on ? C_CYAN : C_DIM, GFX_LEFT, 10, m->pat_voice_name[r]);
}

static void z_step_row(int r)
{
    if (r >= m->pat_voices) return;
    bool on = r == m->pat_voice_row;
    for (int k = 0; step_there(k) && k < UI_STEPS; k++) {
        bool beat = step_tick(k) % m->st.beat_len == 0u;
        int x = UI_STEP_X + UI_STEP_W * k, y = UI_STEP_Y + UI_STEP_H * r + 2;
        gfx_rect(x, y, UI_STEP_W - 2, UI_STEP_H - 5, hits[r][k].count ? (on ? C_CYAN : C_DIM) : beat ? C_PANEL2 : C_PANEL1);
        if (on && m->pat_cursor && step_tick(k) == m->pat_cur_tick) gfx_frame(x, y, UI_STEP_W - 2, UI_STEP_H - 5, 2, C_WHITE);
    }
}

/* LIST: column titles, then one event a row; buttons at the right */
static const int16_t list_x[7] = { 8, 112, 196, 276, 352, 432, UI_LIST_W };

int ui_list_column(int x)
{
    int c = 0;
    while (c < 5 && x >= list_x[c + 1] - 4) c++;
    return c;
}

static void z_list_head(int arg)
{
    static const char *const t[6] = { "POSITION", "TYPE", "VALUE", "VELOC.", "LENGTH", "INFO" };
    char b[32];
    (void)arg;
    for (int i = 0; i < 6; i++) gfx_text(list_x[i], 116, 16, C_DIM, GFX_LEFT, 0, t[i]);
    if (m->pat_list_total > UI_LIST_ROWS) {
        snprintf(b, sizeof b, "%d–%d of %d", m->pat_list_first + 1, m->pat_list_first + m->pat_list_count, m->pat_list_total);
        gfx_text(700, 116, 16, C_DIM, GFX_RIGHT, 0, b);
    }
}

static int list_active(void)                    /* the column of text of the active field, -1 = none */
{
    static const int8_t of_field[5] = { 1, 0, 2, 3, 4 };
    if (m->pat_view != UI_PV_LIST || m->pat_column < 0 || m->pat_column > 4 || m->pat_later[m->pat_column]) return -1;
    return of_field[m->pat_column];
}

static void z_list_row(int r)
{
    int y = UI_LIST_Y + UI_LIST_H * r;
    if (r >= m->pat_list_count) {
        if (r == 0 && m->pat_list_note[0]) gfx_text(16, y + 4, 16, C_DIM, GFX_LEFT, 0, m->pat_list_note);
        return;
    }
    const ui_list_row_t *e = &m->pat_list_rows[r];
    bool on = r == m->pat_list_sel;
    int active = on ? list_active() : -1;
    gfx_rect(4, y, UI_LIST_W - 4, UI_LIST_H - 1, on ? C_CYAN : r % 2 ? C_PANEL1 : C_BG);
    if (active >= 0) gfx_rect(list_x[active] - 4, y, list_x[active + 1] - list_x[active], UI_LIST_H - 1, C_WHITE);
    if (r == m->pat_list_play) gfx_rect(4, y, 4, UI_LIST_H - 1, m->rec == 2 ? C_RED : C_GREEN);
    const char *col[6] = { e->where, e->type, e->value, e->velocity, e->length, e->info };
    for (int i = 0; i < 6; i++) {
        gfx_text(list_x[i], y + 4, 16, on ? C_BLACK : i == 5 ? C_DIM : C_WHITE, GFX_LEFT, (list_x[i + 1] - list_x[i] - 4) / 8, col[i]);
    }
}

static void triangle(int cx, int y, int h, bool up, uint16_t c)
{
    for (int k = 0; k < h; k++) gfx_rect(cx - (up ? k : h - 1 - k), y + k, 2 * (up ? k : h - 1 - k) + 1, 1, c);
}

static void z_list_button(int i)
{
    int x = UI_LIST_W + 4, y = UI_LIST_Y + 66 * i, cx = x + 42;
    bool edit = i >= 2, can = edit ? m->pat_list_sel >= 0 && list_active() >= 0 : m->pat_list_total > 0;
    uint16_t c = can ? C_WHITE : C_EMPTY;
    gfx_rect(x, y, 84, 62, can ? C_PANEL2 : C_PANEL1);
    if (!edit) {
        triangle(cx, y + 12, 14, i == 0, c);
        gfx_text(cx, y + 34, 16, can ? C_DIM : C_EMPTY, GFX_CENTER, 0, "PAGE");
        return;
    }
    gfx_text(cx, y + 4, 24, c, GFX_CENTER, 0, i == 2 ? "−" : "+");
    if (can) gfx_text(cx, y + 38, 16, C_DIM, GFX_CENTER, 10, m->pat_label[m->pat_column]);
}

static void z_pattern_view(int i)
{
    int y = 112 + 48 * i;
    if (i == UI_PV_REC) {
        bool lit = m->rec >= 2 || (m->rec == 1 && m->rec_blink);          /* 3: STEP, keys go at the cursor */
        if (lit) gfx_rect(708, y, 84, 48, C_RED);
        else     gfx_frame(708, y, 84, 48, 2, C_RED);
        gfx_text(750, y + 12, 24, lit ? C_BLACK : C_RED, GFX_CENTER, 0, m->rec == 3 ? "STEP" : "REC");
        return;
    }
    bool on = i == m->pat_view;
    gfx_rect(708, y, 84, 44, on ? C_WHITE : C_PANEL2);
    gfx_text(750, y + 14, 16, on ? C_BLACK : C_WHITE, GFX_CENTER, 0, ui_pattern_view_name[i]);
}

/* ---- CONFIRM ---------------------------------------------------------------------------- */

static void z_confirm_text(int arg)
{
    (void)arg;
    gfx_rect(92, 72, 612, 176, C_PANEL1);
    gfx_frame(92, 72, 612, 176, 2, m->confirm.destructive ? C_RED : C_CYAN);
    gfx_text(112, 90, 24, C_WHITE, GFX_LEFT, 48, m->confirm.title);
    gfx_text(112, 128, 16, C_WHITE, GFX_LEFT, 72, m->confirm.line1);
    gfx_text(112, 152, 16, C_DIM, GFX_LEFT, 72, m->confirm.line2);
}

static void z_confirm_button(int i)
{
    if (i == 0) {
        gfx_rect(92, 264, 260, 84, C_WHITE);
        gfx_text(222, 294, 24, C_BLACK, GFX_CENTER, 0, "CANCEL");
    } else {
        uint16_t c = m->confirm.destructive ? C_RED : C_CYAN;
        gfx_frame(444, 264, 260, 84, 2, c);
        gfx_text(574, 294, 24, c, GFX_CENTER, 20, m->confirm.button);
    }
}

/* ---- bottom ---------------------------------------------------------------------------- */

static void z_ribbon(int arg)
{
    (void)arg;
    if (m->message && m->message[0]) {
        gfx_rect(4, 406, 792, 24, C_WHITE);
        gfx_text(12, 406, 24, C_BLACK, GFX_LEFT, 65, m->message);
        return;
    }
    if (m->hint) {
        gfx_rect(4, 406, 792, 24, C_PANEL1);
        gfx_text(12, 410, 16, C_DIM, GFX_LEFT, 0, m->hint);
        return;
    }
    bool table = m->screen == UI_SCREEN_SECTIONS, layer = m->screen == UI_SCREEN_SECTION;
    bool pattern = m->screen == UI_SCREEN_PATTERN;
    bool init = m->screen == UI_SCREEN_INIT, mix = m->screen == UI_SCREEN_MIXER, harm = m->screen == UI_SCREEN_HARMONY, parts = init || mix || harm || m->screen == UI_SCREEN_PARTS;
    bool chain = m->screen == UI_SCREEN_SONG, tracks = m->screen == UI_SCREEN_TRACKS, control = m->screen == UI_SCREEN_CONTROL, chart = m->screen == UI_SCREEN_CHORDS;
    if (!m->confirm.title && !m->typing && (m->menu || ((table || layer || parts || pattern || chain || tracks || control || chart) && !m->controller))) {
        const char *k = m->menu ? (m->keyboard ? "arrows: choose | Enter: do it | Esc, M: close" : m->menu_title ? "tap: set it | BACK: close" : "tap a command | BACK: close")
                      : pattern && m->job >= 0 ? (m->keyboard ? "arrows: job | Enter: EXECUTE | [ ]: field | + -: change | Ctrl+Z: undo"
                                                                : "tap a job | fields: drag or hold | EXECUTE does it | UNDO takes it back")
                      : pattern && m->rec == 3 ? (m->keyboard ? "play: notes at the cursor | Left, Right: cursor, a rest | Ctrl+Z: undo | R: end"
                                                   : "play: notes at the cursor, then it moves | tap: cursor | STEP: end")
                      : pattern && m->pat_selected ? (m->keyboard ? "chosen notes | [ ]: field | + -: all of them | Delete: all | Ctrl+A: every note"
                                                       : "chosen notes: fields change them all | MENU: delete | tap: none | hold, drag: a frame")
                      : pattern && m->pat_steps && m->pat_cursor ? (m->keyboard ? "Left, Right: step | Up, Down: drum | Enter: on, off | [ ]: field | + -: change | R: record"
                                                                : "tap a step: on, off | drag it: velocity | hold: accent | names: play")
                      : pattern && m->pat_cursor ? (m->keyboard ? "arrows: cursor | Enter: note on, off | Delete | [ ]: field | + -: change | R: record"
                                                                : "tap: cursor | again: note on, off | swipe: bars, octaves | VELOC.: draw")
                      : pattern ? (m->keyboard ? "R: record | Left, Right: bars | Up, Down: notes | PgUp, PgDn: part | [ ]: field | + -: change"
                                               : "REC, then PLAY: record | tap the keys: play | swipe the notes: bars, octaves")
                      : table && m->on_bar ? (m->keyboard ? "Left, Right: step | Up: table | Insert: copy | Delete | [ ]: field | + -: change"
                                                          : "again: the chain goes there | hold: MENU | field: drag or hold | +: add the section")
                      : tracks ? (m->keyboard ? "arrows: part, bar | Shift: more bars | Enter: PATTERN | [ ]: field | + -: change"
                                              : "tap: choose | again: PATTERN | hold, drag: bars for JOB | swipe: next page")
                      : chart ? (chords_recording() ? "play chords: each goes into its place | PLAY: while the chain plays | REC: end"
                                 : m->keyboard ? "arrows: bar | Shift: beat | Enter: ADD, list | Delete | R: REC | [ ]: field | + -: change"
                                               : "tap: choose | again: a chord there | hold: MENU | REC: from the keyboard | swipe: page")
                      : control ? (m->keyboard ? "arrows: bar, change | Shift: beat | Enter: ADD | Delete | [ ]: field | + -: change"
                                               : "tap: choose | again: a change there | TEMPO: drag | hold: MENU | swipe: next page")
                      : chain ? (m->keyboard ? "arrows: step | Enter: SECTION | Insert: copy | Delete | [ ]: field | + -: change | M: MENU"
                                             : "tap: choose | again: the chain goes there | hold: MENU | PLAY, ADD | field: drag or hold")
                      : mix ? (m->keyboard ? "Left, Right: part | Up, Down: volume | [ ], + -: PAN... | Enter: list | I: INIT | Delete: RESET"
                                           : "drag a fader: volume | upper row: drag or hold | INIT: its sound | swipe: next parts")
                      : harm ? (m->hands_pick ? "press a key of the MIDI keyboard for the frame that blinks, or drag the field"
                                : m->keyboard ? "Up, Down: part | Left, Right: field | + -: change | Enter: list | Delete: as the part"
                                              : "tap: choose | again: list of rules | field: drag or hold | FOLLOW: harmony on, off")
                      : init ? (m->keyboard ? "arrows: sound | Home, End: group | PgUp, PgDn: part | [ ]: field | + -: change"
                                            : "tap a sound: the instrument gets it at once | PART: next part, hold: previous")
                      : parts ? (m->keyboard ? "arrows | [ ]: field | + -: change | Enter: list | Insert, Delete | M: MENU"
                                             : "tap: choose | hold: MENU | swipe: next page | field: drag or hold")
                      : !m->keyboard ? (table ? "tap: choose | again: open | hold: MENU | swipe: next page | field: drag or hold"
                                              : "tap: choose | again: open | hold: MENU | field: drag or hold")
                      : table ? "arrows | Enter: open | Insert, Delete | [ ]: field | + -: change | M: MENU"
                              : "arrows | PgUp PgDn: section | Insert, Delete | [ ]: field | + -: change";
        gfx_rect(4, 406, 792, 24, C_PANEL1);
        int x = 12;
        if (m->menu && m->menu_title) {
            gfx_text(x, 410, 16, C_WHITE, GFX_LEFT, 40, m->menu_title);
            x += 8 * ((gfx_len(m->menu_title) < 40 ? gfx_len(m->menu_title) : 40) + 2);
        }
        gfx_text(x, 410, 16, C_DIM, GFX_LEFT, 0, k);
        return;
    }
    if (m->confirm.title || m->typing || m->screen == UI_SCREEN_INFO || m->screen == UI_SCREEN_IMPORT || m->screen == UI_SCREEN_HANDS || m->screen == UI_SCREEN_INPUTS || m->screen == UI_SCREEN_METRONOME || m->screen == UI_SCREEN_DEVICES || m->screen == UI_SCREEN_FILES || m->screen == UI_SCREEN_MAPPING) {
        bool deep = strchr(m->folder, '/') != 0;
        const char *k = !m->confirm.title && m->typing
                      ? m->keyboard ? "type the name | Enter: OK | Esc: CANCEL" : "tap the letters, then OK | BACK: CANCEL"
                      : !m->confirm.title && m->screen == UI_SCREEN_HANDS && m->hands_pick
                      ? m->keyboard ? "press a key of the MIDI keyboard | + -: change | Enter: list | Left/Right: field | Esc: @"
                                    : "press a key of the MIDI keyboard | or the field: drag, hold | another field: keys play"
                      : !m->confirm.title && m->screen == UI_SCREEN_INPUTS && m->hands_pick
                      ? m->keyboard ? "press a key of the MIDI keyboard | + -: change | Enter: list | Left/Right: field | Esc: @"
                                    : "press a key of the MIDI keyboard | or the field: drag, hold | another field: chords"
                      : !m->confirm.title && m->screen == UI_SCREEN_INPUTS
                      ? m->keyboard ? "Up/Down: input | Left/Right: field | + -: change | Enter: list | C: chords | Esc"
                                    : "tap: choose | again: chords on, off | hold: fingers | field: drag or hold | BACK: @"
                      : !m->confirm.title && m->screen == UI_SCREEN_METRONOME
                      ? m->keyboard ? "Left/Right: field | + -: change | Enter: list | K: click on, off | Esc: @"
                                    : "field: drag or hold | the buttons: hear it | BACK: @"
                      : !m->confirm.title && m->screen == UI_SCREEN_HANDS
                      ? m->keyboard ? "Up/Down: hand | Left/Right: field | + -: change | Enter: list | Delete: CLEAR | Esc: @"
                                    : "tap: choose | again: on, off | hold: its part | field: drag or hold | BACK: @"
                      : !m->confirm.title && m->screen == UI_SCREEN_DEVICES
                      ? m->keyboard ? "Up/Down: instrument | Left/Right: zone | [ ]: field | + -: change | Enter: list | M: MENU"
                                    : "tap: choose | hold: MENU | field: drag or hold | an instrument plays on all of its zones"
                      : !m->confirm.title && m->screen == UI_SCREEN_MAPPING
                      ? mapping_learning() ? "press the pad or button of the amber function, then the next one | tap: another function"
                      : m->keyboard ? "arrows: function | Enter: LEARN | Delete: CLEAR | Esc: @"
                                    : "tap: choose | again or LEARN: then press a pad or button of the controller | BACK: @"
                      : !m->confirm.title && m->screen == UI_SCREEN_IMPORT
                      ? m->keyboard ? "Enter: IMPORT | arrows, Insert, Delete: parts | [ ]: field | + -: change | Esc: @"
                                    : "tap a part: take it or not | field: drag or hold | IMPORT: a new project | BACK: @"
                      : !m->confirm.title && m->screen == UI_SCREEN_FILES && m->midi
                      ? m->keyboard ? deep ? "Up/Down: choose | Enter: look into the file, open the folder | Esc: one folder up"
                                         : "Up/Down: choose | Enter: look into the file, open the folder | Esc: projects"
                                    : deep ? "tap: choose | tap again: look into the file, open the folder | BACK: one folder up"
                                    : m->both_shown ? m->styles ? "tap: choose | tap again: look into the file | STYLES, BACK: projects"
                                                                : "tap: choose | tap again: look into the file | MIDI, BACK: projects"
                                    : m->styles ? "tap: choose | tap again: look into the file | STYLES: MIDI files | BACK: projects"
                                                : "tap: choose | tap again: look into the file | MIDI: Yamaha styles | BACK: projects"
                      : !m->confirm.title && m->screen == UI_SCREEN_INFO
                      ? m->keyboard ? "Esc: @" : "BACK: @"
                      : !m->confirm.title ? deep && m->screen == UI_SCREEN_FILES
                                                         ? (m->keyboard ? "Up/Down: choose | Enter: OPEN | Delete: DELETE | Ctrl+S: SAVE | Esc: one folder up"
                                                                        : "tap: choose | tap again: OPEN | BACK: one folder up")
                                          : (m->keyboard ? "Up/Down: choose | Enter: OPEN | Delete: DELETE | Ctrl+S: SAVE | Esc: @"
                                                         : "tap: choose | tap again: OPEN | BACK: @")
                      : m->confirm.destructive ? "Esc = CANCEL | Delete = confirm | Enter does nothing here"
                                               : "Esc = CANCEL | Enter = confirm";
        char b[112];
        const char *to = strchr(k, '@');        /* the screen one came from */
        if (to) { snprintf(b, sizeof b, "%.*s%s", (int)(to - k), k, m->back_to ? m->back_to : "PLAY"); k = b; }
        gfx_rect(4, 406, 792, 24, C_PANEL1);
        gfx_text(12, 410, 16, C_DIM, GFX_LEFT, 0, k);
        return;
    }
    const char *t = !m->controller ? "F1–F8: SECTIONS | 1–8: MUTE | F11: FILL | Up/Down: TEMPO | X: MIXER"
                  : m->controller2 ? "faders: VOLUME | knobs: PAN | S: SECTIONS | M: MUTE | SET + knob 8: TEMPO"
                                   : "faders: VOLUME | knobs: PAN | upper: SECTIONS | lower: MUTE | knob 9: TEMPO";
    if (table || layer) t = m->controller2 ? "knobs: row NAME–HOTKEY | S: SECTIONS | M: MUTE | SET + knob 8: TEMPO"
                                           : "knobs: row NAME–HOTKEY | upper: SECTIONS | lower: MUTE | knob 9: TEMPO";
    if (parts) t = m->controller2 ? "knobs: row NAME–INPUT | S: SECTIONS | M: MUTE | TRACK: next parts"
                                  : "knobs: row NAME–INPUT | upper: SECTIONS | lower: MUTE | knob 9: TEMPO";
    if (mix) t = m->controller2 ? "faders: VOLUME | knobs: the upper row | S: SECTIONS | M: MUTE | TRACK: next parts"
                                : "faders: VOLUME | knobs: the upper row | upper: SECTIONS | lower: MUTE | knob 9: TEMPO";
    if (mix && m->mix_solos) t = m->controller2 ? "faders: VOLUME | knobs: the upper row | S: SECTIONS | M: SOLO | TRACK: next parts"
                                                : "faders: VOLUME | knobs: the upper row | upper: SECTIONS | lower: SOLO | knob 9: TEMPO";
    if (init) t = m->controller2 ? "knobs: row LIST–TRANSP. | S: SECTIONS | M: MUTE | TRACK: next parts"
                                 : "knobs: row LIST–TRANSP. | upper: SECTIONS | lower: MUTE | knob 9: TEMPO";
    if (chain) t = m->controller2 ? "knobs: row SECTION–AT END | S: SECTIONS | M: MUTE | SET + knob 8: TEMPO"
                                  : "knobs: row SECTION–AT END | upper: SECTIONS | lower: MUTE | knob 9: TEMPO";
    if (tracks) t = m->controller2 ? "knobs: row PART–VIEW | S: SECTIONS | M: MUTE | TRACK: next parts"
                                   : "knobs: row PART–VIEW | upper: SECTIONS | lower: MUTE | knob 9: TEMPO";
    if (control) t = m->controller2 ? "knobs: row TRACK–VIEW | S: SECTIONS | M: MUTE | SET + knob 8: TEMPO"
                                    : "knobs: row TRACK–VIEW | upper: SECTIONS | lower: MUTE | knob 9: TEMPO";
    if (pattern) t = m->controller2 ? "REC | R: part | knobs: the row above | faders: velocity of 8 steps | M: MUTE"
                                    : "REC | knobs: the row above | faders: velocity of 8 steps | lower: MUTE | knob 9: TEMPO";
    if (pattern && m->pat_list && m->job < 0) t = m->controller2 ? "REC | R: part | knobs: the row above | hold a row: INSERT, DELETE | M: MUTE"
                                                                 : "REC | knobs: the row above | hold a row: INSERT, DELETE | lower: MUTE | knob 9: TEMPO";
    bool tap = m->touch && !m->controller && !m->keyboard;
    if (tap) t = "tap: SECTIONS, MUTE, FILL | drag: TEMPO | tap NEXT: cancel";
    int w = m->controller ? 28 : 36;
    gfx_rect(4, 406, 792, 24, C_PANEL1);
    gfx_rect(4, 406, w, 24, C_CYAN);
    gfx_text(4 + w / 2, 410, 16, C_BLACK, GFX_CENTER, 0, m->controller ? "NK" : tap ? "TAP" : "KEY");
    gfx_text(w + 12, 410, 16, C_DIM, GFX_LEFT, 0, t);
}

static void z_tab(int i)
{
    static const char *t[9] = { "PLAY", "SECTIONS", "PATTERN", "SONG", "PARTS", "SYSTEM", "UNDO", "MENU", "BACK" };
    int x = col(i);
    bool play = m->screen == UI_SCREEN_PLAY, open = i == (play || m->screen == UI_SCREEN_HANDS ? 0 : m->screen == UI_SCREEN_FILES || m->screen == UI_SCREEN_MAPPING || m->screen == UI_SCREEN_DEVICES || m->screen == UI_SCREEN_INPUTS || m->screen == UI_SCREEN_METRONOME || m->screen == UI_SCREEN_INFO || m->screen == UI_SCREEN_IMPORT ? 5 : m->screen == UI_SCREEN_PARTS || m->screen == UI_SCREEN_INIT || m->screen == UI_SCREEN_MIXER || m->screen == UI_SCREEN_HARMONY ? 4 : m->screen == UI_SCREEN_PATTERN ? 2 : m->screen == UI_SCREEN_SONG || m->screen == UI_SCREEN_TRACKS || m->screen == UI_SCREEN_CONTROL || m->screen == UI_SCREEN_CHORDS ? 3 : 1);
    bool ready = i != 6 || m->can_undo;
    bool mixer = i == 8 && play && !m->menu && !m->confirm.title && !m->typing;      /* nothing to go back to */
    if (i == 7 && m->menu && !m->confirm.title) {
        gfx_rect(x, 434, 84, 44, C_CYAN);
        gfx_text(x + 42, 448, 16, C_BLACK, GFX_CENTER, 0, t[i]);
        return;
    }
    if (open)        gfx_rect(x, 434, 84, 44, C_WHITE);
    else if (i < 6)  gfx_rect(x, 434, 84, 44, ready ? C_PANEL2 : C_PANEL1);
    else             gfx_frame(x, 434, 84, 44, 2, ready ? C_DIM : C_PANEL2);
    gfx_text(x + 42, 448, 16, open ? C_BLACK : ready ? C_WHITE : C_EMPTY, GFX_CENTER, 0, mixer ? "MIXER" : t[i]);
}

/* ---- SYSTEM / DEVICES ---------------------------------------------------------------- */

static void z_instrument(int row)
{
    char b[80];
    int i = devices_at(devices_first() + row), y = 112 + 48 * row;
    if (row == DEVICES_ROWS) {
        gfx_frame(4, y, 260, 44, 1, C_PANEL2);
        gfx_text(134, y + 14, 16, C_DIM, GFX_CENTER, 0, "+ NEW INSTRUMENT");
        return;
    }
    if (i < 0) return;
    bool now = i == devices_selected(), ready = devices_ready((uint8_t)i);
    int parts = 0;
    gfx_rect(4, y, 260, 44, now ? C_CYAN : C_PANEL2);
    gfx_text(12, y + 5, 16, now ? C_BLACK : C_WHITE, GFX_LEFT, 30, devices_name((uint8_t)i));
    for (uint8_t p = 0; p < m->song->part_count; p++) parts += m->song->parts[p].port == i;
    if (parts) {
        snprintf(b, sizeof b, parts == 1 ? "%d part" : "%d parts", parts);
        gfx_text(256, y + 24, 16, now ? C_BLACK : C_DIM, GFX_RIGHT, 0, b);
    }
    gfx_text(12, y + 24, 16, now ? C_BLACK : ready ? C_DIM : C_RED, GFX_LEFT, 0, !ready ? "not plugged in" : devices_clock((uint8_t)i) ? "output + clock" : devices_is_output((uint8_t)i) ? "output" : "instrument");
}

/* ---- SYSTEM / INPUTS ------------------------------------------------------------------ */

static void z_input(int row)
{
    int i = inputs_first() + row, y = 112 + 48 * row;
    char b[8];
    if (i >= inputs_count()) { gfx_frame(4, y, 700, 44, 1, C_PANEL1); return; }
    const seq_chord_input_t *s = inputs_at(i);
    bool sel = i == inputs_selected();
    uint16_t c = sel ? C_BLACK : C_WHITE, d = sel ? C_BLACK : C_DIM;
    gfx_rect(4, y, 700, 44, sel ? C_CYAN : C_PANEL2);
    gfx_text(12, y + 5, 16, c, GFX_LEFT, 28, inputs_name(i));
    gfx_text(12, y + 24, 16, sel || inputs_there(i) ? d : C_RED, GFX_LEFT, 0, !inputs_there(i) ? "not plugged in" : i == 0 ? "DIN input" : "USB");
    if (s->chords) gfx_rect(244, y + 6, 84, 32, C_WHITE);
    else           gfx_frame(244, y + 6, 84, 32, 2, d);
    gfx_text(286, y + 14, 16, s->chords ? C_BLACK : c, GFX_CENTER, 0, s->chords ? "CHORDS" : "NO");
    if (!s->chords) { gfx_text(344, y + 14, 16, d, GFX_LEFT, 0, "the keys only play"); return; }
    snprintf(b, sizeof b, "%s", ui_note_name(s->low));
    gfx_text(344, y + 4, 16, c, GFX_LEFT, 0, b);
    gfx_text(520, y + 4, 16, c, GFX_CENTER, 0, s->plays ? "chords, also played" : "chords, silent");
    gfx_text(696, y + 4, 16, c, GFX_RIGHT, 0, ui_note_name(s->high));
    gfx_rect(344, y + 24, 352, 12, C_BG);
    int from = s->low * 352 / 128, to = (s->high + 1) * 352 / 128;
    gfx_rect(344 + from, y + 24, to - from, 12, C_WHITE);
    for (int k = 12; k < 128; k += 12) gfx_rect(344 + k * 352 / 128, y + 36, 1, 4, d);     /* every C */
}

static void z_metronome(int i)
{
    static const char *const name[METRO_LINES] = { "BEFORE RECORDING", "WHEN IT PLAYS", "WHERE", "ACCENT / BEAT" };
    char b[80];
    int y = 112 + 60 * i;
    metronome_line(i, b, sizeof b);
    gfx_rect(4, y, 700, 56, C_PANEL1);
    gfx_text(16, y + 6, 16, C_DIM, GFX_LEFT, 0, name[i]);
    gfx_text(16, y + 26, 24, i == 2 && metronome_used(METRO_P_SYNTH) && !metronome_there() ? C_RED : C_WHITE, GFX_LEFT, 57, b);
}

static void z_metro_test(int i)
{
    int x = 4 + 352 * i;
    gfx_frame(x, 352, 348, 48, 2, C_DIM);
    gfx_text(x + 174, 368, 16, C_WHITE, GFX_CENTER, 0, i == 0 ? "HEAR THE ACCENT" : "HEAR THE BEAT");
}

static void z_chord_info(int arg)
{
    (void)arg;
    gfx_rect(4, 352, 700, 48, C_PANEL1);
    gfx_text(12, 358, 16, C_DIM, GFX_LEFT, 0, "CHORD");
    gfx_text(12, 374, 24, m->chord[0] ? C_WHITE : C_EMPTY, GFX_LEFT, 11, m->chord[0] ? m->chord : "none");
    gfx_text(160, 358, 16, C_DIM, GFX_LEFT, 0, inputs_at(inputs_selected())->chords ? inputs_method_text() : "CHORDS on: the patterns follow what is held on this input");
    gfx_text(160, 378, 16, C_DIM, GFX_LEFT, 0, m->chord[0] ? "It stays until the next one" : "Without a chord the patterns play as they are recorded");
}

static void z_dev_zone(int k)
{
    char a[80], b[80];
    int y = 112 + 48 * k;
    bool ready = false;
    if (k == 1 && devices_direct()) {
        bool on = devices_clock((uint8_t)devices_selected());
        gfx_rect(268, y, 436, 44, on ? C_WHITE : C_PANEL2);
        gfx_text(276, y + 5, 16, on ? C_BLACK : C_WHITE, GFX_LEFT, 0, on ? "MIDI CLOCK: ON" : "MIDI CLOCK: OFF");
        gfx_text(276, y + 24, 16, on ? C_BLACK : C_DIM, GFX_LEFT, 0, on ? "Clock, Start and Stop go to this output" : "tap: send Clock, Start and Stop to this output");
        return;
    }
    if (!devices_zone_text(k, a, b, sizeof a, &ready)) {
        bool next = !devices_direct() && (k == 0 || devices_zone_text(k - 1, a, b, sizeof a, &ready));
        if (!next) {
            if (k == 2 && devices_direct()) gfx_text(276, y + 14, 16, C_DIM, GFX_LEFT, 0, "An output as it is. MENU: a new instrument or a copy");
            return;
        }
        gfx_frame(268, y, 436, 44, 1, C_PANEL2);
        gfx_text(486, y + 14, 16, C_DIM, GFX_CENTER, 0, "+ ADD ZONE");
        return;
    }
    bool now = k == devices_zone();
    gfx_rect(268, y, 436, 44, now ? C_CYAN : C_PANEL2);
    gfx_text(276, y + 5, 16, now ? C_BLACK : ready ? C_WHITE : C_RED, GFX_LEFT, 0, a);
    gfx_text(276, y + 24, 16, now ? C_BLACK : C_DIM, GFX_LEFT, 0, b);
    if (!ready) gfx_text(696, y + 5, 16, now ? C_BLACK : C_RED, GFX_RIGHT, 0, "not plugged in");
}

/* ---- FILES / IMPORT ------------------------------------------------------------------ */

static void z_import_part(int i)
{
    char b[24];
    int x = col(i % 8), y = 112 + 60 * (i / 8);
    bool taken;
    const char *name;
    uint8_t channel;
    uint32_t notes;
    if (!import_part(i, &taken, &name, &channel, &notes)) { gfx_frame(x, y, 84, 56, 1, C_PANEL1); return; }
    if (taken) gfx_rect(x, y, 84, 56, C_PANEL2);
    else       gfx_frame(x, y, 84, 56, 1, C_PANEL2);
    if (i == import_cursor()) gfx_frame(x, y, 84, 56, 2, C_CYAN);
    if (name[0] == 0) { snprintf(b, sizeof b, "Channel %u", channel + 1u); name = b; }
    gfx_text(x + 4, y + 4, 16, taken ? C_WHITE : C_EMPTY, GFX_LEFT, 9, name);
    char c[24];
    snprintf(c, sizeof c, "ch %u", channel + 1u);
    gfx_text(x + 4, y + 20, 16, taken ? C_DIM : C_EMPTY, GFX_LEFT, 0, c);
    if (taken) snprintf(c, sizeof c, "%lu", (unsigned long)notes);
    else       snprintf(c, sizeof c, "left out");
    gfx_text(x + 80, y + 36, 16, taken ? C_DATA : C_EMPTY, GFX_RIGHT, 0, c);
}

static void z_import_op(int i)
{
    static const char *const name[4] = { "IMPORT", "ALL", "NONE", "FILES" };
    int y = 112 + 60 * i;
    bool on = i != 0 || import_problem() == 0;
    gfx_frame(708, y, 84, 56, 2, on ? i ? C_DIM : C_WHITE : C_PANEL2);
    gfx_text(750, y + 20, 16, on ? C_WHITE : C_EMPTY, GFX_CENTER, 0, name[i]);
}

static void z_import_info(int arg)
{
    (void)arg;
    char a[100], b[100];
    bool error;
    import_notes(a, b, sizeof a, &error);
    gfx_rect(4, 352, 788, 48, C_PANEL1);
    gfx_text(12, 358, 16, C_DIM, GFX_LEFT, 0, a);
    gfx_text(12, 378, 16, error ? C_RED : C_WHITE, GFX_LEFT, 0, b);
}

/* ---- SYSTEM / INFO ------------------------------------------------------------------- */

#define INFO_CELLS 12               /* the hardware on the left, what it does on the right */

static void z_info_head(int arg)
{
    (void)arg;
    gfx_rect(4, 56, 788, 48, C_PANEL2);
    gfx_text(16, 64, 32, C_WHITE, GFX_LEFT, 0, "SeqH7");
    gfx_text(112, 76, 16, C_DIM, GFX_LEFT, 0, "MIDI sequencer");
    gfx_text(780, 60, 24, C_WHITE, GFX_RIGHT, 0, "firmware " SEQH7_VERSION);
    char b[32];
    snprintf(b, sizeof b, "built %s", version_built());
    gfx_text(780, 84, 16, C_DIM, GFX_RIGHT, 0, b);
}

static void z_info(int i)
{
    static const char *const name[INFO_CELLS] = {
        "BOARD", "PROJECT", "PROCESSOR", "SONG", "MEMORY", "MIDI IN", "DISPLAY", "MIDI LOST",
        "CARD", "USB", "UPTIME", "PHONES"
    };
    char b[48] = "-";
    int x = 4 + 352 * (i % 2), y = 112 + 48 * (i / 2);
    uint16_t c = C_WHITE;
    board_info_t h;
    board_info(&h);
    switch (i) {
    case 0: snprintf(b, sizeof b, "%s", h.board); break;
    case 1: snprintf(b, sizeof b, "%s", m->project); break;
    case 2:
        if (h.cpu_mhz) snprintf(b, sizeof b, "%s, %u MHz", h.cpu, h.cpu_mhz);
        else           snprintf(b, sizeof b, "%s", h.cpu);
        break;
    case 3: snprintf(b, sizeof b, "%u sections, %u parts", m->song->section_count, m->song->part_count); break;
    case 4:
        if (m->memory_kb) snprintf(b, sizeof b, "%lu.%lu of 28 MB used", (unsigned long)(m->memory_kb / 1024u), (unsigned long)(m->memory_kb % 1024u * 10u / 1024u));
        else { snprintf(b, sizeof b, "not found"); c = C_RED; }
        break;
    case 5: snprintf(b, sizeof b, "%lu messages", (unsigned long)seq_engine_input_count()); break;
    case 6: snprintf(b, sizeof b, "%u×%u, %s", BOARD_FB_W, BOARD_FB_H, m->touch ? "touch" : "no touch panel"); break;
    case 7:
        if (m->dropped) { snprintf(b, sizeof b, "%lu bytes", (unsigned long)m->dropped); c = C_RED; }
        else            snprintf(b, sizeof b, "nothing");
        break;
    case 8:
        if (m->card == STORAGE_ERROR)      { snprintf(b, sizeof b, "cannot be read"); c = C_RED; }
        else if (m->card != STORAGE_READY) snprintf(b, sizeof b, "none");
        else if (m->free_mb >= 1024u)      snprintf(b, sizeof b, "%lu.%lu GB free", (unsigned long)(m->free_mb / 1024u), (unsigned long)(m->free_mb % 1024u * 10u / 1024u));
        else                               snprintf(b, sizeof b, "%lu MB free", (unsigned long)m->free_mb);
        break;
    case 9:
        if (h.usb_devices < 0) break;
        if (h.usb_mv) snprintf(b, sizeof b, "%d device%s, %u.%u V", h.usb_devices, h.usb_devices == 1 ? "" : "s", h.usb_mv / 1000u, h.usb_mv % 1000u / 100u);
        else          snprintf(b, sizeof b, "%d device%s", h.usb_devices, h.usb_devices == 1 ? "" : "s");
        break;
    case 10: snprintf(b, sizeof b, "%lu:%02lu:%02lu", (unsigned long)(m->seconds / 3600u), (unsigned long)(m->seconds / 60u % 60u), (unsigned long)(m->seconds % 60u)); break;
    default:
        snprintf(b, sizeof b, m->audio_failed ? "no sound" : "ready");
        if (m->audio_failed) c = C_RED;
        break;
    }
    gfx_rect(x, y, 348, 44, C_PANEL1);
    gfx_text(x + 12, y + 14, 16, C_DIM, GFX_LEFT, 0, name[i]);
    gfx_text(x + 104, y + 14, 16, c, GFX_LEFT, 29, b);
}

/* ---- a name is typed -------------------------------------------------------------------- */

static void z_type_text(int arg)
{
    (void)arg;
    const char *t = typing_text();
    int n = gfx_len(t), big = n <= 46 ? 32 : 24;
    if (n > 47) big = 16;
    gfx_rect(4, 56, 788, 80, C_PANEL1);
    gfx_text(12, 60, 16, C_DIM, GFX_LEFT, 0, typing_title());
    if (typing_fresh()) gfx_rect(12, 88, n * big / 2, big + 8, C_CYAN);         /* the first letter replaces it */
    gfx_text(12, 92, big, typing_fresh() ? C_BLACK : C_WHITE, GFX_LEFT, 0, t);
    if (!typing_fresh()) gfx_rect(12 + n * big / 2, 92 + big, big / 2, 3, C_CYAN);
}

static void type_place(int k, int *x, int *y, int *w)
{
    bool last = k >= 4 * TYPING_COLUMNS;
    *x = last ? 4 + 158 * (k - 4 * TYPING_COLUMNS) : 4 + 79 * (k % TYPING_COLUMNS);
    *y = 140 + 52 * (last ? 4 : k / TYPING_COLUMNS);
    *w = last ? 158 : 79;
}

static void z_type_key(int k)
{
    char b[8];
    int x, y, w;
    type_place(k, &x, &y, &w);
    typing_label(k, b);
    bool on = k == 4 * TYPING_COLUMNS && typing_shift(), ok = k == TYPING_KEYS - 1;
    gfx_rect(x, y, w - 4, 48, on || ok ? C_CYAN : C_PANEL2);
    if (w > 100) gfx_text(x + w / 2 - 2, y + 16, 16, on || ok ? C_BLACK : C_WHITE, GFX_CENTER, 0, b);
    else         gfx_text(x + w / 2 - 2, y + 12, 24, C_WHITE, GFX_CENTER, 0, b);
}

/* ---- zones ------------------------------------------------------------------------------- */

typedef struct { int16_t x, y, w, h; void (*draw)(int); } zone_t;

static const zone_t single[] = {
    {   4,   0,  88,  52, z_transport }, {  92, 0, 176, 52, z_position }, { 268, 0, 88, 52, z_tempo },
    { 356,   0, 176,  52, z_project },   { 532, 0,  88, 52, z_switch },   { 620, 0, 88, 52, z_click },
    { 708,   0,  92,  52, z_devices },
    /* name, counter and bar fields change at different times: separate strips */
    {   4,  56, 226,  60, z_now },       { 230, 56, 126, 60, z_now },     { 4, 116, 352, 24, z_now },
    { 356,  56, 278,  84, z_next },      { 634, 56,  74, 84, z_next },    { 708, 56, 92, 84, z_fill },
    {   4, 406, 796,  26, z_ribbon },
};
#define N_SINGLE (int)(sizeof single / sizeof single[0])
#define N_PARTS  UI_PLAY_ITEMS
/* the activity strips come last: they are the first to be skipped */
enum {
    Z_SECTION = N_SINGLE, Z_SECTION_BANK = Z_SECTION + UI_PLAY_ITEMS, Z_PART_BANK = Z_SECTION_BANK + 2, Z_TAB = Z_PART_BANK + 2, Z_PART = Z_TAB + 9,
    Z_HAND = Z_PART + N_PARTS, Z_ONE_TOUCH = Z_HAND + (int)SEQ_HANDS + 1, Z_LOOP = Z_ONE_TOUCH + (int)PROJECT_SETS, Z_ACT = Z_LOOP + N_PARTS, Z_COUNT = Z_ACT + N_PARTS
};

/* ---- zones of the other screens: the top bar, their own, the ribbon and the tabs ---- */
#define N_TOP 7                     /* the first zones of single[] */
typedef struct { zone_t z; int arg; } zone_arg_t;

static const zone_arg_t files_zones[] = {
    { {   4,  56, 704, 52, z_file_params }, 0 }, { { 708,  56, 92, 52, z_file_page }, 0 },
    { {   4, 112, 528, 48, z_file }, 0 }, { {   4, 160, 528, 48, z_file }, 1 }, { {   4, 208, 528, 48, z_file }, 2 },
    { {   4, 256, 528, 48, z_file }, 3 }, { {   4, 304, 528, 48, z_file }, 4 }, { {   4, 352, 528, 48, z_file }, 5 },
    { { 532, 112, 88, 56, z_file_action }, 0 }, { { 620, 112, 88, 56, z_file_action }, 1 },
    { { 532, 168, 88, 56, z_file_action }, 2 }, { { 620, 168, 88, 56, z_file_action }, 3 },
    { { 532, 224, 88, 56, z_file_action }, 4 }, { { 620, 224, 88, 56, z_file_action }, 5 },
    { { 532, 280, 88, 56, z_file_action }, 6 }, { { 620, 280, 88, 56, z_file_action }, 7 },
    { { 532, 336, 88, 56, z_file_action }, 8 },
    { { 708, 112, 92, 48, z_view }, 0 }, { { 708, 160, 92, 48, z_view }, 1 }, { { 708, 208, 92, 48, z_view }, 2 },
    { { 708, 256, 92, 48, z_view }, 3 }, { { 708, 304, 92, 48, z_view }, 4 }, { { 708, 352, 92, 48, z_view }, 5 },
};
static const zone_arg_t confirm_zones[] = {
    { { 92, 72, 612, 176, z_confirm_text }, 0 },
    { { 92, 264, 264, 88, z_confirm_button }, 0 }, { { 444, 264, 264, 88, z_confirm_button }, 1 },
};

enum { L_PLAY = 0, L_FILES, L_CONFIRM, L_SECTIONS, L_SECTION, L_PARTS, L_INIT, L_PATTERN, L_STEPS, L_JOB, L_LIST, L_SONG, L_MENU, L_MAP, L_TRACKS, L_CONTROL, L_DEVICES, L_TYPE, L_INFO, L_IMPORT, L_MIXER, L_HANDS, L_INPUTS, L_HARMONY, L_CHORDS, L_METRONOME };
static int layout;

/* SECTIONS: 8 fields, the corner, then the table or the 32 parts of a section */
#define N_TABLE   (9 + 9 + 9 * table_rows + (table_rows == UI_SECTION_ROWS_BAR ? 9 : 0))
#define N_LAYER   (9 + 32 + 4 + 4)
/* PARTS: the same row, 8 parts, information, 4 buttons, 4 views */
#define N_PARTS_SCREEN (9 + 8 + 1 + 4 + 4)
/* MIXER: the same row, 8 columns, their levels, INIT, mutes, locks, 4 views, 3 buttons */
#define N_MIXER   (9 + 8 + 8 + 8 + 8 + 8 + 4 + 3)
/* HARMONY: the same row, 8 parts, 4 views, 2 buttons */
#define N_HARMONY (9 + 8 + 4 + 2)
/* RIGHT HAND: the row, four cards, 3 buttons */
#define N_INPUTS  (9 + INPUTS_ROWS + 1 + 6)
/* METRONOME: the row, lines of text, 2 buttons, the views */
#define N_METRO   (9 + METRO_LINES + 2 + 6)
#define N_HANDS   (9 + (int)SEQ_HANDS + 3)
/* INIT: the same row, the groups, a page of sounds, 4 views, 2 buttons */
#define N_INIT    (9 + UI_GROUP_CELLS + UI_SOUND_CELLS + 4 + 2)

/* PATTERN: the same row, 6 views, 12 keys, 16 columns in three strips, the name of the lane */
#define N_PATTERN (9 + UI_PV_COUNT + UI_ROLL_ROWS + 3 * UI_ROLL_COLUMNS + 1)
/* STEPS: the row, the views, 16 fields, 10 names, 10 rows of small fields */
#define N_STEPS   (9 + UI_PV_COUNT + UI_STEPS + 2 * UI_STEP_ROWS)
#define N_JOB     (9 + UI_PV_COUNT + UI_JOBS + 3)
#define N_LIST    (9 + UI_PV_COUNT + 1 + UI_LIST_ROWS + 4)
/* SONG / CHAIN: the row, 40 steps, 4 views and ADD */
#define N_SONG    (9 + UI_CHAIN_TILES + 4 + 1)
/* TRACKS: the row, the ruler, 8 parts, 4 views and JOB */
#define N_TRACKS  (9 + 1 + UI_TRACK_ROWS + 4 + 1)
#define N_CHORDS  (9 + CHORDS_CELLS + 4 + 1)
#define N_CONTROL (9 + 1 + UI_CONTROL_ROWS + 4 + 1)
/* MAPPING: what is learned, the functions, 3 buttons, 6 views */
#define N_MAP     (1 + MAPPING_COUNT + 3 + 6)
/* DEVICES: the row, a page of instruments, the zones of one, 6 views */
#define N_DEVICES (9 + DEVICES_ROWS + 1 + (int)ROUTE_ZONES + 6)
#define N_TYPE    (1 + TYPING_KEYS)
/* INFO: the version, the cells, 6 views */
#define N_INFO    (1 + INFO_CELLS + 6)
/* IMPORT: the row, 32 parts, 4 buttons, what to know */
#define N_IMPORT  (9 + 32 + 4 + 1)

static zone_t sections_zone(int i, int *arg)
{
    int x, y, w = 88, h;
    void (*draw)(int);
    if (layout == L_MAP) {
        if (i == 0) {
            x = 4; y = 56; w = 704; h = 52; draw = z_map_info;
        } else if ((i -= 1) < MAPPING_COUNT) {
            x = map_x(i); y = 112 + 40 * (i / MAPPING_COLUMNS); h = 40; draw = z_map;
        } else if ((i -= MAPPING_COUNT) < 3) {
            x = 4 + 176 * i; y = 352; w = 176; h = 52; draw = z_map_action;
        } else {
            i -= 3; x = 708; y = 112 + 48 * i; w = 92; h = 48; draw = z_view;
        }
    } else if (layout == L_INFO) {
        if (i == 0)                     { x = 4; y = 56; w = 796; h = 52; draw = z_info_head; }
        else if ((i -= 1) < INFO_CELLS) { x = 4 + 352 * (i % 2); y = 112 + 48 * (i / 2); w = 352; h = 48; draw = z_info; }
        else                            { i -= INFO_CELLS; x = 708; y = 112 + 48 * i; w = 92; h = 48; draw = z_view; }
    } else if (layout == L_TYPE) {
        if (i == 0)  { x = 4; y = 56; w = 796; h = 84; draw = z_type_text; }
        else         { i--; type_place(i, &x, &y, &w); h = 52; draw = z_type_key; }
    } else if (i < 9) {
        x = col(i); y = 56; h = 52; draw = i == 8 ? z_corner : z_param;
        if (i == 8) { w = 92; i = 0; }
    } else if (layout == L_IMPORT) {
        i -= 9;
        if (i < 32)             { x = col(i % 8); y = 112 + 60 * (i / 8); h = 60; draw = z_import_part; }
        else if ((i -= 32) < 4) { x = 708; y = 112 + 60 * i; w = 92; h = 60; draw = z_import_op; }
        else                    { i = 0; x = 4; y = 352; w = 796; h = 52; draw = z_import_info; }
    } else if (layout == L_DEVICES) {
        i -= 9;
        if (i <= DEVICES_ROWS)                            { x = 4; y = 112 + 48 * i; w = 264; h = 48; draw = z_instrument; }
        else if ((i -= DEVICES_ROWS + 1) < (int)ROUTE_ZONES)  { x = 268; y = 112 + 48 * i; w = 440; h = 48; draw = z_dev_zone; }
        else                                              { i -= (int)ROUTE_ZONES; x = 708; y = 112 + 48 * i; w = 92; h = 48; draw = z_view; }
    } else if (layout == L_TRACKS || layout == L_CONTROL) {
        int rows = layout == L_TRACKS ? UI_TRACK_ROWS : UI_CONTROL_ROWS;
        i -= 9;
        if (i == 0) {
            x = 4; y = 112; w = 704; h = 28; draw = z_track_ruler;
        } else if ((i -= 1) < rows) {
            x = 4; w = 704;
            if (layout == L_TRACKS) { y = 140 + 33 * i; h = 33; draw = z_track; }
            else                    { y = 140 + 52 * i; h = 52; draw = z_control; }
        } else if ((i -= rows) < 4) {
            x = 708; y = 112 + 48 * i; w = 92; h = 48; draw = z_song_view;
        } else {
            i = 1; x = 708; y = 352; w = 92; h = 48; draw = z_song_op;
        }
    } else if (layout == L_CHORDS) {
        i -= 9;
        if (i < CHORDS_CELLS) {
            x = 4 + 176 * (i % CHORDS_IN_ROW); y = 112 + 58 * (i / CHORDS_IN_ROW); w = 176; h = 58; draw = z_chord_bar;
        } else if ((i -= CHORDS_CELLS) < 4) {
            x = 708; y = 112 + 48 * i; w = 92; h = 48; draw = z_song_view;
        } else {
            i = 1; x = 708; y = 352; w = 92; h = 48; draw = z_song_op;
        }
    } else if (layout == L_SONG) {
        i -= 9;
        if (i < UI_CHAIN_TILES) {
            x = 4 + 88 * (i % 8); y = 112 + 58 * (i / 8); h = 58; draw = z_chain_step;
        } else if ((i -= UI_CHAIN_TILES) < 4) {
            x = 708; y = 112 + 48 * i; w = 92; h = 48; draw = z_song_view;
        } else {
            i = 1; x = 708; y = 352; w = 92; h = 48; draw = z_song_op;
        }
    } else if (layout == L_JOB) {
        i -= 9;
        if (i < UI_PV_COUNT) {
            x = 708; y = 112 + 48 * i; w = 92; h = i == UI_PV_REC ? 50 : 48; draw = z_pattern_view;
        } else if ((i -= UI_PV_COUNT) < UI_JOBS) {
            x = 4 + 176 * (i % 4); y = 112 + 48 * (i / 4); w = 176; h = 48; draw = z_job;
        } else {
            i -= UI_JOBS;
            x = i == 2 ? 356 : 4; y = i == 0 ? 260 : 352; w = i == 0 ? 704 : 352; h = i == 0 ? 84 : 52;
            draw = i == 0 ? z_job_info : i == 1 ? z_job_count : z_execute;
            i = 0;
        }
    } else if (layout == L_LIST) {
        i -= 9;
        if (i < UI_PV_COUNT) {
            x = 708; y = 112 + 48 * i; w = 92; h = i == UI_PV_REC ? 50 : 48; draw = z_pattern_view;
        } else if ((i -= UI_PV_COUNT) == 0) {
            x = 4; y = 112; w = 704; h = 24; draw = z_list_head;
        } else {
            i -= 1;
            x = 4; y = UI_LIST_Y + UI_LIST_H * i; w = UI_LIST_W - 4; h = UI_LIST_H; draw = z_list_row;
            if (i >= UI_LIST_ROWS) { i -= UI_LIST_ROWS; x = UI_LIST_W; y = UI_LIST_Y + 66 * i; w = 92; h = 66; draw = z_list_button; }
        }
    } else if (layout == L_STEPS) {
        i -= 9;
        if (i < UI_PV_COUNT) {
            x = 708; y = 112 + 48 * i; w = 92; h = i == UI_PV_REC ? 50 : 48; draw = z_pattern_view;
        } else if ((i -= UI_PV_COUNT) < UI_STEPS) {
            x = col(i % 8); y = 112 + 60 * (i / 8); h = 60; draw = z_step;
        } else if ((i -= UI_STEPS) < UI_STEP_ROWS) {
            x = 4; y = UI_STEP_Y + UI_STEP_H * i; h = UI_STEP_H; draw = z_voice;
        } else {
            i -= UI_STEP_ROWS;
            x = UI_STEP_X; y = UI_STEP_Y + UI_STEP_H * i; w = UI_STEP_W * UI_STEPS; h = UI_STEP_H; draw = z_step_row;
        }
    } else if (layout == L_PATTERN) {
        i -= 9;
        if (i < UI_PV_COUNT) {
            x = 708; y = 112 + 48 * i; w = 92; h = i == UI_PV_REC ? 50 : 48; draw = z_pattern_view;
        } else if ((i -= UI_PV_COUNT) < UI_ROLL_ROWS) {
            x = 4; y = UI_ROLL_Y + UI_ROLL_H * i; w = 60; h = UI_ROLL_H; draw = z_key;
        } else if ((i -= UI_ROLL_ROWS) < 3 * UI_ROLL_COLUMNS) {
            int strip = i / UI_ROLL_COLUMNS;
            i %= UI_ROLL_COLUMNS;
            x = UI_ROLL_X + UI_ROLL_W * i; w = UI_ROLL_W;
            y = strip == 0 ? 112 : strip == 1 ? UI_ROLL_Y : UI_LANE_Y;
            h = strip == 0 ? 18 : strip == 1 ? UI_ROLL_H * UI_ROLL_ROWS : UI_LANE_H;
            draw = strip == 0 ? z_ruler : strip == 1 ? z_roll : z_lane;
        } else {
            i = 0; x = 4; y = UI_LANE_Y; w = 60; h = UI_LANE_H; draw = z_lane_name;
        }
    } else if (layout == L_PARTS) {
        i -= 9;
        if (i < 8)       { x = 4 + 176 * (i % 2); y = 112 + 72 * (i / 2); w = 176; h = 72; draw = z_part_cell; }
        else if (i == 8) { i = 0; x = 356; y = 112; w = 352; h = 184; draw = z_part_info; }
        else if (i < 13) { i -= 9; x = 356 + 176 * (i % 2); y = 296 + 52 * (i / 2); w = 176; h = 52; draw = z_part_op; }
        else             { i -= 13; x = 708; y = 112 + 48 * i; w = 92; h = 48; draw = z_part_view; }
    } else if (layout == L_INPUTS) {
        i -= 9;
        if (i < INPUTS_ROWS)       { x = 4; y = 112 + 48 * i; w = 704; h = 48; draw = z_input; }
        else if (i == INPUTS_ROWS) { x = 4; y = 352; w = 704; h = 52; draw = z_chord_info; i = 0; }
        else                       { i -= INPUTS_ROWS + 1; x = 708; y = 112 + 48 * i; w = 92; h = 48; draw = z_view; }
    } else if (layout == L_METRONOME) {
        i -= 9;
        if (i < METRO_LINES)            { x = 4; y = 112 + 60 * i; w = 704; h = 60; draw = z_metronome; }
        else if ((i -= METRO_LINES) < 2) { x = 4 + 352 * i; y = 352; w = 352; h = 52; draw = z_metro_test; }
        else                            { i -= 2; x = 708; y = 112 + 48 * i; w = 92; h = 48; draw = z_view; }
    } else if (layout == L_HANDS) {
        i -= 9;
        if (i < (int)SEQ_HANDS) { x = 4; y = 112 + 72 * i; w = 704; h = 72; draw = z_hand_card; }
        else                    { i -= (int)SEQ_HANDS; x = 708; y = 112 + 48 * i; w = 92; h = 48; draw = z_hand_op; }
    } else if (layout == L_MIXER) {
        i -= 9;
        if (i < 8)              { x = col(i); y = 112; w = 74; h = 208; draw = z_mix; }
        else if ((i -= 8) < 8)  { x = col(i) + 74; y = 112; w = 14; h = 208; draw = z_mix_level; }
        else if ((i -= 8) < 8)  { x = col(i); y = 320; w = 88; h = 40; draw = z_mix_init; }
        else if ((i -= 8) < 8)  { x = col(i); y = 360; w = 42; h = 44; draw = z_mix_mute; }
        else if ((i -= 8) < 8)  { x = col(i) + 42; y = 360; w = 46; h = 44; draw = z_mix_lock; }
        else if ((i -= 8) < 4)  { x = 708; y = 112 + 48 * i; w = 92; h = 48; draw = z_part_view; }
        else                    { i -= 4; x = 708; y = 304 + 32 * i; w = 92; h = i == 2 ? 36 : 32; draw = z_mix_op; }
    } else if (layout == L_HARMONY) {
        i -= 9;
        if (i < 8)      { x = 4; y = 112 + 36 * i; w = 704; h = 36; draw = z_harm; }
        else if (i < 12) { i -= 8; x = 708; y = 112 + 48 * i; w = 92; h = 48; draw = z_part_view; }
        else            { i -= 12; x = 708; y = 304 + 48 * i; w = 92; h = 48; draw = z_harm_op; }
    } else if (layout == L_INIT) {
        i -= 9;
        if (i < UI_GROUP_CELLS) {
            x = 4 + 88 * (i % 3); y = 112 + 48 * (i / 3); h = 48; draw = z_sound_group;
        } else if ((i -= UI_GROUP_CELLS) < UI_SOUND_CELLS) {
            x = 268 + 220 * (i % 2); y = 112 + 48 * (i / 2); w = 220; h = 48; draw = z_sound;
        } else if ((i -= UI_SOUND_CELLS) < 4) {
            x = 708; y = 112 + 48 * i; w = 92; h = 48; draw = z_part_view;
        } else {
            i -= 4; x = 708; y = 304 + 48 * i; w = 92; h = 48; draw = z_init_op;
        }
    } else if (layout == L_SECTIONS && i < 18) {
        i -= 9;
        x = col(i); y = 112; h = 28; draw = z_head;
        if (i == 8) w = 92;
    } else if (layout == L_SECTIONS && i >= 18 + 9 * table_rows) {
        i -= 18 + 9 * table_rows;
        x = col(i); y = 348; h = 56; draw = i == 8 ? z_bar_page : z_bar_step;
        if (i == 8) { w = 92; i = 0; }
    } else if (layout == L_SECTIONS) {
        i -= 18;
        x = col(i % 9); y = 140 + 52 * (i / 9); h = 52; draw = z_cell;
        if (i % 9 == 8) w = 92;
    } else if (i < 9 + 32) {
        i -= 9;
        x = col(i % 8); y = 112 + 60 * (i / 8); h = 60; draw = z_layer_part;
    } else if (i < 9 + 32 + 4) {
        i -= 9 + 32;
        x = 708; y = 112 + 60 * i; w = 92; h = 60; draw = z_layer_bank;
    } else {
        i -= 9 + 32 + 4;
        x = 4 + 176 * i; y = 352; w = 176; h = 52; draw = z_section_op;
    }
    *arg = i;
    zone_t z = { (int16_t)x, (int16_t)y, (int16_t)w, (int16_t)h, draw };
    return z;
}

/* the most zones a screen may have; the compiler stops when one has more */
#define ZONES_MAX 160
#define FITS(name, own) typedef char fits_##name[N_TOP + (own) + 1 + 9 <= ZONES_MAX ? 1 : -1]
typedef char fits_play[Z_COUNT <= ZONES_MAX ? 1 : -1];
FITS(files, (int)(sizeof files_zones / sizeof files_zones[0])); FITS(confirm, (int)(sizeof confirm_zones / sizeof confirm_zones[0]));
FITS(table, 9 + 9 + 9 * UI_SECTION_ROWS + 9); FITS(layer, N_LAYER); FITS(parts, N_PARTS_SCREEN); FITS(init, N_INIT); FITS(pattern, N_PATTERN);
FITS(steps, N_STEPS); FITS(job, N_JOB); FITS(list, N_LIST); FITS(song, N_SONG); FITS(map, N_MAP); FITS(tracks, N_TRACKS); FITS(control, N_CONTROL);
FITS(devices, N_DEVICES); FITS(type, N_TYPE); FITS(info, N_INFO); FITS(import, N_IMPORT); FITS(mixer, N_MIXER); FITS(hands, N_HANDS);
FITS(inputs, N_INPUTS); FITS(metronome, N_METRO); FITS(harmony, N_HARMONY); FITS(chords, N_CHORDS); FITS(menu, UI_MENU_MAX);

static int zone_count(void)
{
    int own = layout == L_FILES ? (int)(sizeof files_zones / sizeof files_zones[0])
            : layout == L_SECTIONS ? N_TABLE : layout == L_SECTION ? N_LAYER : layout == L_PARTS ? N_PARTS_SCREEN : layout == L_INIT ? N_INIT : layout == L_PATTERN ? N_PATTERN : layout == L_STEPS ? N_STEPS : layout == L_JOB ? N_JOB : layout == L_LIST ? N_LIST : layout == L_SONG ? N_SONG : layout == L_MAP ? N_MAP : layout == L_TRACKS ? N_TRACKS : layout == L_CONTROL ? N_CONTROL : layout == L_DEVICES ? N_DEVICES : layout == L_TYPE ? N_TYPE : layout == L_INFO ? N_INFO : layout == L_IMPORT ? N_IMPORT : layout == L_MIXER ? N_MIXER : layout == L_HANDS ? N_HANDS : layout == L_INPUTS ? N_INPUTS : layout == L_METRONOME ? N_METRO : layout == L_HARMONY ? N_HARMONY : layout == L_CHORDS ? N_CHORDS : layout == L_MENU ? UI_MENU_MAX
            : (int)(sizeof confirm_zones / sizeof confirm_zones[0]);
    return layout == L_PLAY ? Z_COUNT : N_TOP + own + 1 + 9;
}

static zone_t zone(int i, int *arg)
{
    zone_t z;
    *arg = 0;
    if (layout != L_PLAY) {
        int own = zone_count() - N_TOP - 10;
        if (i < N_TOP) return single[i];
        i -= N_TOP;
        if (i < own && (layout == L_SECTIONS || layout == L_HARMONY || layout == L_CHORDS || layout == L_SECTION || layout == L_PARTS || layout == L_INIT || layout == L_PATTERN || layout == L_STEPS || layout == L_JOB || layout == L_LIST || layout == L_SONG || layout == L_MAP || layout == L_TRACKS || layout == L_CONTROL || layout == L_DEVICES || layout == L_TYPE || layout == L_INFO || layout == L_IMPORT || layout == L_MIXER || layout == L_HANDS || layout == L_INPUTS || layout == L_METRONOME)) return sections_zone(i, arg);
        if (i < own && layout == L_MENU) {
            *arg = i;
            z = (zone_t){ (int16_t)(i % 2 ? 356 : 4), (int16_t)(56 + 58 * (i / 2)), 352, 58, z_menu_item };
            return z;
        }
        if (i < own) {
            const zone_arg_t *a = layout == L_FILES ? &files_zones[i] : &confirm_zones[i];
            *arg = a->arg;
            return a->z;
        }
        i -= own;
        if (i == 0) return single[N_SINGLE - 1];       /* the ribbon */
        *arg = i - 1;
        z = (zone_t){ (int16_t)col(*arg), 432, 88, 48, z_tab };
        return z;
    }
    if (i < Z_SECTION) return single[i];
    if (i < Z_SECTION_BANK) {
        *arg = i - Z_SECTION;
        z = (zone_t){ (int16_t)col(*arg % 8), (int16_t)(142 + 64 * (*arg / 8)), 88, 64, z_section };
    } else if (i < Z_PART_BANK) {
        *arg = i - Z_SECTION_BANK;
        z = (zone_t){ 708, (int16_t)(142 + 64 * *arg), 92, 64, z_section_bank };
    } else if (i < Z_TAB) {
        *arg = i - Z_PART_BANK;
        z = (zone_t){ 708, (int16_t)(278 + UI_PART_H * *arg), 92, UI_PART_H, z_part_bank };
    } else if (i >= Z_ONE_TOUCH && i < Z_LOOP) {
        *arg = i - Z_ONE_TOUCH;
        z = (zone_t){ (int16_t)col(4 + *arg), 354, 88, 50, z_one_touch };
    } else if (i >= Z_HAND && i < Z_ONE_TOUCH) {
        *arg = i - Z_HAND;
        z = (zone_t){ (int16_t)col(*arg == (int)SEQ_HANDS ? 8 : *arg), 354, *arg == (int)SEQ_HANDS ? 92 : 88, 50, z_hand };
    } else if (i < Z_PART) {
        *arg = i - Z_TAB;
        z = (zone_t){ (int16_t)col(*arg), 432, 88, 48, z_tab };
    } else {
        /* a part field in three strips: name, activity, loop */
        static const int16_t y0[3] = { 0, 26, 18 }, h[3] = { 18, 10, 8 };
        int k = i < Z_HAND ? 0 : 1 + (i - Z_LOOP) / N_PARTS;
        *arg = k == 0 ? i - Z_PART : (i - Z_LOOP) % N_PARTS;
        z = (zone_t){ (int16_t)col(*arg % 8), (int16_t)(278 + UI_PART_H * (*arg / 8) + y0[k]), 88, h[k], z_part };
    }
    return z;
}

static ui_target_t target_of(void (*draw)(int))
{
    static const struct { void (*draw)(int); ui_target_t target; } map[] = {
        { z_transport, UI_TRANSPORT }, { z_position, UI_POSITION }, { z_tempo, UI_TEMPO }, { z_project, UI_PROJECT },
        { z_switch, UI_SWITCH }, { z_click, UI_CLICK }, { z_devices, UI_DEVICES }, { z_next, UI_NEXT }, { z_fill, UI_FILL },
        { z_section, UI_SECTION }, { z_section_bank, UI_SECTION_BANK }, { z_part, UI_PART },
        { z_part_bank, UI_PART_BANK }, { z_tab, UI_TAB }, { z_file, UI_FILE }, { z_file_page, UI_FILE_PAGE },
        { z_file_action, UI_FILE_ACTION }, { z_import_part, UI_IMPORT_PART }, { z_import_op, UI_IMPORT_OP }, { z_view, UI_VIEW }, { z_map, UI_MAP }, { z_map_action, UI_MAP_ACTION }, { z_instrument, UI_INSTRUMENT }, { z_dev_zone, UI_ZONE }, { z_type_key, UI_TYPE }, { z_confirm_button, UI_CONFIRM },
        { z_param, UI_PARAM }, { z_corner, UI_CORNER }, { z_cell, UI_CELL }, { z_layer_part, UI_LAYER_PART },
        { z_layer_bank, UI_PART_BANK }, { z_section_op, UI_SECTION_OP }, { z_menu_item, UI_MENU_ITEM },
        { z_part_cell, UI_PART_CELL }, { z_part_op, UI_PART_OP }, { z_part_view, UI_PART_VIEW }, { z_hand, UI_HAND }, { z_one_touch, UI_ONE_TOUCH }, { z_hand_card, UI_HAND_CARD }, { z_input, UI_INPUT }, { z_metro_test, UI_METRO_TEST }, { z_hand_op, UI_HAND_OP }, { z_mix, UI_MIX }, { z_mix_level, UI_MIX }, { z_mix_init, UI_MIX_INIT }, { z_mix_mute, UI_MIX_MUTE }, { z_mix_lock, UI_MIX_LOCK }, { z_mix_op, UI_MIX_OP }, { z_harm, UI_HARM }, { z_harm_op, UI_HARM_OP },
        { z_sound_group, UI_SOUND_GROUP }, { z_sound, UI_SOUND }, { z_init_op, UI_INIT_OP },
        { z_pattern_view, UI_PATTERN_VIEW }, { z_key, UI_KEY }, { z_roll, UI_ROLL }, { z_lane, UI_LANE }, { z_step, UI_STEP }, { z_job, UI_JOB }, { z_execute, UI_EXECUTE }, { z_voice, UI_KEY }, { z_step_row, UI_STEP_ROW }, { z_ruler, UI_RULER }, { z_list_row, UI_LIST_ROW }, { z_list_button, UI_LIST_BUTTON },
        { z_chain_step, UI_CHAIN_STEP }, { z_track, UI_TRACK }, { z_control, UI_CONTROL }, { z_chord_bar, UI_CHORD_BAR }, { z_bar_step, UI_BAR_STEP }, { z_bar_page, UI_BAR_PAGE }, { z_song_view, UI_SONG_VIEW }, { z_song_op, UI_SONG_OP },
    };
    for (unsigned k = 0; k < sizeof map / sizeof map[0]; k++) if (map[k].draw == draw) return map[k].target;
    return UI_NONE;
}

int  ui_layout(void)       { return layout; }
bool ui_layout_modal(void) { return layout == L_MENU || layout == L_CONFIRM; }

bool ui_place(int i, ui_place_t *p)
{
    if (i >= zone_count()) return false;
    zone_t z = zone(i, &p->arg);
    p->target = target_of(z.draw);
    p->x = z.x;
    p->y = z.y;
    p->w = z.w;
    p->h = z.h;
    return true;
}

ui_target_t ui_hit(int x, int y, int *arg)
{
    if (x < 4) x = 4;                               /* the margins belong to columns 1 and 9 */
    if (x > 795) x = 795;
    for (int i = 0; i < zone_count(); i++) {
        zone_t z = zone(i, arg);
        if (x < z.x || x >= z.x + z.w || y < z.y || y >= z.y + z.h) continue;
        ui_target_t t = target_of(z.draw);
        if (t != UI_NONE) return t;
        break;
    }
    *arg = 0;
    return UI_NONE;
}

/* ---- frames -------------------------------------------------------------------------------- */

typedef struct { const uint16_t *fb; bool valid; uint32_t hash[ZONES_MAX]; } buffer_t;

static buffer_t buffers[2];
static uint32_t shown[ZONES_MAX];     /* what is on the screen */
static bool     shown_valid;

void ui_invalidate(void)
{
    buffers[0].valid = buffers[1].valid = false;
    shown_valid = false;
}

static buffer_t *buffer_for(const uint16_t *fb)
{
    for (int i = 0; i < 2; i++) {
        if (buffers[i].valid && buffers[i].fb == fb) return &buffers[i];
    }
    buffer_t *b = buffers[0].valid ? &buffers[1] : &buffers[0];
    b->fb = fb;
    b->valid = false;
    return b;
}

/* the frame of the encoder, over what the zone shows */
static void draw_focus(void)
{
    const ui_focus_t *f = &m->focus;
    if (f->w == 0) return;
    gfx_frame(f->x, f->y, f->w, f->h, 3, f->active ? C_WHITE : C_CYAN);
    gfx_frame(f->x + 3, f->y + 3, f->w - 6, f->h - 6, 1, C_BLACK);
}

void ui_draw(const ui_model_t *model)
{
    static uint32_t want[ZONES_MAX];
    int arg;
    m = model;
    tick = m->st.running && m->st.position ? m->st.position - 1u : 0u;

    int l = m->confirm.title ? L_CONFIRM : m->menu ? L_MENU : m->typing ? L_TYPE : m->screen == UI_SCREEN_FILES ? L_FILES : m->screen == UI_SCREEN_DEVICES ? L_DEVICES : m->screen == UI_SCREEN_INFO ? L_INFO : m->screen == UI_SCREEN_IMPORT ? L_IMPORT : m->screen == UI_SCREEN_MIXER ? L_MIXER : m->screen == UI_SCREEN_HANDS ? L_HANDS : m->screen == UI_SCREEN_INPUTS ? L_INPUTS : m->screen == UI_SCREEN_METRONOME ? L_METRONOME : m->screen == UI_SCREEN_HARMONY ? L_HARMONY : m->screen == UI_SCREEN_CHORDS ? L_CHORDS
          : m->screen == UI_SCREEN_SECTIONS ? L_SECTIONS : m->screen == UI_SCREEN_SECTION ? L_SECTION
          : m->screen == UI_SCREEN_SONG ? L_SONG : m->screen == UI_SCREEN_MAPPING ? L_MAP : m->screen == UI_SCREEN_TRACKS ? L_TRACKS : m->screen == UI_SCREEN_CONTROL ? L_CONTROL
          : m->screen == UI_SCREEN_PARTS ? L_PARTS : m->screen == UI_SCREEN_INIT ? L_INIT : m->screen == UI_SCREEN_PATTERN ? m->job >= 0 ? L_JOB : m->pat_list ? L_LIST : m->pat_steps ? L_STEPS : L_PATTERN : L_PLAY;
    if (l == L_PATTERN) find_seen();
    if (l == L_STEPS) find_hits();
    if (l == L_SECTIONS || l == L_SECTION) {
        seq_section_order(m->song, order);
        sel_row = 0;
        while (sel_row < m->song->section_count - 1 && order[sel_row] != m->sel_section) sel_row++;
    }
    int rows = m->chain_bar ? UI_SECTION_ROWS_BAR : UI_SECTION_ROWS;
    if (l != layout || rows != table_rows) {
        table_rows = rows;
                              /* other zones: start from an empty screen */
        layout = l;
        ui_invalidate();
    }
    const int zones = zone_count();

    bool changed = !shown_valid;
    for (int i = 0; i < zones; i++) {
        zone_t z = zone(i, &arg);
        gfx_begin(0, z.x, z.y, z.w, z.h);
        z.draw(arg);
        draw_focus();
        want[i] = gfx_hash();
        if (want[i] != shown[i]) changed = true;
    }
    if (!changed) return;

    uint16_t *fb = board_fb();
    if (fb == 0) return;                            /* no display, or the last frame still waits */
    uint32_t t0 = board_millis();
    buffer_t *b = buffer_for(fb);
    if (!b->valid) {
        gfx_begin(fb, 0, 0, (int)BOARD_FB_W, (int)BOARD_FB_H);
        gfx_rect(0, 0, (int)BOARD_FB_W, (int)BOARD_FB_H, C_BG);
    }
    for (int i = 0; i < zones; i++) {
        if (b->valid && b->hash[i] == want[i]) continue;
        if (b->valid && layout == L_PLAY && i >= Z_ACT && (uint32_t)(board_millis() - t0) >= DRAW_BUDGET_MS) continue;
        zone_t z = zone(i, &arg);
        gfx_begin(fb, z.x, z.y, z.w, z.h);
        gfx_rect(z.x, z.y, z.w, z.h, C_BG);
        z.draw(arg);
        draw_focus();
        b->hash[i] = want[i];
    }
    b->valid = true;
    for (int i = 0; i < zones; i++) shown[i] = b->hash[i];
    shown_valid = true;
    board_fb_flush();
}
