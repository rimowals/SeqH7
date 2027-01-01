/*
 * host_test.c - runs the core on a PC with a fake transmitter and checks it
 * against the spec (v0.2): FR-016, FR-018, FR-021..FR-025.
 * Build: gcc -std=c99 -Wall -Wextra -I../core/inc ../core/src/seq_engine.c
 *        ../core/src/seq_model.c ../core/src/midi_out.c ../core/src/midi_route.c ../core/src/demo_pattern.c
 *        ../core/src/ctl_map.c ../core/src/project.c ../core/src/song_edit.c ../core/src/harmony.c
 *        host_test.c -o host_test
 */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "seq_engine.h"
#include "midi_out.h"
#include "midi_route.h"
#include "demo_pattern.h"
#include "seq_config.h"
#include "ctl_map.h"
#include "seq_record.h"
#include "midi_in.h"
#include "clip_job.h"
#include "project.h"
#include "song_edit.h"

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
    route_init();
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

    /* one to try: while stopped, also when it is off; the note ends by itself, never while playing */
    reset(demo_song());
    c.enabled = false;
    seq_engine_set_click(&c);
    audio_clicks = audio_accents = 0;
    seq_engine_test_click(true);
    run(BAR);
    seq_engine_test_click(false); run(10); seq_engine_test_click(false); run(BAR);
    parse(0, &cl, &a, &b);
    CHECK(count_on(9, 0, 3u * BAR, 76) == 1 && count_on(9, 0, 3u * BAR, 77) == 2 && a == b, "tried: %d notes, %d end", a, b);
    CHECK(audio_clicks == 3 && audio_accents == 1, "tried on the device: %d/%d", audio_clicks, audio_accents);
    seq_engine_request_start(); run(10); seq_engine_test_click(true); run(BAR); stop(); run(BAR);
    CHECK(audio_clicks == 3, "not while playing");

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

/* UX stage 1a: names, slots, cancel, fill on demand, time to the change */
static void test_slots(void)
{
    const seq_song_t *d = demo_song();
    CHECK(seq_section_is_fill(d, 2) && seq_section_is_fill(d, 3) && !seq_section_is_fill(d, 0), "fills found");
    CHECK(seq_slot_count(d) == 2, "2 sections without fills");
    CHECK(seq_slot_section(d, 1) == 1 && seq_slot_section(d, 2) == SEQ_NONE, "slot -> section");
    CHECK(seq_section_slot(d, 1) == 1 && seq_section_slot(d, 2) == SEQ_NONE, "section -> slot");
    CHECK(strcmp(seq_part_name(d, 2), "Drums") == 0 && seq_part_name(d, 20)[0] == 0, "part names");
    CHECK(strcmp(seq_section_name(d, 1), "B") == 0 && seq_section_name(d, 99)[0] == 0, "section names");

    /* a fill in the middle of the list does not use up a slot */
    seq_section_t secs[4];
    seq_song_t s = *d;
    memcpy(secs, d->sections, sizeof secs);
    secs[0].fill = 1; secs[1].fill = SEQ_NONE; secs[2].fill = SEQ_NONE; secs[3].fill = SEQ_NONE;
    s.sections = secs;
    CHECK(seq_slot_count(&s) == 3 && seq_slot_section(&s, 1) == 2 && seq_section_slot(&s, 3) == 2, "fill in the middle");
}

static void test_cancel(void)
{
    seq_status_t st;
    seq_change_t ch;
    reset(demo_song());
    seq_engine_request_start();
    run(100);
    CHECK(!seq_engine_change(&ch), "nothing waits");
    seq_engine_request_section(1);
    run(10);
    CHECK(seq_engine_change(&ch) && ch.target == 1, "B waits");
    seq_engine_cancel_request();
    run(1);
    CHECK(!seq_engine_change(&ch), "cancelled");
    run(2u * BAR);
    seq_engine_status(&st);
    CHECK(st.section == 0 && !st.in_fill, "A goes on after cancel");

    /* cancel while the fill plays: it leads back to the old section */
    seq_engine_request_section(1);
    run(BAR);
    seq_engine_status(&st);
    CHECK(st.in_fill && st.fill_target == 1 && st.fill_from == 0, "in FILL B");
    seq_engine_cancel_request();
    run(BAR);
    seq_engine_status(&st);
    CHECK(st.section == 0 && !st.in_fill, "back to A after a cancelled fill (sec %u)", st.section);

    /* request and cancel within one tick: the last one wins */
    seq_engine_request_section(1);
    seq_engine_cancel_request();
    run(2u * BAR);
    seq_engine_status(&st);
    CHECK(st.section == 0, "request + cancel");
    stop();
    int c, a, b;
    parse(0, &c, &a, &b);
}

static void test_fill_on_demand(void)
{
    seq_status_t st;
    seq_change_t ch;
    reset(demo_song());
    seq_engine_request_fill();                  /* stopped: ignored */
    seq_engine_request_start();
    run(100);
    seq_engine_status(&st);
    CHECK(st.pending == SEQ_NONE, "fill request while stopped is ignored");
    seq_engine_request_section(1);
    run(5);
    seq_engine_request_fill();                  /* replaces the request for B */
    run(1);
    CHECK(seq_engine_change(&ch) && ch.target == 0 && ch.fill == 2 && ch.change_pos == BAR && ch.target_pos == 2u * BAR,
          "fill of A waits");
    run(BAR - 105u);
    seq_engine_status(&st);
    CHECK(st.in_fill && st.section == 2 && st.fill_target == 0, "FILL A plays at the bar line");
    seq_engine_request_fill();                  /* during a fill: ignored */
    run(BAR);
    seq_engine_status(&st);
    CHECK(st.section == 0 && !st.in_fill && st.pending == SEQ_NONE, "back in A");

    /* a section without a fill-in: nothing happens */
    seq_section_t secs[4];
    seq_song_t s = *demo_song();
    memcpy(secs, s.sections, sizeof secs);
    secs[0].fill = SEQ_NONE;
    s.sections = secs;
    stop();
    reset(&s);
    seq_engine_request_start();
    run(10);
    seq_engine_request_fill();
    run(10);
    CHECK(!seq_engine_change(&ch), "no fill-in, no request");
    stop();
}

static void test_time_to_change(void)
{
    seq_change_t ch, pv;
    seq_status_t st;
    reset(demo_song());
    CHECK(!seq_engine_preview(1, &pv), "no preview while stopped");
    seq_engine_set_switch_mode(SEQ_SWITCH_BAR);
    seq_engine_request_start();
    run(BAR / 4u + 1u);                         /* tick 480 played = 1.2 */
    CHECK(seq_engine_preview(1, &pv) && pv.target == 1 && pv.fill == 3, "preview B");
    seq_engine_request_section(1);
    run(1);
    CHECK(seq_engine_change(&ch) && ch.change_pos == pv.change_pos && ch.target_pos == pv.target_pos, "preview was right");
    CHECK(ch.change_pos == BAR && ch.target_pos == 2u * BAR, "fill at bar 2, B at bar 3");
    CHECK(ch.beats_left == 3, "beat 2 of 4: 3 beats left, got %u", ch.beats_left);
    run(2u * SEQ_PPQN - 1u);                    /* first tick of beat 4 played */
    CHECK(seq_engine_change(&ch) && ch.beats_left == 1 && ch.ticks_left == SEQ_PPQN, "last beat: %u", ch.beats_left);
    run(SEQ_PPQN);                              /* first tick of the fill */
    seq_engine_status(&st);
    CHECK(st.in_fill && seq_engine_change(&ch) && ch.target == 1 && ch.fill == SEQ_NONE &&
          ch.beats_left == 4 && ch.target_pos == 2u * BAR, "in the fill: 4 beats to B");
    run(BAR);
    CHECK(!seq_engine_change(&ch), "B plays, nothing waits");

    /* END mode: counted to the end of the section; B is 2 bars long */
    seq_engine_set_switch_mode(SEQ_SWITCH_END);
    seq_engine_request_section(0);
    run(1);
    CHECK(seq_engine_change(&ch) && ch.change_pos == 4u * BAR && ch.beats_left == 8, "END: %u beats", ch.beats_left);
    stop();
    CHECK(!seq_engine_change(&ch), "stopped: nothing waits");
}

static void test_mute_now(void)
{
    static const seq_event_t ev[] = { { 0, 2u * BAR, 0x90, 60, 100 }, { STEP, 0, 0xB0, 7, 90 } };
    static const seq_clip_t clip = { ev, 2, 2u * BAR };
    static seq_section_t sec[1];
    static seq_song_t s;
    memset(&s, 0, sizeof s);
    sec[0].pattern[0] = &clip; sec[0].bars = 2; sec[0].fill = SEQ_NONE;
    s.part_count = 1; s.sections = sec; s.section_count = 1; s.meter_num = 4; s.meter_den = 4;
    reset(&s);
    seq_engine_request_start();
    run(50);
    seq_engine_set_mute(0, true);
    run(200);
    int off = 0, cc = 0;
    for (uint32_t i = 0; i + 2 < wire_len[0]; i++) {
        if (wire[0][i].b == 0x80 && wire[0][i + 1].b == 60) { off++; CHECK(wire[0][i].tick == 50, "off at tick %u", wire[0][i].tick); }
        if (wire[0][i].b == 0xB0 && wire[0][i + 1].b == 7) cc++;
    }
    CHECK(off == 1, "mute cuts the sounding note");
    CHECK(cc == 1, "controllers of a muted part are still sent");
    stop();
    int c, a, b;
    parse(0, &c, &a, &b);
}

/* What the song sets on a channel is known, and a locked part keeps its volume. */
static void test_mix(void)
{
    static const seq_event_t ev[] = { { 0, 0, 0xB0, 7, 50 }, { 0, 0, 0xB0, 10, 20 }, { 0, 0, 0xB0, 91, 30 }, { 0, 0, 0xB0, 93, 40 }, { 0, 0, 0xB0, 1, 9 },
                                      { STEP, 0, 0xB0, 7, 60 }, { 2u * STEP, 0, 0xB0, 7, 100 } };
    static const seq_clip_t clip = { ev, 7, BAR };
    static seq_section_t sec[1];
    static seq_song_t s, moved;
#define MIX(p) seq_engine_mix(p, SEQ_MIX_VOLUME), seq_engine_mix(p, SEQ_MIX_PAN), seq_engine_mix(p, SEQ_MIX_REVERB), seq_engine_mix(p, SEQ_MIX_CHORUS)
#define MIXED(p, a, b, c, d) do { const uint8_t g_[4] = { MIX(p) }; CHECK(g_[0] == a && g_[1] == b && g_[2] == c && g_[3] == d, "part %d: %u %u %u %u", p, g_[0], g_[1], g_[2], g_[3]); } while (0)
    memset(&s, 0, sizeof s);
    sec[0].pattern[0] = &clip; sec[0].bars = 1; sec[0].fill = SEQ_NONE;
    s.part_count = 3; s.sections = sec; s.section_count = 1; s.meter_num = 4; s.meter_den = 4;
    s.parts[0].volume = 101; s.parts[1].channel = 1; s.parts[2].volume = 81;        /* the third one is on the channel of the first */
    reset(&s);
    seq_engine_request_start();
    run(10); MIXED(0, 51, 21, 31, 41); MIXED(1, 0, 0, 0, 0); MIXED(2, 51, 21, 31, 41);
    run(STEP); MIXED(0, 61, 21, 31, 41);
    run(STEP); MIXED(0, 0, 21, 31, 41); MIXED(2, 101, 21, 31, 41);                  /* its own value again */
    /* sent by the program */
    CHECK(seq_engine_send_cc(0, 0, 7, 80), "queued"); run(5); MIXED(0, 81, 21, 31, 41); MIXED(2, 0, 21, 31, 41);
    seq_engine_mix_own(0, SEQ_MIX_PAN); MIXED(0, 81, 0, 31, 41);
    /* the parts change places */
    uint8_t map[SEQ_MAX_SECTIONS], parts[SEQ_MAX_PARTS];
    for (uint8_t i = 0; i < SEQ_MAX_SECTIONS; i++) map[i] = i;
    for (uint8_t i = 0; i < SEQ_MAX_PARTS; i++) parts[i] = i == 0u ? 1u : i == 1u ? 0u : i;
    moved = s; moved.parts[0] = s.parts[1]; moved.parts[1] = s.parts[0];
    seq_engine_change_song(&moved, map, parts); run(1); MIXED(1, 81, 0, 31, 41); MIXED(0, 0, 0, 0, 0);
    stop();

    /* locked: also when another part of the channel is; everything else goes on */
    for (int k = 0; k < 3; k += 2) {
        s.parts[0].lock = k == 0; s.parts[2].lock = k == 2;
        reset(&s);
        seq_engine_request_start(); run(3u * BAR + 20u); MIXED(0, 0, 21, 31, 41);
        const seq_hand_t h[SEQ_HANDS] = { { 1, true, 0, 0, 127 } };
        seq_engine_hands(h);
        seq_engine_input(0, 0xB0, 7, 33); seq_engine_input(0, 0xB0, 10, 99); run(3); MIXED(0, 0, 100, 31, 41);
        int volume = 0, others = 0;
        for (uint32_t i = 0; i + 2 < wire_len[0]; i++) if (wire[0][i].b == 0xB0) { if (wire[0][i + 1].b == 7) volume++; else others++; }
        CHECK(volume == 0 && others >= 12, "locked: %d times volume, %d others", volume, others);
        CHECK(seq_engine_send_cc(0, 0, 7, 70), "the fader"); run(5); MIXED(0, 71, 100, 31, 41);
        stop();
    }
    s.parts[2].lock = false;
#undef MIXED
#undef MIX
}

/* Only the parts on solo play, also muted ones; the mutes are there again afterwards. */
static void test_solo(void)
{
    static const seq_event_t ev[] = { { 0, BAR, 0x90, 60, 100 }, { STEP, 10, 0x90, 64, 100 }, { STEP, 0, 0xB0, 11, 90 } };
    static const seq_clip_t clip = { ev, 3, BAR };
    static seq_section_t sec[1];
    static seq_song_t s, moved;
    memset(&s, 0, sizeof s);
    s.part_count = 3; s.sections = sec; s.section_count = 1; s.meter_num = 4; s.meter_den = 4;
    sec[0].bars = 1; sec[0].fill = SEQ_NONE;
    for (uint8_t p = 0; p < 3; p++) { sec[0].pattern[p] = &clip; s.parts[p].channel = p; }
    s.parts[1].mute = true;
    reset(&s);
    int c, a, b;
#define PLAYED(from, to, x, y, z) do { parse(0, &c, &a, &b); CHECK(count_on(0, from, to, 64) == x && count_on(1, from, to, 64) == y && count_on(2, from, to, 64) == z, \
        "from %d: %d %d %d", (int)(from), count_on(0, from, to, 64), count_on(1, from, to, 64), count_on(2, from, to, 64)); } while (0)
    seq_engine_request_start();
    run(BAR + 5u);
    CHECK(seq_engine_silent(1) && !seq_engine_silent(0) && !seq_engine_any_solo(), "no solo: the mute");
    seq_engine_set_solo(1, true);
    CHECK(!seq_engine_silent(1) && seq_engine_silent(0) && seq_engine_muted(1) && !seq_engine_muted(0), "solo is over the mute");
    run(3);
    int off = 0, cc = 0;
    for (uint32_t i = 0; i + 1 < wire_len[0]; i++) if ((wire[0][i].b == 0x80 || wire[0][i].b == 0x82) && wire[0][i + 1].b == 60 && wire[0][i].tick >= BAR + 5u) off++;
    CHECK(off == 2, "the others end at once: %d", off);
    run(BAR - 8u);
    seq_engine_set_solo(2, true); run(BAR);
    seq_engine_set_solo(1, false); run(BAR);
    /* parts change places: 2 -> 0 */
    uint8_t map[SEQ_MAX_SECTIONS], parts[SEQ_MAX_PARTS];
    for (uint8_t i = 0; i < SEQ_MAX_SECTIONS; i++) map[i] = i;
    for (uint8_t i = 0; i < SEQ_MAX_PARTS; i++) parts[i] = i == 0u ? 2u : i == 2u ? 0u : i;
    moved = s; moved.parts[0] = s.parts[2]; moved.parts[2] = s.parts[0];
    seq_engine_change_song(&moved, map, parts); run(1);
    CHECK(seq_engine_solo(0) && !seq_engine_solo(2) && !seq_engine_silent(0) && seq_engine_silent(2), "goes with its part");
    seq_engine_set_solo(0, false); run(BAR - 1u);
    stop();
    PLAYED(0, BAR, 1, 0, 1); PLAYED(BAR, 2u * BAR, 0, 1, 0); PLAYED(2u * BAR, 3u * BAR, 0, 1, 1); PLAYED(3u * BAR, 4u * BAR, 0, 0, 1); PLAYED(4u * BAR, 5u * BAR, 1, 0, 1);
    for (int i = 0; i < nmsgs; i++) if ((msgs[i].s & 0xF0) == 0xB0 && msgs[i].d1 == 11) cc++;
    CHECK(cc == 15, "controllers go on: %d", cc);
    seq_engine_set_solo(1, true);
    CHECK(seq_engine_set_song(&s) && !seq_engine_any_solo() && seq_engine_muted(1), "another song: no solo");
#undef PLAYED
}

static void test_panic(void)
{
    reset(demo_song());
    seq_engine_request_start();
    run(5);
    seq_engine_request_panic();
    run(1);
    CHECK(seq_engine_running(), "panic does not stop the song");
    run(50);
    stop();
    seq_engine_request_panic();                 /* works while stopped */
    run(1);
    int c, a, b, n[SEQ_MIDI_PORTS] = { 0 };
    for (uint8_t p = 0; p < 2u; p++) {
        parse(p, &c, &a, &b);
        for (int i = 0; i < nmsgs; i++) if ((msgs[i].s & 0xF0) == 0xB0 && msgs[i].d1 == 123) n[p]++;
        CHECK(n[p] == 32, "all notes off on 16 channels, twice: %d", n[p]);
        int whole = 0;
        for (int i = 2; i < nmsgs; i++) if (msgs[i].d1 == 123 && (msgs[i].s & 0xF0) == 0xB0) whole += msgs[i - 1].s == msgs[i].s && msgs[i - 1].d1 == 120 && msgs[i - 1].d2 == 0 && msgs[i - 2].s == msgs[i].s && msgs[i - 2].d1 == 64 && msgs[i - 2].d2 == 0;
        CHECK(whole == 32, "the pedal up and all sound off before it: %d", whole);
        CHECK(midi_out_dropped(p) == 0, "panic fits in the buffer");
    }
}

static bool key(uint8_t usage, uint8_t mods, ctl_action_t a, int v)
{
    ctl_cmd_t c;
    return ctl_from_hid_key(usage, mods, &c) && c.action == a && c.value == v;
}
static bool cc(uint8_t d1, uint8_t d2, uint32_t ms, ctl_action_t a, int v)
{
    ctl_cmd_t c;
    return ctl_from_midi(0xB0, d1, d2, ms, &c) && c.action == a && c.value == v;
}

static ctl_oxygen_t ox(uint8_t cable, uint8_t s, uint8_t d1, uint8_t d2, uint32_t ms, ctl_cmd_t *c)
{
    const uint8_t p[4] = { (uint8_t)(cable << 4 | s >> 4), s, d1, d2 };
    return ctl_from_oxygen(p, ms, c);
}
#define OX(cable, s, d1, d2, a, v) do { t += 1000u; ctl_oxygen_t r = ox(cable, s, d1, d2, t, &c); \
    CHECK(r == CTL_OX_COMMAND && c.action == (a) && c.value == (v), "oxygen %02X %u: %d %s", s, d1, r, ctl_action_name(c.action)); } while (0)

static void test_oxygen(void)
{
    ctl_cmd_t c;
    uint32_t t = 0;
    /* the keys stay keys, also with the notes of the pads and of Mackie */
    CHECK(ox(0, 0x90, 36, 90, t, &c) == CTL_OX_KEYS && ox(0, 0x80, 94, 0, t, &c) == CTL_OX_KEYS && ox(0, 0x90, 94, 90, t, &c) == CTL_OX_KEYS, "keys");
    CHECK(ox(0, 0xB0, 1, 127, t, &c) == CTL_OX_KEYS && ox(0, 0xB0, 64, 127, t, &c) == CTL_OX_KEYS && ox(0, 0xE0, 0, 70, t, &c) == CTL_OX_KEYS && ox(0, 0xB0, 20, 5, t, &c) == CTL_OX_KEYS, "wheels, pedal, knobs");
    /* transport */
    OX(2, 0x90, 94, 127, CTL_START, 0); OX(2, 0x90, 93, 127, CTL_STOP, 0); OX(2, 0x90, 95, 127, CTL_RECORD, 0);
    OX(2, 0x90, 91, 127, CTL_SECTION_PREV, 0); OX(2, 0x90, 92, 127, CTL_SECTION_NEXT, 0); OX(2, 0x90, 47, 127, CTL_SECTION_BANK, 1);
    CHECK(ox(2, 0x90, 94, 0, t, &c) == CTL_OX_IGNORE && ox(2, 0x80, 94, 0, t, &c) == CTL_OX_IGNORE, "let go");
    OX(2, 0xBF, 115, 127, CTL_START, 0); OX(2, 0xBF, 114, 127, CTL_STOP, 0); OX(2, 0xBF, 116, 127, CTL_RECORD, 0);
    CHECK(ox(2, 0xBF, 115, 0, t, &c) == CTL_OX_IGNORE, "CC let go");
    OX(2, 0xB0, 118, 127, CTL_START, 0); OX(2, 0xB0, 117, 127, CTL_STOP, 0);
    CHECK(ox(0, 0xFC, 0, 0, t + 10, &c) == CTL_OX_IGNORE, "the same STOP on port 1");
    OX(0, 0xFA, 0, 0, CTL_START, 0); OX(0, 0xFC, 0, 0, CTL_STOP, 0);
    CHECK(ox(0, 0xF8, 0, 0, t, &c) == CTL_OX_IGNORE, "clock");
    static const uint8_t mmc[2][4] = { { 0x04, 0xF0, 0x7F, 0x7F }, { 0x07, 0x06, 0x02, 0xF7 } };
    CHECK(ctl_from_oxygen(mmc[0], t + 2000, &c) == CTL_OX_IGNORE && ctl_from_oxygen(mmc[1], t + 2000, &c) == CTL_OX_COMMAND && c.action == CTL_START, "MMC play");
    CHECK(ctl_from_oxygen(mmc[1], t + 4000, &c) == CTL_OX_IGNORE, "not MMC");
    CHECK(ox(2, 0x99, 60, 100, t, &c) == CTL_OX_IGNORE && ox(2, 0xB0, 16, 1, t, &c) == CTL_OX_IGNORE, "the rest of port 3 never sounds");
    CHECK(ox(0, 0x99, 36, 100, t, &c) == CTL_OX_KEYS, "pads play until they are taught");
}

static void test_ctl_map(void)
{
    ctl_cmd_t c;
    /* keyboard */
    CHECK(key(0x2C, 0, CTL_START_STOP, 0), "space");
    CHECK(key(0x2C, 0x01, CTL_PANIC, 0) && key(0x2C, 0x10, CTL_PANIC, 0), "Ctrl+Space, both Ctrl keys");
    CHECK(key(0x3A, 0, CTL_SECTION, 0) && key(0x41, 0, CTL_SECTION, 7), "F1, F8");
    CHECK(key(0x42, 0, CTL_SECTION_BANK, -1) && key(0x43, 0, CTL_SECTION_BANK, 1), "F9, F10");
    CHECK(key(0x44, 0, CTL_FILL, 0) && key(0x45, 0, CTL_TAB, 0), "F11, F12");
    CHECK(key(0x1E, 0, CTL_MUTE_TOGGLE, 0) && key(0x25, 0, CTL_MUTE_TOGGLE, 7), "1, 8");
    CHECK(key(0x26, 0, CTL_PART_BANK, -1) && key(0x27, 0, CTL_PART_BANK, 1), "9, 0");
    CHECK(key(0x4B, 0, CTL_PAGE, -1) && key(0x4E, 0, CTL_PAGE, 1), "PgUp, PgDn");
    CHECK(key(0x4A, 0, CTL_FIRST, 0) && key(0x4D, 0, CTL_LAST, 0), "Home, End");
    CHECK(key(0x2F, 0, CTL_PARAM, -1) && key(0x30, 0, CTL_PARAM, 1) && key(0x49, 0, CTL_INSERT, 0) && key(0x10, 0, CTL_MENU, 0), "[ ] Insert M");
    CHECK(key(0x1D, 0x01, CTL_UNDO, 0) && key(0x1C, 0x01, CTL_REDO, 0) && key(0x06, 0x01, CTL_COPY, 0) &&
          key(0x1B, 0x01, CTL_CUT, 0) && key(0x19, 0x01, CTL_PASTE, 0), "Ctrl+Z Y C X V");
    CHECK(key(0x1E, 0x01, CTL_TAB, 0) && key(0x23, 0x01, CTL_TAB, 5), "Ctrl+1, Ctrl+6");
    CHECK(!ctl_from_hid_key(0x24, 0x01, &c), "Ctrl+7 unmapped");
    CHECK(key(0x52, 0, CTL_UP, 100) && key(0x51, 0x20, CTL_DOWN, -1000), "up, shift down");
    CHECK(key(0x2E, 0x01, CTL_VALUE_DELTA, 1) && key(0x56, 0, CTL_VALUE_DELTA, -100), "Ctrl+plus, keypad minus");
    CHECK(key(0x50, 0, CTL_LEFT, 0) && key(0x4F, 0, CTL_RIGHT, 0), "left, right");
    CHECK(key(0x4C, 0, CTL_DELETE, 0) && key(0x28, 0, CTL_ENTER, 0) && key(0x16, 0x01, CTL_SAVE, 0), "Delete, Enter, Ctrl+S");
    CHECK(key(0x29, 0, CTL_BACK, 0), "Esc = back, not stop");
    CHECK(key(0x17, 0, CTL_SWITCH_MODE, 0) && key(0x0E, 0, CTL_CLICK_TOGGLE, 0) && key(0x0F, 0, CTL_CLICK_OUTPUT, 0) && key(0x06, 0, CTL_CHORDS_TOGGLE, 0), "T, K, L, C");
    CHECK(key(0x1B, 0, CTL_MIXER, 0) && key(0x0C, 0, CTL_INIT, 0), "X, I");
    CHECK(!ctl_from_hid_key(0x04, 0, &c) && c.action == CTL_NONE, "A unmapped");
    /* nanoKONTROL2 */
    ctl_set_midi_map(CTL_MIDI_NANOKONTROL2);
    CHECK(cc(41, 127, 0, CTL_START, 0), "play");
    CHECK(!ctl_from_midi(0xB0, 41, 0, 0, &c) && c.action == CTL_NONE, "play release ignored");
    CHECK(ctl_from_midi(0xB5, 42, 127, 0, &c) && c.action == CTL_STOP, "stop, any channel");
    CHECK(cc(32, 127, 0, CTL_SECTION, 0) && cc(39, 127, 0, CTL_SECTION, 7), "S1, S8");
    CHECK(cc(48, 127, 0, CTL_MUTE_TOGGLE, 0) && cc(55, 127, 0, CTL_MUTE_TOGGLE, 7), "M1, M8");
    CHECK(cc(64, 127, 0, CTL_PART_SELECT, 0) && cc(71, 127, 0, CTL_PART_SELECT, 7) && cc(45, 127, 0, CTL_RECORD, 0), "R1, R8, REC");
    CHECK(cc(58, 127, 0, CTL_PART_BANK, -1) && cc(59, 127, 0, CTL_PART_BANK, 1), "TRACK");
    CHECK(cc(61, 127, 0, CTL_SECTION_BANK, -1) && cc(62, 127, 0, CTL_SECTION_BANK, 1), "MARKER");
    CHECK(cc(46, 127, 0, CTL_SWITCH_MODE, 0), "CYCLE");
    CHECK(!ctl_from_midi(0xB0, 60, 127, 0, &c) && cc(60, 0, 50, CTL_CLICK_TOGGLE, 0), "SET acts on release");
    CHECK(!ctl_from_midi(0xB0, 23, 50, 60, &c) && cc(23, 52, 70, CTL_KNOB, 2), "knob 8 without SET");
    CHECK(!ctl_from_midi(0xB0, 17, 10, 60, &c) && ctl_from_midi(0xB0, 17, 7, 70, &c) && c.action == CTL_KNOB &&
          c.value == -3 && c.index == 1, "knob 2 by difference");
    CHECK(!ctl_from_midi(0xB0, 60, 127, 100, &c) && cc(23, 55, 110, CTL_TEMPO_DELTA, 300), "SET + knob 8: +3 BPM");
    CHECK(!ctl_midi_hold(5000, &c), "holding SET does nothing by itself");
    CHECK(!ctl_from_midi(0xB0, 60, 0, 5000, &c), "SET used with the knob: no metronome on release");
    CHECK(!ctl_from_midi(0x90, 41, 127, 0, &c), "note on is not a control");
    CHECK(cc(0, 0, 0, CTL_FADER, 0) && ctl_from_midi(0xB0, 7, 127, 0, &c) && c.action == CTL_FADER && c.value == 127 && c.index == 7 && !ctl_from_midi(0xB0, 8, 127, 0, &c), "faders 1, 8");
    /* original nanoKONTROL */
    CHECK(ctl_midi_map_for_usb(0x0944, 0x0117) == CTL_MIDI_NANOKONTROL2, "PID nanoKONTROL2");
    ctl_set_midi_map(CTL_MIDI_NANOKONTROL);
    static const uint8_t faders[8] = { 2, 3, 4, 5, 6, 8, 9, 12 };
    for (int i = 0; i < 8; i++) CHECK(ctl_from_midi(0xB0, faders[i], 5, 0, &c) && c.action == CTL_FADER && c.value == 5 && c.index == i, "fader %d of the first model", i + 1);
    CHECK(cc(13, 5, 0, CTL_TEMPO_FADER, 5), "fader 9: tempo");
    ctl_set_midi_map(CTL_MIDI_NANOKONTROL2);
    CHECK(ctl_midi_map_for_usb(0x0944, 0x0104) == CTL_MIDI_NANOKONTROL, "other Korg PID");
    CHECK(ctl_midi_map_for_usb(0x1234, 0x0001) == CTL_MIDI_NANOKONTROL2, "not Korg");
    ctl_set_midi_map(CTL_MIDI_NANOKONTROL);
    CHECK(cc(45, 127, 0, CTL_START, 0) && cc(46, 127, 0, CTL_STOP, 0), "v1 play, stop");
    CHECK(cc(47, 127, 0, CTL_SECTION_PREV, 0) && cc(48, 127, 0, CTL_SECTION_NEXT, 0), "v1 rew, ff");
    CHECK(cc(23, 127, 0, CTL_SECTION, 0) && cc(30, 127, 0, CTL_SECTION, 7), "v1 upper 1, 8");
    CHECK(cc(31, 127, 0, CTL_SECTION_BANK, 1), "v1 upper 9");
    CHECK(cc(33, 127, 0, CTL_MUTE_TOGGLE, 0) && cc(40, 127, 0, CTL_MUTE_TOGGLE, 7), "v1 lower 1, 8");
    CHECK(cc(41, 127, 0, CTL_PART_BANK, 1), "v1 lower 9");
    CHECK(!ctl_from_midi(0xB0, 49, 127, 1000, &c) && !ctl_midi_hold(1500, &c) && cc(49, 0, 1550, CTL_SWITCH_MODE, 0),
          "v1 LOOP short = switch mode on release");
    CHECK(!ctl_from_midi(0xB0, 49, 127, 2000, &c) && ctl_midi_hold(2600, &c) && c.action == CTL_CLICK_TOGGLE,
          "v1 LOOP held 0.6 s = metronome");
    CHECK(!ctl_midi_hold(3000, &c) && !ctl_from_midi(0xB0, 49, 0, 3100, &c), "v1 LOOP: once, nothing on release");
    CHECK(!ctl_from_midi(0xB0, 22, 64, 0, &c), "v1 knob 9: first position only");
    CHECK(cc(22, 66, 0, CTL_TEMPO_DELTA, 200) && cc(22, 65, 0, CTL_TEMPO_DELTA, -100), "v1 knob 9 by difference");
    ctl_set_midi_map(CTL_MIDI_NANOKONTROL);
    CHECK(!ctl_from_midi(0xB0, 22, 10, 0, &c), "reconnected: position forgotten");
    CHECK(cc(13, 127, 0, CTL_TEMPO_FADER, 127), "v1 fader 9");
    CHECK(!ctl_from_midi(0xB0, 14, 64, 0, &c) && cc(14, 65, 0, CTL_KNOB, 1) && c.index == 0, "v1 knob 1");
    ctl_set_midi_map(CTL_MIDI_NANOKONTROL2);
}

/* ---- changes to the song ---- */

static unsigned rnd(unsigned n)
{
    static uint32_t x = 12345u;
    x = x * 1664525u + 1013904223u;
    return (x >> 8) % n;
}

static size_t image(uint8_t *buf, size_t cap)
{
    static const project_settings_t set = { .tempo_x100 = 12000u };
    return project_write(edit_song(), &set, buf, cap);
}

static uint8_t renamed;                 /* the section edit_anything() gave another name, or SEQ_NONE */

static void edit_anything(void)
{
    renamed = SEQ_NONE;
    uint8_t n = edit_song()->section_count, s = (uint8_t)rnd(n);
    uint8_t pc = edit_song()->part_count, p = (uint8_t)rnd(pc);
    seq_part_t v = edit_song()->parts[p];
    seq_tempo_t t = { (uint8_t)rnd(edit_song()->chain_count + 1u), (uint8_t)(1u + rnd(3)), (uint8_t)rnd(4), (uint8_t)rnd(5), (uint16_t)(2000u + rnd(29000)) };
    seq_init_t c = { t.step, t.pass, t.bar, t.beat, p, (uint8_t)rnd(129), (uint8_t)rnd(129), 0, (uint8_t)rnd(129), (uint8_t)rnd(8), 1, 2, (uint8_t)rnd(128), "GS", "Piano" };
    switch (rnd(28)) {
    case 0: edit_set_bars(s, (uint8_t)(1u + rnd(64))); break;
    case 1: edit_set_fill(s, rnd(3) ? (uint8_t)rnd(n) : SEQ_NONE); break;
    case 2: edit_set_is_fill(s, rnd(2) != 0u); break;
    case 3: edit_move(s, (uint8_t)rnd(n)); break;
    case 4: edit_new_section(s); break;
    case 5: edit_new_fill(s); break;
    case 6: edit_duplicate(s); break;
    case 7: case 8: edit_delete(s); break;
    case 9:
        v.port = (uint8_t)rnd(2); v.channel = (uint8_t)rnd(16); v.volume = (uint8_t)rnd(129);
        v.pan = (uint8_t)rnd(129); v.transpose = (int8_t)((int)rnd(97) - 48);
        v.reverb = (uint8_t)rnd(129); v.chorus = (uint8_t)rnd(129); v.sound = (uint8_t)rnd(8); v.msb = (uint8_t)rnd(128);
        v.quantize = (uint16_t)(rnd(2) ? 0u : SEQ_PPQN / (1u + rnd(8))); v.swing = (uint8_t)(rnd(2) ? 0u : 50u + rnd(26));
        v.program = (uint8_t)rnd(128); snprintf(v.list, sizeof v.list, "L%u", rnd(100)); snprintf(v.sound_name, sizeof v.sound_name, "S%u", rnd(9999));
        edit_set_part(p, &v, "part");
        break;
    case 10: if (rnd(2)) edit_set_part_name(p, rnd(2) ? "Bass" : "Pad"); else if (edit_set_section_name(s, rnd(2) ? "Verse" : "A name longer than the room there is for it in a section")) renamed = s; break;
    case 11: edit_new_part(); break;
    case 12: edit_delete_part(p); break;
    case 14: edit_chain_insert((uint8_t)rnd(edit_song()->chain_count + 1u), s, (uint8_t)(1u + rnd(99))); break;
    case 15: edit_chain_delete((uint8_t)rnd(edit_song()->chain_count + 1u)); break;
    case 16: edit_chain_set((uint8_t)rnd(edit_song()->chain_count + 1u), s, (uint8_t)(1u + rnd(99))); break;
    case 17: edit_chain_move((uint8_t)rnd(edit_song()->chain_count + 1u), (uint8_t)rnd(edit_song()->chain_count + 1u)); break;
    case 18: edit_chain_loop(rnd(2) != 0u); break;
    case 19: case 20: case 21: case 22: edit_set_tempo(&t); break;
    case 23: if (edit_song()->tempo_count) { t = edit_song()->tempos[rnd(edit_song()->tempo_count)]; edit_delete_tempo(&t); } break;
    case 24: case 25: case 26: edit_set_init(&c); break;
    case 27: if (edit_song()->init_count) { c = edit_song()->inits[rnd(edit_song()->init_count)]; edit_delete_init(&c); } break;
    default: edit_set_pattern(s, p, rnd(2) ? edit_empty_clip((uint8_t)(1u + rnd(8))) : NULL, "pattern"); break;
    }
}

static void test_edit(void)
{
    enum { CAP = 60000 };
    static uint8_t img[EDIT_UNDO_STEPS + 1u][CAP], now[CAP];
    static size_t  len[EDIT_UNDO_STEPS + 1u];
    void *m = malloc(edit_memory_size());
    edit_init(m);
    edit_load(demo_song());
    CHECK(edit_undo(-1) == NULL && edit_undo(1) == NULL, "nothing to undo after loading");

    /* names follow the sections through every map; undo and redo give back the same file */
    for (int round = 0; round < 400; round++) {
        uint32_t steps = 0;
        char name[SEQ_MAX_SECTIONS][EDIT_NAME_BYTES];
        edit_load(demo_song());
        len[0] = image(img[0], CAP);
        while (steps < EDIT_UNDO_STEPS) {
            const seq_song_t *before = edit_song();
            uint8_t n = before->section_count;
            for (uint8_t i = 0; i < n; i++) strcpy(name[i], seq_section_name(before, i));
            edit_anything();
            if (edit_song() == before) continue;
            steps++;
            const uint8_t *map = edit_map();
            for (uint8_t i = 0; i < n; i++) {
                if (i == renamed) { CHECK(map[i] == i && strlen(seq_section_name(edit_song(), i)) < EDIT_NAME_BYTES, "a new name"); continue; }
                CHECK(map[i] == SEQ_NONE || strcmp(name[i], seq_section_name(edit_song(), map[i])) == 0, "section lost its place");
            }
            len[steps] = image(img[steps], CAP);
            CHECK(len[steps] > 0u, "a change gives a song that can be saved");
        }
        for (uint32_t i = steps; i > 0u; i--) {
            CHECK(edit_undo(-1) != NULL && image(now, CAP) == len[i - 1u] && memcmp(now, img[i - 1u], len[i - 1u]) == 0, "undo %u", i);
        }
        CHECK(edit_undo(-1) == NULL, "32 steps");
        for (uint32_t i = 1; i <= steps; i++) {
            CHECK(edit_undo(1) != NULL && image(now, CAP) == len[i] && memcmp(now, img[i], len[i]) == 0, "redo %u", i);
        }
        if (failures) break;
    }

    edit_load(demo_song());
    CHECK(edit_set_section_name(0, "Verse") && !strcmp(seq_section_name(edit_song(), 0), "Verse") && edit_undo(-1) && !strcmp(seq_section_name(edit_song(), 0), "A") &&
          !edit_set_section_name(edit_song()->section_count, "X"), "name of a section");

    /* one turn of a knob is one step */
    edit_load(demo_song());
    edit_set_bars(0, 3); edit_join(true); edit_set_bars(0, 4); edit_join(true); edit_set_bars(0, 5);
    CHECK(edit_song()->sections[0].bars == 5 && edit_undo(-1) && edit_song()->sections[0].bars == 2 && !edit_undo(-1), "joined steps");
    CHECK(strcmp(seq_section_name(edit_song(), edit_duplicate(0)), "A 2") == 0, "name of a copy");
    CHECK(strcmp(seq_section_name(edit_song(), edit_duplicate(1)), "A 3") == 0, "name of a copy of a copy");
    edit_init(NULL);
    edit_load(demo_song());
    CHECK(edit_song() == demo_song() && !edit_set_bars(0, 3), "no memory: the song plays, changes fail");
    free(m);
}

/* Changes while playing: no hanging notes, the right place, the same section. */
static void test_edit_playing(void)
{
    seq_status_t st;
    void *m = malloc(edit_memory_size());
    edit_init(m);
    reset(edit_load(demo_song()));
    seq_engine_request_start();
    run(BAR + 100u);
    uint8_t s = edit_new_section(SEQ_NONE);
    seq_engine_change_song(edit_song(), edit_map(), edit_part_map());
    CHECK(edit_move(s, 0) && seq_section_is_fill(edit_song(), 3), "move before the first one");
    seq_engine_change_song(edit_song(), edit_map(), edit_part_map());        /* two changes before the next tick */
    run(1);
    seq_engine_status(&st);
    CHECK(st.song == edit_song() && st.section == 1 && st.section_pos == BAR + 101u, "A plays on as the second one: %u %lu",
          st.section, (unsigned long)st.section_pos);
    seq_engine_request_section(2);                          /* B, then everything moves again */
    edit_undo(-1);
    seq_engine_change_song(edit_song(), edit_map(), edit_part_map());
    edit_undo(-1);
    seq_engine_change_song(edit_song(), edit_map(), edit_part_map());
    run(1);
    seq_engine_status(&st);
    CHECK(st.section == 0 && st.pending == 1, "back, B still waits: %u %u", st.section, st.pending);
    seq_engine_cancel_request();
    run(1);
    edit_set_bars(0, 1);                                    /* shorter than the place we are at */
    seq_engine_change_song(edit_song(), edit_map(), edit_part_map());
    run(1);
    seq_engine_status(&st);
    CHECK(st.section_len == BAR && st.section_pos == 104u, "wrapped on the same beat: %lu", (unsigned long)st.section_pos);

    for (int i = 0; i < 3000; i++) {                        /* anything goes, also deleting what plays */
        const seq_song_t *before = edit_song();
        if (rnd(4)) edit_anything(); else edit_undo(rnd(2) ? 1 : -1);
        if (edit_song() != before) seq_engine_change_song(edit_song(), edit_map(), edit_part_map());
        if (rnd(3) == 0) seq_engine_request_section((uint8_t)rnd(edit_song()->section_count));
        if (rnd(5) == 0) seq_engine_request_fill();
        run(rnd(40));
    }
    run(1);
    seq_engine_status(&st);
    CHECK(st.song == edit_song() && st.section < st.song->section_count, "still a section of the song");
    stop();
    int c, a, b;
    parse(0, &c, &a, &b);
    CHECK(a == 1 && b == 1, "one start and stop");
    edit_init(NULL);
    seq_engine_init();
    free(m);
}

/* Parts: volume and pan, transposition, and a part deleted while it sounds. */
static void test_parts(void)
{
    int c, a, b;
    void *m = malloc(edit_memory_size());
    edit_init(m);
    reset(edit_load(demo_song()));
    seq_engine_set_mute(2, true);
    seq_engine_request_start();
    run(BAR + 20u);
    CHECK(edit_delete_part(0), "bass deleted");
    seq_engine_change_song(edit_song(), edit_map(), edit_part_map());
    run(1);
    CHECK(!seq_engine_muted(0) && seq_engine_muted(1) && !seq_engine_muted(2), "the mute moved with the drums");
    uint32_t from = now_tick + 1u;
    run(2u * BAR);
    edit_undo(-1);
    seq_engine_change_song(edit_song(), edit_map(), edit_part_map());
    run(1);
    CHECK(!seq_engine_muted(0) && !seq_engine_muted(1) && seq_engine_muted(2), "and back");
    uint32_t back = now_tick + 1u;
    run(2u * BAR);
    seq_part_t v = edit_song()->parts[0];
    v.transpose = 12; v.port = SEQ_PORT_OUT_B; v.channel = 4;
    CHECK(edit_set_part(0, &v, "x"), "part changed");
    seq_engine_change_song(edit_song(), edit_map(), edit_part_map());
    for (int i = 0; i < 40; i++) CHECK(seq_engine_send_cc(0, 1, 7, (uint8_t)i), "room for 40 changes");
    CHECK(seq_engine_send_cc(0, 7, 0, 8) && seq_engine_send_cc(0, 7, 32, 0) && seq_engine_send_program(0, 7, 33), "a sound");
    run(2u * BAR);
    stop();
    parse(0, &c, &a, &b);
    int bank = 0;
    for (int i = 0; i < nmsgs; i++) {
        if (msgs[i].s == 0xB7 && msgs[i].d1 == 0 && msgs[i].d2 == 8) bank = 1;
        if (msgs[i].s == 0xB7 && msgs[i].d1 == 32 && bank == 1) bank = 2;
        if (msgs[i].s == 0xC7 && msgs[i].d1 == 33 && bank == 2) bank = 3;
    }
    CHECK(bank == 3, "bank, then program (%d)", bank);
    CHECK(count_on(0, from, back - 2u, -1) == 0 && count_on(0, back, back + 2u * BAR, -1) > 4, "bass gone, then back");
    int cc = 0;
    for (int i = 0; i < nmsgs; i++) if (msgs[i].s == 0xB1 && msgs[i].d1 == 7 && msgs[i].d2 == cc) cc++;
    CHECK(cc == 40, "control changes in order: %d", cc);
    int low = 127;
    parse(1, &c, &a, &b);
    for (int i = 0; i < nmsgs; i++) if (msgs[i].s == 0x94 && msgs[i].d1 < low) low = msgs[i].d1;
    CHECK(low >= 40 && low < 64, "an octave higher on OUT-B channel 5 (%d)", low);
    edit_init(NULL);
    seq_engine_init();
    free(m);
}

/* ---- live input and recording ---- */

static void play(uint8_t note, uint8_t vel) { seq_engine_input(0, vel ? 0x90 : 0x80, note, vel); }

static const seq_clip_t *record_put(uint8_t sec, uint8_t part, int32_t now, bool join)
{
    seq_captured_t c;
    bool bad;
    while (seq_engine_captured(&c)) rec_event(&c);
    if (now == INT32_MAX) rec_release((int32_t)seq_engine_position());
    const seq_clip_t *clip = rec_clip(now, &bad);
    CHECK(!bad, "recorded: %s", edit_error());
    if (clip == NULL) return NULL;
    edit_join(join);
    CHECK(edit_set_pattern(sec, part, clip, "record"), "put: %s", edit_error());
    seq_engine_change_song(edit_song(), edit_map(), edit_part_map());
    return clip;
}

static void test_midi_parser(void)
{
    static const uint8_t in[] = { 0x40, 0x90, 60, 0xF8, 100, 62, 0xFE, 101, 0xF0, 1, 2, 3, 0xF7, 5, 6, 0xC3, 7, 0xE1, 0, 64, 0x82, 60, 0 };
    static const uint8_t want[][3] = { { 0x90, 60, 100 }, { 0x90, 62, 101 }, { 0xC3, 7, 0 }, { 0xE1, 0, 64 }, { 0x82, 60, 0 } };
    midi_parser_t p = { 0, 0, false };
    uint8_t m[3];
    unsigned n = 0;
    for (unsigned i = 0; i < sizeof in; i++) {
        if (!midi_parse(&p, in[i], m)) continue;
        CHECK(n < 5 && memcmp(m, want[n], 3) == 0, "message %u: %02x %u %u", n, m[0], m[1], m[2]);
        n++;
    }
    CHECK(n == 5, "%u messages", n);
}

static void test_record(void)
{
    int c, a, b;
    void *m = malloc(edit_memory_size()), *r = malloc(rec_memory_size());
    memset(m, 0xA5, edit_memory_size());            /* PSRAM starts with rubbish */
    edit_init(m);
    rec_init(r);
    reset(edit_load(demo_song()));
    seq_status_t st;

    /* thru while stopped, the key goes off on the part it was played on */
    seq_engine_live_part(0);
    play(60, 99); run(2);
    CHECK(seq_engine_key_held(60), "held");
    seq_engine_live_part(1);
    play(60, 0); play(61, 80); run(2);
    seq_engine_release_input(); run(2);
    parse(0, &c, &a, &b);
    CHECK(nmsgs == 4 && msgs[0].s == 0x90 && msgs[0].d2 == 99 && msgs[1].s == 0x80 && msgs[2].s == 0x91 && msgs[3].s == 0x81, "thru (%d)", nmsgs);

    /* four parts at once: octave, range, the same instrument twice; what is held ends where it began */
    reset(edit_load(demo_song()));
    static const seq_hand_t two[SEQ_HANDS] = { { 1u, true, 0, 0u, 127u }, { 2u, true, 1, 60u, 127u }, { 3u, false, 0, 0u, 127u }, { 1u, true, 0, 0u, 127u } };
    static const seq_hand_t none[SEQ_HANDS] = { { 0u } };
    seq_engine_hands(two);
    play(64, 90); play(50, 90); run(2);
    CHECK(wire_len[0] == 9u, "two parts, one of them twice (%u)", (unsigned)wire_len[0]);
    seq_engine_input(0, 0xB0, 64, 127); run(2);
    seq_engine_hands(none); run(2);
    play(64, 0); play(50, 0); play(70, 90); play(70, 0); run(2);
    parse(0, &c, &a, &b);
    CHECK(msgs[0].s == 0x90 && msgs[0].d1 == 64 && msgs[1].s == 0x91 && msgs[1].d1 == 76 && msgs[2].s == 0x90 && msgs[2].d1 == 50, "two parts (%d)", nmsgs);
    CHECK(nmsgs == 8 && msgs[3].s == 0xB0 && msgs[4].s == 0xB1 && msgs[5].s == 0x80 && msgs[5].d1 == 64 && msgs[6].s == 0x81 && msgs[6].d1 == 76 && msgs[7].d1 == 50, "ends where it began (%d)", nmsgs);
    seq_engine_input(0, 0xB0, 64, 0); run(2);
    parse(0, &c, &a, &b);
    CHECK(nmsgs == 10 && msgs[8].s == 0xB0 && msgs[8].d2 == 0 && msgs[9].s == 0xB1 && msgs[9].d2 == 0, "the pedal is let go there too (%d)", nmsgs);
    seq_engine_input(0, 0xB0, 64, 127); run(2);
    parse(0, &c, &a, &b);
    CHECK(nmsgs == 10, "nothing is left (%d)", nmsgs);

    /* count-in of 1 bar, then 2 passes over a new pattern of 1 bar in section A */
    reset(edit_load(demo_song()));
    uint8_t part = edit_new_part();
    CHECK(part != SEQ_NONE, "new part");
    seq_engine_change_song(edit_song(), edit_map(), edit_part_map());
    run(1);
    const seq_part_t *ps = &edit_song()->parts[part];
    uint8_t ch = ps->channel;
    rec_setup_t set = { NULL, BAR, seq_section_ticks(edit_song(), 0), SEQ_PPQN / 4u, 0, false };
    CHECK(rec_begin(&set), "begin");
    seq_engine_record(0, part, BAR, false, 0, 0);
    seq_engine_live_part(part);
    seq_engine_set_record_click(true);
    run(1);
    uint32_t t0 = now_tick;
    int clicks = audio_clicks;
    seq_engine_request_start_after(1);
    run(1);
    seq_engine_status(&st);
    CHECK(!st.running && st.count_in == BAR - 1u && seq_engine_running(), "count-in %u", st.count_in);
    run(BAR - 41u);
    CHECK(audio_clicks - clicks == 4, "4 clicks (%d)", audio_clicks - clicks);
    parse(0, &c, &a, &b);
    CHECK(a == 0 && c == 0, "no start and clock in the count-in");
    play(70, 90);                                   /* 40 ticks too early: the first note */
    run(140); play(70, 0);                          /* held until tick 100 */
    seq_engine_status(&st);
    CHECK(st.running && st.position == 100u, "playing at %u", st.position);
    run(SEQ_PPQN - 100u - 30u); play(72, 80);       /* 30 ticks early: waits for the beat */
    run(10);
    play(72, 0); run(5);
    const seq_clip_t *k = record_put(0, part, (int32_t)seq_engine_position(), false);
    CHECK(k && k->count == 1 && k->events[0].tick == 0 && k->events[0].d1 == 70 && k->events[0].gate == 100, "the first note is in");
    run(SEQ_PPQN);
    k = record_put(0, part, (int32_t)seq_engine_position(), true);
    CHECK(k && k->count == 2 && k->events[1].tick == SEQ_PPQN && k->events[1].gate == 10, "the second one on the beat");
    uint32_t p1 = now_tick;
    seq_engine_status(&st);
    run(BAR - st.position % BAR);
    run(3u * SEQ_PPQN + 50u); play(74, 70); run(BAR);       /* held through the loop */
    play(74, 0); run(1);
    k = record_put(0, part, (int32_t)seq_engine_position(), true);
    CHECK(k && k->count == 3 && k->events[2].tick == 3u * SEQ_PPQN && k->events[2].gate == BAR && seq_song_validate(edit_song(), NULL) == SEQ_OK, "over the loop");
    CHECK(record_put(0, part, (int32_t)seq_engine_position(), true) == NULL, "nothing new");
    play(76, 60); run(20);                          /* held when it ends */
    seq_engine_status(&st);
    uint32_t tail = st.section_pos % BAR;
    k = record_put(0, part, INT32_MAX, true);
    CHECK(k && k->count == 4, "held at the end (%u at %u)", k ? k->count : 0, tail);
    seq_engine_record_off();
    play(76, 0);
    run(BAR);
    stop();
    parse(0, &c, &a, &b);
    CHECK(count_on(ch, p1, p1 + BAR, 70) == 1 && count_on(ch, p1, p1 + BAR, 72) == 1, "played back once in a pass");
    CHECK(count_on(ch, t0, p1 + 1u, 72) == 1, "a note moved later does not sound twice (%d)", count_on(ch, t0, p1 + 1u, 72));
    const char *undone = edit_undo(-1);
    CHECK(undone && strncmp(undone, "record ", 7) == 0 && edit_song()->sections[0].pattern[part] == NULL, "one step: %s", undone);
    CHECK(edit_undo(1) && edit_song()->sections[0].pattern[part] == k && k->count == 4, "redo");
    seq_engine_set_record_click(false);

    /* replace: the old notes are silent and go away as the music passes, the rest stays */
    reset(edit_load(demo_song()));
    const seq_clip_t *old = edit_song()->sections[0].pattern[0];
    uint32_t before = 0, half = old->length / 2u;
    for (uint16_t i = 0; i < old->count; i++) if (old->events[i].tick < half) before++;
    set.base = old; set.length = old->length; set.quantize = 0; set.replace = true; set.velocity = 55;
    CHECK(rec_begin(&set), "begin");
    seq_engine_live_part(0);
    seq_engine_record(0, 0, old->length, true, 0, 0);
    run(1);
    t0 = now_tick;
    seq_engine_request_start();
    run(61); play(40, 100); run(40); play(40, 0);
    seq_engine_input(0, 0xB0, 1, 33); seq_engine_input(0, 0xB0, 0, 5); seq_engine_input(0, 0xE0, 0, 70);
    run(half - 101u);
    k = record_put(0, 0, INT32_MAX, false);
    seq_engine_record_off();
    CHECK(k && k->count == old->count - before + 3u, "replaced: %u of %u, %u before", k ? k->count : 0, old->count, before);
    CHECK(k->events[0].tick == 61 && k->events[0].d2 == 55 && k->events[0].gate == 40, "at %u, velocity %u", k->events[0].tick, k->events[0].d2);
    CHECK(k->events[1].status == 0xB0 && k->events[1].d1 == 1 && k->events[2].status == 0xE0, "controllers without bank select");
    run(half);
    stop();
    parse(0, &c, &a, &b);
    CHECK(count_on(0, t0, t0 + half, -1) == 1, "only the new note in the first half (%d)", count_on(0, t0, t0 + half, -1));
    CHECK(count_on(0, t0 + half, t0 + 2u * half, -1) == (int)(old->count - before), "then the old ones");

    /* PUNCH over the second half: only there notes are taken and the old ones go away */
    reset(edit_load(demo_song()));
    old = edit_song()->sections[0].pattern[0];
    set.base = old; set.punch_from = half; set.punch_to = old->length;
    CHECK(rec_begin(&set), "begin");
    seq_engine_live_part(0);
    seq_engine_record(0, 0, old->length, true, half, old->length);
    run(1);
    t0 = now_tick;
    seq_engine_request_start();
    run(61); play(40, 100); run(40); play(40, 0);           /* before PUNCH IN: heard, not taken */
    run(half - 101u + 61u); play(41, 100); run(half); play(41, 0);    /* held past PUNCH OUT */
    k = record_put(0, 0, INT32_MAX, false);
    seq_engine_record_off();
    CHECK(k && k->count == before + 1u, "punch: %u, %u before", k ? k->count : 0, before);
    CHECK(k->events[before].tick == half + 61u && k->events[before].d1 == 41 && k->events[before].gate == old->length - half - 61u,
          "punched note at %u, gate %u", k->events[before].tick, k->events[before].gate);
    stop();
    parse(0, &c, &a, &b);
    CHECK(count_on(0, t0, t0 + half, -1) == (int)before + 1, "the old ones before PUNCH IN (%d)", count_on(0, t0, t0 + half, -1));
    CHECK(count_on(0, t0 + half, t0 + 2u * half, -1) == 1, "only the new one after it (%d)", count_on(0, t0 + half, t0 + 2u * half, -1));
    set.punch_from = set.punch_to = 0u;

    /* random playing with changes of section and undo: nothing hangs, the storage does not run out */
    srand(5);
    reset(edit_load(demo_song()));
    seq_engine_request_start();
    run(10);
    for (int round = 0; round < 400; round++) {
        uint8_t s = (uint8_t)(rand() % 3), p = (uint8_t)(rand() % 3);
        const seq_clip_t *base = edit_song()->sections[s].pattern[p];
        rec_setup_t x = { base, base ? base->length : BAR, seq_section_ticks(edit_song(), s), (uint16_t)(rand() % 2 * 120), 0, rand() % 2 == 0 };
        CHECK(rec_begin(&x), "begin");
        edit_keep_clip(2, base);
        seq_engine_record(s, p, x.length, x.replace, 0, 0);
        seq_engine_live_part(p);
        seq_engine_request_section(s);
        bool join = false;
        for (int i = 0; i < 12; i++) {
            for (int n = rand() % 6; n > 0; n--) { play((uint8_t)(50 + rand() % 12), (uint8_t)(rand() % 3 ? 1 + rand() % 127 : 0)); run((uint32_t)(rand() % 80)); }
            run((uint32_t)(rand() % SEQ_PPQN) + 1u);
            if (record_put(s, p, i == 11 ? INT32_MAX : (int32_t)seq_engine_position(), join)) join = true;
            run(1);
        }
        seq_engine_record_off();
        CHECK(seq_song_validate(edit_song(), NULL) == SEQ_OK, "valid in round %d", round);
        if (rand() % 3 == 0 && edit_undo(-1)) { seq_engine_change_song(edit_song(), edit_map(), edit_part_map()); run(1); }
        if (wire_len[0] > 200000u) break;
    }
    seq_engine_release_input();
    run(2);
    stop();
    parse(0, &c, &a, &b);                           /* checks hanging notes */
    CHECK(midi_out_dropped(0) == 0, "dropped %u", midi_out_dropped(0));
    edit_init(NULL);
    rec_init(NULL);
    seq_engine_init();
    free(m);
    free(r);
}

/* ---- jobs ---- */

#define JBAR (4u * SEQ_PPQN)
static seq_event_t job_in[4000], job_out[20000];
static seq_clip_t  job_clip = { job_in, 0, 0 };
static job_result_t job_do(job_kind_t k, uint32_t from, uint32_t to, int note, int32_t v, int32_t g, uint32_t target)
{
    clip_job_t j = { k, from, to, note, v, g, target, 1u };
    job_result_t r = clip_job_run(&j, &job_clip, job_out);
    CHECK(r.count <= clip_job_room(&j, &job_clip), "job %d: %u events in a room for %u", k, (unsigned)r.count, (unsigned)clip_job_room(&j, &job_clip));
    for (uint32_t i = 0; i < r.count; i++) {
        const seq_event_t *e = &job_out[i];
        bool is = (e->status & 0xF0) == 0x90;
        if (e->tick >= r.length || (i && e->tick < job_out[i - 1].tick) || (is && (e->gate == 0 || e->gate > r.length || e->d2 == 0 || e->d2 > 127)) || e->d1 > 127) {
            CHECK(0, "job %d: event %u is wrong", k, (unsigned)i);
            break;
        }
    }
    return r;
}

static void test_jobs(void)
{
    static const seq_event_t some[] = {
        { 0, 100, 0x90, 60, 100 }, { 115, 100, 0x90, 62, 80 }, { 480, 0, 0xB0, 1, 64 }, { 490, 200, 0x90, 60, 100 }, { 1910, 100, 0x90, 64, 50 },
        { JBAR, 100, 0x90, 60, 100 }, { JBAR + 960, 100, 0x90, 126, 90 },
    };
    memcpy(job_in, some, sizeof some);
    job_clip.count = 7;
    job_clip.length = 2u * JBAR;
    job_result_t r = job_do(JOB_QUANTIZE, 0, 2 * JBAR, -1, 120, 100, 0);
    CHECK(r.count == 7 && r.changed == 3 && job_out[1].tick == 120 && job_out[3].tick == 480 && job_out[4].tick == JBAR, "quantize: %u, %u", (unsigned)r.count, (unsigned)r.changed);
    r = job_do(JOB_QUANTIZE, 0, 2 * JBAR, -1, 120, 50, 0);
    CHECK(job_out[1].tick == 117 && job_out[3].tick == 485 && r.length == 2 * JBAR, "half of the way: %u", (unsigned)job_out[3].tick);
    r = job_do(JOB_TRANSPOSE, 0, 2 * JBAR, -1, 12, 0, 0);
    CHECK(job_out[0].d1 == 72 && job_out[2].d1 == 1 && job_out[6].d1 == 126 && r.left == 1 && r.changed == 5, "transpose");
    r = job_do(JOB_TRANSPOSE, 0, JBAR, 60, -1, 0, 0);
    CHECK(r.changed == 2 && job_out[0].d1 == 59 && job_out[1].d1 == 62 && job_out[5].d1 == 60, "one note in one bar");
    r = job_do(JOB_VELOCITY, 0, JBAR, -1, 10, 50, 0);
    CHECK(job_out[0].d2 == 60 && job_out[5].d2 == 100, "velocity %u", job_out[0].d2);
    r = job_do(JOB_GATE, 0, JBAR, -1, 0, 50, 0);
    CHECK(job_out[3].gate == 100 && job_out[5].gate == 100, "gate");
    r = job_do(JOB_COPY, 0, JBAR, -1, 2, 0, JBAR);
    CHECK(r.length == 3 * JBAR && r.count == 15 && job_out[5].tick == JBAR && job_out[5].d1 == 60 && job_out[14].tick == 2 * JBAR + 1910, "copy: %u", (unsigned)r.count);
    r = job_do(JOB_INSERT, JBAR, 2 * JBAR, -1, 0, 0, 0);
    CHECK(r.length == 3 * JBAR && r.count == 7 && job_out[5].tick == 2 * JBAR, "insert");
    r = job_do(JOB_DELETE, 0, JBAR, -1, 0, 0, 0);
    CHECK(r.length == JBAR && r.count == 2 && job_out[0].tick == 0 && job_out[1].tick == 960, "delete");
    r = job_do(JOB_SHIFT, 0, JBAR, -1, 20, 0, 0);
    CHECK(job_out[0].tick == 10 && job_out[0].d1 == 64 && job_out[1].tick == 20 && job_out[5].tick == JBAR, "shift goes round");
    r = job_do(JOB_SHIFT, 0, JBAR, -1, -115, 0, 0);
    CHECK(job_out[0].tick == 0 && job_out[0].d1 == 62, "shift back");
    r = job_do(JOB_CLEAR, 0, JBAR, -1, 1, 0, 0); CHECK(r.count == 3 && job_out[0].status == 0xB0, "clear notes");
    r = job_do(JOB_CLEAR, 0, JBAR, -1, 2, 0, 0); CHECK(r.count == 6, "clear controllers");
    r = job_do(JOB_CLEAR, 0, 2 * JBAR, -1, 0, 0, 0); CHECK(r.count == 0 && r.length == 2 * JBAR, "clear all");
    r = job_do(JOB_CRESCENDO, 0, 2 * JBAR, -1, 50, 100, 0);
    CHECK(job_out[0].d2 == 50 && job_out[5].d2 == 75, "crescendo %u %u", job_out[0].d2, job_out[5].d2);
    clip_job_t j = { JOB_EXTRACT, 0, 2 * JBAR, 60, 0, 0, 0, 0 };
    r = clip_job_merge(&j, &job_clip, NULL, job_out);
    CHECK(r.count == 3 && r.changed == 3 && r.length == 2 * JBAR && clip_job_notes(&j, &job_clip) == 3, "extract");

    /* two notes of a pitch that meet at one tick become one, the louder */
    job_in[0] = (seq_event_t){ 0, 50, 0x90, 60, 70 };
    job_in[1] = (seq_event_t){ 20, 90, 0x90, 60, 110 };
    job_in[2] = (seq_event_t){ 30, 90, 0x90, 61, 90 };
    job_clip.count = 3;
    r = job_do(JOB_QUANTIZE, 0, JBAR, -1, 120, 100, 0);
    CHECK(r.count == 2 && job_out[0].d1 == 60 && job_out[0].d2 == 110 && job_out[1].d1 == 61, "notes that meet: %u", (unsigned)r.count);

    /* many events in any order of size: nothing is lost, what is at one tick keeps its order */
    unsigned seed = 5;
    for (int round = 0; round < 300; round++) {
#define RND(n) (seed = seed * 1103515245u + 12345u, (seed >> 16) % (n))
        uint32_t n = round < 290 ? RND(60) : 4000u, t = 0;
        for (uint32_t i = 0; i < n; i++) {
            t += RND(n < 100 ? 300 : 4);
            if (t >= 4 * JBAR) t = 4 * JBAR - 1;
            bool note = RND(4) != 0;
            job_in[i] = (seq_event_t){ t, note ? 1 + RND(500) : 0, (uint8_t)(note ? 0x90 : 0xB0), (uint8_t)(note ? RND(128) : 1), (uint8_t)(note ? 1 + RND(127) : i & 127) };
        }
        job_clip.count = (uint16_t)n;
        job_clip.length = 4 * JBAR;
        uint32_t from = RND(4) * JBAR, to = from + (1 + RND(3)) * JBAR;
        for (int k = 0; k < JOB_EXTRACT; k++) {
            static const uint16_t grids[] = { 480, 240, 160, 120, 80, 60 };
            int32_t v = k == JOB_QUANTIZE ? grids[RND(6)] : k == JOB_COPY ? 1 + (int32_t)RND(3) : k == JOB_SHIFT ? (int32_t)RND(4000) - 2000 : k == JOB_CLEAR ? (int32_t)RND(3) : (int32_t)RND(60);
            (void)job_do((job_kind_t)k, from, to, RND(5) ? -1 : 60, v, 1 + (int32_t)RND(150), RND(6) * JBAR);
        }
        r = job_do(JOB_SHIFT, 0, 4 * JBAR, -1, (int32_t)RND(8000), 0, 0);
        uint32_t cc = 0, had = 0;
        for (uint32_t i = 0; i < n; i++) if (job_in[i].status == 0xB0) had++;
        for (uint32_t i = 0; i < r.count; i++) {
            if (job_out[i].status != 0xB0) continue;
            cc++;
            if (i && job_out[i - 1].status == 0xB0 && job_out[i - 1].tick == job_out[i].tick && n < 100 && job_out[i - 1].d2 > job_out[i].d2) CHECK(0, "order in round %d", round);
        }
        CHECK(cc == had, "controllers: %u of %u", (unsigned)cc, (unsigned)had);
    }
}


/* ---- PLAY FX: QUANTIZE and SWING while playing ---- */

static int ticks_of(uint8_t ch, int note, uint32_t *at, int most)
{
    int k = 0;
    for (int i = 0; i < nmsgs && k < most; i++) {
        msg_t *m = &msgs[i];
        if ((m->s & 0xF0) == 0x90 && m->d2 && (m->s & 0x0F) == ch && m->d1 == note) at[k++] = m->tick;
    }
    return k;
}

static void test_play_fx(void)
{
    static seq_section_t sec[SEQ_MAX_SECTIONS];
    static const seq_event_t ev[] = {
        { 10, 50, 0x90, 60, 100 }, { 10, 0, 0xB0, 1, 64 }, { 60, 50, 0x90, 61, 100 }, { 130, 50, 0x90, 62, 100 },
        { 250, 50, 0x90, 63, 100 }, { 2 * BAR - 20, 50, 0x90, 64, 100 },
    };
    static const seq_clip_t clip = { ev, 6, 2 * BAR };
    seq_song_t g = *demo_song();
    memcpy(sec, g.sections, g.section_count * sizeof sec[0]);
    g.sections = sec;
    sec[0].pattern[0] = &clip;
    uint32_t at[8];
    int clocks, starts, stops;

    g.parts[0].quantize = SEQ_PPQN / 2u;                    /* 1/8 */
    CHECK(seq_song_validate(&g, NULL) == SEQ_OK, "valid");
    reset(&g);
    seq_engine_request_start();
    run(4u * BAR + 10u);
    stop();
    parse(0, &clocks, &starts, &stops);
    CHECK(ticks_of(0, 60, at, 8) == 3 && at[0] == 0 && at[1] == 2 * BAR, "60 on the beat: %u", at[0]);
    CHECK(ticks_of(0, 61, at, 8) == 3 && at[0] == 0, "61 too: %u", at[0]);
    CHECK(ticks_of(0, 62, at, 8) == 2 && at[0] == 240, "62: %u", at[0]);
    CHECK(ticks_of(0, 63, at, 8) == 2 && at[0] == 240, "63: %u", at[0]);
    CHECK(ticks_of(0, 64, at, 8) == 3 && at[0] == 0 && at[1] == 2 * BAR && at[2] == 4 * BAR, "64 at the next pass: %u %u", at[0], at[1]);
    int cc = 0;
    for (int i = 0; i < nmsgs; i++) if (msgs[i].s == 0xB0 && msgs[i].d1 == 1 && msgs[i].tick == 10) cc++;
    CHECK(cc == 1, "a controller stays where it is");
    CHECK(count_on(9, 0, 4u * BAR, -1) == 14 * 4, "other parts as they are");

    g.parts[0].quantize = 0;                                /* swing alone: 1/16 */
    g.parts[0].swing = 75;
    reset(&g);
    seq_engine_request_start();
    run(2u * BAR);
    stop();
    parse(0, &clocks, &starts, &stops);
    CHECK(ticks_of(0, 60, at, 8) == 1 && at[0] == 15, "60: %u", at[0]);
    CHECK(ticks_of(0, 61, at, 8) == 1 && at[0] == 90, "61: %u", at[0]);
    CHECK(ticks_of(0, 62, at, 8) == 1 && at[0] == 185, "62 late: %u", at[0]);

    g.parts[0].quantize = SEQ_PPQN / 4u;                    /* both */
    g.parts[0].swing = 60;
    reset(&g);
    seq_engine_request_start();
    run(2u * BAR);
    stop();
    parse(0, &clocks, &starts, &stops);
    CHECK(ticks_of(0, 62, at, 8) == 1 && at[0] == 144, "62 on the swung 1/16: %u", at[0]);
    CHECK(ticks_of(0, 63, at, 8) == 1 && at[0] == 240, "63: %u", at[0]);
    CHECK(midi_out_dropped(0) == 0, "dropped");

    g.parts[0].swing = 40;
    CHECK(seq_song_validate(&g, NULL) != SEQ_OK, "swing under 50 is not valid");
}


/* ---- the chain edited while it plays: it stays with its step ---- */

static void changed(void)
{
    seq_engine_change_song(edit_song(), edit_map(), edit_part_map());
}

#define CHAIN_IS(on, step, sec, pass) do { seq_engine_status(&st); \
    CHECK(st.running && st.chain == (on) && (!(on) || (st.chain_step == (step) && st.chain_pass == (pass))) && st.section == (sec), \
          "chain %d step %u pass %u section %u", st.chain, st.chain_step, st.chain_pass, st.section); } while (0)

static void chain_play(uint8_t step, bool loop)
{
    /* A B A2 B */
    edit_load(demo_song());
    edit_set_fill(0, SEQ_NONE);
    edit_set_fill(1, SEQ_NONE);
    edit_chain_insert(0, 0, 1);
    edit_chain_insert(1, 1, 1);
    edit_chain_insert(2, 0, 2);
    edit_chain_insert(3, 1, 1);
    edit_chain_loop(loop);
    reset(edit_song());
    seq_engine_chain(step);
    seq_engine_request_start();
    run(100);
}

static void test_chain_edit(void)
{
    seq_status_t st;
    void *m = malloc(edit_memory_size());
    edit_init(m);
    chain_play(1, false);
    uint32_t a = seq_section_ticks(edit_song(), 0), b = seq_section_ticks(edit_song(), 1), bar = seq_song_bar_ticks(edit_song());
    CHAIN_IS(true, 1, 1, 1);

    /* before the playing one: insert, delete, undo, move */
    CHECK(edit_chain_insert(0, 1, 7), "insert"); changed(); run(1); CHAIN_IS(true, 2, 1, 1);
    CHECK(edit_chain_delete(0) && edit_chain_delete(0), "two edits"); changed(); run(1); CHAIN_IS(true, 0, 1, 1);
    CHECK(edit_undo(-1) != NULL, "undo"); changed(); run(1); CHAIN_IS(true, 1, 1, 1);
    CHECK(edit_chain_move(0, 3), "move"); changed(); run(1); CHAIN_IS(true, 0, 1, 1);
    run(b); CHAIN_IS(true, 1, 0, 1);                            /* A2 comes, not another one */

    /* the playing step itself: repeats, moved */
    CHECK(edit_chain_set(1, 0, 3), "repeats"); changed(); run(a); CHAIN_IS(true, 1, 0, 2);
    CHECK(edit_chain_set(1, 0, 1), "fewer"); changed(); run(1); CHAIN_IS(true, 1, 0, 1);
    CHECK(edit_chain_move(1, 0), "move it"); changed(); run(1); CHAIN_IS(true, 0, 0, 1);
    run(a); CHAIN_IS(true, 1, 1, 1);

    /* deleted while it plays: the pass ends, the next one follows; undo brings it back */
    chain_play(2, false);
    CHECK(edit_chain_delete(2), "delete it"); changed(); run(1); CHAIN_IS(true, SEQ_NONE, 0, 0);
    CHECK(edit_chain_insert(0, 0, 1), "and one before"); changed(); run(1);
    run(a); CHAIN_IS(true, 3, 1, 1);
    chain_play(2, false);
    CHECK(edit_chain_delete(2), "delete"); changed(); run(1);
    CHECK(edit_undo(-1) != NULL, "undo"); changed(); run(a); CHAIN_IS(true, 2, 0, 2);

    /* the last one deleted: the end, the beginning in a loop, or a step added meanwhile */
    chain_play(3, false);
    edit_chain_delete(3); changed(); run(b);
    seq_engine_status(&st); CHECK(!st.running, "the end");
    chain_play(3, true);
    edit_chain_delete(3); changed(); run(b); CHAIN_IS(true, 0, 0, 1);
    chain_play(3, false);
    edit_chain_delete(3); changed(); run(1);
    edit_chain_insert(3, 0, 1); changed(); run(b); CHAIN_IS(true, 3, 0, 1);

    /* all deleted: the section plays on */
    chain_play(1, false);
    for (int i = 0; i < 4; i++) edit_chain_delete(0);
    changed(); run(b); CHAIN_IS(false, 0, 1, 0);

    /* another section of the step: with the next pass */
    chain_play(2, false);
    edit_chain_set(2, 1, 2); changed(); run(1); CHAIN_IS(true, 2, 0, 1);
    run(a); CHAIN_IS(true, 2, 1, 2);

    /* a request, and the edit before the tick takes it or while it waits */
    chain_play(0, false);
    seq_engine_chain(3);
    edit_chain_delete(1); changed(); run(1);
    seq_engine_status(&st); CHECK(st.chain_step == 2 && st.pending == 1, "waits: step %u %u", st.chain_step, st.pending);
    edit_chain_delete(2); changed(); run(1);
    seq_engine_status(&st); CHECK(!st.chain && st.pending == SEQ_NONE, "deleted: no request");
    chain_play(0, false);
    seq_engine_chain(1); run(1);
    edit_chain_delete(1); changed(); run(1);
    seq_engine_status(&st); CHECK(st.chain && st.chain_step == 1 && st.pending == 0, "the next one instead: %u %u", st.chain_step, st.pending);
    run(bar); CHAIN_IS(true, 1, 0, 1);

    /* stopped: the start stays with the step */
    chain_play(1, false);
    seq_engine_request_stop(); run(2);
    seq_engine_chain(1);
    edit_chain_insert(0, 0, 1); changed(); run(1);
    seq_engine_status(&st); CHECK(st.chain && st.chain_step == 2 && st.section == 1, "stopped: %u", st.chain_step);
    edit_chain_delete(2); changed(); run(1);
    seq_engine_request_start(); run(10); CHAIN_IS(true, 2, 0, 1);

    /* random edits, also several in one tick: the step is always the same one */
    chain_play(1, true);
    for (int i = 0; i < 3000; i++) {
        seq_engine_status(&st);
        uint16_t id = st.chain && st.chain_step != SEQ_NONE ? edit_song()->chain[st.chain_step].id : 0u;
        for (uint32_t n = 1u + rnd(3); n > 0u; n--) {
            uint8_t k = (uint8_t)rnd(edit_song()->chain_count + 1u), to = (uint8_t)rnd(edit_song()->chain_count + 1u);
            switch (rnd(5)) {
            case 0: if (edit_song()->chain_count < 20u) edit_chain_insert(k, (uint8_t)rnd(2), 1); break;
            case 1: if (edit_song()->chain_count > 1u) edit_chain_delete(k); break;
            case 2: edit_chain_move(k, to); break;
            case 3: edit_undo(-1); break;
            default: edit_undo(1); break;
            }
        }
        changed(); run(1);
        seq_engine_status(&st);
        bool there = false;
        for (uint8_t k = 0; k < edit_song()->chain_count; k++) there |= id != 0u && edit_song()->chain[k].id == id;
        if (there && st.chain) CHECK(st.chain_step != SEQ_NONE && edit_song()->chain[st.chain_step].id == id, "edit %d: another step", i);
        if (!st.chain && edit_song()->chain_count) { seq_engine_chain(0); run(bar + 1u); }
        else run(rnd(bar));
    }
    seq_engine_request_stop(); run(2);
    edit_init(NULL);
    seq_engine_init();
    free(m);
}

/* ---- the chain: steps of sections, repeats, the end, a request takes over ---- */

static void test_chain(void)
{
    seq_status_t st;
    void *m = malloc(edit_memory_size());
    edit_init(m);
    edit_load(demo_song());
    edit_set_fill(0, SEQ_NONE);
    edit_set_fill(1, SEQ_NONE);
    CHECK(edit_chain_insert(0, 1, 1) && edit_chain_insert(0, 0, 2), "steps");
    CHECK(!edit_chain_insert(2, 2, 1) && !edit_chain_insert(2, 0, 0), "no fill, no 0 times: %s", edit_error());
    const seq_song_t *g = edit_song();
    CHECK(g->chain_count == 2 && g->chain[0].section == 0 && g->chain[0].repeats == 2 && g->chain[1].section == 1, "order");
    uint32_t a = seq_section_ticks(g, 0), b = seq_section_ticks(g, 1);

    /* A twice, B once, then it stops */
    reset(g);
    seq_engine_chain(0);
    seq_engine_status(&st);
    CHECK(st.chain && st.chain_step == 0 && st.section == 0, "ready while stopped");
    seq_engine_request_start();
    run(100);
    seq_engine_status(&st);
    CHECK(st.running && st.chain && st.section == 0 && st.chain_pass == 1, "first pass");
    run(a);
    seq_engine_status(&st);
    CHECK(st.section == 0 && st.chain_pass == 2, "second pass: %u", st.chain_pass);
    run(a);
    seq_engine_status(&st);
    CHECK(st.section == 1 && st.chain_step == 1 && st.chain_pass == 1, "then B: %u", st.section);
    run(b);
    seq_engine_status(&st);
    CHECK(!st.running && !st.chain, "stops after the last step");

    /* a request of a section takes over */
    seq_engine_chain(0);
    seq_engine_request_start();
    run(100);
    seq_engine_request_section(1);
    run(1);
    seq_engine_status(&st);
    CHECK(st.running && !st.chain && st.pending == 1, "the player takes over");
    seq_engine_request_stop();
    run(2);

    /* it loops; while playing a step comes at the next bar line */
    CHECK(edit_chain_loop(true), "loop");
    seq_engine_change_song(edit_song(), edit_map(), edit_part_map());
    run(1);
    seq_engine_request_section(0);
    seq_engine_request_start();
    run(100);
    seq_engine_chain(1);
    run(1);
    seq_engine_status(&st);
    CHECK(st.chain && st.pending == 1 && st.section == 0, "waits for its moment");
    run(seq_song_bar_ticks(g));
    seq_engine_status(&st);
    CHECK(st.chain && st.section == 1 && st.chain_step == 1, "plays the step: %u", st.section);
    run(b);
    seq_engine_status(&st);
    CHECK(st.running && st.chain && st.chain_step == 0 && st.section == 0, "begins again");
    seq_engine_request_stop();
    run(2);

    /* the chain follows the sections; it is in the file */
    CHECK(edit_new_section(SEQ_NONE) != SEQ_NONE && edit_move(2, 0), "a section before them");
    g = edit_song();
    CHECK(g->chain[0].section == 1 && g->chain[1].section == 2, "moved: %u %u", g->chain[0].section, g->chain[1].section);
    CHECK(!edit_set_is_fill(1, true), "a section of the chain is not a fill: %s", edit_error());
    CHECK(edit_chain_move(1, 0) && edit_song()->chain[0].section == 2, "move a step");
    CHECK(edit_chain_set(0, 0, 5) && edit_song()->chain[0].repeats == 5, "change a step");
    static uint8_t buf[60000];
    static const project_settings_t set = { .tempo_x100 = 12000u };
    size_t n = project_write(edit_song(), &set, buf, sizeof buf);
    project_pool_t *pool = malloc(sizeof *pool);
    project_settings_t back;
    CHECK(n > 0u && project_read(buf, n, pool, &back) == PROJECT_OK, "read back");
    CHECK(pool->song.chain_count == 2 && pool->song.chain_loop && pool->song.chain[0].section == 0 && pool->song.chain[0].repeats == 5
          && pool->song.chain[1].section == 1, "the chain in the file");
    CHECK(edit_delete(0) && edit_song()->chain_count == 1 && edit_song()->chain[0].section == 0, "a step of a deleted section goes");
    CHECK(edit_undo(-1) && edit_song()->chain_count == 2, "undo");
    CHECK(edit_chain_delete(0) && edit_song()->chain_count == 1, "delete a step");
    free(pool);
    edit_init(NULL);
    seq_engine_init();
    free(m);
}

/* ---- tempo changes in the chain ---- */

static bool put_tempo(uint8_t step, uint8_t pass, uint8_t bar, uint8_t beat, uint16_t x100)
{
    seq_tempo_t t = { step, pass, bar, beat, x100 };
    return edit_set_tempo(&t);
}
static void tempo_edit(void) { seq_engine_change_song(edit_song(), edit_map(), edit_part_map()); }
static bool tempo_is(uint16_t x100, bool own)
{
    seq_status_t st;
    seq_engine_status(&st);
    if (st.tempo_x100 != x100 || st.tempo_own != own) printf("tempo %u %d\n", st.tempo_x100, st.tempo_own);
    return st.tempo_x100 == x100 && st.tempo_own == own;
}

static void test_tempo_changes(void)
{
    void *m = malloc(edit_memory_size());
    edit_init(m);
    edit_load(demo_song());
    edit_set_fill(0, SEQ_NONE);
    edit_set_fill(1, SEQ_NONE);
    edit_set_bars(0, 2);
    edit_set_bars(1, 2);
    CHECK(!put_tempo(0, 1, 0, 0, 9000), "no chain, no place");
    edit_chain_insert(0, 0, 2);                             /* A A B, 2 bars each */
    edit_chain_insert(1, 1, 1);
    edit_chain_loop(true);
    CHECK(put_tempo(0, 2, 1, 2, 9000) && put_tempo(1, 1, 0, 0, 15000) && put_tempo(0, 1, 1, 0, 6000), "changes: %s", edit_error());
    CHECK(!put_tempo(0, 3, 0, 0, 9000) && !put_tempo(0, 1, 2, 0, 9000) && !put_tempo(0, 1, 0, 0, 2000), "places and values that are not there");
    const seq_song_t *g = edit_song();
    CHECK(g->tempo_count == 3 && g->tempos[0].tempo_x100 == 6000 && g->tempos[1].tempo_x100 == 9000 && g->tempos[2].tempo_x100 == 15000, "in order");
    uint32_t bar = seq_song_bar_ticks(g), beat = bar / 4u;

    /* from the beginning: 120, bar 2 60, bar 4 beat 3 90, bar 5 150, and 120 again in the loop */
    reset(g);
    seq_engine_set_tempo(12000);
    seq_engine_chain(0);
    seq_engine_request_start();
    run(bar);              CHECK(tempo_is(12000, false), "bar 1");
    run(1);                CHECK(tempo_is(6000, true), "bar 2");
    uint32_t us = seq_engine_tick();
    CHECK(us >= 1000000u / SEQ_PPQN && us <= 1000000u / SEQ_PPQN + 1u, "its ticks are longer: %u us", us);
    run(2u * bar + 2u * beat - 2u); CHECK(tempo_is(6000, true), "bar 4 beat 2");
    run(1);                CHECK(tempo_is(9000, true), "bar 4 beat 3");
    run(2u * beat - 1u);   CHECK(tempo_is(9000, true), "the end of A");
    run(1);                CHECK(tempo_is(15000, true), "B");
    run(2u * bar);         CHECK(tempo_is(12000, false), "the loop: the tempo of the project");

    /* by hand: until the next change; the tempo of the project stays */
    run(bar);              CHECK(tempo_is(6000, true), "bar 2 again");
    seq_engine_bend_tempo(7000); run(beat);
    CHECK(tempo_is(7000, true), "bent");
    run(2u * bar + beat);  CHECK(tempo_is(9000, true), "until the next change");

    /* edits while it plays: the changes stay with their steps, at once */
    edit_chain_insert(0, 1, 1); tempo_edit(); run(1);
    CHECK(tempo_is(9000, true) && edit_song()->tempos[0].step == 1, "a step before it");
    CHECK(put_tempo(1, 2, 1, 2, 9500), "another value"); tempo_edit(); run(1);
    CHECK(tempo_is(9500, true) && edit_song()->tempo_count == 3, "the value now");
    seq_tempo_t here = { 1, 2, 1, 2, 0 };
    CHECK(edit_delete_tempo(&here) && !edit_delete_tempo(&here), "delete"); tempo_edit(); run(1);
    CHECK(tempo_is(6000, true), "the one before it rules");
    CHECK(edit_undo(-1) != NULL, "undo"); tempo_edit(); run(1);
    CHECK(tempo_is(9500, true), "back");

    /* a request ends the chain: the tempo stays until the stop */
    seq_engine_request_section(0); run(bar);
    CHECK(tempo_is(9500, true), "goes on");
    seq_engine_request_stop(); run(1);
    CHECK(tempo_is(12000, false), "stopped");

    /* a later step begins with the change before it, also in the count-in */
    CHECK(edit_chain_move(2, 0), "B first"); tempo_edit(); run(1);
    CHECK(edit_song()->tempos[0].tempo_x100 == 15000 && edit_song()->tempos[0].step == 0 && edit_song()->tempos[1].step == 2, "they moved");
    seq_engine_chain(1); run(1);
    CHECK(tempo_is(15000, true), "ready to start");
    seq_engine_request_start_after(1); run(10);
    CHECK(tempo_is(15000, true), "count-in");
    run(bar); CHECK(tempo_is(15000, true), "plays");
    seq_engine_request_stop(); run(1);
    seq_engine_chain(1); run(1);
    seq_engine_request_section(0); run(1);
    CHECK(tempo_is(12000, false), "a section in place of the chain");

    /* a shorter step keeps what it does not reach, a deleted one does not */
    uint8_t n = edit_song()->tempo_count;
    CHECK(edit_chain_set(2, 0, 1) && edit_song()->tempo_count == n && edit_song()->tempos[2].tempo_x100 == 9500, "not reached: kept");
    seq_tempo_t end = { 2, 1, 1, 3, 0 };
    CHECK(seq_tempo_at(edit_song(), &end)->tempo_x100 == 6000, "and does nothing");
    seq_tempo_t next = { 3, 1, 0, 0, 0 };
    edit_chain_insert(3, 0, 1);
    CHECK(seq_tempo_at(edit_song(), &next)->tempo_x100 == 6000, "also after its step");

    /* the file */
    static uint8_t buf[60000];
    static const project_settings_t set = { .tempo_x100 = 12000u };
    size_t size = project_write(edit_song(), &set, buf, sizeof buf);
    project_pool_t *pool = malloc(sizeof *pool);
    project_settings_t back;
    CHECK(size > 0u && project_read(buf, size, pool, &back) == PROJECT_OK && pool->song.tempo_count == n
          && memcmp(pool->song.tempos, edit_song()->tempos, n * sizeof(seq_tempo_t)) == 0, "read back");
    free(pool);
    CHECK(edit_chain_delete(2) && edit_song()->tempo_count == 1, "its changes go with the step");
    CHECK(edit_undo(-1) && edit_song()->tempo_count == n, "undo");

    /* full: those not reached make room */
    edit_load(demo_song());
    edit_chain_insert(0, 0, 40);
    uint8_t bars = edit_song()->sections[0].bars;
    for (unsigned i = 0; i < SEQ_MAX_TEMPOS; i++) CHECK(put_tempo(0, (uint8_t)(1u + i / 4u / bars), (uint8_t)(i / 4u % bars), (uint8_t)(i % 4u), (uint16_t)(3000u + i)), "change %u", i);
    CHECK(!put_tempo(0, 40, 0, 0, 9000), "128 at most");
    CHECK(edit_chain_set(0, 0, 3) && put_tempo(0, 1, 0, 0, 9000) && edit_song()->tempo_count == SEQ_MAX_TEMPOS, "a value needs no room");
    edit_chain_insert(1, 0, 1);
    CHECK(put_tempo(1, 1, 0, 0, 9000) && edit_song()->tempo_count == 3u * bars * 4u + 1u, "room: %u", edit_song()->tempo_count);
    edit_init(NULL);
    seq_engine_init();
    seq_engine_set_tempo(12000);
    free(m);
}

/* ---- INIT changes in the chain ---- */

static bool put_init(uint8_t step, uint8_t pass, uint8_t bar, uint8_t beat, uint8_t part, uint8_t volume, uint8_t program)
{
    seq_init_t c = { step, pass, bar, beat, part, (uint8_t)(volume ? volume + 1u : 0u), 0, 0, 0, 0, 0, 0, 0, "", "" };
    if (program) { c.sound = SEQ_SOUND_PROGRAM | SEQ_SOUND_MSB; c.msb = 8; c.program = program; strcpy(c.sound_name, "Sound"); }
    return edit_set_init(&c);
}

/* the control and program changes since the last call, "n" = notes between them: "0:7=90 0:P12 " */
static const char *setups(uint8_t port)
{
    static char b[2000];
    static uint32_t from;
    size_t at = 0;
    b[0] = 0;
    if (wire_len[port] < from) from = 0;
    for (uint32_t i = from; i < (uint32_t)wire_len[port] && at < sizeof b - 30u; i++) {
        uint8_t s = wire[port][i].b;
        if ((s & 0xF0u) == 0xC0u) at += (size_t)sprintf(b + at, "%u:P%u ", s & 15u, wire[port][i + 1].b);
        if ((s & 0xF0u) == 0xB0u) at += (size_t)sprintf(b + at, "%u:%u=%u ", s & 15u, wire[port][i + 1].b, wire[port][i + 2].b);
        if ((s & 0xF0u) == 0x90u && (at < 2u || b[at - 2u] != 'n')) at += (size_t)sprintf(b + at, "n ");
    }
    from = (uint32_t)wire_len[port];
    return b;
}
#define SETUPS(text) do { const char *g_ = setups(0); CHECK(strcmp(g_, text) == 0, "sent \"%s\", expected \"%s\"", g_, text); } while (0)

static void test_init_changes(void)
{
    static const seq_event_t ev[] = { { 0, 100, 0x90, 60, 100 } };
    seq_clip_t clip = { ev, 1, BAR };
    seq_section_t secs[2];
    seq_song_t s;
    memset(&s, 0, sizeof s);
    memset(secs, 0, sizeof secs);
    s.part_count = 3; s.sections = secs; s.section_count = 2; s.meter_num = s.meter_den = 4;
    for (int i = 0; i < 2; i++) { secs[i].bars = 2; secs[i].fill = SEQ_NONE; secs[i].name = i ? "B" : "A"; }
    for (uint8_t p = 0; p < 3; p++) { s.parts[p].channel = p; s.parts[p].name = "P"; }
    s.parts[0].volume = 101; s.parts[0].sound = SEQ_SOUND_PROGRAM; s.parts[0].program = 5;     /* part 1 has no INIT */
    secs[1].pattern[0] = &clip;
    void *m = malloc(edit_memory_size());
    edit_init(m);
    edit_load(&s);
    CHECK(!put_init(0, 1, 0, 0, 0, 90, 0), "no chain, no place");
    edit_chain_insert(0, 0, 1);
    edit_chain_insert(1, 1, 1);
    edit_chain_loop(true);
    CHECK(put_init(1, 1, 0, 0, 0, 0, 12) && put_init(0, 1, 1, 2, 1, 70, 0) && put_init(0, 1, 1, 2, 0, 90, 0), "changes: %s", edit_error());
    CHECK(!put_init(0, 1, 0, 0, 3, 90, 0) && !put_init(0, 2, 0, 0, 0, 90, 0), "no such part or place");
    const seq_song_t *g = edit_song();
    CHECK(g->init_count == 3 && g->inits[0].part == 0 && g->inits[1].part == 1 && g->inits[2].step == 1, "in order");

    /* each at its beat, before the notes; the loop and the stop give the values of the part back */
    reset(g);
    (void)setups(0);
    seq_engine_chain(0);
    seq_engine_request_start();
    run(BAR + BAR / 2u);   SETUPS("");
    run(1);                SETUPS("0:7=90 1:7=70 ");
    run(BAR / 2u - 1u);    SETUPS("");
    run(1);                SETUPS("0:0=8 0:P12 n ");
    run(2u * BAR - 1u);    SETUPS("n ");
    run(1);                SETUPS("0:P5 0:7=100 ");         /* the loop; part 2 has no value to go back to */
    run(3u * BAR);         SETUPS("0:7=90 1:7=70 0:0=8 0:P12 n ");
    seq_engine_request_stop(); run(2);
    SETUPS("0:P5 0:7=100 ");

    /* locked: its volume stays, the sound changes; saved with the project */
    seq_part_t locked = edit_song()->parts[0];
    locked.lock = true;
    CHECK(edit_set_part(0, &locked, "lock of"), "LOCK"); tempo_edit(); run(2); (void)setups(0);
    seq_engine_request_start(); seq_engine_chain(0); run(4u * BAR); SETUPS("1:7=70 0:0=8 0:P12 n ");
    seq_engine_request_stop(); run(2); SETUPS("0:P5 ");
    CHECK(edit_undo(-1) && !edit_song()->parts[0].lock, "undo"); tempo_edit(); run(2); (void)setups(0);

    /* a later step begins with what the changes before it set */
    seq_engine_chain(1); run(2);
    SETUPS("0:0=8 0:P12 0:7=90 1:7=70 ");
    seq_engine_request_section(0); run(2);
    SETUPS("0:P5 0:7=100 ");

    /* edits while it plays */
    seq_engine_chain(1); seq_engine_request_start(); run(10); (void)setups(0);
    CHECK(put_init(0, 1, 1, 2, 0, 60, 0), "another value"); tempo_edit(); run(2); SETUPS("0:7=60 ");
    CHECK(edit_undo(-1) != NULL, "undo"); tempo_edit(); run(2); SETUPS("0:7=90 ");
    CHECK(edit_delete_part(0) && edit_song()->init_count == 1 && edit_song()->inits[0].part == 0, "they go with the part"); tempo_edit(); run(2); SETUPS("");
    CHECK(edit_undo(-1) && edit_song()->init_count == 3, "and come back"); tempo_edit(); run(2); SETUPS("0:0=8 0:P12 0:7=90 ");
    CHECK(edit_chain_move(1, 0) && edit_song()->inits[0].program == 12 && edit_song()->inits[1].step == 1, "they move with the step");
    tempo_edit(); run(2); SETUPS("0:7=100 ");
    seq_engine_request_stop(); run(2); (void)setups(0);
    seq_part_t v = edit_song()->parts[0];
    seq_tempo_t at = { 1, 1, 1, 3, 0 };
    CHECK(seq_init_at(edit_song(), &at, 0, &v) && v.volume == 91 && v.program == 12, "what rules there");
    CHECK(!seq_init_at(edit_song(), &at, 2, &v), "nothing for part 3");

    /* the file; full */
    static uint8_t buf[60000];
    static const project_settings_t set = { .tempo_x100 = 12000u };
    size_t size = project_write(edit_song(), &set, buf, sizeof buf);
    project_pool_t *pool = malloc(sizeof *pool);
    project_settings_t back;
    CHECK(size > 0u && project_read(buf, size, pool, &back) == PROJECT_OK && pool->song.init_count == 3
          && memcmp(pool->song.inits, edit_song()->inits, 3 * sizeof(seq_init_t)) == 0, "read back");
    free(pool);
    CHECK(edit_chain_delete(0) && edit_song()->init_count == 2, "its changes go with the step");
    edit_load(&s);
    edit_chain_insert(0, 0, 40);
    for (unsigned i = 0; i < SEQ_MAX_INITS; i++) CHECK(put_init(0, (uint8_t)(1u + i / 8u), (uint8_t)(i / 4u % 2u), (uint8_t)(i % 4u), 0, 50, 0), "change %u", i);
    CHECK(!put_init(0, 40, 0, 0, 0, 90, 0) && put_init(0, 1, 0, 0, 0, 90, 0), "128 at most");
    CHECK(edit_chain_set(0, 0, 3) && put_init(0, 1, 0, 0, 1, 90, 0) && edit_song()->init_count == 25, "room: %u", edit_song()->init_count);
    edit_init(NULL);
    seq_engine_init();
    free(m);
}

/* ---- logical instruments ---- */

/* what an output has got since the last call, as text without clock */
static const char *wired(uint8_t port)
{
    static char t[400];
    size_t at = 0;
    t[0] = 0;
    for (uint32_t i = 0; i < wire_len[port] && at < sizeof t - 8u; i++) {
        uint8_t b = wire[port][i].b;
        if (b < 0xF8u) at += (size_t)sprintf(t + at, b >= 0x80u ? "%s%02X" : "%s%d", at ? " " : "", b);
    }
    wire_len[port] = 0;
    return t;
}
#define WIRED(p, want) do { const char *w_ = wired(p); CHECK(strcmp(w_, want) == 0, "output %d: \"%s\", expected \"%s\"", p, w_, want); } while (0)

static bool known(uint8_t i, project_instrument_t *k)
{
    if (i > 5u) return false;
    memset(k, 0, sizeof *k);
    k->direct = i < 2u;
    route_direct(&k->def, i == 0u ? "OUT-A" : i == 5u ? "percussions" : "x", 0);
    strcpy(k->out[0].key, i == 5u ? "0763:0042:AB12:1" : "A");
    if (i == 5u) {
        k->def.zones = 2u;
        k->def.zone[0].channel = 9u; k->def.zone[0].high = 36u;
        k->def.zone[1] = (route_zone_t){ 3u, 0u, 37u, 127u, -24, ROUTE_NOTES };
        strcpy(k->out[1].key, "0944:0001::0"); strcpy(k->out[1].name, "volca beats");
    }
    return true;
}

static void test_instruments(void)
{
    static route_instrument_t t[SEQ_INSTRUMENTS];
    static seq_event_t ev[2] = { { 0, 100, 0x90, 36, 90 }, { 0, 100, 0x90, 60, 80 } };
    static const seq_clip_t clip = { ev, 2, 4u * 480u };
    static seq_section_t sec[1];
    static seq_song_t g;
    memset(&g, 0, sizeof g);
    memset(sec, 0, sizeof sec);
    sec[0].bars = 1; sec[0].fill = SEQ_NONE; sec[0].pattern[0] = &clip; sec[0].name = "A";
    g.parts[0].port = 5; g.parts[0].channel = 3; g.parts[0].name = "drums";
    g.part_count = 1; g.sections = sec; g.section_count = 1; g.meter_num = g.meter_den = 4;

    reset(&g);
    memset(t, 0, sizeof t);
    route_direct(&t[0], "OUT-A", 0); route_direct(&t[1], "OUT-B", 1);
    strcpy(t[5].name, "percussions");
    t[5].zones = 2;
    t[5].zone[0] = (route_zone_t){ 0, 9, 0, 36, 0, ROUTE_ALL };          /* up to C1: channel 10 of the first */
    t[5].zone[1] = (route_zone_t){ 3, 0, 37, 127, -24, ROUTE_NOTES };    /* the rest two octaves lower, channel 1 */
    midi_out_connect(3, true);
    CHECK(route_set(t) && !route_set(t), "the second one waits"); run(1); CHECK(route_set(t), "taken"); run(1);
    seq_engine_request_start(); run(1);
    WIRED(0, "99 36 90"); WIRED(3, "90 36 80");
    run(100); WIRED(0, "89 36 0"); WIRED(3, "80 36 0");

    /* controllers go where a zone wants them, the sound of the part not to NOTES */
    seq_engine_live_part(0);
    seq_engine_input(0, 0xB0, 1, 33); run(1); WIRED(0, "B9 1 33"); WIRED(3, "");
    seq_engine_send_program(5, 3, 7); run(2); WIRED(0, "C9 7"); WIRED(3, "");
    t[5].zone[0].sends = ROUTE_NO_PROGRAM; (void)route_set(t); run(1);
    seq_engine_send_cc(5, 3, 0, 1); seq_engine_send_program(5, 3, 7); seq_engine_send_cc(5, 3, 7, 99); run(6); WIRED(0, "B9 7 99");

    /* another table while a key is held: the note ends where it was sent */
    seq_engine_input(0, 0x90, 72, 50); run(1); WIRED(3, "90 48 50");
    t[5].zone[1].transpose = 0; (void)route_set(t); run(1); WIRED(3, "80 48 0"); CHECK(!seq_engine_key_held(72), "let go");
    /* an overlap plays on both; out of the range of MIDI it plays nothing */
    t[5].zone[1].low = 0; t[5].zone[1].transpose = -24; (void)route_set(t); run(1);
    seq_engine_input(0, 0x90, 30, 50); seq_engine_input(0, 0x90, 20, 51); run(1);
    WIRED(0, "99 30 50 99 20 51"); WIRED(3, "90 6 50");
    seq_engine_input(0, 0x80, 30, 0); seq_engine_input(0, 0x80, 20, 0); run(1); WIRED(0, "89 30 0 89 20 0"); WIRED(3, "80 6 0");

    /* two instruments on one key of one output: it ends with the last one */
    route_direct(&t[6], "same", 3); (void)route_set(t); run(1);
    CHECK(route_put3(5, 0x93, 84, 70) && route_put3(6, 0x90, 60, 71), "both"); uart_isr(); WIRED(3, "90 60 70 80 60 0 90 60 71");
    route_put3(5, 0x83, 84, 0); uart_isr(); WIRED(3, ""); route_put3(6, 0x80, 60, 0); uart_isr(); WIRED(3, "80 60 0");

    /* the device is gone: silence, no error, no hanging note when it is back */
    midi_out_connect(3, false); uint32_t lost = midi_out_dropped(3);
    seq_engine_input(0, 0x90, 72, 50); run(1); WIRED(3, ""); CHECK(midi_out_dropped(3) == lost, "not an error");
    midi_out_connect(3, true); seq_engine_input(0, 0x80, 72, 0); run(1); WIRED(3, "80 48 0");
    seq_engine_request_panic(); run(1); (void)wired(0); (void)wired(3);
    /* an instrument that is not there */
    CHECK(route_put3(40, 0x90, 60, 100) && !route_put3(64, 0x90, 60, 100), "nothing hangs"); WIRED(0, "");
    midi_out_connect(3, false);

    /* the file: by name, with the outputs spelled out */
    static uint8_t buf[4000];
    static project_pool_t pool;
    project_settings_t set, back;
    memset(&set, 0, sizeof set);
    set.tempo_x100 = 12000; seq_engine_get_click(&set.click);
    size_t n = project_write(&g, &set, buf, sizeof buf);
    CHECK(n > 0 && project_read(buf, n, &pool, &back) == PROJECT_OK && pool.instrument_count == 0 && pool.plays_on[0] == SEQ_NONE && pool.song.parts[0].port == 0, "without the table");
    project_instrument = known;
    g.parts[1] = g.parts[0]; g.parts[1].port = 0; g.parts[2] = g.parts[0]; g.part_count = 3;
    n = project_write(&g, &set, buf, sizeof buf);
    project_instrument = NULL;
    CHECK(n > 0 && project_read(buf, n, &pool, &back) == PROJECT_OK && pool.instrument_count == 2, "%d instruments", pool.instrument_count);
    const project_instrument_t *k = &pool.instruments[0];
    CHECK(pool.plays_on[0] == 0 && pool.plays_on[1] == 1 && pool.plays_on[2] == 0 && pool.instruments[1].direct && !k->direct, "who plays on what");
    CHECK(strcmp(k->def.name, "percussions") == 0 && k->def.zones == 2 && k->def.zone[0].channel == 9 && k->def.zone[0].high == 36 &&
          k->def.zone[1].low == 37 && k->def.zone[1].transpose == -24 && k->def.zone[1].sends == ROUTE_NOTES &&
          strcmp(k->out[0].key, "0763:0042:AB12:1") == 0 && strcmp(k->out[1].name, "volca beats") == 0, "the zones");
    for (size_t cut = 0; cut < n; cut++) CHECK(project_read(buf, cut, &pool, &back) != PROJECT_OK, "cut at %u", (unsigned)cut);

    /* the metronome: on an instrument of a part, on one of its own, in a file without it */
    CHECK(pool.click_on == 1 && back.click_set, "that of part 2: %d", pool.click_on);
    set.click.port = 5; set.count_in = 2; set.rec_click = true; project_instrument = known; g.part_count = 2; g.parts[0].port = 0;
    n = project_write(&g, &set, buf, sizeof buf);
    project_instrument = NULL;
    CHECK(n > 0 && project_read(buf, n, &pool, &back) == PROJECT_OK && pool.instrument_count == 2 && pool.click_on == 1 && strcmp(pool.instruments[1].def.name, "percussions") == 0, "its own: %d of %d", pool.click_on, pool.instrument_count);
    CHECK(back.count_in == 2 && back.rec_click && back.click_set, "count-in %u", back.count_in);
}

static int clock_bytes(uint8_t port, uint32_t from, uint8_t b, uint32_t *at)      /* how many b, *at: tick of the first */
{
    int n = 0;
    for (uint32_t i = 0; i < wire_len[port]; i++) if (wire[port][i].b == b && wire[port][i].tick >= from && n++ == 0) *at = wire[port][i].tick;
    return n;
}

/* an output joins and leaves the clock while the song plays */
/* notes on the wire of OUT-A on this channel since the last call, as "+60 -60 " */
static const char *heard_on(uint8_t ch)
{
    static char b[400];
    static uint32_t at;
    size_t n = 0;
    b[0] = 0;
    if (at > wire_len[0]) at = 0;
    for (; at < wire_len[0]; at++) {
        uint8_t s = wire[0][at].b;
        if ((s != (0x90 | ch) && s != (0x80 | ch)) || n > sizeof b - 8) continue;
        n += (size_t)snprintf(b + n, sizeof b - n, "%c%d ", s >= 0x90 && wire[0][at + 2].b ? '+' : '-', wire[0][at + 1].b);
    }
    return b;
}
#define HEARD(want, ch) do { const char *h = heard_on(ch); CHECK(strcmp(h, want) == 0, "%s, not %s", h, want); } while (0)

/* through the first tick of the next beat */
static void to_beat(void) { do run(1); while ((seq_engine_position() - 1u) % SEQ_PPQN != 0u); }

/* ---- the changes of harmony, with undo ---- */

static void test_harmony_edit(void)
{
    static seq_section_t sec[SEQ_MAX_SECTIONS];
    static seq_song_t g;
    void *m = malloc(edit_memory_size());
    memset(&g, 0, sizeof g); memset(sec, 0, sizeof sec);
    for (int s = 0; s < 8; s++) { sec[s].bars = 1; sec[s].fill = SEQ_NONE; }
    g.sections = sec; g.section_count = 8; g.meter_num = g.meter_den = 4; g.part_count = 32;
    edit_init(m); edit_load(&g);
    seq_rule_t r;
    memset(&r, 0, sizeof r);
    r.rule = HARM_BASS;
    CHECK(!edit_set_rule(0, 32, &r) && !edit_set_rule(8, 0, &r) && !edit_set_rule(SEQ_NONE, 0, NULL), "places that are not there");
    r.high = 10; r.low = 20; CHECK(!edit_set_rule(0, 0, &r), "a wrong rule"); r.high = r.low = 0;
    CHECK(edit_set_rule(0, 3, &r) && edit_set_rule(1, 4, &r) && edit_song()->rule_count == 1 && edit_song()->sections[1].rule[4] == 1, "shared");
    r.rule = HARM_ROOT; CHECK(edit_set_rule(0, 3, &r) && edit_song()->rule_count == 2 && seq_rule_of(edit_song(), &edit_song()->sections[0], 3)->rule == HARM_ROOT && seq_rule_of(edit_song(), &edit_song()->sections[1], 4)->rule == HARM_BASS, "apart");
    CHECK(edit_set_rule(1, 4, NULL) && edit_song()->rule_count == 1 && seq_rule_of(edit_song(), &edit_song()->sections[0], 3)->rule == HARM_ROOT, "packed");
    CHECK(edit_undo(-1) && seq_rule_of(edit_song(), &edit_song()->sections[1], 4)->rule == HARM_BASS && edit_song()->rule_count == 2, "undo");
    /* no more than there is room for */
    int n = 0;
    for (int s = 0; s < 8; s++) for (int p = 0; p < 32; p++) { r.rule = HARM_CHORD; r.low = (uint8_t)(n % 128); r.held = (uint8_t)(n / 128); r.high_root = 3; if (!edit_set_rule((uint8_t)s, (uint8_t)p, &r)) break; n++; }
    CHECK(edit_song()->rule_count == SEQ_MAX_RULES && n >= 127 && n < 256, "%d rules, %d set", edit_song()->rule_count, n);
    CHECK(seq_rule_of(edit_song(), &edit_song()->sections[1], 0)->low == 32 && seq_song_validate(edit_song(), NULL) == SEQ_OK, "each has its own");
    r = edit_song()->rules[5]; CHECK(edit_set_rule(7, 31, &r), "one that is there");
    CHECK(edit_set_chord(2, 9, CHORD_MIN7) && !edit_set_chord(2, 12, 0) && !edit_set_chord(2, 0, CHORD_TYPES), "chords");
    CHECK(edit_set_harmony(2, SEQ_HARMONY_ROOT) && edit_set_harmony(SEQ_NONE, SEQ_HARMONY_ON) && edit_song()->sections[2].harmony == SEQ_HARMONY_ROOT && edit_song()->sections[3].harmony == SEQ_HARMONY_ON, "all but one");
    CHECK(edit_set_harmony(SEQ_NONE, SEQ_HARMONY_OFF) && edit_song()->sections[2].harmony == 0 && !edit_set_harmony(0, SEQ_HARMONY_MODES), "off");
    edit_init(NULL); free(m);
}

static void test_harmony(void)
{
    /* a chord of a bar, a bass on every beat, drums; two sections of one bar */
    static const seq_event_t ch[4] = { { 0, BAR - 10, 0x90, 60, 90 }, { 0, BAR - 10, 0x90, 64, 90 }, { 0, BAR - 10, 0x90, 67, 90 }, { 0, BAR - 10, 0x90, 71, 90 } };
    static const seq_event_t ba[4] = { { 0, 100, 0x90, 36, 90 }, { SEQ_PPQN, 100, 0x90, 40, 90 }, { 2 * SEQ_PPQN, 100, 0x90, 43, 90 }, { 3 * SEQ_PPQN, 100, 0x90, 36, 90 } };
    static const seq_event_t dr[1] = { { 0, 100, 0x99, 38, 90 } };
    static const seq_clip_t c0 = { ch, 4, BAR }, c1 = { ba, 4, BAR }, c2 = { dr, 1, BAR };
    static seq_section_t sec[2];
    static seq_song_t g;
    const seq_chord_t f = { 5, CHORD_MAJ7, CHORD_NO_BASS }, am = { 9, CHORD_MIN7, CHORD_NO_BASS }, ce = { 0, CHORD_MAJ, 4 };
    seq_chord_t c;
    memset(&g, 0, sizeof g); memset(sec, 0, sizeof sec);
    for (int s = 0; s < 2; s++) { sec[s].bars = 1; sec[s].fill = SEQ_NONE; sec[s].pattern[0] = &c0; sec[s].pattern[1] = &c1; sec[s].pattern[2] = &c2; }
    g.sections = sec; g.section_count = 2; g.meter_num = g.meter_den = 4; g.part_count = 4;
    g.parts[1].channel = 1; g.parts[2].channel = 9; g.parts[3].channel = 3;
    g.parts[0].harm.rule = HARM_CHORD; g.parts[1].harm.rule = HARM_BASS;
    sec[0].harmony = SEQ_HARMONY_ON;

    /* no chord yet: as recorded */
    reset(&g); (void)heard_on(0); seq_engine_request_start(); run(BAR);
    CHECK(!seq_engine_chord(&c), "none");
    HEARD("+60 +64 +67 +71 -60 -64 -67 -71 ", 0);

    /* F before the bar, then Am7 in the middle of it: the notes that change start again */
    seq_engine_set_chord(&f); CHECK(seq_engine_chord(&c) && c.root == 5, "F");
    run(2 * SEQ_PPQN + 130); HEARD("+60 +64 +65 +69 ", 0);
    seq_engine_set_chord(&am); run(SEQ_PPQN - 130); HEARD("", 0); CHECK(seq_engine_chord_waits() && seq_engine_chord(&c) && c.root == 9, "it waits for the beat");
    run(1); HEARD("-65 +67 ", 0); CHECK(!seq_engine_chord_waits(), "on the beat");
    run(SEQ_PPQN - 1); HEARD("-60 -64 -67 -69 ", 0);
    run(1); HEARD("+60 +64 +67 +69 ", 0);
    seq_engine_set_chord(&ce); run(BAR - 1); (void)heard_on(0);
    run(200); stop();
    wire_len[0] = 0; (void)heard_on(1);

    /* the bass: C/E, the drums stay */
    reset(&g); seq_engine_set_chord(&ce); seq_engine_request_start(); run(BAR);
    HEARD("+40 -40 +40 -40 +43 -43 +40 -40 ", 1);
    int a, b, d; stop(); parse(0, &a, &b, &d); CHECK(count_on(9, 0, BAR, 38) == 1, "drums");

    /* held notes that stop or stay */
    g.parts[0].harm.held = HARM_HELD_STOP; reset(&g); (void)heard_on(0); seq_engine_request_start(); seq_engine_set_chord(&f); run(150); (void)heard_on(0);
    seq_engine_set_chord(&am); to_beat(); HEARD("-60 -64 -65 -69 ", 0); stop();
    g.parts[0].harm.held = HARM_HELD_STAYS; reset(&g); (void)heard_on(0); seq_engine_request_start(); seq_engine_set_chord(&f); run(150); (void)heard_on(0);
    seq_engine_set_chord(&am); to_beat(); HEARD("", 0); stop(); HEARD("-60 -64 -65 -69 ", 0);
    g.parts[0].harm.held = HARM_HELD_AGAIN;

    /* the first chord comes in the middle of a note */
    reset(&g); (void)heard_on(0); seq_engine_request_start(); run(150); HEARD("+60 +64 +67 +71 ", 0);
    seq_engine_set_chord(&f); to_beat(); HEARD("-67 -71 +65 +69 ", 0); stop();

    /* a little after the beat: at once, and the notes of this beat are played again also when held ones stop or stay */
    for (uint8_t held = HARM_HELD_AGAIN; held <= HARM_HELD_STAYS; held++) {
        g.parts[0].harm.held = held;
        reset(&g); (void)heard_on(0); seq_engine_request_start(); run(60); HEARD("+60 +64 +67 +71 ", 0);
        seq_engine_set_chord(&f); run(1); CHECK(!seq_engine_chord_waits(), "not late"); HEARD("-67 -71 +65 +69 ", 0);
        /* the same after a later beat: the chord is held from before */
        run(SEQ_PPQN); seq_engine_set_chord(&am); run(1); CHECK(!seq_engine_chord_waits(), "beat 2");
        HEARD(held == HARM_HELD_AGAIN ? "-65 +67 " : held == HARM_HELD_STOP ? "-60 -64 -65 -69 " : "", 0);
        stop(); (void)heard_on(0);
    }
    g.parts[0].harm.held = HARM_HELD_AGAIN;
    reset(&g); (void)heard_on(1); seq_engine_request_start(); run(50); HEARD("+36 ", 1); seq_engine_set_chord(&f); run(1); HEARD("-36 +41 ", 1); stop();
    /* not longer than 0.1 s, and a quarter of a beat when it is fast */
    for (int fast = 0; fast < 2; fast++) {
        reset(&g); seq_engine_set_tempo(fast ? 24000 : 6000); seq_engine_request_start();
        run(fast ? 119 : 50); seq_engine_set_chord(&f); run(1); CHECK(!seq_engine_chord_waits(), "in time");
        run(fast ? 1 : 60); seq_engine_set_chord(&am); run(1); CHECK(seq_engine_chord_waits(), "too late"); to_beat(); CHECK(!seq_engine_chord_waits(), "the next beat");
        stop();
    }
    seq_engine_set_tempo(12000); (void)heard_on(0);

    /* notes a little longer than their beat end with the old chord, before the new notes */
    static const seq_event_t lg[2] = { { 0, SEQ_PPQN + 20, 0x90, 67, 90 }, { SEQ_PPQN, SEQ_PPQN, 0x90, 67, 90 } };
    static const seq_clip_t c3 = { lg, 2, BAR };
    sec[0].pattern[0] = &c3;
    reset(&g); (void)heard_on(0); seq_engine_set_chord(&ce); seq_engine_request_start(); run(SEQ_PPQN - 5); HEARD("+67 ", 0);
    seq_engine_set_chord(&f); run(5); HEARD("", 0); run(1); HEARD("-67 +65 ", 0); run(40); HEARD("", 0); stop();
    sec[0].pattern[0] = &c0;

    /* a rule for this section only: silent over minor chords, written over Am7 */
    static seq_rule_t own[1];
    memset(own, 0, sizeof own); own[0].rule = HARM_ROOT; own[0].high_root = 12; own[0].skip = 1u << CHORD_MIN7; own[0].from_root = 9; own[0].from_type = CHORD_MIN7 + 1;
    g.rules = own; g.rule_count = 1; sec[0].rule[0] = 1;
    reset(&g); (void)heard_on(0); seq_engine_set_chord(&f); seq_engine_request_start(); run(150); HEARD("+56 +60 +63 +67 ", 0);
    seq_engine_set_chord(&am); to_beat(); HEARD("-56 -60 -63 -67 ", 0); run(BAR); HEARD("", 0); stop();
    sec[0].rule[0] = 0;

    /* a section without harmony; one that only moves; recording stays in the source chord */
    reset(&g); (void)heard_on(0); seq_engine_request_section(1); seq_engine_set_chord(&f); seq_engine_request_start(); run(10); HEARD("+60 +64 +67 +71 ", 0); stop();
    sec[1].harmony = SEQ_HARMONY_ROOT;
    reset(&g); (void)heard_on(0); seq_engine_request_section(1); seq_engine_set_chord(&f); seq_engine_request_start(); run(10); HEARD("+65 +69 +72 +76 ", 0); stop();
    reset(&g); (void)heard_on(0); seq_engine_set_chord(&f); seq_engine_record(0, 1, BAR, false, 0, 0); seq_engine_request_start(); run(10); HEARD("+60 +64 +67 +71 ", 0);
    seq_engine_record_off(); stop();

    /* 1+8: the notes that meet are one; the keys of a part without a pattern are never changed */
    const seq_chord_t cm = { 0, CHORD_OCTAVE, CHORD_NO_BASS };
    seq_hand_t h[SEQ_HANDS] = { { 4, true, 0, 0, 127 } };
    g.parts[3].harm.rule = HARM_MELODY;
    reset(&g); (void)heard_on(0); seq_engine_hands(h); seq_engine_set_chord(&cm); seq_engine_request_start(); run(10); HEARD("+60 +72 ", 0);
    seq_engine_input(0, 0x90, 64, 90); run(2); seq_engine_input(0, 0x80, 64, 0); run(2);
    (void)heard_on(3); run(BAR); stop(); parse(0, &a, &b, &d); CHECK(count_on(3, 0, BAR, 64) == 1, "the key as it is");
    run(2); seq_engine_set_chord(NULL); CHECK(!seq_engine_chord(&c), "none again");

    /* chords from the keys of a device: 2 gives them up to B3, 3 does not */
    {
        #define KEY(dev, k, v) seq_engine_input_of(1, dev, (v) ? 0x90 : 0x80, k, v)
        #define CHORD_IS(want) do { char nm[CHORD_NAME_BYTES] = ""; if (seq_engine_chord(&c)) (void)chord_name(&c, nm); CHECK(!strcmp(nm, want), "chord %s, not %s", nm, want); } while (0)
        const uint32_t ms = 1000u * 1000u / 1000u;
        const uint32_t few = 9u * ms / seq_engine_period_us() + 2u, some = 45u * ms / seq_engine_period_us() + 2u, late = 400u * ms / seq_engine_period_us();
        seq_chord_input_t in = { true, false, CHORD_FINGERED, 0, 59 };
        seq_hand_t one[SEQ_HANDS] = { { 1, true, 0, 0, 127 } };
        reset(&g); (void)heard_on(0); seq_engine_hands(one); seq_engine_chord_input(2, &in); run(2);
        KEY(3, 45, 90); KEY(3, 48, 90); KEY(3, 52, 90); run(few); HEARD("+45 +48 +52 ", 0); CHORD_IS(""); KEY(3, 45, 0); KEY(3, 48, 0); KEY(3, 52, 0); run(2); (void)heard_on(0);
        KEY(2, 45, 90); run(1); KEY(2, 48, 90); run(1); KEY(2, 52, 90); KEY(2, 72, 90); run(2); HEARD("+72 ", 0); CHORD_IS("");
        KEY(2, 55, 90); run(few); CHORD_IS("Am7"); HEARD("", 0);
        /* let go one after another, late: it stays */
        run(late); KEY(2, 45, 0); run(some); KEY(2, 48, 0); run(some); KEY(2, 52, 0); KEY(2, 55, 0); KEY(2, 72, 0); run(some); CHORD_IS("Am7"); HEARD("-72 ", 0);
        /* bound: F comes while a part of C is still held */
        KEY(2, 48, 90); KEY(2, 52, 90); KEY(2, 55, 90); run(late); CHORD_IS("C");
        KEY(2, 53, 90); KEY(2, 57, 90); run(1); KEY(2, 52, 0); KEY(2, 55, 0); run(some); CHORD_IS("F"); KEY(2, 48, 0); KEY(2, 53, 0); KEY(2, 57, 0); run(late); CHORD_IS("F");
        /* a short chord: whichever finger goes first, it is not looked for again among those left */
        for (int first = 0; first < 3; first++) {
            static const uint8_t gm[3] = { 55, 58, 50 };
            KEY(2, 48, 90); KEY(2, 52, 90); KEY(2, 55, 90); run(late); KEY(2, 48, 0); KEY(2, 52, 0); KEY(2, 55, 0); run(some); CHORD_IS("C");
            for (int i = 0; i < 3; i++) { KEY(2, gm[i], 90); run(few / 4u); }
            run(3u * some); CHORD_IS("Gm");
            KEY(2, gm[first], 0); run(some); CHORD_IS("Gm"); KEY(2, gm[(first + 1) % 3], 0); run(some); KEY(2, gm[(first + 2) % 3], 0); run(some); CHORD_IS("Gm");
        }
        /* the same bound to the one before: the old keys go in the middle of it */
        KEY(2, 48, 90); KEY(2, 52, 90); run(1); KEY(2, 57, 90); run(late); CHORD_IS("Am");
        KEY(2, 55, 90); KEY(2, 58, 90); KEY(2, 50, 90); run(few); KEY(2, 48, 0); KEY(2, 52, 0); KEY(2, 57, 0); run(few); KEY(2, 58, 0); run(some); CHORD_IS("Gm");
        KEY(2, 55, 0); KEY(2, 50, 0); run(late); CHORD_IS("Gm");
        /* the third comes late: no fifth in between, but a fifth that stays is one */
        KEY(2, 48, 90); KEY(2, 55, 90); run(2u * few); CHORD_IS("Gm"); KEY(2, 52, 90); run(few); CHORD_IS("C"); KEY(2, 48, 0); KEY(2, 52, 0); KEY(2, 55, 0); run(late);
        KEY(2, 50, 90); KEY(2, 57, 90); run(some); CHORD_IS("D5"); KEY(2, 50, 0); KEY(2, 57, 0); run(late);
        KEY(2, 48, 90); KEY(2, 55, 90); run(few); KEY(2, 48, 0); KEY(2, 55, 0); run(some); CHORD_IS("C5"); run(late);
        /* a key hit by mistake that made no chord */
        KEY(2, 55, 90); KEY(2, 58, 90); KEY(2, 59, 90); KEY(2, 50, 90); run(some); CHORD_IS("C5"); KEY(2, 59, 0); run(some); CHORD_IS("Gm");
        KEY(2, 55, 0); KEY(2, 58, 0); KEY(2, 50, 0); run(late); CHORD_IS("Gm");
        /* bass, single, also played */
        in.method = CHORD_ON_BASS; in.plays = true; seq_engine_chord_input(2, &in); run(1);
        KEY(2, 40, 90); KEY(2, 48, 90); KEY(2, 55, 90); run(few); CHORD_IS("C/E"); HEARD("+40 +48 +55 ", 0); KEY(2, 40, 0); KEY(2, 48, 0); KEY(2, 55, 0); run(2); HEARD("-40 -48 -55 ", 0);
        in.method = CHORD_FINGER_SINGLE; in.plays = false; seq_engine_chord_input(2, &in); run(1);
        KEY(2, 50, 90); run(few); CHORD_IS("D"); KEY(2, 49, 90); run(few); CHORD_IS("Dm");
        /* the settings change, the device goes while keys are held */
        seq_engine_chord_input(2, NULL); run(1); KEY(2, 49, 0); KEY(2, 50, 0); run(2); HEARD("", 0); KEY(2, 45, 90); KEY(2, 45, 0); run(few); HEARD("+45 -45 ", 0); CHORD_IS("Dm");
        in.high = 10; in.low = 20; seq_engine_chord_input(2, &in); run(1); KEY(2, 15, 90); KEY(2, 15, 0); run(2); HEARD("+15 -15 ", 0);
        in.low = 0; in.high = 127; in.method = CHORD_FINGERED; seq_engine_chord_input(2, &in); seq_engine_request_start(); run(20); (void)heard_on(0);
        KEY(2, 57, 90); KEY(2, 60, 90); KEY(2, 64, 90); run(few + 1); to_beat(); CHORD_IS("Am"); CHECK(heard_on(0)[0] != 0, "the pattern follows while it plays"); stop();
        seq_engine_release_input(); run(2);
    }

    /* chords as fast as they can come: nothing hangs */
    reset(&g); seq_engine_request_start();
    for (int i = 0; i < 4000; i++) {
        const seq_chord_t x = { (uint8_t)(i * 7 % 12), (uint8_t)(i % CHORD_TYPES), (uint8_t)(i % 5 ? 0xFF : i % 12) };
        seq_engine_set_chord(&x); run(1 + (uint32_t)(i % 40));
    }
    stop(); parse(0, &a, &b, &d);

    /* the file */
    static uint8_t buf[PROJECT_MAX_FILE];
    static project_pool_t pool;
    project_settings_t set, got;
    memset(&set, 0, sizeof set); set.tempo_x100 = 12000;
    g.parts[1].harm = (seq_rule_t){ HARM_BASS, 9, 28, 55, HARM_HELD_STOP };
    sec[1].chord_root = 9; sec[1].chord_type = CHORD_MIN7 + 1;
    sec[1].rule[0] = 1;
    size_t n = project_write(&g, &set, buf, sizeof buf);
    CHECK(n && project_read(buf, n, &pool, &got) == PROJECT_OK, "read");
    CHECK(memcmp(&pool.song.parts[1].harm, &g.parts[1].harm, sizeof(seq_rule_t)) == 0 && pool.song.parts[2].harm.rule == HARM_OFF, "rules");
    CHECK(pool.song.rule_count == 1 && harm_rule_same(&pool.rules[0], own) && pool.sections[1].rule[0] == 1, "its own rule");
    c = seq_source_chord(&pool.sections[1], &pool.song.parts[0].harm);
    CHECK(pool.sections[0].harmony == SEQ_HARMONY_ON && pool.sections[1].harmony == SEQ_HARMONY_ROOT && c.root == 9 && c.type == CHORD_MIN7, "sections");
    sec[1].chord_type = CHORD_TYPES + 1; CHECK(seq_song_validate(&g, NULL) == SEQ_ERR_HARMONY, "no such type"); sec[1].chord_type = 0;
    g.parts[0].harm.rule = HARM_RULES; CHECK(seq_song_validate(&g, NULL) == SEQ_ERR_HARMONY, "no such rule");
}

static void test_clock_join(void)
{
    uint32_t start = 0, at = 0, t = 0;
    reset(demo_song());
    seq_engine_set_clock_out(1, false);
    seq_engine_request_start();
    run(BAR / 2u);
    CHECK(clock_bytes(0, 0, 0xFA, &start) == 1 && clock_bytes(1, 0, 0xFA, &at) == 0 && clock_bytes(1, 0, 0xF8, &at) == 0, "only output 0");
    seq_engine_set_clock_out(1, true);
    run(BAR);
    CHECK(clock_bytes(1, 0, 0xFA, &at) == 1 && at == start + BAR, "Start at the bar: %u", at - start);
    CHECK(clock_bytes(0, at, 0xF8, &t) == clock_bytes(1, at, 0xF8, &t) && clock_bytes(1, 0, 0xF8, &t) > 0, "the same clocks from there");
    seq_engine_set_clock_out(1, false);
    run(BAR);
    CHECK(clock_bytes(1, 0, 0xFC, &at) == 1 && at <= start + BAR * 3u / 2u + SEQ_PPQN / 24u + 1u, "Stop soon: %u", at - start);
    CHECK(clock_bytes(1, at, 0xF8, &t) == 0, "then nothing");
    stop();
    CHECK(clock_bytes(1, 0, 0xFC, &at) == 1 && clock_bytes(0, 0, 0xFC, &at) == 1 && clock_bytes(0, 0, 0xFA, &at) == 1, "one Stop each");

    /* plugged in while the song plays; unplugged and back: Start again */
    reset(demo_song());
    midi_out_connect(2, false);
    seq_engine_request_start();
    run(BAR / 4u);
    midi_out_connect(2, true);
    run(BAR);
    CHECK(clock_bytes(2, 0, 0xFA, &at) == 1, "a device that comes gets Start");
    midi_out_connect(2, false); run(BAR / 4u); midi_out_connect(2, true); run(BAR);
    CHECK(clock_bytes(2, 0, 0xFA, &at) == 2, "and when it comes back");
    stop();
    CHECK(clock_bytes(2, 0, 0xFC, &at) == 1, "Stop");
    midi_out_connect(2, false);
}

/* ---- intro and ending ---- */

#define PLAYS(s, f) do { seq_engine_status(&st); CHECK(st.running && st.section == (s) && st.in_fill == (f), "plays %u%s%s, not %u", st.section, st.in_fill ? " (fill)" : "", st.running ? "" : " (stopped)", s); } while (0)

static void test_intro_ending(void)
{
    /* 0 Main A (fill 5), 1 Main B (fill 6), 2 Intro A, 3 Intro B, 4 Ending A, 5, 6 fills */
    static const char *const names[7] = { "Main A", "Main B", "Intro A", "Intro B", "Ending A", "Fill In AA", "Fill In BB" };
    static const seq_event_t ev[1] = { { 0, 5 * BAR, 0x90, 60, 90 } };
    static const seq_clip_t clip = { ev, 1, 2 * BAR };
    static seq_section_t sec[7];
    static seq_song_t g;
    seq_status_t st;
    seq_change_t ch;
    void *m = malloc(edit_memory_size());
    memset(&g, 0, sizeof g); memset(sec, 0, sizeof sec);
    for (int s = 0; s < 7; s++) { sec[s].name = names[s]; sec[s].bars = s < 5 ? 2 : 1; sec[s].fill = SEQ_NONE; sec[s].is_fill = s > 4; sec[s].pattern[0] = &clip; }
    sec[0].fill = 5; sec[1].fill = 6;
    sec[2].kind = sec[3].kind = SEQ_TYPE_INTRO; sec[2].next = sec[3].next = SEQ_NONE; sec[4].kind = SEQ_TYPE_ENDING;
    g.sections = sec; g.section_count = 7; g.meter_num = g.meter_den = 4; g.part_count = 1;
    CHECK(seq_song_validate(&g, NULL) == SEQ_OK && seq_section_next(&g, 2) == 0 && seq_section_next(&g, 3) == 1, "by the letter");

    /* an intro once, then its Main without the fill */
    reset(&g); seq_engine_request_section(3); seq_engine_request_start(); run(BAR);
    PLAYS(3, false); CHECK(seq_engine_change(&ch) && ch.target == 1 && ch.fill == SEQ_NONE && ch.target_pos == 2 * BAR, "it says what comes: %u", ch.target);
    run(BAR - 1); PLAYS(3, false); run(1); PLAYS(1, false); run(4 * BAR); PLAYS(1, false);
    stop();
    /* another one is chosen: it waits for the end, no fill; the last choice counts; a cancel: its own again */
    reset(&g); seq_engine_request_section(3); seq_engine_request_start(); run(10);
    seq_engine_request_section(1); run(2); seq_engine_request_section(0); run(2);
    CHECK(seq_engine_change(&ch) && ch.target == 0 && ch.fill == SEQ_NONE && ch.target_pos == 2 * BAR, "chosen"); run(BAR); PLAYS(3, false); run(BAR - 15); PLAYS(3, false); run(1); PLAYS(0, false); run(1);
    seq_engine_request_section(1); run(BAR + 1); PLAYS(6, true); stop();                 /* from a Main with the fill as always */
    reset(&g); seq_engine_request_section(2); seq_engine_request_start(); run(10); seq_engine_request_section(1); run(5); seq_engine_cancel_request(); run(2 * BAR); PLAYS(0, false); stop();
    /* from intro to intro and to the ending; a fill asked for in an intro */
    reset(&g); seq_engine_request_section(2); seq_engine_request_start(); run(10); seq_engine_request_fill(); run(BAR); PLAYS(2, false); seq_engine_request_section(3); run(BAR); PLAYS(3, false);
    seq_engine_request_section(4); run(2 * BAR); PLAYS(4, false);
    run(2 * BAR); seq_engine_status(&st); CHECK(!st.running && st.section == 3, "stopped, next time from %u", st.section); stop();

    /* the ending stops by itself, all notes off, Stop is sent; the next start is the Main before it */
    reset(&g); seq_engine_request_start(); run(10); seq_engine_request_section(4); run(BAR); PLAYS(4, false); run(2 * BAR - 11); PLAYS(4, false);
    run(1); seq_engine_status(&st); CHECK(!st.running && st.section == 0 && !st.in_fill, "after the ending: %d %u", st.running, st.section);
    int a, b, c; uint32_t at; parse(0, &a, &b, &c); CHECK(b == 1 && c == 1, "%d starts, %d stops", b, c); CHECK(clock_bytes(0, 0, 0xFC, &at) == 1, "Stop");
    run(BAR); seq_engine_request_start(); run(2); PLAYS(0, false);
    /* another section is chosen while the ending plays: it goes on */
    seq_engine_request_section(4); run(BAR); PLAYS(4, false); seq_engine_request_section(1); run(BAR); PLAYS(6, true); run(BAR); PLAYS(1, false); stop();
    /* chosen in its last ticks */
    reset(&g); seq_engine_request_section(4); seq_engine_request_start(); run(2 * BAR - 1); seq_engine_request_section(0); run(3); PLAYS(5, true); stop();
    /* recording repeats both */
    reset(&g); seq_engine_request_section(4); seq_engine_record(4, 0, 2 * BAR, false, 0, 0); seq_engine_request_start(); run(5 * BAR); PLAYS(4, false); seq_engine_record_off(); stop();

    /* the chain: its order and its repeats */
    edit_init(m); edit_load(&g);
    CHECK(edit_chain_insert(0, 2, 2) && edit_chain_insert(1, 1, 1) && edit_chain_insert(2, 4, 1) && edit_chain_insert(3, 0, 1), "chain");
    reset(edit_song()); seq_engine_chain(0); seq_engine_request_start(); run(3 * BAR); PLAYS(2, false); run(BAR + 1); PLAYS(1, false); run(3 * BAR); PLAYS(4, false); run(BAR); PLAYS(5, true); stop();

    /* edits */
    CHECK(edit_set_next(2, 1) && seq_section_next(edit_song(), 2) == 1 && !edit_set_next(2, 5) && !edit_set_next(2, 2) && !edit_set_next(0, 1), "NEXT");
    CHECK(edit_move(1, 0) && seq_section_next(edit_song(), 2) == 0 && !strcmp(seq_section_name(edit_song(), 0), "Main B"), "it moves along");
    CHECK(edit_undo(-1) && !edit_set_fill(2, 5) && edit_set_type(0, SEQ_TYPE_INTRO) && edit_song()->sections[0].fill == SEQ_NONE && edit_undo(-1), "an intro has no fill");
    static uint8_t buf[60000];
    static const project_settings_t set = { .tempo_x100 = 12000u };
    size_t size = project_write(edit_song(), &set, buf, sizeof buf);
    project_pool_t *pool = malloc(sizeof *pool);
    project_settings_t back;
    CHECK(size && project_read(buf, size, pool, &back) == PROJECT_OK && pool->song.sections[2].kind == SEQ_TYPE_INTRO && pool->song.sections[2].next == 1 && pool->song.sections[4].kind == SEQ_TYPE_ENDING && pool->song.sections[3].next == SEQ_NONE, "read back");
    free(pool);
    edit_load(&g);
    CHECK(edit_set_next(2, 1) && edit_delete(1) && edit_song()->sections[1].next == SEQ_NONE && seq_section_next(edit_song(), 1) == 0 && seq_section_next(edit_song(), 2) == 0, "it is gone: the next plain one");
    CHECK(edit_undo(-1) && edit_set_fill(1, SEQ_NONE) && edit_set_type(1, SEQ_TYPE_FILL) && edit_song()->sections[2].next == SEQ_NONE && seq_song_validate(edit_song(), NULL) == SEQ_OK, "it is a fill now");
    CHECK(edit_set_type(1, SEQ_TYPE_ENDING) && edit_song()->sections[1].kind == SEQ_TYPE_ENDING && !edit_song()->sections[1].is_fill, "and an ending");
    /* any requests, stops and edits: it never hangs, the song is right */
    reset(edit_song()); seq_engine_request_start();
    for (int i = 0; i < 6000; i++) {
        int r = rand() % 12;
        if (r < 5) seq_engine_request_section((uint8_t)(rand() % edit_song()->section_count));
        else if (r == 5) seq_engine_request_fill();
        else if (r == 6) seq_engine_cancel_request();
        else if (r == 7) seq_engine_request_start();
        else {
            if (r == 8) (void)edit_set_type((uint8_t)(rand() % 7), (seq_type_t)(rand() % SEQ_TYPES));
            else if (r == 9) (void)edit_set_next((uint8_t)(rand() % 7), (uint8_t)(rand() % 8 ? rand() % 7 : SEQ_NONE));
            else if (r == 10) (void)edit_set_fill((uint8_t)(rand() % 7), (uint8_t)(rand() % 3 ? rand() % 7 : SEQ_NONE));
            CHECK(seq_song_validate(edit_song(), NULL) == SEQ_OK, "right after %d", r);
            tempo_edit();
        }
        run((uint32_t)(rand() % 500));
        seq_engine_status(&st);
        if (st.section >= 7) { CHECK(0, "section %u", st.section); break; }
    }
    stop(); seq_engine_init(); free(m);
}

/* ---- the chords of the chain ---- */

static bool track_chord(const char *want)
{
    seq_chord_t c;
    char b[CHORD_NAME_BYTES] = "";
    if (seq_engine_chord(&c)) (void)chord_name(&c, b);
    if (strcmp(b, want)) printf("chord \"%s\", not \"%s\"\n", b, want);
    return strcmp(b, want) == 0;
}

static void test_chord_track(void)
{
    void *m = malloc(edit_memory_size());
    edit_init(m);
    edit_load(demo_song());
    edit_set_fill(0, SEQ_NONE); edit_set_fill(1, SEQ_NONE);
    edit_set_bars(0, 2); edit_set_bars(1, 2);
    #define CH(s, p, b, q, r, t) { s, p, b, q, r, (t) + 1, CHORD_NO_BASS }
    seq_chord_change_t c[] = { CH(0, 1, 0, 0, 9, CHORD_MIN7), CH(0, 1, 1, 2, 2, CHORD_MAJ), CH(0, 2, 0, 0, 5, CHORD_MAJ), { 1, 1, 1, 0, 0, 0, CHORD_NO_BASS } };
    CHECK(!edit_set_chords(c, 1, "chord", "x"), "no chain, no place");
    edit_chain_insert(0, 0, 2); edit_chain_insert(1, 1, 1); edit_chain_loop(true);      /* A A B, 2 bars each */
    CHECK(edit_set_chords(c, 4, "chord", "x") && edit_song()->chord_count == 4, "%s", edit_error());
    seq_chord_change_t bad[2] = { c[1], c[0] };
    CHECK(!edit_set_chords(bad, 2, "chord", "x") && edit_song()->chord_count == 4, "not sorted");
    bad[0] = c[0]; bad[0].type = CHORD_TYPES + 1; CHECK(!edit_set_chords(bad, 1, "chord", "x"), "no such type");
    const seq_song_t *g = edit_song();
    uint32_t bar = seq_song_bar_ticks(g), beat = bar / 4u;

    /* played: from its beat until the next one, one played by hand too; again in the loop */
    const seq_chord_t e = { 4, CHORD_MAJ, CHORD_NO_BASS };
    reset(g); seq_engine_chain(0); run(1); seq_engine_request_start();
    run(1);              CHECK(track_chord("Am7"), "bar 1");
    run(bar + 2u * beat - 1u); CHECK(track_chord("Am7"), "bar 2 beat 2");
    run(1);              CHECK(track_chord("D"), "bar 2 beat 3");
    seq_engine_set_chord(&e); run(beat); CHECK(track_chord("E"), "by hand");
    run(beat);           CHECK(track_chord("F"), "bar 3: the next change");
    run(2u * bar);       CHECK(track_chord("F"), "B goes on with it");
    run(bar);            CHECK(track_chord(""), "N.C.");
    run(bar);            CHECK(track_chord("Am7"), "the loop");
    stop(); run(2);

    /* from a later step the one that rules there; a chord played before the start gives way */
    seq_engine_set_chord(&e); run(2); seq_engine_chain(1); run(2); seq_engine_request_start(); run(2);
    CHECK(track_chord("F"), "from step 2"); stop(); run(2);
    /* outside the chain nothing touches the chord that is played */
    seq_engine_set_chord(&e); seq_engine_request_section(0); seq_engine_request_start(); run(3u * bar); CHECK(track_chord("E"), "no chain"); stop(); run(2);

    /* the changes go with their steps, one that is deleted takes them away, undo brings them back */
    CHECK(edit_chain_insert(0, 1, 1) && edit_song()->chords[0].step == 1 && edit_song()->chords[3].step == 2, "a step before");
    CHECK(edit_chain_delete(1) && edit_song()->chord_count == 1 && edit_song()->chords[0].step == 1, "the step is gone: %u", edit_song()->chord_count);
    CHECK(edit_undo(-1) && edit_undo(-1) && edit_song()->chord_count == 4 && !memcmp(edit_song()->chords, c, sizeof c), "undo");

    /* the file */
    static uint8_t buf[60000];
    static const project_settings_t set = { .tempo_x100 = 12000u };
    size_t size = project_write(edit_song(), &set, buf, sizeof buf);
    project_pool_t *pool = malloc(sizeof *pool);
    project_settings_t back;
    CHECK(size && project_read(buf, size, pool, &back) == PROJECT_OK && pool->song.chord_count == 4 && !memcmp(pool->song.chords, c, sizeof c), "read back");
    free(pool);

    /* keys that are recorded: the place comes with them, and the chain leaves its own chords out */
    seq_chord_input_t in = { true, false, CHORD_FINGERED, 0, 59 };
    seq_chord_played_t p;
    const uint32_t few = 9000u / seq_engine_period_us() + 2u;
    reset(edit_song()); seq_engine_chord_input(2, &in); run(2);
    KEY(2, 48, 90); KEY(2, 52, 90); KEY(2, 55, 90); run(few); CHECK(track_chord("C") && !seq_engine_chord_played(&p), "not recorded");
    KEY(2, 48, 0); KEY(2, 52, 0); KEY(2, 55, 0); run(2); seq_engine_record_chords(true);
    KEY(2, 50, 90); KEY(2, 54, 90); KEY(2, 57, 90); run(few); CHECK(seq_engine_chord_played(&p) && !p.chain && p.chord.root == 2 && !seq_engine_chord_played(&p), "while it stands");
    KEY(2, 50, 0); KEY(2, 54, 0); KEY(2, 57, 0); run(2);
    seq_engine_chain(0); run(1); seq_engine_request_start(); run(bar + 10u); CHECK(track_chord("Am7"), "the chain has its own");
    KEY(2, 48, 90); KEY(2, 52, 90); KEY(2, 55, 90); run(few);
    CHECK(seq_engine_chord_played(&p) && p.chain && p.step == 0 && p.pass == 1 && p.pos == bar, "on the beat: %u", (unsigned)p.pos);
    KEY(2, 48, 0); KEY(2, 52, 0); KEY(2, 55, 0); run(beat / 2u); KEY(2, 48, 90); KEY(2, 52, 90); KEY(2, 55, 90); run(few);
    CHECK(seq_engine_chord_played(&p) && p.pos > bar + beat / 2u && p.pos < bar + beat, "after it: %u", (unsigned)p.pos);
    run(3u * bar); CHECK(track_chord("C"), "none of the chain any more");
    stop(); seq_engine_record_chords(false); seq_engine_release_input(); run(2);
    seq_engine_chain(0); run(1); seq_engine_request_start(); run(2); CHECK(track_chord("Am7"), "played back"); stop();
    seq_engine_init();
    free(m);
}

int main(void)
{
    test_clock_join();
    test_harmony();
    test_harmony_edit();
    test_instruments();
    test_play_fx();
    test_jobs();
    test_midi_parser();
    test_record();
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
    test_slots();
    test_cancel();
    test_fill_on_demand();
    test_time_to_change();
    test_mute_now();
    test_mix();
    test_solo();
    test_panic();
    test_ctl_map();
    test_oxygen();
    test_edit();
    test_edit_playing();
    test_parts();
    test_chain();
    test_chain_edit();
    test_tempo_changes();
    test_init_changes();
    test_chord_track();
    test_intro_ending();
    printf(failures ? "%d FAILURE(S)\n" : "ALL TESTS PASSED\n", failures);
    return failures ? 1 : 0;
}
