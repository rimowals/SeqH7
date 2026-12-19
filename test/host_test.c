/*
 * host_test.c - runs the core on a PC with a fake transmitter and checks it
 * against the spec (v0.2): FR-016, FR-018, FR-021..FR-025.
 * Build: gcc -std=c99 -Wall -Wextra -I../core/inc ../core/src/seq_engine.c
 *        ../core/src/seq_model.c ../core/src/midi_out.c ../core/src/demo_pattern.c
 *        host_test.c -o host_test
 */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "seq_engine.h"
#include "midi_out.h"
#include "demo_pattern.h"
#include "seq_config.h"
#include "ctl_map.h"

#define BAR   (4u * SEQ_PPQN)
#define STEP  (SEQ_PPQN / 4u)

/* ---- fake transmitter: every byte is stored with the tick it was queued in */
typedef struct { uint32_t tick; uint8_t b; } wb_t;
static wb_t     wire[SEQ_MIDI_PORTS][1 << 18];
static uint32_t wire_len[SEQ_MIDI_PORTS];
static int      tx_busy[SEQ_MIDI_PORTS];
static uint32_t now_tick;

void seq_port_midi_tx(uint8_t port, const uint8_t *data, uint16_t len)
{
    if (tx_busy[port]) { printf("FAIL: tx started while busy\n"); exit(1); }
    for (uint16_t i = 0; i < len; i++) {
        wire[port][wire_len[port]].tick = now_tick;
        wire[port][wire_len[port]++].b = data[i];
    }
    tx_busy[port] = 1;
}

static int audio_clicks, audio_accents;
void seq_port_click(bool accent, uint8_t level)
{
    (void)level;
    audio_clicks++;
    if (accent) audio_accents++;
}

static void uart_isr(void)
{
    for (uint8_t p = 0; p < SEQ_MIDI_PORTS; p++) {
        while (tx_busy[p]) { tx_busy[p] = 0; midi_out_tx_done(p); }
    }
}

static int failures;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); failures++; } } while (0)

static void reset(const seq_song_t *s)
{
    midi_out_init();
    seq_engine_init();
    seq_engine_set_tempo(12000);
    memset(wire_len, 0, sizeof wire_len);
    if (!seq_engine_set_song(s)) { printf("FAIL: set_song\n"); exit(1); }
    now_tick = 0;
}

/* Runs n ticks. The engine's tick k processes musical position k. */
static void run(uint32_t n)
{
    for (uint32_t i = 0; i < n; i++) {
        now_tick = seq_engine_running() ? seq_engine_position() : now_tick;
        seq_engine_tick();
        uart_isr();
    }
}

static void stop(void) { seq_engine_request_stop(); run(1); }

/* ---- wire analysis ---- */
typedef struct { uint32_t tick; uint8_t s, d1, d2; } msg_t;
static msg_t msgs[1 << 17];
static int   nmsgs;

static void parse(uint8_t port, int *clocks, int *starts, int *stops)
{
    nmsgs = 0; *clocks = *starts = *stops = 0;
    static int held[16][128];
    memset(held, 0, sizeof held);
    for (uint32_t i = 0; i < wire_len[port]; ) {
        uint8_t s = wire[port][i].b;
        uint32_t t = wire[port][i].tick;
        if (s == 0xF8) { (*clocks)++; i++; continue; }
        if (s == 0xFA) { (*starts)++; i++; continue; }
        if (s == 0xFC) { (*stops)++; i++; continue; }
        if (!(s & 0x80)) { printf("FAIL: garbage at %u\n", i); failures++; i++; continue; }
        uint8_t hi = s & 0xF0, ch = s & 0x0F;
        int len = (hi == 0xC0 || hi == 0xD0) ? 2 : 3;
        msg_t m = { t, s, wire[port][i + 1].b, len == 3 ? wire[port][i + 2].b : 0 };
        if (hi == 0x90 && m.d2) {
            held[ch][m.d1]++;
            CHECK(held[ch][m.d1] == 1, "double note-on ch%d n%d at %u", ch + 1, m.d1, t);
        } else if (hi == 0x80 || hi == 0x90) {
            held[ch][m.d1]--;
            CHECK(held[ch][m.d1] == 0, "orphan note-off ch%d n%d at %u", ch + 1, m.d1, t);
        }
        msgs[nmsgs++] = m;
        i += (uint32_t)len;
    }
    for (int c = 0; c < 16; c++) for (int n = 0; n < 128; n++)
        CHECK(held[c][n] == 0, "hanging note ch%d n%d", c + 1, n);
}

static int count_on(uint8_t ch, uint32_t from, uint32_t to, int note)
{
    int k = 0;
    for (int i = 0; i < nmsgs; i++) {
        msg_t *m = &msgs[i];
        if ((m->s & 0xF0) == 0x90 && m->d2 && (m->s & 0x0F) == ch && m->tick >= from && m->tick < to &&
            (note < 0 || m->d1 == note)) k++;
    }
    return k;
}

static uint8_t section_at(uint32_t ticks_from_start, seq_status_t *st)
{
    seq_engine_status(st);
    (void)ticks_from_start;
    return st->section;
}

/* ---- tests ---- */

static void test_tempo(void)
{
    reset(demo_song());
    uint64_t us = 0;
    for (int i = 0; i < (int)SEQ_PPQN * 100; i++) us += seq_engine_period_us();
    CHECK(us >= 49999999ull && us <= 50000001ull, "100 beats at 120 BPM took %llu us", (unsigned long long)us);

    seq_engine_set_tempo(13337);
    us = 0;
    for (int i = 0; i < (int)SEQ_PPQN * 1000; i++) us += seq_engine_tick();
    double expect = 1000.0 * 60e6 / 133.37;
    CHECK(llabs((long long)us - (long long)(expect + 0.5)) <= 1, "133.37 BPM drift: %llu vs %.1f", (unsigned long long)us, expect);

    seq_engine_set_tempo(100);      /* clamped to 25 BPM */
    seq_engine_set_tempo(65000);    /* clamped to 300 BPM */
    us = 0;
    for (int i = 0; i < (int)SEQ_PPQN; i++) us += seq_engine_period_us();
    CHECK(us >= 199999 && us <= 200001, "300 BPM clamp: %llu us/beat", (unsigned long long)us);
}

static void test_validate(void)
{
    seq_section_t secs[3];
    static const seq_event_t ev_bad[] = { { 10, 1, 0x90, 60, 100 }, { 5, 1, 0x90, 62, 100 } };
    static const seq_clip_t bad = { ev_bad, 2, BAR };
    seq_song_t s;
    memset(&s, 0, sizeof s);
    memset(secs, 0, sizeof secs);
    s.part_count = 1; s.sections = secs; s.section_count = 3; s.meter_num = 4; s.meter_den = 4;
    for (int i = 0; i < 3; i++) { secs[i].bars = 1; secs[i].fill = SEQ_NONE; }
    uint8_t w;
    CHECK(seq_song_validate(&s, &w) == SEQ_OK, "empty song ok");
    CHECK(seq_song_validate(demo_song(), &w) == SEQ_OK, "demo ok");
    secs[0].fill = 0;  CHECK(seq_song_validate(&s, &w) == SEQ_ERR_FILL, "fill to itself");
    secs[0].fill = 1; secs[1].fill = 2;
    CHECK(seq_song_validate(&s, &w) == SEQ_ERR_FILL && w == 0, "fill with its own fill (FR-023)");
    secs[1].fill = SEQ_NONE; secs[0].fill = 9;
    CHECK(seq_song_validate(&s, &w) == SEQ_ERR_FILL, "fill out of range");
    secs[0].fill = SEQ_NONE; secs[2].bars = 65;
    CHECK(seq_song_validate(&s, &w) == SEQ_ERR_BARS && w == 2, "65 bars (FR-022)");
    secs[2].bars = 0;  CHECK(seq_song_validate(&s, &w) == SEQ_ERR_BARS, "0 bars");
    secs[2].bars = 1; secs[1].pattern[0] = &bad;
    CHECK(seq_song_validate(&s, &w) == SEQ_ERR_CLIP && w == 1, "unsorted clip");
    secs[1].pattern[0] = NULL; s.part_count = 33;
    CHECK(seq_song_validate(&s, &w) == SEQ_ERR_PARTS, "33 parts (FR-001)");
    s.part_count = 1; s.meter_den = 3;
    CHECK(seq_song_validate(&s, &w) == SEQ_ERR_METER, "meter x/3");
    CHECK(!seq_engine_set_song(&s), "engine refuses invalid song");
}

static void test_section_a(void)
{
    reset(demo_song());
    seq_engine_request_start();
    run(4u * BAR);                  /* section A (2 bars) twice */
    stop();
    int clocks, starts, stops;
    parse(0, &clocks, &starts, &stops);
    CHECK(starts == 1 && stops == 1, "start/stop %d/%d", starts, stops);
    CHECK(clocks == (int)(4u * BAR / (SEQ_PPQN / 24u)), "clocks %d", clocks);
    CHECK(count_on(0, 0, 4u * BAR, -1) == 16 * 4, "bass %d", count_on(0, 0, 4u * BAR, -1));
    CHECK(count_on(9, 0, 4u * BAR, -1) == 14 * 4, "drums %d", count_on(9, 0, 4u * BAR, -1));
    /* lead: 12-step pattern in a 32-step section -> 12+12+8 per section (FR-016) */
    CHECK(count_on(1, 0, 4u * BAR, -1) == 32 * 2, "lead %d", count_on(1, 0, 4u * BAR, -1));
    CHECK(count_on(1, 2u * BAR, 2u * BAR + 1u, 64) == 1, "lead restarts with the section");
    CHECK(midi_out_dropped(0) == 0, "dropped %u bytes", midi_out_dropped(0));
    /* activity counters for the display: notes on ch 1, 2, 10 only */
    CHECK(midi_out_activity(0, 0) == (uint8_t)(16 * 4), "activity ch1 %u", midi_out_activity(0, 0));
    CHECK(midi_out_activity(0, 9) == (uint8_t)(14 * 4), "activity ch10 %u", midi_out_activity(0, 9));
    CHECK(midi_out_activity(0, 3) == 0 && midi_out_activity(1, 0) == 0, "no activity elsewhere");
    CHECK(midi_out_last_velocity(0, 0) > 0 && midi_out_last_velocity(0, 0) <= 127, "last velocity ch1");
}

static void test_switch_bar(void)
{
    seq_status_t st;
    reset(demo_song());
    seq_engine_set_switch_mode(SEQ_SWITCH_BAR);
    seq_engine_request_start();
    run(100);
    seq_engine_request_section(1);              /* B, has FILL B */
    run(1);
    seq_engine_status(&st);
    CHECK(st.section == 0 && st.pending == 1 && !st.in_fill, "pending B: sec %u pend %u", st.section, st.pending);
    run(BAR - 101u);                            /* up to the end of bar 1 */
    seq_engine_status(&st);
    CHECK(st.section == 0, "still A before the bar line");
    run(1);                                     /* tick BAR: switch */
    seq_engine_status(&st);
    CHECK(st.section == 3 && st.in_fill && st.fill_target == 1 && st.pending == SEQ_NONE,
          "fill B at bar 2: sec %u fill %d", st.section, st.in_fill);
    run(BAR - 1u);
    CHECK(section_at(0, &st) == 1 && !st.in_fill && st.section_pos == 0, "B after the fill: sec %u", st.section);
    run(2u * BAR);
    CHECK(section_at(0, &st) == 1, "B keeps looping");
    stop();
    int c, a, b;
    parse(0, &c, &a, &b);
    CHECK(count_on(9, BAR, 2u * BAR, 48) == 2, "high tom of FILL B in bar 2");
    CHECK(count_on(9, 0, BAR, 48) == 0 && count_on(9, 2u * BAR, 4u * BAR, 48) == 0, "tom only in the fill");
    CHECK(count_on(1, BAR, 2u * BAR, -1) == 0, "lead silent in fill (no pattern)");
    CHECK(count_on(9, 2u * BAR, 2u * BAR + 1u, 49) == 1, "crash on B start");
}

static void test_switch_end(void)
{
    seq_status_t st;
    reset(demo_song());
    seq_engine_set_switch_mode(SEQ_SWITCH_END);
    seq_engine_request_start();
    run(100);
    seq_engine_request_section(1);
    run(BAR);                                   /* past the bar line */
    seq_engine_status(&st);
    CHECK(st.section == 0 && st.pending == 1, "END mode: no switch at bar 2");
    run(BAR - 100u + 1u);                       /* tick 2*BAR: section end */
    seq_engine_status(&st);
    CHECK(st.section == 3 && st.in_fill, "END mode: fill at section end");
    stop();
}

static void test_last_request_wins(void)
{
    seq_status_t st;
    reset(demo_song());
    seq_engine_request_section(1);              /* stopped: selects B directly, no fill */
    seq_engine_request_start();
    run(1);
    seq_engine_status(&st);
    CHECK(st.section == 1 && !st.in_fill, "start in B without fill");
    run(50);
    seq_engine_request_section(0);
    run(10);
    seq_engine_request_section(1);              /* replaces A */
    run(10);
    seq_engine_request_section(0);              /* replaces B: A wins */
    run(BAR - 71u + 1u);
    seq_engine_status(&st);
    CHECK(st.section == 2 && st.in_fill && st.fill_target == 0, "last request (A) -> FILL A");
    /* request during the fill retargets it */
    run(100);
    seq_engine_request_section(1);
    run(BAR - 101u);
    seq_engine_status(&st);
    CHECK(st.section == 1 && !st.in_fill, "request during fill retargets to B (sec %u)", st.section);
    stop();
}

static void test_same_section_plays_fill(void)
{
    seq_status_t st;
    reset(demo_song());
    seq_engine_request_start();
    run(10);
    seq_engine_request_section(0);              /* A again: fill-in, then A from the top */
    run(BAR - 9u);
    seq_engine_status(&st);
    CHECK(st.section == 2 && st.fill_target == 0, "same section -> its fill");
    stop();
}

static void test_stop_during_fill(void)
{
    seq_status_t st;
    reset(demo_song());
    seq_engine_request_start();
    run(10);
    seq_engine_request_section(1);
    run(BAR + 50u);                             /* inside FILL B */
    stop();
    seq_engine_status(&st);
    CHECK(!st.running && st.section == 1 && !st.in_fill, "stop in fill -> start section = target");
    seq_engine_request_start();
    run(1);
    seq_engine_status(&st);
    CHECK(st.section == 1 && !st.in_fill, "restart plays B, no fill");
    stop();
    int c, a, b;
    parse(0, &c, &a, &b);
    CHECK(a == 2 && b == 2, "two starts and stops");
}

static void test_mute(void)
{
    reset(demo_song());
    seq_engine_set_mute(2, true);
    seq_engine_request_start();
    run(2u * BAR);
    seq_engine_set_mute(2, false);
    run(2u * BAR);
    stop();
    int c, a, b;
    parse(0, &c, &a, &b);
    CHECK(count_on(9, 0, 2u * BAR, -1) == 0, "muted drums silent");
    CHECK(count_on(9, 2u * BAR, 4u * BAR, -1) == 28, "unmuted drums play");
}

static void test_channel_port_truncate(void)
{
    /* status 0x93 (ch4) in the clip, part on ch6 / OUT-B; second note lies
     * beyond the 1-bar section and must never sound (FR-016). */
    static const seq_event_t ev[] = {
        { 0, STEP, 0x93, 60, 100 }, { 0, 0, 0xB3, 7, 90 }, { 0, 0, 0xC3, 5, 0 },
        { BAR + 0, STEP, 0x93, 62, 100 },
    };
    static const seq_clip_t clip = { ev, 4, 2u * BAR };
    static seq_section_t sec[1];
    static seq_song_t s;
    memset(&s, 0, sizeof s);
    sec[0].name = "T"; sec[0].pattern[0] = &clip; sec[0].bars = 1; sec[0].fill = SEQ_NONE;
    s.parts[0].port = SEQ_PORT_OUT_B; s.parts[0].channel = 5;
    s.part_count = 1; s.sections = sec; s.section_count = 1; s.meter_num = 4; s.meter_den = 4;
    reset(&s);
    seq_engine_request_start();
    run(3u * BAR);
    stop();
    int c, a, b;
    parse(1, &c, &a, &b);
    CHECK(count_on(5, 0, 3u * BAR, 60) == 3, "note on ch6 / OUT-B every bar");
    CHECK(count_on(5, 0, 3u * BAR, 62) == 0, "note beyond section length never plays");
    CHECK(count_on(3, 0, 3u * BAR, -1) == 0, "clip channel ignored");
    int cc = 0, pc = 0;
    for (int i = 0; i < nmsgs; i++) { if (msgs[i].s == 0xB5) cc++; if (msgs[i].s == 0xC5) pc++; }
    CHECK(cc == 3 && pc == 3, "CC/PC remapped to ch6: %d %d", cc, pc);
    parse(0, &c, &a, &b);
    CHECK(nmsgs == 0, "nothing but realtime on OUT-A");

    /* 3/4 meter: bar = 3 beats */
    s.meter_num = 3;
    CHECK(seq_song_bar_ticks(&s) == 3u * SEQ_PPQN, "3/4 bar ticks");
    s.meter_num = 6; s.meter_den = 8;
    CHECK(seq_song_bar_ticks(&s) == 3u * SEQ_PPQN, "6/8 bar ticks");
}

static void test_click(void)
{
    seq_click_t c;
    reset(demo_song());
    seq_engine_get_click(&c);
    CHECK(!c.enabled, "metronome off by default");
    CHECK(c.outputs == (SEQ_CLICK_OUT_MIDI | SEQ_CLICK_OUT_AUDIO), "both outputs by default");
    audio_clicks = audio_accents = 0;
    for (uint8_t p = 0; p < DEMO_PART_COUNT; p++) seq_engine_set_mute(p, true);
    c.enabled = true;
    seq_engine_set_click(&c);
    seq_engine_request_start();
    run(2u * BAR);
    c.enabled = false;
    seq_engine_set_click(&c);                   /* while playing */
    run(BAR);
    stop();
    int cl, a, b;
    parse(0, &cl, &a, &b);
    CHECK(count_on(9, 0, 2u * BAR, 76) == 2, "accent on each bar: %d", count_on(9, 0, 2u * BAR, 76));
    CHECK(count_on(9, 0, 2u * BAR, 77) == 6, "other beats: %d", count_on(9, 0, 2u * BAR, 77));
    CHECK(count_on(9, SEQ_PPQN, SEQ_PPQN + 1u, 77) == 1, "beat 2 exactly on tick %u", SEQ_PPQN);
    CHECK(count_on(9, 2u * BAR, 3u * BAR, -1) == 0, "off while playing");
    CHECK(count_on(0, 0, 3u * BAR, -1) == 0, "parts muted, click still plays");

    CHECK(audio_clicks == 8 && audio_accents == 2, "device clicks %d/%d", audio_clicks, audio_accents);

    /* outputs: device only -> no MIDI notes; MIDI only -> no device clicks */
    reset(demo_song());
    for (uint8_t p = 0; p < DEMO_PART_COUNT; p++) seq_engine_set_mute(p, true);
    seq_engine_get_click(&c);
    c.enabled = true;
    c.outputs = SEQ_CLICK_OUT_AUDIO;
    seq_engine_set_click(&c);
    audio_clicks = audio_accents = 0;
    seq_engine_request_start();
    run(BAR);
    c.outputs = SEQ_CLICK_OUT_MIDI;
    seq_engine_set_click(&c);
    run(BAR);
    stop();
    parse(0, &cl, &a, &b);
    CHECK(audio_clicks == 4 && audio_accents == 1, "device only, bar 1: %d", audio_clicks);
    CHECK(count_on(9, 0, BAR, -1) == 0, "no MIDI click when output = device");
    CHECK(count_on(9, BAR, 2u * BAR, -1) == 4, "MIDI click when output = MIDI");
    c.outputs = SEQ_CLICK_OUT_MIDI | SEQ_CLICK_OUT_AUDIO;

    /* follows section switches and fills: still one accent per bar */
    reset(demo_song());
    c.enabled = true;
    seq_engine_set_click(&c);
    for (uint8_t p = 0; p < DEMO_PART_COUNT; p++) seq_engine_set_mute(p, true);
    seq_engine_request_start();
    run(300);
    seq_engine_request_section(1);
    run(4u * BAR - 300u);
    stop();
    parse(0, &cl, &a, &b);
    CHECK(count_on(9, 0, 4u * BAR, 76) == 4 && count_on(9, 0, 4u * BAR, 77) == 12, "click across fill");
}

static void test_ctl_map(void)
{
    ctl_cmd_t c;
    /* keyboard */
    CHECK(ctl_from_hid_key(0x2C, 0, &c) && c.action == CTL_START_STOP, "space");
    CHECK(ctl_from_hid_key(0x3A, 0, &c) && c.action == CTL_SECTION && c.value == 0, "F1");
    CHECK(ctl_from_hid_key(0x45, 0, &c) && c.action == CTL_SECTION && c.value == 11, "F12");
    CHECK(ctl_from_hid_key(0x1E, 0, &c) && c.action == CTL_MUTE_TOGGLE && c.value == 0, "1");
    CHECK(ctl_from_hid_key(0x27, 0, &c) && c.action == CTL_MUTE_TOGGLE && c.value == 9, "0");
    CHECK(ctl_from_hid_key(0x52, 0, &c) && c.action == CTL_TEMPO_DELTA && c.value == 100, "up");
    CHECK(ctl_from_hid_key(0x51, 0x20, &c) && c.action == CTL_TEMPO_DELTA && c.value == -1000, "shift down");
    CHECK(!ctl_from_hid_key(0x04, 0, &c) && c.action == CTL_NONE, "A unmapped");
    /* nanoKONTROL2 */
    CHECK(ctl_from_midi(0xB0, 41, 127, &c) && c.action == CTL_START, "play");
    CHECK(!ctl_from_midi(0xB0, 41, 0, &c), "play release ignored");
    CHECK(ctl_from_midi(0xB5, 42, 127, &c) && c.action == CTL_STOP, "stop, any channel");
    CHECK(ctl_from_midi(0xB0, 33, 127, &c) && c.action == CTL_SECTION && c.value == 1, "S2");
    CHECK(ctl_from_midi(0xB0, 71, 127, &c) && c.action == CTL_SECTION && c.value == 15, "R8");
    CHECK(ctl_from_midi(0xB0, 55, 127, &c) && c.action == CTL_MUTE_TOGGLE && c.value == 7, "M8");
    CHECK(ctl_from_midi(0xB0, 16, 0, &c) && c.action == CTL_TEMPO_SET && c.value == 6000, "knob min");
    CHECK(ctl_from_midi(0xB0, 16, 127, &c) && c.value == 18700, "knob max");
    CHECK(!ctl_from_midi(0x90, 41, 127, &c), "note on is not a control");
    CHECK(!ctl_from_midi(0xB0, 1, 127, &c), "fader unmapped");
    /* original nanoKONTROL */
    CHECK(ctl_midi_map_for_usb(0x0944, 0x0117) == CTL_MIDI_NANOKONTROL2, "PID nanoKONTROL2");
    CHECK(ctl_midi_map_for_usb(0x0944, 0x0104) == CTL_MIDI_NANOKONTROL, "other Korg PID");
    CHECK(ctl_midi_map_for_usb(0x1234, 0x0001) == CTL_MIDI_NANOKONTROL2, "not Korg");
    ctl_set_midi_map(CTL_MIDI_NANOKONTROL);
    CHECK(ctl_from_midi(0xB0, 45, 127, &c) && c.action == CTL_START, "v1 play");
    CHECK(ctl_from_midi(0xB0, 46, 127, &c) && c.action == CTL_STOP, "v1 stop");
    CHECK(ctl_from_midi(0xB0, 47, 127, &c) && c.action == CTL_SECTION_PREV, "v1 rew");
    CHECK(ctl_from_midi(0xB0, 48, 127, &c) && c.action == CTL_SECTION_NEXT, "v1 ff");
    CHECK(ctl_from_midi(0xB0, 49, 127, &c) && c.action == CTL_CLICK_TOGGLE, "v1 loop");
    CHECK(ctl_from_midi(0xB0, 23, 127, &c) && c.action == CTL_SECTION && c.value == 0, "v1 upper 1");
    CHECK(ctl_from_midi(0xB0, 41, 127, &c) && c.action == CTL_MUTE_TOGGLE && c.value == 8, "v1 lower 9");
    CHECK(ctl_from_midi(0xB0, 14, 64, &c) && c.action == CTL_TEMPO_SET && c.value == 12400, "v1 knob 1");
    CHECK(!ctl_from_midi(0xB0, 16, 64, &c), "v1: CC16 unmapped");
    ctl_set_midi_map(CTL_MIDI_NANOKONTROL2);
}

int main(void)
{
    test_tempo();
    test_validate();
    test_section_a();
    test_switch_bar();
    test_switch_end();
    test_last_request_wins();
    test_same_section_plays_fill();
    test_stop_during_fill();
    test_mute();
    test_channel_port_truncate();
    test_click();
    test_ctl_map();
    printf(failures ? "%d FAILURE(S)\n" : "ALL TESTS PASSED\n", failures);
    return failures ? 1 : 0;
}
