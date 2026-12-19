/*
 * ui_test.c - runs app/ on a fake board: controls, messages and the screen.
 * The screen has two frame buffers like the real board. After every step the
 * incrementally drawn frame must be identical to one drawn from scratch.
 * ui_test --bmp DIR saves the checked screens as BMP files.
 */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "app.h"
#include "board.h"
#include "gfx.h"
#include "ui.h"
#include "ctl_map.h"
#include "midi_out.h"
#include "seq_engine.h"
#include "mock_song.h"
#include "demo_pattern.h"

#define BAR (4u * SEQ_PPQN)

/* ---- fake board ---- */
static uint16_t fbs[3][BOARD_FB_W * BOARD_FB_H];
static uint16_t *back = fbs[0], *front = fbs[1];
static bool     redirect, fb_busy, button;
static uint32_t ms, frames;
static bool     led[BOARD_LED_COUNT];
static int      tx_busy[SEQ_MIDI_PORTS];
static board_touch_t finger[BOARD_TOUCH_MAX];
static int      n_fingers = -1;             /* -1 = no touch panel */

void      board_led(uint8_t i, bool on) { led[i] = on; }
bool      board_button(void) { return button; }
int       board_touch(board_touch_t t[BOARD_TOUCH_MAX])
{
    for (int i = 0; i < n_fingers; i++) t[i] = finger[i];
    return n_fingers;
}
uint32_t  board_millis(void) { return ms; }
uint16_t *board_fb(void) { return redirect ? fbs[2] : fb_busy ? 0 : back; }
void      board_fb_flush(void)
{
    if (redirect) return;
    uint16_t *t = front; front = back; back = t;
    frames++;
}
void seq_port_midi_tx(uint8_t p, const uint8_t *d, uint16_t n) { (void)d; (void)n; tx_busy[p] = 1; }
void seq_port_click(bool a, uint8_t l) { (void)a; (void)l; }

static int failures;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); failures++; } } while (0)

static void ticks(uint32_t n)
{
    while (n--) {
        seq_engine_tick();
        for (uint8_t p = 0; p < SEQ_MIDI_PORTS; p++) while (tx_busy[p]) { tx_busy[p] = 0; midi_out_tx_done(p); }
    }
}

static uint32_t max_px, sum_px, polls;

static uint32_t act_at;                     /* mirrors the 50 ms activity period of app.c */
static void poll(uint32_t dt)
{
    ms += dt;
    app_poll();
    if (ms - act_at >= 50u) act_at = ms;
    uint32_t px = gfx_pixels();
    if (px > max_px) max_px = px;
    sum_px += px;
    polls++;
}

/* n ticks with the main loop running every 10 ms (120 BPM: ~1 tick per ms) */
static void run(uint32_t n)
{
    while (n) {
        uint32_t k = n < 10u ? n : 10u;
        ticks(k);
        poll(10);
        n -= k;
    }
}

static const char *bmp_dir;
static void save(const char *name, const uint16_t *fb)
{
    if (!bmp_dir) return;
    char path[512];
    uint8_t h[54] = { 'B', 'M' };
    uint32_t size = 54u + 800u * 480u * 3u, off = 54, bi = 40, w = 800, ht = 480;
    memcpy(h + 2, &size, 4); memcpy(h + 10, &off, 4); memcpy(h + 14, &bi, 4); memcpy(h + 18, &w, 4); memcpy(h + 22, &ht, 4);
    h[26] = 1; h[28] = 24;
    snprintf(path, sizeof path, "%s/%s.bmp", bmp_dir, name);
    FILE *f = fopen(path, "wb");
    if (!f) { printf("cannot write %s\n", path); failures++; return; }
    fwrite(h, 1, 54, f);
    for (int y = 479; y >= 0; y--) for (int x = 0; x < 800; x++) {
        uint16_t c = fb[y * 800 + x];
        uint8_t p[3] = { (uint8_t)((c & 31) * 255 / 31), (uint8_t)((c >> 5 & 63) * 255 / 63), (uint8_t)((c >> 11) * 255 / 31) };
        fwrite(p, 1, 3, f);
    }
    fclose(f);
}

static int diff(const uint16_t *a, const uint16_t *b)
{
    for (int i = 0; i < 800 * 480; i++) if (a[i] != b[i]) return i;
    return -1;
}

/* The frame on the screen must equal a frame drawn from scratch. */
static void check_screen(const char *name)
{
    poll(10);                               /* show the last command */
    while (ms + 10u - act_at >= 50u) poll(10);
    redirect = true;                        /* same state, 10 ms later, into a third buffer */
    ui_invalidate();
    ms += 10u;
    app_poll();
    (void)gfx_pixels();
    redirect = false;
    int d = diff(front, fbs[2]);
    CHECK(d < 0, "screen %s differs from a full redraw at %d,%d", name, d % 800, d / 800);
    save(name, front);
}

/* scratch: make the app forget the third buffer */
static void resync(void) { ui_invalidate(); poll(10); poll(10); (void)gfx_pixels(); }

static void cmd(ctl_action_t a, int v)
{
    ctl_cmd_t c = { a, (int16_t)v };
    app_command(&c);
    ticks(2);                               /* human speed: the engine takes it before the next one */
}
#define SAYS(t) CHECK(strcmp(app_message(), t) == 0, "message \"%s\", expected \"%s\"", app_message(), t)

static void key(uint8_t usage, uint8_t mods)
{
    ctl_cmd_t c;
    CHECK(ctl_from_hid_key(usage, mods, &c), "key %02x has a function", usage);
    app_command(&c);
    ticks(2);                               /* human speed: the engine takes it before the next one */
}

static void test_screens(void)
{
    app_usb_status(APP_USB_VBUS | APP_USB_DEV | APP_USB_KBD | APP_USB_MIDI);
    ctl_set_midi_map(CTL_MIDI_NANOKONTROL);
    app_init_song(mock_song(6));
    run(5);
    cmd(CTL_STOP, 0);                       /* it would start by itself */
    run(1);
    run(3000);
    check_screen("1-stopped");
    resync();
    CHECK(!led[0] && !led[3], "LEDs off while stopped");

    cmd(CTL_SECTION, 1);
    SAYS("Start section: Verse");
    run(2500);                              /* the message goes away after 2 s */
    CHECK(app_message()[0] == 0, "message gone");
    key(0x2C, 0);
    SAYS("Play: Verse");
    run(2u * BAR + 100u);                   /* bar 3 */
    check_screen("2-playing");
    resync();
    CHECK(led[0], "LD1 on while playing");

    run(BAR / 4u);                          /* both buffers are complete again */
    max_px = sum_px = polls = 0;
    run(4u * BAR);
    printf("drawing while playing: max %lu px per frame, average %lu px per 10 ms (full screen 384000)\n",
           (unsigned long)max_px, (unsigned long)(sum_px / polls));
    CHECK(max_px < 384000u / 3u, "playing never redraws a large part of the screen");
    check_screen("2b-playing-bar-7");
    resync();

    cmd(CTL_SECTION, 2);
    SAYS("Chorus: enters at bar 9");        /* fill in bar 8 */
    check_screen("3a-request-message");
    resync();
    run(2100);
    cmd(CTL_SWITCH_MODE, 0); SAYS("Switch: at section end");
    cmd(CTL_SWITCH_MODE, 0); SAYS("Switch: at next bar");
    run(10);
    seq_status_t st;
    seq_engine_status(&st);
    CHECK(st.in_fill, "the fill started");
    check_screen("4-fill");
    resync();
    CHECK(led[3], "LD4 on during a fill");

    run(BAR);
    seq_engine_status(&st);
    CHECK(!st.in_fill && st.section == 2, "in Chorus (%u)", st.section);
    cmd(CTL_SWITCH_MODE, 0);                /* END: the request waits for the end of the section */
    run(BAR - st.section_pos % BAR + 2u * SEQ_PPQN);
    cmd(CTL_SECTION, 3);
    run(2200);
    check_screen("3c-waiting-bars");        /* more than 8 beats: counted in bars */
    resync();
    cmd(CTL_SWITCH_MODE, 0);                /* BAR */

    /* as makiety/01-play.svg: Verse, bar 3 beat 4, Chorus waits */
    cmd(CTL_STOP, 0);
    cmd(CTL_SECTION, 1);
    cmd(CTL_START, 0);
    run(2u * BAR + 3u * SEQ_PPQN - 50u);
    cmd(CTL_SECTION, 2); SAYS("Chorus: enters at bar 5");
    poll(2100);
    run(70);
    check_screen("3-waiting");
    resync();
}

static void test_commands(void)
{
    seq_status_t st;
    app_init_song(mock_song(10));
    run(BAR / 2u);
    key(0x3B, 0); SAYS("Verse: enters at bar 3");                  /* F2 */
    key(0x4C, 0); SAYS("Cancelled: Verse");
    run(10);
    key(0x4C, 0); SAYS("Nothing to cancel");
    key(0x44, 0); SAYS("Intro has no fill");
    key(0x1E, 0); SAYS("Mute: 1 Bass");
    CHECK(seq_engine_muted(0), "part 1 muted");
    key(0x1E, 0); SAYS("Unmute: 1 Bass");
    key(0x27, 0); SAYS("Keys and controller: parts 9–16");
    key(0x1F, 0); SAYS("Mute: 10 Drums");
    key(0x25, 0); SAYS("Part 16 is empty");
    check_screen("5-mute-bank-2");
    resync();
    key(0x27, 0); key(0x27, 0); key(0x27, 0); SAYS("Keys and controller: parts 1–8");
    key(0x43, 0); SAYS("Sections 9–16");
    key(0x3D, 0); SAYS("Section 12 is empty");
    key(0x3B, 0); SAYS("Przejście: enters at bar 3");
    run(400);
    check_screen("6-section-bank-2");
    resync();
    key(0x43, 0); SAYS("Sections 1–8");                            /* empty banks are skipped */
    key(0x42, 0); SAYS("Sections 9–16");
    key(0x4C, 0);
    key(0x50, 0);                                                  /* left from Intro: the last one */
    run(5);
    seq_engine_status(&st);
    CHECK(st.pending == 9, "previous of the first = the last, not a fill (%u)", st.pending);
    key(0x4F, 0); SAYS("Intro: enters at bar 2");
    key(0x4C, 0);
    run(5);
    key(0x1F, 0x01); SAYS("SECTIONS: Coming soon");
    run(2500);
    key(0x29, 0);
    CHECK(app_message()[0] == 0 && seq_engine_running(), "Esc on PLAY: nothing, the song plays on");
    uint16_t t = app_tempo();
    cmd(CTL_TEMPO_FADER, 127);
    CHECK(app_tempo() == t, "tempo fader ignored while playing");
    key(0x52, 0); SAYS("Tempo: 121.00");
    key(0x2D, 0x01); SAYS("Tempo: 120.99");
    key(0x2C, 0); SAYS("Stop");
    run(5);
    CHECK(!seq_engine_running(), "Space stops");
    cmd(CTL_TEMPO_FADER, 127); SAYS("Tempo: 300.00");
    cmd(CTL_TEMPO_FADER, 0); SAYS("Tempo: 25.00");
    cmd(CTL_STOP, 0); SAYS("Stopped: all notes off");
    key(0x0E, 0); SAYS("Metronome: on, MIDI + headphones");
    key(0x0F, 0); SAYS("Metronome: MIDI only");
    key(0x0E, 0); SAYS("Metronome: off");

    /* the section already requested is the base for the next step */
    key(0x2C, 0);
    run(5);
    key(0x4F, 0); run(5); key(0x4F, 0); run(5);
    seq_engine_status(&st);
    CHECK(st.pending == 2, "right, right = two sections on (%u)", st.pending);

    /* unplugging does not stop the music; a waiting section has priority */
    app_usb_status(APP_USB_VBUS | APP_USB_KBD);
    check_screen("7-waiting-nk-unplugged");
    resync();
    key(0x4C, 0);
    check_screen("8-nk-unplugged");
    resync();
    CHECK(seq_engine_running(), "unplugging the controller does not stop the song");
    app_usb_status(APP_USB_VBUS | APP_USB_KBD | APP_USB_MIDI);

    /* USER button */
    run(20); button = true; run(40);
    CHECK(!seq_engine_running(), "USER stops");
    button = false; run(40);

    /* display busy: nothing is lost, the change is drawn later */
    fb_busy = true;
    key(0x1E, 0);
    run(50);
    fb_busy = false;
    check_screen("9-after-busy");
    resync();
}

/* ---- touch ---- */

static void down(int i, int x, int y)       /* finger i comes down or moves */
{
    finger[i].id = (uint8_t)(i + 3);
    finger[i].x = (int16_t)x;
    finger[i].y = (int16_t)y;
    if (i >= n_fingers) n_fingers = i + 1;
    poll(10); ticks(2);
}
static void up(void) { n_fingers = 0; poll(10); ticks(2); }
static void tap(int x, int y) { down(0, x, y); up(); }
static void hold(int x, int y, uint32_t t) { down(0, x, y); poll(t); ticks(2); }

/* every point of the zones in makiety/strefy.csv gives the right target */
static void test_zones(void)
{
    static const struct { int x, y, w, h; ui_target_t t; } z[] = {
        { 4, 0, 88, 52, UI_TRANSPORT }, { 92, 0, 176, 52, UI_POSITION }, { 268, 0, 88, 52, UI_TEMPO },
        { 356, 0, 176, 52, UI_PROJECT }, { 532, 0, 88, 52, UI_SWITCH }, { 620, 0, 88, 52, UI_CLICK },
        { 708, 0, 88, 52, UI_DEVICES }, { 4, 56, 352, 84, UI_NONE }, { 356, 56, 352, 84, UI_NEXT },
        { 708, 56, 88, 84, UI_FILL }, { 708, 142, 88, 64, UI_SECTION_BANK }, { 4, 406, 792, 24, UI_NONE },
    };
    int bad = 0, arg;
    for (unsigned i = 0; i < sizeof z / sizeof z[0]; i++)
        for (int y = z[i].y; y < z[i].y + z[i].h; y++) for (int x = z[i].x; x < z[i].x + z[i].w; x++)
            if (ui_hit(x, y, &arg) != z[i].t || arg != 0) bad++;
    for (int x = 4; x < 796; x++) {
        int c = (x - 4) / 88;
        for (int y = 142; y < 206; y++) if (c < 8 && (ui_hit(x, y, &arg) != UI_SECTION || arg != c)) bad++;
        for (int y = 210; y < 402; y++) {
            int r = (y - 210) / 48;
            if (ui_hit(x, y, &arg) != (c < 8 ? UI_PART : UI_PART_BANK) || arg != (c < 8 ? r * 8 + c : r)) bad++;
        }
        for (int y = 432; y < 480; y++) if (ui_hit(x, y, &arg) != UI_TAB || arg != c) bad++;
    }
    CHECK(bad == 0, "%d points of the screen give a wrong zone", bad);
    CHECK(ui_hit(0, 220, &arg) == UI_PART && arg == 0, "left edge of the screen = column 1");
    CHECK(ui_hit(799, 479, &arg) == UI_TAB && arg == 8, "last point of the screen = BACK");
}

static void test_touch(void)
{
    seq_status_t st;
    n_fingers = 0;
    app_usb_status(0);
    app_init_song(mock_song(10));
    run(BAR / 2u);
    check_screen("10-touch-only");
    resync();

    /* while playing these act when the finger comes down */
    down(0, 136, 174); SAYS("Verse: enters at bar 3");
    poll(700); ticks(2); SAYS("Verse: enters at bar 3");           /* holding adds nothing */
    up();
    seq_engine_status(&st);
    CHECK(st.pending == 1, "section 2 waits (%u)", st.pending);
    down(0, 500, 100); SAYS("Verse: enters at bar 3");             /* cancel only when it goes up */
    up(); SAYS("Cancelled: Verse");
    run(10);
    tap(500, 100); SAYS("Nothing to cancel");
    tap(750, 100); SAYS("Intro has no fill");
    down(0, 48, 230); SAYS("Mute: 1 Bass");
    CHECK(seq_engine_muted(0), "part 1 muted at once");
    down(1, 136, 230); SAYS("Mute: 2 Lead");                       /* the first finger is still down */
    down(2, 136, 280); SAYS("Mute: 10 Drums");                     /* any part, not only of the bank */
    CHECK(seq_engine_muted(0) && seq_engine_muted(1) && seq_engine_muted(9), "three fingers: three mutes");
    up();
    CHECK(seq_engine_muted(0) && seq_engine_muted(1) && seq_engine_muted(9), "lifting changes nothing");
    check_screen("11-touch-mutes");
    resync();
    tap(48, 230); SAYS("Unmute: 1 Bass");
    tap(660, 260); SAYS("Part 16 is empty");

    /* one finger lifted, the other keeps its zone (the list is re-ordered) */
    down(0, 570, 20); down(1, 750, 280);
    finger[0] = finger[1]; n_fingers = 1; poll(10); ticks(2); SAYS("Switch: at section end");
    up(); SAYS("Keys and controller: parts 9–16");
    tap(570, 20); SAYS("Switch: at next bar");

    /* banks */
    tap(750, 170); SAYS("Sections 9–16");
    hold(750, 170, 650); SAYS("Sections 1–8");
    up(); SAYS("Sections 1–8");

    /* sliding off the button calls it off */
    tap(660, 20); SAYS("Metronome: on, MIDI + headphones");
    down(0, 660, 20); down(0, 660, 150); up(); SAYS("Metronome: on, MIDI + headphones");
    hold(660, 20, 650); SAYS("Metronome: MIDI only");
    up(); SAYS("Metronome: MIDI only");
    tap(660, 20); SAYS("Metronome: off");

    /* tempo: 8 px = 1 BPM, up or right is faster; also outside the field */
    cmd(CTL_TEMPO_DELTA, 12000 - app_tempo());
    uint16_t t = app_tempo();
    down(0, 310, 30); down(0, 310, 24);
    CHECK(app_tempo() == t, "6 px: nothing");
    down(0, 310, 14); CHECK(app_tempo() == t + 200, "16 px up: +2 (%u)", app_tempo());
    down(0, 310, 18); down(0, 310, 13); CHECK(app_tempo() == t + 200, "a trembling finger changes nothing");
    down(0, 394, 14); CHECK(app_tempo() == t + 1200, "84 px right: +10 (%u)", app_tempo());
    down(0, 310, 190); CHECK(app_tempo() == t - 2000, "160 px down: -20 (%u)", app_tempo());
    char msg[96]; strcpy(msg, app_message());
    up(); SAYS(msg);

    /* tabs and fixed buttons */
    tap(136, 450); SAYS("SECTIONS: Coming soon");
    tap(570, 450); SAYS("UNDO: Coming soon");
    tap(660, 450); SAYS("MENU: Coming soon");
    run(2500);
    tap(48, 450); tap(750, 450); tap(100, 100);
    CHECK(app_message()[0] == 0, "PLAY, BACK and NOW do nothing here");

    /* stopped: holding a section or part is not a tap */
    down(0, 48, 20); SAYS("Stop"); up(); run(5);
    CHECK(!seq_engine_running(), "stopped by touch");
    hold(224, 174, 100); SAYS("Stop"); up(); SAYS("Start section: Chorus");
    hold(48, 174, 650); SAYS("SECTIONS: Coming soon"); up(); run(5);
    seq_engine_status(&st);
    CHECK(st.section == 2, "holding does not change the start section (%u)", st.section);
    bool was = seq_engine_muted(2);
    hold(224, 230, 650); SAYS("PARTS: Coming soon"); up();
    CHECK(seq_engine_muted(2) == was, "holding does not mute");
    tap(224, 230);
    CHECK(seq_engine_muted(2) != was, "a tap does");

    /* start, fill */
    tap(48, 20); SAYS("Play: Chorus");
    run(50);
    CHECK(seq_engine_running(), "started by touch");

    /* the panel stops answering with a finger on it: not a tap */
    bool end = seq_engine_switch_mode() == SEQ_SWITCH_END;
    down(0, 570, 20); n_fingers = -1; poll(10); n_fingers = 0; poll(10);
    CHECK((seq_engine_switch_mode() == SEQ_SWITCH_END) == end, "a lost panel is not a tap");
}

int main(int argc, char **argv)
{
    if (argc == 3 && strcmp(argv[1], "--bmp") == 0) bmp_dir = argv[2];
    test_screens();
    test_commands();
    test_zones();
    test_touch();
    app_init();                             /* the built-in demo */
    run(500);
    check_screen("demo");
    printf(failures ? "%d FAILURE(S)\n" : "ALL UI TESTS PASSED\n", failures);
    return failures ? 1 : 0;
}
