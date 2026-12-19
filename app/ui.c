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
#include "gfx.h"
#include "board.h"
#include <stdio.h>
#include <string.h>

#define DRAW_BUDGET_MS 10u         /* past this, activity bars wait for the next frame */

static const ui_model_t *m;
static uint32_t tick;               /* the tick sounding now */

static int col(int c) { return 4 + 88 * c; }       /* c = 0..8 */

/* ---- top bar ------------------------------------------------------------------ */

static void z_transport(int arg)
{
    (void)arg;
    bool on = m->st.running;
    gfx_rect(4, 2, 84, 48, on ? C_GREEN : C_PANEL2);
    if (on) gfx_play(38, 8, 20, C_BLACK);
    else    gfx_rect(36, 8, 20, 20, C_WHITE);
    gfx_text(46, 32, 16, on ? C_BLACK : C_WHITE, GFX_CENTER, 0, on ? "PLAY" : "STOP");
}

static void z_position(int arg)
{
    (void)arg;
    char b[24];
    uint32_t bar = tick / m->st.bar_len + 1u;
    uint32_t beat = (tick % m->st.bar_len) / m->st.beat_len;
    uint32_t n = m->song->meter_num;
    gfx_rect(92, 2, 172, 48, C_PANEL1);
    snprintf(b, sizeof b, "%03lu.%lu", (unsigned long)(bar % 1000u), (unsigned long)(beat + 1u));
    gfx_text(beat >= 9u ? 94 : 100, 10, 32, C_WHITE, GFX_LEFT, 0, b);
    if (n > 8u) {                                   /* a number instead of fields */
        snprintf(b, sizeof b, "/%lu", (unsigned long)n);
        gfx_text(258, 14, 24, C_DIM, GFX_RIGHT, 0, b);
        return;
    }
    int w = n <= 4u ? 14 : 8, step = n <= 4u ? 18 : 9;
    for (uint32_t i = 0; i < n; i++) {
        gfx_rect(190 + (int)i * step, 18, w, 16, m->st.running && i == beat ? C_WHITE : C_LINE);
    }
}

static void z_tempo(int arg)
{
    (void)arg;
    char b[24];
    gfx_rect(268, 2, 84, 48, C_PANEL1);
    gfx_frame(268, 2, 84, 48, 2, C_CYAN);           /* PLAY: tempo is the active parameter */
    snprintf(b, sizeof b, "%u.%02u", m->tempo_x100 / 100u, m->tempo_x100 % 100u);
    gfx_text(310, 4, 24, C_WHITE, GFX_CENTER, 0, b);
    snprintf(b, sizeof b, "%u/%u INT", m->song->meter_num, m->song->meter_den);
    gfx_text(310, 30, 16, C_DIM, GFX_CENTER, 0, b);
}

static void z_project(int arg)
{
    (void)arg;
    char b[80];
    gfx_rect(356, 2, 172, 48, C_PANEL1);
    if (m->screen == UI_SCREEN_PLAY) {
        gfx_text(364, 6, 24, C_WHITE, GFX_LEFT, 13, m->project);
        gfx_text(364, 30, 16, C_DIM, GFX_LEFT, 0,
                 m->unsaved ? "not saved" : m->saved ? "saved" : "built-in song");
        return;
    }
    gfx_text(364, 6, 24, C_WHITE, GFX_LEFT, 13, seq_section_name(m->song, m->st.section));
    if (m->has_change) snprintf(b, sizeof b, "→%s", seq_section_name(m->song, m->change.target));
    else               snprintf(b, sizeof b, "%s", m->st.running ? "playing" : "stopped");
    gfx_text(364, 30, 16, m->has_change ? C_AMBER : C_DIM, GFX_LEFT, 20, b);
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
    const bool on[4] = { m->keyboard, m->controller, false, m->card == STORAGE_READY };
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
        gfx_text(368, 68, 32, C_EMPTY, GFX_LEFT, 0, "—");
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
    int x = col(i), y = 142;
    uint8_t slot = (uint8_t)(m->section_bank * 8u + (unsigned)i);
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
    if (sec->fill != SEQ_NONE) gfx_text(x + 4, y + 42, 16, lit ? C_BLACK : C_VIOLET, GFX_LEFT, 0, "F");
}

static void z_section_bank(int arg)
{
    (void)arg;
    char b[16];
    unsigned from = m->section_bank * 8u + 1u;
    unsigned used = (seq_slot_count(m->song) + 7u) / 8u;
    gfx_rect(708, 142, 84, 60, C_PANEL1);
    gfx_text(750, 148, 16, C_DIM, GFX_CENTER, 0, "SECTIONS");
    snprintf(b, sizeof b, "%u–%u", from, from + 7u);
    gfx_text(750, 168, 16, C_WHITE, GFX_CENTER, 0, b);
    for (unsigned i = 0; i < 8u; i++) {
        gfx_rect(715 + (int)i * 9, 190, 7, 6, i == m->section_bank ? C_WHITE : i < used ? C_EMPTY : C_PANEL2);
    }
}

/* ---- parts --------------------------------------------------------------------------- */

static void z_part(int p)
{
    char b[12];
    int x = col(p % 8), y = 210 + 48 * (p / 8);
    snprintf(b, sizeof b, "%d", p + 1);
    if (p >= m->song->part_count) {
        gfx_frame(x, y, 84, 44, 1, C_PANEL1);
        gfx_text(x + 6, y + 4, 16, C_EMPTY, GFX_LEFT, 0, b);
        return;
    }
    bool mute = (m->mute_mask >> p) & 1u;
    if (mute) gfx_frame(x, y, 84, 44, 2, C_EMPTY);
    else      gfx_rect(x, y, 84, 44, C_PANEL2);
    gfx_text(x + 4, y + 3, 16, C_DIM, GFX_LEFT, 0, b);
    int nx = x + 4 + (p >= 9 ? 18 : 10);
    gfx_text(nx, y + 3, 16, mute ? C_DIM : C_WHITE, GFX_LEFT, (x + 82 - nx) / 8, seq_part_name(m->song, (uint8_t)p));
    if (mute) {
        gfx_text(x + 42, y + 19, 16, C_DIM, GFX_CENTER, 0, "MUTE");
    } else {
        gfx_rect(x + 4, y + 23, 76, 8, C_PANEL1);
        gfx_rect(x + 4, y + 23, m->level[p], 8, C_DATA);
    }

    /* loop: one field per bar of the pattern, green = where the part is now */
    const seq_clip_t *c = m->song->sections[m->st.section].pattern[p];
    if (c == 0) return;
    uint16_t off = mute ? C_PANEL2 : C_LINE;
    uint32_t pos = m->st.section_pos % c->length;
    int bars = (int)((c->length + m->st.bar_len - 1u) / m->st.bar_len);
    if (bars > 16) {
        gfx_rect(x + 4, y + 37, 76, 4, off);
        if (m->st.running) gfx_rect(x + 4, y + 37, (int)((uint64_t)76u * pos / c->length) + 1, 4, C_GREEN);
        return;
    }
    int w = (76 - (bars - 1) * 2) / bars;
    for (int k = 0; k < bars; k++) {
        bool here = m->st.running && (uint32_t)k == pos / m->st.bar_len;
        gfx_rect(x + 4 + k * (w + 2), y + 37, w, 4, here ? C_GREEN : off);
    }
}

static void z_part_bank(int i)
{
    static const char *t[4] = { "1–8", "9–16", "17–24", "25–32" };
    bool on = i == m->part_bank;
    int y = 210 + 48 * i;
    if (on) gfx_frame(708, y, 84, 44, 2, C_CYAN);
    else    gfx_rect(708, y, 84, 44, C_PANEL1);
    gfx_text(750, y + 14, 16, on ? C_CYAN : C_DIM, GFX_CENTER, 0, t[i]);
}

/* ---- SYSTEM / FILES ------------------------------------------------------------------- */

const char *const ui_file_action_name[UI_FILE_ACTIONS] = {
    "OPEN", "SAVE", "SAVE AS", "NEW", "IMPORT…", "EXPORT…", "RENAME…", "COPY", "DELETE…"
};
const char *const ui_view_name[6] = { "FILES", "METRONOME", "MIDI/SYNC", "MAPPING", "DEVICES", "DISPLAY" };

static void param(int c, const char *label, const char *value, bool big)
{
    int x = col(c);
    gfx_rect(x, 56, 84, 48, C_PANEL2);
    gfx_text(x + 42, 60, 16, C_DIM, GFX_CENTER, 0, label);
    gfx_text(x + 42, big ? 78 : 82, big ? 24 : 16, C_WHITE, GFX_CENTER, big ? 6 : 10, value);
}

static void z_file_params(int arg)
{
    (void)arg;
    char b[24];
    param(0, "TYPE", "project", false);
    param(1, "FOLDER", STORAGE_FOLDER, false);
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
    int pages = (projects_count() + UI_FILE_ROWS - 1) / UI_FILE_ROWS;
    snprintf(b, sizeof b, "%d of %d", m->file / UI_FILE_ROWS + 1, pages > 0 ? pages : 1);
    param(8, "PAGE", b, false);
}

static void z_file(int row)
{
    char b[24];
    int i = m->file / UI_FILE_ROWS * UI_FILE_ROWS + row, y = 112 + 48 * row;
    const projects_entry_t *e = m->card == STORAGE_READY ? projects_entry(i) : 0;
    if (e == 0) {
        gfx_frame(4, y, 524, 44, 1, C_PANEL1);
        if (row != 0) return;
        gfx_text(12, y + 14, 16, m->card == STORAGE_ERROR ? C_RED : C_DIM, GFX_LEFT, 0,
                 m->card == STORAGE_READY ? "No projects yet: SAVE makes the first one"
                 : m->card == STORAGE_ERROR ? "The card cannot be read (FAT32 or exFAT needed)" : "No card: insert a microSD card");
        return;
    }
    bool sel = i == m->file, open = m->saved && strcmp(e->name, m->project) == 0;
    uint16_t c = sel ? C_BLACK : C_WHITE;
    gfx_rect(4, y, 524, 44, sel ? C_CYAN : C_PANEL1);
    gfx_text(12, y + 10, 24, c, GFX_LEFT, open ? 28 : 35, e->name);
    if (open) gfx_text(432, y + 14, 16, sel ? C_BLACK : C_DIM, GFX_RIGHT, 0, "open now");
    snprintf(b, sizeof b, "%lu KB", (unsigned long)((e->size + 1023u) / 1024u));
    gfx_text(520, y + 14, 16, c, GFX_RIGHT, 0, b);
}

static void z_file_action(int i)
{
    int x = 532 + 88 * (i % 2), y = 112 + 56 * (i / 2);
    bool file = m->card == STORAGE_READY && projects_entry(m->file) != 0;
    bool on = i == UI_OPEN || i == UI_DELETE ? file : (i == UI_SAVE || i == UI_SAVE_AS) && m->card == STORAGE_READY;
    uint16_t c = !on ? C_EMPTY : i == UI_DELETE ? C_RED : C_WHITE;
    gfx_frame(x, y, 84, 52, 2, !on ? C_PANEL2 : i == UI_DELETE ? C_RED : C_DIM);
    gfx_text(x + 42, y + 18, 16, c, GFX_CENTER, 0, ui_file_action_name[i]);
}

static void z_view(int i)
{
    int y = 112 + 48 * i;
    gfx_rect(708, y, 84, 44, i == 0 ? C_WHITE : C_PANEL1);
    gfx_text(750, y + 14, 16, i == 0 ? C_BLACK : C_EMPTY, GFX_CENTER, 0, ui_view_name[i]);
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
    if (m->confirm.title || m->screen == UI_SCREEN_FILES) {
        const char *k = !m->confirm.title ? (m->keyboard ? "Up/Down: choose | Enter: OPEN | Delete: DELETE | Ctrl+S: SAVE | Esc: PLAY"
                                                         : "tap: choose | tap again: OPEN | BACK: PLAY")
                      : m->confirm.destructive ? "Esc = CANCEL | Delete = confirm | Enter does nothing here"
                                               : "Esc = CANCEL | Enter = confirm";
        gfx_rect(4, 406, 792, 24, C_PANEL1);
        gfx_text(12, 410, 16, C_DIM, GFX_LEFT, 0, k);
        return;
    }
    const char *t = !m->controller ? "F1–F8: SECTIONS | 1–8: MUTE | F11: FILL | Up/Down: TEMPO"
                  : m->controller2 ? "S: SECTIONS | M: MUTE | SET + knob 8: TEMPO"
                                   : "upper: SECTIONS | lower: MUTE | knob 9: TEMPO";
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
    bool play = m->screen == UI_SCREEN_PLAY, open = i == (play ? 0 : 5);
    bool ready = i == 0 || i == 5 || (i == 8 && (!play || m->confirm.title));   /* the rest: later stages, dimmed */
    if (open)        gfx_rect(x, 434, 84, 44, C_WHITE);
    else if (i < 6)  gfx_rect(x, 434, 84, 44, ready ? C_PANEL2 : C_PANEL1);
    else             gfx_frame(x, 434, 84, 44, 2, ready ? C_DIM : C_PANEL2);
    gfx_text(x + 42, 448, 16, open ? C_BLACK : ready ? C_WHITE : C_EMPTY, GFX_CENTER, 0, t[i]);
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
    { 708, 142,  92,  64, z_section_bank },
    {   4, 406, 796,  26, z_ribbon },
};
#define N_SINGLE (int)(sizeof single / sizeof single[0])
#define N_PARTS  (int)SEQ_MAX_PARTS
/* the activity strips come last: they are the first to be skipped */
enum {
    Z_SECTION = N_SINGLE, Z_PART_BANK = Z_SECTION + 8, Z_TAB = Z_PART_BANK + 4, Z_PART = Z_TAB + 9,
    Z_LOOP = Z_PART + N_PARTS, Z_ACT = Z_LOOP + N_PARTS, Z_COUNT = Z_ACT + N_PARTS
};

/* ---- zones of the other screens: the top bar, their own, the ribbon and the tabs ---- */
#define N_TOP 7                     /* the first zones of single[] */
typedef struct { zone_t z; int arg; } zone_arg_t;

static const zone_arg_t files_zones[] = {
    { {   4,  56, 356, 52, z_file_params }, 0 }, { { 708,  56, 92, 52, z_file_page }, 0 },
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

enum { L_PLAY = 0, L_FILES, L_CONFIRM };
static int layout;

static int zone_count(void)
{
    int own = layout == L_FILES ? (int)(sizeof files_zones / sizeof files_zones[0])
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
    if (i < Z_PART_BANK) {
        *arg = i - Z_SECTION;
        z = (zone_t){ (int16_t)col(*arg), 142, 88, 64, z_section };
    } else if (i < Z_TAB) {
        *arg = i - Z_PART_BANK;
        z = (zone_t){ 708, (int16_t)(210 + 48 * *arg), 92, 48, z_part_bank };
    } else if (i < Z_PART) {
        *arg = i - Z_TAB;
        z = (zone_t){ (int16_t)col(*arg), 432, 88, 48, z_tab };
    } else {
        /* a part field in three strips: name, activity, loop */
        static const int16_t y0[3] = { 0, 35, 19 }, h[3] = { 19, 13, 16 };
        int k = (i - Z_PART) / N_PARTS;
        *arg = (i - Z_PART) % N_PARTS;
        z = (zone_t){ (int16_t)col(*arg % 8), (int16_t)(210 + 48 * (*arg / 8) + y0[k]), 88, h[k], z_part };
    }
    return z;
}

ui_target_t ui_hit(int x, int y, int *arg)
{
    static const struct { void (*draw)(int); ui_target_t target; } map[] = {
        { z_transport, UI_TRANSPORT }, { z_position, UI_POSITION }, { z_tempo, UI_TEMPO }, { z_project, UI_PROJECT },
        { z_switch, UI_SWITCH }, { z_click, UI_CLICK }, { z_devices, UI_DEVICES }, { z_next, UI_NEXT }, { z_fill, UI_FILL },
        { z_section, UI_SECTION }, { z_section_bank, UI_SECTION_BANK }, { z_part, UI_PART },
        { z_part_bank, UI_PART_BANK }, { z_tab, UI_TAB }, { z_file, UI_FILE }, { z_file_page, UI_FILE_PAGE },
        { z_file_action, UI_FILE_ACTION }, { z_view, UI_VIEW }, { z_confirm_button, UI_CONFIRM },
    };
    if (x < 4) x = 4;                               /* the margins belong to columns 1 and 9 */
    if (x > 795) x = 795;
    for (int i = 0; i < zone_count(); i++) {
        zone_t z = zone(i, arg);
        if (x < z.x || x >= z.x + z.w || y < z.y || y >= z.y + z.h) continue;
        for (unsigned k = 0; k < sizeof map / sizeof map[0]; k++) {
            if (map[k].draw == z.draw) return map[k].target;
        }
        break;
    }
    *arg = 0;
    return UI_NONE;
}

/* ---- frames -------------------------------------------------------------------------------- */

typedef struct { const uint16_t *fb; bool valid; uint32_t hash[Z_COUNT]; } buffer_t;

static buffer_t buffers[2];
static uint32_t shown[Z_COUNT];     /* what is on the screen */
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

void ui_draw(const ui_model_t *model)
{
    static uint32_t want[Z_COUNT];
    int arg;
    m = model;
    tick = m->st.running && m->st.position ? m->st.position - 1u : 0u;

    int l = m->confirm.title ? L_CONFIRM : m->screen == UI_SCREEN_FILES ? L_FILES : L_PLAY;
    if (l != layout) {                         /* other zones: start from an empty screen */
        layout = l;
        ui_invalidate();
    }
    const int zones = zone_count();

    bool changed = !shown_valid;
    for (int i = 0; i < zones; i++) {
        zone_t z = zone(i, &arg);
        gfx_begin(0, z.x, z.y, z.w, z.h);
        z.draw(arg);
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
        b->hash[i] = want[i];
    }
    b->valid = true;
    for (int i = 0; i < zones; i++) shown[i] = b->hash[i];
    shown_valid = true;
    board_fb_flush();
}
