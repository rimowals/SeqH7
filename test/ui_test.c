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
#include "app_priv.h"
#include "board.h"
#include "gfx.h"
#include "ui.h"
#include "mapping.h"
#include "usb_in.h"
#include "usb_out.h"
#include "devices.h"
#include "typing.h"
#include "ctl_map.h"
#include "midi_out.h"
#include "seq_engine.h"
#include "mock_song.h"
#include "sounds.h"
#include "parts.h"
#include "pattern.h"
#include "demo_pattern.h"
#include "song.h"
#include "tracks.h"
#include "control.h"
#include "encoder.h"
#include "splash.h"
#include "hands.h"
#include "inputs.h"
#include "metronome.h"
#include "harms.h"
#include "chords.h"
#include "projects.h"
#include "import.h"
#include <stdarg.h>
#include "version.h"
#include "song_edit.h"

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
static int  enc_turned;
static bool enc_down;
int       board_encoder(bool *pressed) { int d = enc_turned; enc_turned = 0; *pressed = enc_down; return d; }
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
static int8_t  usb_device[SEQ_MIDI_PORTS];
static uint8_t usb_cable[SEQ_MIDI_PORTS];
void board_midi_out(uint8_t port, int device, uint8_t cable) { usb_device[port] = (int8_t)device; usb_cable[port] = cable; }
static char notes_sent[400];                /* note-ons, "C10 36 " = output 2 channel 10 key 36 */
static char setup_sent[4000];               /* control and program changes, "A1 C33 " = OUT-A channel 1 program 33 */
static uint32_t notes_on;             /* sent on all outputs */
void seq_port_midi_tx(uint8_t p, const uint8_t *d, uint16_t n)
{
    for (uint16_t i = 0; i + 2u < n; i++) if ((d[i] & 0xF0u) == 0x90u && d[i + 2u] != 0u) notes_on++;
    size_t at = strlen(setup_sent);
    for (uint16_t i = 0; i + 1u < n && at < sizeof setup_sent - 40u; i++) {
        int ch = (d[i] & 15) + 1;
        if ((d[i] & 0xF0) == 0xC0) at += (size_t)sprintf(setup_sent + at, "%c%d P%d ", 'A' + p, ch, d[i + 1u]);
        if ((d[i] & 0xF0) == 0xB0 && i + 2u < n) at += (size_t)sprintf(setup_sent + at, "%c%d %d=%d ", 'A' + p, ch, d[i + 1u], d[i + 2u]);
    }
    at = strlen(notes_sent);
    for (uint16_t i = 0; i + 2u < n && at < sizeof notes_sent - 20u; i++) {
        if ((d[i] & 0xF0) == 0x90 && d[i + 2u]) at += (size_t)sprintf(notes_sent + at, "%c%d %d ", 'A' + p, (d[i] & 15) + 1, d[i + 1u]);
    }
    tx_busy[p] = 1;
}
#define SENT(t) do { run(60); CHECK(strcmp(setup_sent, t) == 0, "sent \"%s\", expected \"%s\"", setup_sent, t); setup_sent[0] = 0; } while (0)
void seq_port_click(bool a, uint8_t l) { (void)a; (void)l; }

void *board_memory(uint32_t n) { static void *p; if (n > 0x01C00000u) { printf("%u bytes: the board has 28 MB\n", (unsigned)n); exit(1); } if (!p) { p = calloc(1, n); printf("memory: %u KB\n", (unsigned)(n / 1024u)); } return p; }

/* ---- fake card: files in memory; after `power` changes everything fails ---- */
static struct { char name[STORAGE_PATH_BYTES]; uint8_t *data; uint32_t size; bool freed; } disk[40];
static bool split;                          /* power lost in a rename leaves both names on one file */
static storage_state_t card_state = STORAGE_NO_CARD;
static int power = -1;                      /* -1 = never */

static int slot(const char *n) { for (int i = 0; i < 40; i++) if (disk[i].data && !strcmp(disk[i].name, n)) return i; return -1; }
static bool alive(void) { if (power < 0) return true; if (power == 0) return false; power--; return true; }
storage_state_t storage_state(void) { return card_state; }
uint32_t storage_free_mb(void) { return 7372; }
static char made[4][STORAGE_FOLDER_BYTES];                   /* folders with nothing in them */
static bool is_folder(const char *n)
{
    size_t k = strlen(n);
    for (int i = 0; i < 4; i++) if (made[i][0] && !strcmp(made[i], n)) return true;
    for (int i = 0; i < 40; i++) if (disk[i].data && !strncmp(disk[i].name, n, k) && disk[i].name[k] == '/') return true;
    return false;
}
bool storage_exists(const char *n) { return slot(n) >= 0 || is_folder(n); }
int storage_list(const char *folder, storage_file_t *f, int max)
{
    int n = 0;
    size_t k = strlen(folder) + (folder[0] != 0);
    if (strchr(folder, '/') && !is_folder(folder)) return -1;
    for (int i = 0; i < 44 && n < max; i++) {
        const char *p = i < 4 ? made[i] : disk[i - 4].data ? disk[i - 4].name : "";
        if (!p[0] || strncmp(p, folder, strlen(folder)) || strlen(p) <= k || (k && p[k - 1] != '/')) continue;
        const char *end = strchr(p + k, '/');
        if (i >= 4 && !end) continue;
        size_t len = end ? (size_t)(end - p) - k : strlen(p + k);
        bool twice = false;
        for (int j = 0; j < n; j++) if (strlen(f[j].name) == len && !strncmp(f[j].name, p + k, len)) twice = true;
        if (twice) continue;
        snprintf(f[n].name, sizeof f[n].name, "%.*s", (int)len, p + k);
        f[n].size = 0u;
        f[n++].folder = true;
    }
    for (int i = 0; i < 40 && n < max; i++) {
        if (!disk[i].data || strncmp(disk[i].name, folder, strlen(folder)) || (k && disk[i].name[k - 1] != '/') || strchr(disk[i].name + k, '/')) continue;
        strcpy(f[n].name, disk[i].name + k);
        f[n].folder = false;
        f[n++].size = disk[i].size;
    }
    return n;
}
int32_t storage_read(const char *n, uint8_t *b, uint32_t cap)
{
    int i = slot(n);
    if (i < 0 || disk[i].size > cap) return -1;
    memcpy(b, disk[i].data, disk[i].size);
    return (int32_t)disk[i].size;
}
bool storage_remove(const char *n)
{
    int i = slot(n);
    if (i < 0) return true;
    if (!alive()) return false;
    bool shared = false;
    for (int k = 0; k < 40; k++) if (k != i && disk[k].data == disk[i].data) shared = disk[k].freed = true;
    if (!shared) free(disk[i].data);
    disk[i].data = 0;
    return true;
}
bool storage_write(const char *n, const uint8_t *b, uint32_t size)
{
    if (!storage_remove(n)) return false;
    bool ok = alive();                      /* power lost while writing: half a file */
    for (int i = 0; i < 40; i++) if (!disk[i].data) {
        strcpy(disk[i].name, n);
        disk[i].data = malloc(size + 1u);
        disk[i].freed = false;
        disk[i].size = ok ? size : size / 2u;
        memcpy(disk[i].data, b, disk[i].size);
        return ok;
    }
    return false;
}
bool storage_rename(const char *a, const char *b)
{
    int i = slot(a);
    if (i < 0 || slot(b) >= 0) return false;
    if (!alive()) {
        for (int k = 0; k < 40 && split; k++) if (!disk[k].data) {
            disk[k] = disk[i];
            strcpy(disk[k].name, b);
            split = false;
        }
        return false;
    }
    strcpy(disk[i].name, b);
    return true;
}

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
    while (ms + 10u - act_at >= 50u || (ms + 10u) / 50u != (ms - 10u) / 50u) poll(10);      /* nothing blinks in between */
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
    key(0x21, 0x01); run(5); key(0x29, 0);                        /* SONG, back */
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
static void tap(int x, int y) { down(0, x, y); up(); poll(10); }     /* the result is drawn before the next one */
static void hold(int x, int y, uint32_t t) { down(0, x, y); poll(t); ticks(2); }

/* every point of the zones in makiety/strefy.csv gives the right target */
static void test_zones(void)
{
    static const struct { int x, y, w, h; ui_target_t t; } z[] = {
        { 4, 0, 88, 52, UI_TRANSPORT }, { 92, 0, 176, 52, UI_POSITION }, { 268, 0, 88, 52, UI_TEMPO },
        { 356, 0, 176, 52, UI_PROJECT }, { 532, 0, 88, 52, UI_SWITCH }, { 620, 0, 88, 52, UI_CLICK },
        { 708, 0, 88, 52, UI_DEVICES }, { 4, 56, 352, 84, UI_NONE }, { 356, 56, 352, 84, UI_NEXT },
        { 708, 56, 88, 84, UI_FILL }, { 4, 406, 792, 24, UI_NONE },
    };
    int bad = 0, arg;
    for (unsigned i = 0; i < sizeof z / sizeof z[0]; i++)
        for (int y = z[i].y; y < z[i].y + z[i].h; y++) for (int x = z[i].x; x < z[i].x + z[i].w; x++)
            if (ui_hit(x, y, &arg) != z[i].t || arg != 0) bad++;
    for (int x = 4; x < 796; x++) {
        int c = (x - 4) / 88;
        for (int y = 142; y < 270; y++) {
            int r = (y - 142) / 64;
            if (ui_hit(x, y, &arg) != (c < 8 ? UI_SECTION : UI_SECTION_BANK) || arg != (c < 8 ? r * 8 + c : r)) bad++;
        }
        for (int y = 278; y < 350; y++) {
            int r = (y - 278) / 36;
            if (ui_hit(x, y, &arg) != (c < 8 ? UI_PART : UI_PART_BANK) || arg != (c < 8 ? r * 8 + c : r)) bad++;
        }
        for (int y = 354; y < 402; y++) if (ui_hit(x, y, &arg) != (c >= 4 && c < 8 ? UI_ONE_TOUCH : UI_HAND) || arg != (c < 4 ? c : c < 8 ? c - 4 : 4)) bad++;
        for (int y = 432; y < 480; y++) if (ui_hit(x, y, &arg) != UI_TAB || arg != c) bad++;
    }
    CHECK(bad == 0, "%d points of the screen give a wrong zone", bad);
    CHECK(ui_hit(0, 290, &arg) == UI_PART && arg == 0, "left edge of the screen = column 1");
    CHECK(ui_hit(799, 479, &arg) == UI_TAB && arg == 8, "last point of the screen = BACK");
}

static void test_touch(void)
{
    seq_status_t st;
    int arg;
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
    down(0, 48, 290); SAYS("Mute: 1 Bass");
    CHECK(seq_engine_muted(0), "part 1 muted at once");
    down(1, 136, 290); SAYS("Mute: 2 Lead");                       /* the first finger is still down */
    down(2, 136, 330); SAYS("Mute: 10 Drums");                     /* any part, not only of the bank */
    CHECK(seq_engine_muted(0) && seq_engine_muted(1) && seq_engine_muted(9), "three fingers: three mutes");
    up();
    CHECK(seq_engine_muted(0) && seq_engine_muted(1) && seq_engine_muted(9), "lifting changes nothing");
    check_screen("11-touch-mutes");
    resync();
    tap(48, 290); SAYS("Unmute: 1 Bass");
    tap(660, 330); SAYS("Part 16 is empty");

    /* one finger lifted, the other keeps its zone (the list is re-ordered) */
    down(0, 570, 20); down(1, 750, 330);
    finger[0] = finger[1]; n_fingers = 1; poll(10); ticks(2); SAYS("Switch: at section end");
    up(); SAYS("Keys and controller: parts 9–16");
    tap(570, 20); SAYS("Switch: at next bar");

    /* banks */
    tap(750, 230); SAYS("Sections 9–16"); tap(750, 170); SAYS("Sections 1–8"); tap(750, 170); SAYS("Sections 1–8");
    hold(750, 170, 650); SAYS("Sections 1–8");
    up(); SAYS("Sections 1–8");
    tap(750, 290); SAYS("Keys and controller: parts 1–8"); tap(750, 290); SAYS("Keys and controller: parts 17–24");
    tap(48, 290); SAYS("Part 17 is empty"); tap(750, 330); SAYS("Keys and controller: parts 25–32"); tap(750, 330); SAYS("Keys and controller: parts 1–8"); tap(750, 330);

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
    tap(312, 450); run(5);
    tap(570, 450); SAYS("Nothing to undo");
    run(2500);
    tap(48, 450); tap(100, 100);
    CHECK(app_message()[0] == 0, "PLAY and NOW do nothing here");

    /* stopped: holding a section or part is not a tap */
    down(0, 48, 20); SAYS("Stop"); up(); run(5);
    CHECK(!seq_engine_running(), "stopped by touch");
    hold(224, 174, 100); SAYS("Stop"); up(); SAYS("Start section: Chorus");
    hold(48, 174, 650); up(); run(5);
    CHECK(ui_hit(750, 160, &arg) == UI_CELL, "holding a section opens SECTIONS");
    tap(48, 450);
    seq_engine_status(&st);
    CHECK(st.section == 2, "holding does not change the start section (%u)", st.section);
    bool was = seq_engine_muted(2);
    hold(224, 290, 650); up(); poll(10);
    CHECK(ui_hit(100, 290, &arg) == UI_PART_CELL, "holding a part opens PARTS");
    tap(48, 450);
    CHECK(seq_engine_muted(2) == was, "holding does not mute");
    tap(224, 290);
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

/* ---- projects ---- */

static void test_projects(void)
{
    static project_pool_t pool;
    static uint8_t a[PROJECT_MAX_FILE], b[PROJECT_MAX_FILE];
    project_settings_t s = { 13337, SEQ_SWITCH_END, { 0 } }, t;
    seq_status_t st;
    const char *err;
    seq_engine_click_defaults(&s.click);

    /* what is written reads back the same */
    size_t n = project_write(mock_song(20), &s, a, sizeof a);
    CHECK(n > 1000u && project_read(a, n, &pool, &t) == PROJECT_OK, "the project reads back");
    CHECK(project_write(&pool.song, &t, b, sizeof b) == n && memcmp(a, b, n) == 0, "written again it is the same file");
    int accepted = 0;
    for (size_t i = 0; i < n; i += 37u) {
        a[i] ^= 0x10u;
        if (project_read(a, n, &pool, &t) == PROJECT_OK && i != 10u && i != 11u) accepted++;
        a[i] ^= 0x10u;
        if (project_read(a, i, &pool, &t) == PROJECT_OK) accepted++;
    }
    CHECK(accepted == 0, "%d damaged files accepted", accepted);
    static seq_song_t with_lock;
    with_lock = *mock_song(20);
    with_lock.parts[1].lock = true;
    n = project_write(&with_lock, &s, a, sizeof a);
    CHECK(n > 0u && project_read(a, n, &pool, &t) == PROJECT_OK && pool.song.parts[1].lock && !pool.song.parts[0].lock && !pool.song.parts[2].lock, "LOCK is saved");

    /* power lost at every step of a save: the old or the new version is there */
    n_fingers = 0;
    card_state = STORAGE_READY;
    app_init_song(mock_song(6));
    for (int cut = 0; cut < 16; cut++) {
        power = -1;
        projects_delete("X");
        s.tempo_x100 = 10000; CHECK(projects_save("X", mock_song(6), &s) == 0, "first save");
        s.tempo_x100 = 11000; CHECK(projects_save("X", mock_song(6), &s) == 0, "second save");
        s.tempo_x100 = 12000;
        power = cut % 8;
        split = cut >= 8;
        (void)projects_save("X", mock_song(6), &s);
        power = -1;
        CHECK(projects_list() == 1 && projects_load("X", &t, &err) != 0 && (t.tempo_x100 == 11000 || t.tempo_x100 == 12000),
              "save cut at step %d", cut);
        split = false;
        for (int i = 0; i < 40; i++) CHECK(!disk[i].data || !disk[i].freed, "%s lost its space, step %d", disk[i].name, cut);
    }
    projects_delete("X");

    /* projects from before the folder: moved with their .bak; cut at every step nothing is lost */
    for (int cut = 0; cut < 24; cut++) {
        power = -1;
        split = false;
        projects_delete("X"); projects_delete("X 01");
        bool other = cut >= 16;                                    /* another X is there already */
        s.tempo_x100 = 10000; projects_save("X", mock_song(6), &s);
        s.tempo_x100 = 11000; projects_save("X", mock_song(6), &s);
        CHECK(storage_rename("projects/X.sq7", "X.sq7") && storage_rename("projects/X.bak", "X.bak"), "as it was");
        if (other) { s.tempo_x100 = 13000; projects_save("X", mock_song(6), &s); }
        power = cut % 8;
        split = cut >= 8 && !other;
        (void)projects_list();
        power = -1;
        split = false;
        CHECK(projects_list() == (other ? 2 : 1) && projects_load("X", &t, &err) != 0 && t.tempo_x100 == (other ? 13000 : 11000), "move cut at step %d: %d projects", cut, projects_count());
        if (other) CHECK(projects_load("X 01", &t, &err) != 0 && t.tempo_x100 == 11000, "the other X, step %d", cut);
        CHECK(!storage_exists("X.sq7") && !storage_exists("X.bak") && storage_exists(other ? "projects/X 01.bak" : "projects/X.bak"), "all is moved, step %d", cut);
        for (int i = 0; i < 40; i++) CHECK(!disk[i].data || !disk[i].freed, "%s lost its space, move %d", disk[i].name, cut);
    }
    projects_delete("X"); projects_delete("X 01");

    /* a rename cut at every step: the project is there under one of the names, or both, and whole */
    for (int cut = 0; cut < 32; cut++) {
        power = -1;
        split = false;
        projects_delete("X"); projects_delete("Y");
        s.tempo_x100 = 10000; projects_save("X", mock_song(6), &s);
        s.tempo_x100 = 11000; projects_save("X", mock_song(6), &s);
        power = cut % 16;
        split = cut >= 16;
        const char *e = projects_rename("X", "Y");
        power = -1;
        split = false;
        int k = projects_list(), good = 0;
        for (int i = 0; i < k; i++) if (projects_load(projects_entry(i)->name, &t, &err) != 0 && t.tempo_x100 == 11000) good++;
        CHECK(k >= 1 && k <= 2 && good >= 1 && (e || (k == 1 && storage_exists("projects/Y.bak"))), "rename cut at step %d: %d projects, %d good", cut, k, good);
        for (int i = 0; i < 40; i++) CHECK(!disk[i].data || !disk[i].freed, "%s lost its space, rename %d", disk[i].name, cut);
    }
    projects_delete("X"); projects_delete("Y"); (void)projects_list();
    char clean[PROJECT_NAME_BYTES];
    projects_clean_name(" .a/b:c?. ", clean); CHECK(!strcmp(clean, "-a-b-c-"), "clean: %s", clean);
    projects_clean_name("1234567890123456789012345678901234567890123456\xC5\x81", clean); CHECK(strlen(clean) == 46, "a whole character: %s", clean);

    /* from the screen */
    app_init_song(mock_song(6));
    run(20);
    cmd(CTL_STOP, 0);
    cmd(CTL_TEMPO_DELTA, 500);
    uint16_t tempo = app_tempo();
    key(0x1F, 0);                                                  /* mute 2 */
    key(0x16, 0x01); SAYS("Saved: Bossa 01");
    tap(440, 20);                                                  /* the project field opens FILES */
    check_screen("12-files"); resync();
    tap(570, 190); check_screen("save_as"); resync(); app_key(0x28, 0); SAYS("Saved: Bossa 02");
    cmd(CTL_TEMPO_DELTA, 700);
    key(0x52, 0);                                                  /* up: Bossa 01 */
    key(0x28, 0); check_screen("13-confirm"); resync();
    key(0x28, 0); key(0x29, 0);                                    /* Enter does nothing, Esc cancels */
    CHECK(app_tempo() == tempo + 700, "not opened");
    key(0x28, 0); key(0x4C, 0); run(20); SAYS("Opened: Bossa 01");
    CHECK(app_tempo() == tempo && seq_engine_muted(1), "tempo and mutes come back");
    key(0x4C, 0); run(10); tap(570, 300); SAYS("Deleted: Bossa 01");
    CHECK(projects_list() == 1 && projects_find("Bossa 02") == 0, "one project left");
    card_state = STORAGE_NO_CARD; poll(300);
    check_screen("14-no-card"); resync();
    key(0x16, 0x01); SAYS("SAVE: no card");
    card_state = STORAGE_READY; poll(300);

    /* after power-up the last project is open and waits */
    projects_set_last("projects", "Bossa 02");
    app_init(); run(20); SAYS("Opened: Bossa 02");
    seq_engine_status(&st);
    CHECK(!st.running && app_tempo() == tempo && app_track_count() == 12, "opened after power-up");

    /* a new empty project: from MENU on PLAY and from FILES, it asks when something would be lost */
    cmd(CTL_TEMPO_DELTA, 700);
    tap(660, 450); check_screen("15-menu-new"); resync(); tap(500, 140); run(5); check_screen("16-new-confirm"); resync();
    key(0x28, 0); key(0x29, 0); run(20); CHECK(app_track_count() == 12, "not without Delete");
    tap(660, 450); tap(500, 140); key(0x4C, 0); run(20); SAYS("New project: empty, SAVE makes the file");
    const seq_song_t *g = edit_song();
    CHECK(app_track_count() == 8 && g->section_count == 1 && g->chain_count == 0 && g->tempo_count == 0 && app_tempo() == 12000 && g->parts[0].channel == 9, "it is empty");
    for (int p = 0; p < 8; p++) CHECK(g->sections[0].pattern[p] == NULL, "no pattern in part %d", p + 1);
    CHECK(edit_undo_map(-1) == NULL, "nothing to undo");
    run(2500); check_screen("17-new"); resync();
    CHECK(projects_list() == 1, "no file yet");
    key(0x2C, 0); run(20); tap(440, 20); tap(660, 190); run(5); key(0x28, 0); run(20); SAYS("New project: empty, SAVE makes the file");      /* it played: asks */
    seq_engine_status(&st); CHECK(!st.running, "stopped");
    key(0x16, 0x01); SAYS("Saved: New project");
    tap(660, 190); run(20); SAYS("New project 01: empty, SAVE makes the file");
    app_init(); run(20); SAYS("Opened: New project"); CHECK(app_track_count() == 8, "opened again");
    projects_delete("New project"); projects_set_last("projects", "Bossa 02");
    card_state = STORAGE_NO_CARD;
}

/* ---- SECTIONS ---- */

static const seq_song_t *playing_song(void)
{
    seq_status_t st;
    ticks(1);
    seq_engine_status(&st);
    return st.song;
}
#define SEC(i) (&playing_song()->sections[i])
#define NAMED_AS(i, n) CHECK(strcmp(seq_section_name(playing_song(), i), n) == 0, "section %d is \"%s\", not \"%s\"", i, seq_section_name(playing_song(), i), n)

static void test_sections(void)
{
    static project_pool_t pool;
    project_settings_t set;
    seq_status_t st;
    int arg;
    n_fingers = 0;
    card_state = STORAGE_READY;
    app_usb_status(APP_USB_VBUS | APP_USB_KBD);
    app_init_song(mock_song(10));                                  /* 10 sections, then FILL 1, FILL 2 */
    run(BAR / 2u);
    key(0x1F, 0x01);                                               /* Ctrl+2 */
    run(2500);
    check_screen("20-sections"); resync();
    int bad = 0;
    for (int x = 4; x < 796; x++) {                                /* zones as in the design */
        int c = (x - 4) / 88;
        for (int y = 56; y < 108; y++) if (ui_hit(x, y, &arg) != (c < 8 ? UI_PARAM : UI_CORNER) || arg != (c < 8 ? c : 0)) bad++;
        for (int y = 140; y < 348; y++) if (ui_hit(x, y, &arg) != UI_CELL || arg != (y - 140) / 52 * 9 + c) bad++;
        for (int y = 348; y < 404; y++) if (ui_hit(x, y, &arg) != (c < 8 ? UI_BAR_STEP : UI_BAR_PAGE) || arg != (c < 8 ? c : 0)) bad++;
    }
    CHECK(bad == 0, "%d points of the table give a wrong zone", bad);

    /* values: keys, one undo step for a quick series */
    uint8_t bars = SEC(0)->bars;
    uint16_t tempo = app_tempo();
    key(0x2E, 0); key(0x2E, 0); key(0x2E, 0x02);                   /* + + Shift+ */
    CHECK(SEC(0)->bars == bars + 12 && app_tempo() == tempo, "+ changes the length here, not the tempo (%u)", SEC(0)->bars);
    key(0x1D, 0x01); SAYS("Undo: length of Intro");
    CHECK(SEC(0)->bars == bars, "one step back");
    key(0x1D, 0x01); SAYS("Nothing to undo");
    key(0x1C, 0x01); SAYS("Redo: length of Intro");
    CHECK(SEC(0)->bars == bars + 12, "redo");
    key(0x2D, 0); poll(1500); key(0x2D, 0);
    key(0x1D, 0x01); CHECK(SEC(0)->bars == bars + 11, "slow changes are separate steps");
    key(0x2D, 0x02); key(0x2D, 0x02); key(0x2D, 0x02); CHECK(SEC(0)->bars == 1, "not less than 1 bar");
    key(0x2D, 0);                                                  /* already 1: no change, and nothing to join */
    poll(1500);
    key(0x1D, 0x01);

    /* knobs by the difference of positions; the list goes 4 times slower */
    ctl_cmd_t k = { CTL_KNOB, 2, 1 };
    bars = SEC(0)->bars;
    app_command(&k); CHECK(SEC(0)->bars == bars + 2, "knob 2 = LENGTH");
    k.index = 2; k.value = 3; app_command(&k); CHECK(SEC(0)->fill == SEQ_NONE, "knob 3: not yet");
    k.value = 1; app_command(&k); CHECK(SEC(0)->fill == 10, "knob 3: FILL 1 (%u)", SEC(0)->fill);
    SAYS("Intro: FILL 1");
    k.index = 0; app_command(&k); SAYS("NAME: tap to type it, hold to choose from a list");

    /* the section that plays or waits stays */
    key(0x4F, 0); key(0x4F, 0);                                    /* part 3 */
    for (int i = 0; i < 6; i++) key(0x4F, 0);                      /* the name */
    key(0x4C, 0); SAYS("Delete: Intro plays now");
    key(0x3B, 0);                                                  /* F2 */
    key(0x51, 0); key(0x4C, 0); SAYS("Delete: Verse is waiting to play");
    key(0x51, 0); key(0x4C, 0); SAYS("Deleted: Chorus  (UNDO brings it back)");
    run(10);
    seq_engine_status(&st);
    CHECK(st.pending == 1 && st.song->section_count == 11 && st.running, "Verse still waits, the song plays");
    check_screen("21-sections-deleted"); resync();
    key(0x1D, 0x01); SAYS("Undo: delete section Chorus");
    NAMED_AS(2, "Chorus");

    /* copy, paste, cut, clear, new pattern */
    key(0x50, 0); key(0x4A, 0);                                    /* part 8, first section */
    key(0x06, 0x01); SAYS("Copied: Arp in Intro");
    key(0x4D, 0);                                                  /* the last row: FILL 2 */
    key(0x19, 0x01); SAYS("Pasted: Arp in FILL 2");
    CHECK(SEC(11)->pattern[7] == SEC(0)->pattern[7] && SEC(11)->pattern[7], "pasted");
    key(0x4C, 0); SAYS("Cleared: Arp in FILL 2");
    CHECK(SEC(11)->pattern[7] == 0, "cleared");
    key(0x28, 0); SAYS("New pattern: Arp in FILL 2, 4 bars, no notes yet");
    CHECK(SEC(11)->pattern[7] && SEC(11)->pattern[7]->length == 4u * BAR, "4 bars");
    key(0x28, 0); poll(10); CHECK(ui_hit(80, 200, &arg) == UI_ROLL, "Enter opens PATTERN");
    key(0x1F, 0x01);
    key(0x1B, 0x01); SAYS("Cut: Arp in FILL 2");
    key(0x4C, 0); SAYS("There is no pattern here");

    /* the menu */
    key(0x10, 0); check_screen("22-menu"); resync();
    key(0x28, 0); SAYS("New: Sec 11");
    NAMED_AS(10, "Sec 11");
    check_screen("23-new-section"); resync();
    key(0x10, 0); key(0x4F, 0); key(0x28, 0); SAYS("New: FILL 3, fill of Sec 11");
    key(0x10, 0); poll(10); CHECK(ui_hit(750, 160, &arg) == UI_NONE || ui_hit(400, 160, &arg) == UI_MENU_ITEM, "M opens the menu");
    key(0x29, 0); poll(10);
    CHECK(ui_hit(750, 160, &arg) == UI_CELL, "Esc closes only the menu");

    /* order and type */
    key(0x4A, 0);
    for (int i = 0; i < 5; i++) key(0x30, 0); key(0x2E, 0); SAYS("Intro: position 2");     /* from NAME */
    NAMED_AS(0, "Verse"); NAMED_AS(1, "Intro");
    key(0x30, 0); key(0x2E, 0); SAYS("Intro: intro, once, then Chorus"); key(0x1D, 1);
    key(0x2F, 0);

    /* the layer with one section */
    key(0x28, 0); check_screen("24-section"); resync();
    CHECK(ui_hit(90, 380, &arg) == UI_SECTION_OP && arg == 0, "START");
    tap(260, 380); tap(570, 450);
    tap(260, 380); SAYS("Intro copied to Intro 2");                /* after undo the original is chosen */
    tap(440, 380); SAYS("Cleared: all patterns of Intro 2");
    tap(620, 380); SAYS("Deleted: Intro 2  (UNDO brings it back)");
    tap(570, 450); tap(570, 450);
    CHECK(playing_song()->sections[2].pattern[0] != 0, "the copy is back with its patterns");
    tap(48, 140); tap(48, 140); poll(10); CHECK(ui_hit(80, 200, &arg) == UI_ROLL, "tap opens PATTERN");
    key(0x1F, 0x01); poll(10); tap(750, 160); tap(750, 160);       /* and back to the layer */
    tap(750, 80); run(2500);
    check_screen("25-next-section"); resync();
    key(0x29, 0); poll(10); CHECK(ui_hit(750, 160, &arg) == UI_CELL, "Esc: back to the table");

    /* started from here while stopped */
    key(0x2C, 0); run(5);
    key(0x4A, 0);
    tap(750, 220); tap(750, 220); run(20); tap(90, 380); poll(10); run(20);
    seq_engine_status(&st);
    CHECK(st.running && st.section == 1, "START plays the section (%u)", st.section);
    key(0x29, 0);

    /* touch: choose, again = open, swipe, drag, hold */
    key(0x4A, 0);
    down(0, 400, 180); down(0, 400, 120); up();                    /* up: the next page */
    tap(48, 160); tap(48, 160); poll(10); CHECK(ui_hit(80, 200, &arg) == UI_ROLL, "tap opens PATTERN");
    key(0x1F, 0x01);
    run(2500);
    check_screen("26-page-2"); resync();
    down(0, 400, 180); down(0, 300, 180); up();                    /* left: the next bank */
    run(2500);
    check_screen("27-bank-2"); resync();
    key(0x06, 0x01); CHECK(strncmp(app_message(), "Copied: Perc 1 in", 17) == 0, "the cursor follows the bank: %s", app_message());
    tap(48 + 88 * 7, 160); tap(48 + 88 * 7, 160); SAYS("Part 16 is empty");
    down(0, 136, 80); down(0, 136, 56); up();                      /* 24 px on LENGTH: 3 bars */
    tap(570, 450); CHECK(strncmp(app_message(), "Undo: length of", 15) == 0, "dragged: %s", app_message());
    hold(660, 160, 650); up(); check_screen("28-hold-menu"); resync();
    tap(660, 450); run(2500);
    CHECK(ui_hit(750, 160, &arg) == UI_CELL && app_message()[0] == 0, "MENU closes the menu");

    /* TYPE and FILL: holding opens a list */
    key(0x4A, 0);
    run(2500);
    int fills = playing_song()->section_count - seq_slot_count(playing_song());
    uint8_t first = seq_slot_section(playing_song(), 0), had = SEC(first)->fill;
    tap(570, 80); SAYS("TYPE: hold to choose from a list, or drag up or down");
    hold(224, 80, 650); up(); check_screen("29-list-of-fills"); resync();
    CHECK(ui_hit(100, 80, &arg) == UI_MENU_ITEM && arg == 0, "the list is open");
    tap(100, 80); SAYS("Verse: no fill");
    CHECK(SEC(first)->fill == SEQ_NONE, "none chosen");
    tap(570, 450); CHECK(SEC(first)->fill == had, "undo of a choice");
    hold(224, 80, 650); up(); tap(500, 140);                       /* none, 1, 2, 3: the third fill */
    CHECK(SEC(first)->fill != had && SEC(first)->fill != SEQ_NONE, "another fill chosen");
    hold(224, 80, 650); up(); tap(fills % 2 ? 100 : 500, 80 + 58 * ((fills + 1) / 2));
    CHECK(strncmp(app_message(), "New: FILL", 9) == 0 && SEC(first)->fill == playing_song()->section_count - 1, "new fill: %s", app_message());
    uint8_t count = playing_song()->section_count;
    tap(570, 450); CHECK(playing_song()->section_count == count - 1, "one undo step takes it all back");
    hold(570, 80, 650); up(); tap(500, 138); SAYS("TYPE: it has a fill of its own, set FILL to none first");
    hold(224, 80, 650); up(); tap(100, 80);          /* FILL: none */
    hold(570, 80, 650); up(); check_screen("30-list-of-types"); resync();
    tap(500, 138); SAYS("Verse: fill");
    CHECK(SEC(first)->is_fill, "a fill now");
    hold(570, 80, 650); up(); tap(100, 80); SAYS("Verse: section");
    tap(570, 450); tap(570, 450); tap(570, 450);
    key(0x4A, 0);
    for (int i = 0; i < 12; i++) { key(0x10, 0); key(0x4F, 0); key(0x28, 0); key(0x4A, 0); }       /* many fills: pages */
    hold(224, 80, 650); up(); check_screen("31-many-fills"); resync();
    tap(500, 370); check_screen("32-many-fills-2"); resync();
    key(0x29, 0); poll(10);
    for (int i = 0; i < 12; i++) key(0x1D, 0x01);

    /* saved and opened it is the same */
    static uint8_t a[PROJECT_MAX_FILE], b[PROJECT_MAX_FILE];
    key(0x16, 0x01); SAYS("Saved: Bossa 01");
    int32_t n = storage_read("projects/Bossa 01.sq7", a, sizeof a);
    CHECK(n > 0 && project_read(a, (size_t)n, &pool, &set) == PROJECT_OK && pool.song.section_count == playing_song()->section_count,
          "every section is in the file");
    key(0x23, 0x01); key(0x28, 0); key(0x28, 0); run(40); SAYS("Opened: Bossa 01");
    key(0x1D, 0x01); SAYS("Nothing to undo");
    key(0x16, 0x01);
    CHECK(storage_read("projects/Bossa 01.sq7", b, sizeof b) == n && memcmp(a, b, (size_t)n) == 0, "opened and saved again: the same file");
    card_state = STORAGE_NO_CARD;
    projects_delete("Bossa 01");
}

/* ---- PARTS ---- */

static const seq_song_t *chosen(int x, int y)        /* tap a field of the bank */
{
    tap(x, y);
    return playing_song();
}

static void test_part_screen(void)
{
    static project_pool_t pool;
    static uint8_t a[PROJECT_MAX_FILE], b[PROJECT_MAX_FILE];
    project_settings_t set;
    seq_status_t st;
    int arg;
    n_fingers = 0;
    card_state = STORAGE_READY;
    app_usb_status(APP_USB_VBUS | APP_USB_KBD);
    app_init_song(mock_song(10));                                  /* 12 parts */
    run(BAR / 2u);
    key(0x22, 0x01);                                               /* Ctrl+5 */
    run(2500);
    check_screen("40-parts"); resync();
    int bad = 0;
    for (int x = 4; x < 796; x++) for (int y = 112; y < 400; y++) {        /* zones as in the design */
        int c = x < 356 ? (x - 4) / 176 + 2 * ((y - 112) / 72) : 0;
        ui_target_t t = ui_hit(x, y, &arg);
        if (x < 356 ? t != UI_PART_CELL || arg != c
            : x >= 708 ? (y < 304 ? t != UI_PART_VIEW || arg != (y - 112) / 48 : t != UI_NONE)
            : y >= 296 ? t != UI_PART_OP || arg != (x - 356) / 176 + 2 * ((y - 296) / 52) : t != UI_NONE) bad++;
    }
    CHECK(bad == 0, "%d points of the screen give a wrong zone", bad);

    /* values from the keys, the knobs and a finger; a quick series is one step */
    chosen(260, 140);                                              /* part 2 */
    seq_part_t was = playing_song()->parts[1];
#define PART(i) (&playing_song()->parts[i])
    tap(224, 80); SAYS("CHANNEL: hold to choose from a list, or drag up or down");
    key(0x2E, 0); key(0x2E, 0);
    CHECK(PART(1)->channel == was.channel + 2, "channel by + (%u)", PART(1)->channel);
    key(0x1D, 0x01); CHECK(PART(1)->channel == was.channel, "one undo step");
    ctl_cmd_t k = { CTL_KNOB, 1, 3 };                              /* knob 4: volume */
    CHECK(PART(1)->volume == 0, "nothing is sent until it is set");
    app_command(&k); SAYS("Lead: volume 100");
    k.value = 40; app_command(&k); SAYS("Lead: volume 127");
    down(0, 400, 80); down(0, 400, 56); up(); SAYS("Lead: pan 0");
    down(0, 400, 80); down(0, 400, 56); up(); SAYS("Lead: pan R3");
    poll(1500);
    k.index = 5; k.value = -100; app_command(&k); SAYS("Lead: -48 semitones");
    k.index = 7; k.value = 1; app_command(&k); SAYS("INPUT: Coming soon");
    tap(570, 80); SAYS("Mute: 2 Lead");
    CHECK(seq_engine_muted(1), "muted");
    run(2500);
    check_screen("41-part-values"); resync();
    tap(570, 80); SAYS("Unmute: 2 Lead");

    /* lists */
    hold(224, 80, 650); up(); check_screen("42-list-of-channels"); resync();
    tap(500, 80); SAYS("Lead: channel 2");
    hold(224, 80, 650); up(); tap(500, 370); tap(100, 80); SAYS("Lead: channel 12");
    hold(136, 80, 650); up(); tap(100, 80); SAYS("Lead: OUT-A");
    hold(48, 80, 650); up(); check_screen("43-list-of-names"); resync();
    tap(100, 140); SAYS("Part 2: Pad");
    CHECK(strcmp(seq_part_name(playing_song(), 1), "Pad") == 0, "the name");
    hold(312, 80, 650); up(); tap(100, 80); SAYS("Pad: volume not sent, the instrument keeps its own");
    hold(400, 80, 650); up(); check_screen("44-list-of-pans"); resync();
    key(0x29, 0);

    /* keys: cursor, a list by Enter, the next field */
    key(0x4A, 0); key(0x51, 0); key(0x4F, 0);                      /* part 4 */
    key(0x4C, 0); run(5);
    CHECK(strncmp(app_message(), "Deleted: ", 9) == 0 && playing_song()->part_count == 11, "deleted while playing: %s", app_message());
    seq_engine_status(&st);
    CHECK(st.running, "still playing");
    key(0x1D, 0x01); CHECK(playing_song()->part_count == 12, "back");
    key(0x30, 0); key(0x28, 0); poll(10);
    CHECK(ui_hit(100, 80, &arg) == UI_MENU_ITEM, "Enter opens the list of the chosen field");
    key(0x29, 0); poll(10);
    CHECK(ui_hit(100, 140, &arg) == UI_PART_CELL, "Esc closes only the list");

    /* a new part in the first free place, the empty ones after it */
    tap(750, 80); poll(10);                                        /* bank 9-16 */
    run(2500);
    check_screen("45-parts-bank-2"); resync();
    tap(260, 350); SAYS("Part 16 is empty");
    tap(100, 280); CHECK(strncmp(app_message(), "New: Part 13", 12) == 0, "new: %s", app_message());
    CHECK(playing_song()->part_count == 13, "13 parts");
    check_screen("46-new-part"); resync();
    tap(570, 450); CHECK(playing_song()->part_count == 12, "undone");
    hold(100, 140, 650); up(); check_screen("47-part-menu"); resync();
    key(0x29, 0);
    while (playing_song()->part_count < 32) key(0x49, 0);          /* Insert */
    key(0x49, 0); SAYS("New part: 32 parts at most");
    check_screen("48-32-parts"); resync();
    for (int i = 0; i < 20; i++) key(0x1D, 0x01);
    while (playing_song()->part_count > 1) key(0x4C, 0);
    key(0x4C, 0); SAYS("Delete: the song needs at least one part");
    for (int i = 0; i < 11; i++) key(0x1D, 0x01);
    CHECK(playing_song()->part_count == 12, "all are back (%u)", playing_song()->part_count);

    /* the cursor on a free place: fields say so */
    key(0x4D, 0); key(0x4F, 0); tap(224, 80); SAYS("Part 13 is empty");
    run(2500); check_screen("49-free-place"); resync();
    hold(224, 80, 650); up(); SAYS("Part 13 is empty");

    /* saved and opened it is the same */
    key(0x16, 0x01); SAYS("Saved: Bossa 01");
    int32_t n = storage_read("projects/Bossa 01.sq7", a, sizeof a);
    CHECK(n > 0 && project_read(a, (size_t)n, &pool, &set) == PROJECT_OK, "reads back");
    const seq_part_t *p = &pool.song.parts[1];
    CHECK(p->port == 0 && p->channel == 11 && p->volume == 0 && p->pan == 68 && p->transpose == -48 && strcmp(p->name, "Pad") == 0,
          "the values are in the file (%u %u %u %u %d %s)", p->port, p->channel, p->volume, p->pan, p->transpose, p->name);
    key(0x23, 0x01); key(0x28, 0); key(0x28, 0); run(40); SAYS("Opened: Bossa 01");
    key(0x16, 0x01);
    CHECK(storage_read("projects/Bossa 01.sq7", b, sizeof b) == n && memcmp(a, b, (size_t)n) == 0, "opened and saved again: the same file");
    card_state = STORAGE_NO_CARD;
    projects_delete("Bossa 01");
}

/* ---- lists of sounds from the card ---- */

static void ins_file(const char *name, const char *text) { storage_write(name, (const uint8_t *)text, (uint32_t)strlen(text)); }

static void card_in(void)
{
    card_state = STORAGE_NO_CARD; run(400); poll(300);
    card_state = STORAGE_READY; run(400); poll(300); poll(10);
}

static void test_card_lists(void)
{
    static char big[300000];
    int arg;
    size_t n;
    app_usb_status(APP_USB_VBUS | APP_USB_KBD);
    app_init_song(mock_song(10));
    run(BAR / 2u);
    tap(400, 450); tap(750, 230);
    card_in(); SAYS("Card ready");                                  /* no files: the built-in lists stay */
    CHECK(sounds_lists() == 4, "%d lists", sounds_lists());

    /* a synthesizer with many banks, names with a common start, code page 1252, kits by Drum[] */
    n = (size_t)sprintf(big, ".Patch Names\r\n");
    for (int b = 0; b < 22; b++) {
        n += (size_t)sprintf(big + n, "[JV-1080 Set %c]\r\n", 'A' + b);
        for (int k = 0; k < 128; k++) n += (size_t)sprintf(big + n, "%d=%s %c%03d\r\n", k, k == 1 ? "Caf\xe9" : "Tone", 'A' + b, k + 1);
    }
    n += (size_t)sprintf(big + n, ".Instrument Definitions\r\n[Roland JV-1080 (Studio)]\r\nBankSelMethod=0\r\n");
    for (int b = 0; b < 22; b++) n += (size_t)sprintf(big + n, "Patch[%d]=JV-1080 Set %c\r\n", 81 * 128 + b, 'A' + b);
    sprintf(big + n, "Drum[%d,*]=1\r\n", 81 * 128 + 21);
    ins_file("JV.INS", big);
    /* numbers only; "X Drums" without an X; an own GM replaces the built-in one and keeps its kit */
    ins_file("other.ins", ".Patch Names\n[My]\n0=Upright\n1=\n[Kits]\n0=Kit One\n.Note Names\n[N]\n1=x\n.Instrument Definitions\n"
             "[Plain Synth]\nPatch[*]=1..128\n[Foo Drums]\nPatch[*]=Kits\n[GM]\nPatch[*]=My\n[Only Notes]\nKey[*,*]=N\n");
    ins_file("._JV.ins", "rubbish");
    card_in(); SAYS("Card ready: 4 lists of sounds");
    CHECK(sounds_lists() == 7, "%d lists", sounds_lists());
    CHECK(sounds_find_list("GM") >= 3 && sounds_find_list("Only Notes") < 0, "the GM of the card replaces the built-in one");

    hold(48, 80, 650); up(); check_screen("60-card-lists"); resync();
    tap(750, 450);
    tap(48, 130); run(60); setup_sent[0] = 0;
    sounds_open(sounds_find_list("Roland JV-1080 (Studio)"));
    parts_new_lists(); poll(10); poll(10); resync();
    CHECK(sounds_count() == 22 * 128 && sounds_groups() == 22, "%d sounds, %d groups", sounds_count(), sounds_groups());
    CHECK(strcmp(sounds_group_name(0), "A") == 0 && strcmp(sounds_group_name(21), "Drum kits") == 0, "%s %s", sounds_group_name(0), sounds_group_name(21));
    CHECK(strcmp(sounds_at(1)->name, "Cafe A002") == 0, "code page: %s", sounds_at(1)->name);
    check_screen("61-many-groups"); resync();
    CHECK(ui_hit(220, 370, &arg) == UI_SOUND_GROUP && arg == 17, "More");
    tap(220, 370); check_screen("62-more-groups"); resync();
    tap(48, 130);                                                   /* group 18: R */
    tap(570, 130); SENT("A1 0=81 A1 32=17 A1 P1 ");
    CHECK(strcmp(playing_song()->parts[0].list, "Roland JV-1080 (Studio)") == 0, "%s", playing_song()->parts[0].list);

    /* another part and back: its list and the page with its group */
    key(0x4E, 0); key(0x4B, 0); check_screen("63-back"); resync();

    sounds_open(sounds_find_list("Plain Synth"));
    CHECK(sounds_count() == 128 && sounds_groups() == 16 && strcmp(sounds_at(9)->name, "Program 10") == 0 &&
          strcmp(sounds_group_name(1), "9-16") == 0, "numbers: %d %s %s", sounds_count(), sounds_at(9)->name, sounds_group_name(1));
    sounds_open(sounds_find_list("GM"));
    CHECK(sounds_count() == 3 && strcmp(sounds_at(0)->name, "Upright") == 0 && sounds_is_kit(2), "own GM: %d", sounds_count());

    /* the card goes away: the lists stay; trouble with a file is said, the others work */
    card_state = STORAGE_NO_CARD; run(400); poll(300);
    CHECK(sounds_lists() == 7, "without the card");
    storage_write("a16.ins", (const uint8_t *)"\xff\xfe.\0", 4);
    card_state = STORAGE_READY; run(400); poll(300); poll(10);
    SAYS("Lists: a16.ins: is in UTF-16, save it as ANSI or UTF-8");
    CHECK(sounds_lists() == 7, "the good files");
    ins_file("a16.ins", "hello");
    card_in(); SAYS("Lists: a16.ins: no instruments in it");
    storage_remove("a16.ins"); storage_remove("JV.INS"); storage_remove("other.ins"); storage_remove("._JV.ins");
    ins_file("x.ins", ".Patch Names\n[P]\n0=P\n.Instrument Definitions\n[New One]\nPatch[*]=P\n");
    card_in(); SAYS("Card ready: 1 list of sounds");
    /* the list of part 1 is gone, its sound stays and is sent */
    setup_sent[0] = 0;
    tap(750, 320); SENT("A1 0=81 A1 32=17 A1 P1 ");
    check_screen("64-list-missing"); resync();

    /* anything in a file: no crash */
    uint32_t seed = 1;
    for (int r = 0; r < 60; r++) {
        for (n = 0; n < 3000; n++) {
            seed = seed * 1103515245u + 12345u;
            big[n] = "[]=.,*0129\n\n\r\xc3\xa9PK; "[(seed >> 16) % 19u];
        }
        n = 0;
        memcpy(big + 100, "\n.Patch Names\n[P]\n0=", 21); memcpy(big + 1500, "\n.Instrument Definitions\n[Q]\nPatch[*]=P\nPatch[", 47);
        storage_write("x.ins", (const uint8_t *)big, 3000);
        char why[120];
        (void)sounds_load_card(why, sizeof why);
        for (int l = 0; l < sounds_lists(); l++) sounds_open(l);
    }
    storage_remove("x.ins");
    parts_new_lists();
    card_state = STORAGE_NO_CARD;
}

/* ---- INIT ---- */

static void test_init_screen(void)
{
    static project_pool_t pool;
    static uint8_t a[PROJECT_MAX_FILE];
    project_settings_t set;
    int arg;
    n_fingers = 0;
    card_state = STORAGE_READY;
    app_usb_status(APP_USB_VBUS | APP_USB_KBD);
    app_init_song(mock_song(10));
    run(BAR / 2u);

    /* the lists */
    CHECK(sounds_lists() == 4, "4 lists (%d)", sounds_lists());
    static const struct { const char *name; int sounds, groups; } want[4] = {
        { "GM", 128 + 1, 17 }, { "GS", 417 + 13, 17 }, { "XG", 438 + 42 + 11, 17 }, { "SD1000", 512 + 47, 5 }
    };
    for (int i = 0; i < 4; i++) {
        sounds_open(i);
        CHECK(strcmp(sounds_list_name(i), want[i].name) == 0 && sounds_count() == want[i].sounds && sounds_groups() == want[i].groups,
              "%s: %d sounds in %d groups", sounds_list_name(i), sounds_count(), sounds_groups());
        for (int k = 0; k < sounds_count(); k++) CHECK(strlen(sounds_at(k)->name) < SEQ_SOUND_BYTES, "%s is long", sounds_at(k)->name);
    }
    sounds_open(0);

    tap(400, 450); tap(750, 230);                                  /* PARTS, INIT */
    run(2500);
    check_screen("50-init"); resync();
    int bad = 0;
    for (int x = 4; x < 796; x++) for (int y = 112; y < 400; y++) {
        ui_target_t t = ui_hit(x, y, &arg);
        int row = (y - 112) / 48;
        if (x < 268 ? t != UI_SOUND_GROUP || arg != (x - 4) / 88 + 3 * row
            : x < 708 ? t != UI_SOUND || arg != (x - 268) / 220 + 2 * row
            : row < 4 ? t != UI_PART_VIEW || arg != row : t != UI_INIT_OP || arg != row - 4) bad++;
    }
    CHECK(bad == 0, "%d points of INIT give a wrong zone", bad);

    /* a tap chooses and sends, also while playing */
    setup_sent[0] = 0;
    tap(130, 180);                                                 /* Bass: row 2, column 2 */
    tap(570, 130); SAYS("Bass: 34 Electric Bass (finger)");
    SENT("A1 0=0 A1 32=0 A1 P33 ");
    key(0x4F, 0); SENT("A1 0=0 A1 32=0 A1 P34 ");                  /* right: the next one */
    key(0x1D, 0x01); SENT("A1 0=0 A1 32=0 A1 P33 ");               /* undo plays the old one again */
    check_screen("51-init-chosen"); resync();

    /* GS: variations, then a kit */
    hold(48, 80, 650); up(); check_screen("52-lists"); resync();
    tap(500, 80); SAYS("GS: 430 sounds, choose one for Bass");
    SENT("");
    check_screen("53-gs"); resync();
    tap(400, 180); SENT("A1 0=16 A1 32=0 A1 P0 ");
    tap(570, 370); tap(570, 370); tap(570, 370);                   /* More: three pages and back to the first */
    tap(130, 370);                                                 /* Drum kits */
    tap(300, 130); SAYS("Bass: Standard 1 plays only on channel 10");
    SENT("A1 P0 ");                                                /* the channel makes it a kit, no bank */
    check_screen("54-gs-kits"); resync();
    key(0x4F, 0);                                                  /* the next kit */
    run(60); CHECK(strstr(setup_sent, "0=") == 0 && strstr(setup_sent, "A1 P") == setup_sent, "a kit: %s", setup_sent);
    setup_sent[0] = 0;

    /* volume, pan, reverb and chorus; the first step of reverb gives a usual value */
    key(0x30, 0); key(0x2E, 0); SENT("A1 7=100 ");
    key(0x30, 0); key(0x2E, 0); run(60); CHECK(strncmp(setup_sent, "A1 10=", 6) == 0, "pan: %s", setup_sent); setup_sent[0] = 0;
    key(0x30, 0); key(0x2E, 0); SAYS("Bass: reverb 40"); SENT("A1 91=40 ");
    key(0x2E, 0); SENT("A1 91=41 ");
    key(0x30, 0); key(0x2E, 0); SAYS("Bass: chorus 20"); SENT("A1 93=20 ");
    tap(400, 80); SAYS("REVERB: hold to choose from a list, or drag up or down");
    hold(400, 80, 650); up(); check_screen("55-reverb"); resync();
    tap(750, 450);                                                 /* BACK closes the list */

    /* another part, XG: the bank is in the LSB, a kit has bank 127 */
    key(0x4E, 0);
    hold(48, 80, 650); up(); tap(100, 140);
    tap(48, 130); tap(570, 130); run(60);
    CHECK(strstr(setup_sent, " 0=0 ") && !strstr(setup_sent, " 32=0 ") && strstr(setup_sent, " 32="), "XG variation: %s", setup_sent);
    setup_sent[0] = 0;
    check_screen("56-xg"); resync();
    tap(130, 370); tap(300, 130); run(60);
    CHECK(strstr(setup_sent, " 0=12") != 0, "XG kit: %s", setup_sent); setup_sent[0] = 0;
    CHECK(strstr(app_message(), "only on channel 10") == 0, "an XG kit plays on any channel: %s", app_message());

    /* SD1000: groups are the banks; only MSB */
    key(0x4E, 0);
    hold(48, 80, 650); up(); tap(500, 140);
    tap(130, 130); tap(300, 130); run(60);
    CHECK(strstr(setup_sent, " 0=1 ") && !strstr(setup_sent, " 32="), "SD1000 bank B: %s", setup_sent);
    setup_sent[0] = 0;
    check_screen("57-sd1000"); resync();

    /* no sound; undo */
    tap(750, 370); CHECK(strstr(app_message(), "no sound is sent") != 0, "%s", app_message());
    SENT("");
    tap(750, 320); CHECK(strstr(app_message(), "INIT is empty") != 0, "%s", app_message());
    SENT("");
    key(0x1D, 0x01); run(60); CHECK(strstr(setup_sent, " 0=1 ") != 0, "undo: %s", setup_sent);
    setup_sent[0] = 0;

    /* the first part comes back with its own list and group; SEND repeats everything */
    key(0x4B, 0); key(0x4B, 0);
    check_screen("58-back-to-bass"); resync();
    tap(750, 320); run(60);
    CHECK(strstr(setup_sent, "A1 P") == setup_sent && strstr(setup_sent, "7=100 ") && strstr(setup_sent, "91=41 ") &&
          strstr(setup_sent, "93=20 "), "SEND: %s", setup_sent);
    tap(750, 130); check_screen("59-parts-with-sound"); resync();  /* PARTS */
    tap(750, 230); tap(750, 450); CHECK(ui_hit(400, 130, &arg) != UI_SOUND, "BACK goes to PARTS");

    /* in the file; opening the project sends it */
    key(0x16, 0x01);
    char was[64];
    snprintf(was, sizeof was, "%s", app_message());
    CHECK(strncmp(was, "Saved: ", 7) == 0, "%s", was);
    char file[64];
    snprintf(file, sizeof file, "projects/%s.sq7", was + 7);
    int32_t n = storage_read(file, a, sizeof a);
    CHECK(n > 0 && project_read(a, (size_t)n, &pool, &set) == PROJECT_OK, "reads back");
    const seq_part_t *p = &pool.song.parts[0], *x = &pool.song.parts[1], *d = &pool.song.parts[2];
    CHECK(strcmp(p->list, "GS") == 0 && p->sound == SEQ_SOUND_PROGRAM && p->program > 0 && p->reverb == 42 && p->chorus == 21 &&
          p->volume == 101, "part 1 in the file: %s %s", p->list, p->sound_name);
    CHECK(strcmp(x->list, "XG") == 0 && x->msb >= 126, "part 2: %s %s %u", x->list, x->sound_name, x->msb);
    CHECK(strcmp(d->list, "SD1000") == 0 && d->msb == 1 && d->sound == (SEQ_SOUND_PROGRAM | SEQ_SOUND_MSB), "part 3: %s %s", d->list, d->sound_name);
    setup_sent[0] = 0;
    key(0x23, 0x01); key(0x28, 0); key(0x28, 0); run(100);
    CHECK(strncmp(app_message(), "Opened: ", 8) == 0, "%s", app_message());
    CHECK(strstr(setup_sent, "91=41 ") && strstr(setup_sent, " 0=1 ") && strstr(setup_sent, " P"), "opening sends: %s", setup_sent);
    was[0] = 0;
    projects_delete(strtok(file, "."));
}

/* ---- PATTERN and recording ---- */

static void note(uint8_t n, uint8_t v) { seq_engine_input(1, v ? 0x90 : 0x80, n, v); }
static const seq_clip_t *pattern_of(int s, int p) { return playing_song()->sections[s].pattern[p]; }
static int notes_at(const seq_clip_t *c, uint32_t tick, int n)
{
    int k = 0;
    for (uint16_t i = 0; c && i < c->count; i++) if (c->events[i].tick == tick && c->events[i].d1 == n) k++;
    return k;
}

static void test_pattern_screen(void)
{
    int arg;
    seq_status_t st;
    n_fingers = 0;
    card_state = STORAGE_READY;
    app_usb_status(APP_USB_VBUS | APP_USB_KBD);
    app_init_song(mock_song(10));
    run(BAR / 2u);
    tap(224, 450); run(2500);                                      /* from PLAY: the section that plays */
    check_screen("70-pattern"); resync();
    tap(750, 130); check_screen("71-roll"); resync();
    int bad = 0;
    for (int x = 4; x < 796; x++) for (int y = 112; y < 400; y++) {
        ui_target_t t = ui_hit(x, y, &arg), want = UI_NONE;
        int a = 0;
        if (x >= 708)                                { want = UI_PATTERN_VIEW; a = (y - 112) / 48; }
        else if (x >= 64 && x < 704 && y < 130)      { want = UI_RULER; a = (x - 64) / 40; }
        else if (x >= 64 && x < 704 && ((y >= 132 && y < 324) || y >= 328)) { want = y >= 328 ? UI_LANE : UI_ROLL; a = (x - 64) / 40; }
        else if (x < 64 && y >= 132 && y < 324)      { want = UI_KEY; a = (y - 132) / 16; }
        if (x >= 704 && x < 708) continue;
        if (t != want || arg != a) bad++;
    }
    CHECK(bad == 0, "%d points of PATTERN give a wrong zone", bad);
    tap(750, 320);                                                 /* RECORD */

    /* fields: lists, knobs, dragging */
    hold(48, 80, 650); up(); check_screen("72-mode"); resync(); tap(100, 80); SAYS("MODE: Overdub, new notes join the old ones");
    key(0x30, 0); key(0x2E, 0); SAYS("COUNT-IN: 2 bars"); key(0x2D, 0); SAYS("COUNT-IN: 1 bar");
    ctl_cmd_t k = { CTL_KNOB, 4, 2 };
    app_command(&k); SAYS("INPUT QUANTIZE: 1/16T"); k.value = -4; app_command(&k); SAYS("INPUT QUANTIZE: 1/16");
    down(0, 570, 80); down(0, 570, 60); up(); SAYS("VELOCITY: all notes get 2");
    down(0, 570, 60); down(0, 570, 90); up(); SAYS("VELOCITY: as played");
    key(0x30, 0); check_screen("73-fields"); resync();
    const seq_clip_t *was = pattern_of(0, 0);
    uint32_t bars = was->length / BAR;
    k.index = 3; k.value = 1 - (int16_t)bars; app_command(&k); run(5);
    CHECK(pattern_of(0, 0)->length == BAR, "1 bar");
    k.value = (int16_t)(bars - 1u); app_command(&k); run(5);
    CHECK(pattern_of(0, 0)->count == was->count && pattern_of(0, 0)->length == was->length, "longer again: the notes are back");
    key(0x1D, 0x01); run(5); CHECK(pattern_of(0, 0) == was, "one undo step");

    /* a new pattern in the free place: part 8 of section 1 */
    key(0x2C, 0); run(5);
    cmd(CTL_PART_SELECT, 7); SAYS("Part: 8 Arp");
    key(0x4C, 0); run(5);                                          /* it had one: now it is free */
    CHECK(pattern_of(0, 7) == 0, "free");
    run(2500); check_screen("74-no-pattern"); resync();
    key(0x15, 0); SAYS("REC: Arp in Intro, PLAY counts in 1 bar");
    CHECK(!led[2], "not recording yet");
    run(250); check_screen("75-armed"); resync();
    key(0x2C, 0); SAYS("REC: Arp in Intro");
    run(BAR / 2u); seq_engine_status(&st); CHECK(st.count_in != 0u && !st.running, "count-in");
    check_screen("76-count-in"); resync();
    while (seq_engine_status(&st), !st.running) run(1);
    note(60, 100); run(100); note(60, 0); run(SEQ_PPQN - 110u);
    CHECK(led[2], "LD3 on while recording");
    note(64, 90); run(200); note(64, 0); run(SEQ_PPQN);
    CHECK(notes_at(pattern_of(0, 7), 0, 60) == 1 && notes_at(pattern_of(0, 7), SEQ_PPQN, 64) == 1, "the notes are there while it plays");
    note(67, 127);
    run(10); check_screen("77-recording"); resync();
    run(SEQ_PPQN); note(67, 0); run(5);
    key(0x2C, 0); run(30); SAYS("Recorded: 3 notes, Arp in Intro");
    CHECK(!led[2] && pattern_of(0, 7) && pattern_of(0, 7)->count == 3 && pattern_of(0, 7)->length == 4u * BAR, "kept");
    check_screen("78-recorded"); resync();
    key(0x1D, 0x01); run(5); CHECK(pattern_of(0, 7) == 0, "undo takes the whole recording back: %s", app_message());
    key(0x1C, 0x01); run(5); CHECK(pattern_of(0, 7)->count == 3, "redo");

    /* punch in and out while playing, with the keys of the screen; the part changes in between */
    key(0x2C, 0); run(BAR / 2u);
    cmd(CTL_RECORD, 0); SAYS("REC: Arp in Intro"); run(50);
    down(0, 30, 140); run(200); up(); run(20);
    cmd(CTL_PART_SELECT, 0); run(30); CHECK(strncmp(app_message(), "Recorded: 1 note,", 17) == 0, "%s", app_message());
    uint16_t n = pattern_of(0, 0)->count;
    note(30, 99); run(90); note(30, 0); run(50);
    tap(750, 370); SAYS("Recorded: 1 note, Bass in Intro");
    run(5); CHECK(pattern_of(0, 0)->count == n + 1, "%u notes", pattern_of(0, 0)->count);

    /* another section plays: REC goes there; nothing played; a deleted pattern ends it */
    seq_status_t before;
    seq_engine_status(&before);
    key(0x1F, 0x01); key(0x51, 0); key(0x28, 0); poll(10);
    uint8_t rs, rp;
    sections_selected(&rs, &rp);
    seq_status_t now;
    seq_engine_status(&now);
    CHECK(before.running && now.section != rs, "another section plays");
    cmd(CTL_RECORD, 0); run(5); CHECK(strstr(app_message(), ", it plays at the next switch") != 0, "%s", app_message());
    run(2 * BAR); seq_engine_status(&now);
    CHECK(now.running && now.section == rs && pattern_recording(), "it records there: %u %u", now.section, rs);
    note(50, 90); run(90); note(50, 0); run(30);
    cmd(CTL_RECORD, 0); run(5); CHECK(strncmp(app_message(), "Recorded: 1 note, ", 18) == 0, "%s", app_message());
    key(0x1D, 0x01); run(5);
    key(0x1F, 0x01); key(0x52, 0); key(0x28, 0); poll(10);
    cmd(CTL_RECORD, 0); run(2 * BAR); cmd(CTL_RECORD, 0); SAYS("REC off: nothing was played");
    cmd(CTL_RECORD, 0); run(50); key(0x4C, 0); run(30);
    CHECK(pattern_of(0, 0) == 0, "cleared"); check_screen("79-cleared"); resync();
    tap(750, 450);

    /* the metronome belongs to the project, "rec only" does not */
    seq_click_t c;
    key(0x20 + 1, 0x01);
    seq_engine_get_click(&c); CHECK(!c.enabled, "off");

    /* recorded notes are in the file */
    key(0x16, 0x01);
    char file[96];
    snprintf(file, sizeof file, "projects/%s.sq7", strlen(app_message()) > 7 ? app_message() + 7 : "");
    static project_pool_t pool;
    static uint8_t a[PROJECT_MAX_FILE];
    project_settings_t set;
    int32_t size = storage_read(file, a, sizeof a);
    CHECK(size > 0 && project_read(a, (size_t)size, &pool, &set) == PROJECT_OK, "reads back: %s", app_message());
    CHECK(pool.song.sections[0].pattern[7] && pool.song.sections[0].pattern[7]->count == 4, "the recording is in the file");
    projects_delete(strtok(file, "."));
}

/* ---- changing notes in ROLL ---- */

#define CLIP pattern_of(0, 7)
static const seq_event_t *nth(int i) { return CLIP && i < CLIP->count ? &CLIP->events[i] : NULL; }

static void test_pattern_notes(void)
{
    seq_status_t st;
    n_fingers = 0;
    app_usb_status(APP_USB_VBUS | APP_USB_KBD);
    app_init_song(mock_song(10));
    run(20);
    key(0x2C, 0); run(5);                                          /* stopped */
    tap(224, 450); tap(750, 130); run(20);
    cmd(CTL_PART_SELECT, 7); run(5);
    key(0x1F, 0x01); key(0x4C, 0); run(5); CHECK(CLIP == 0, "free");
    cmd(CTL_PART_SELECT, 0); tap(224, 450); run(5); cmd(CTL_PART_SELECT, 7); run(2500); check_screen("80-cursor"); resync();

    /* keys: the first note makes the pattern */
    key(0x4A, 0); key(0x28, 0); SAYS("C4 at 1.1.000");
    CHECK(CLIP && CLIP->count == 1 && CLIP->length == 4u * BAR && nth(0)->gate == 120 && nth(0)->d2 == 100, "a note and a pattern");
    CHECK(seq_engine_key_held(60) || (run(2), seq_engine_key_held(60)), "it is heard");
    run(300); CHECK(!seq_engine_key_held(60), "and ends");
    key(0x4F, 0x02); key(0x52, 0x02); key(0x52, 0); key(0x49, 0); SAYS("C#5 at 2.1.000");
    key(0x49, 0); SAYS("There is a note here");
    key(0x4F, 0); key(0x4C, 0); SAYS("There is no note here");
    key(0x50, 0); key(0x4C, 0); SAYS("Deleted: C#5 at 2.1.000"); CHECK(CLIP->count == 1, "one left");
    key(0x1D, 0x01); run(5); CHECK(CLIP->count == 2, "undo"); key(0x1C, 0x01); run(5); CHECK(CLIP->count == 1, "redo");

    /* the fields: the note under the cursor; one turn = one undo step */
    key(0x4A, 0); key(0x51, 0x02); key(0x51, 0); run(1100);
    ctl_cmd_t k = { CTL_KNOB, 1, 0 };
    k.value = 4; app_command(&k); k.value = 1; app_command(&k); run(5);
    CHECK(nth(0)->d1 == 65, "NOTE %u", nth(0)->d1);
    key(0x1D, 0x01); run(5); CHECK(nth(0)->d1 == 60, "one step back: %u", nth(0)->d1);
    key(0x4A, 0); for (int i = 0; i < 5; i++) key(0x51, 0);        /* the cursor stayed on F4 */
    run(1100);
    k.index = 1; k.value = 3; app_command(&k); run(5); CHECK(nth(0)->tick == 360, "POSITION %u", (unsigned)nth(0)->tick);
    k.index = 2; k.value = 12; app_command(&k); run(5); CHECK(nth(0)->gate == 240, "LENGTH 3 up: %u", (unsigned)nth(0)->gate);
    k.index = 3; k.value = -40; app_command(&k); run(5); CHECK(nth(0)->d2 == 60, "VELOCITY %u", nth(0)->d2);
    k.value = -100; app_command(&k); run(5); CHECK(nth(0)->d2 == 1, "never 0: %u", nth(0)->d2);
    run(2500); check_screen("81-note"); resync();
    hold(400, 80, 650); up(); run(5); check_screen("82-quantize-later"); resync(); run(2500);
    hold(224, 80, 650); up(); check_screen("83-lengths"); resync(); key(0x29, 0);
    hold(488, 80, 650); up(); check_screen("84-grids"); resync(); tap(100, 80); run(5);

    /* touch: 1 bar, so a column is 1/16; grid 1/16 */
    app_init_song(mock_song(10)); run(20); key(0x2C, 0); run(5);
    tap(224, 450); run(5); cmd(CTL_PART_SELECT, 7); run(5);
    key(0x1F, 0x01); key(0x4C, 0); run(5); cmd(CTL_PART_SELECT, 0); tap(224, 450); run(5); cmd(CTL_PART_SELECT, 7); run(5);
    hold(488, 80, 650); up(); tap(450, 140); run(5);               /* the 4th of the list */
    hold(664, 80, 650); up(); tap(450, 80); run(5);                /* VIEW: 1 bar */
    tap(84, 140); CHECK(CLIP == 0, "the first touch is the cursor");
    tap(84, 140); run(5); CHECK(CLIP && CLIP->count == 1 && nth(0)->d1 == 71 && nth(0)->tick == 0, "the second makes a note: %s", app_message());
    tap(244, 140); tap(244, 140); run(5); CHECK(CLIP->count == 2 && nth(1)->tick == 480, "another: %s", app_message());
    tap(404, 140); tap(404, 140); run(5); CHECK(CLIP->count == 3, "%s", app_message());
    run(2500); check_screen("85-three"); resync();
    uint32_t t2 = nth(1)->tick;
    tap(84, 140); run(1100);
    k.index = 1; k.value = 4; app_command(&k); k.value = 2; app_command(&k); run(5);
    CHECK(CLIP->count == 3 && nth(0)->tick == t2 && nth(1)->tick == 720, "it went past the second one (%u)", CLIP->count);
    key(0x1D, 0x01); run(5); CHECK(nth(0)->tick == 0, "back");

    /* the velocity strip: a ramp, one undo step */
    down(0, 66, 400);
    for (int x = 66; x <= 410; x += 20) { down(0, x, 400 - (x - 66) / 6); }
    up(); run(5);
    CHECK(nth(0)->d2 < 10 && nth(0)->d2 < nth(1)->d2 && nth(1)->d2 < nth(2)->d2, "a ramp: %u %u %u", nth(0)->d2, nth(1)->d2, nth(2)->d2);
    check_screen("86-ramp"); resync();
    key(0x1D, 0x01); run(5); CHECK(nth(0)->d2 == 100 && nth(2)->d2 == 100, "undone at once: %u %u %u, %s", nth(0)->d2, nth(1)->d2, nth(2)->d2, app_message());
    tap(246, 330); run(5); CHECK(nth(1)->d2 == 127 && nth(0)->d2 == 100, "a tap: %u", nth(1)->d2);
    tap(244, 140); tap(244, 140); run(5); CHECK(CLIP->count == 2, "touch deletes: %s", app_message());

    /* swipes still turn the view and make nothing */
    down(0, 400, 180); down(0, 400, 240); up(); run(5); CHECK(CLIP->count == 2, "swipe");

    /* while it plays, and not while recording */
    key(0x2C, 0); run(200);
    key(0x4A, 0); key(0x51, 0); key(0x28, 0); run(BAR); run(5);
    seq_engine_status(&st); CHECK(st.running && CLIP->count == 3, "in while playing: %u", CLIP->count);
    cmd(CTL_RECORD, 0); run(50); key(0x28, 0); SAYS("End recording first");
    cmd(CTL_RECORD, 0); run(20);
    key(0x2C, 0); run(5);

    /* any keys in any order: the pattern stays in order */
    unsigned r = 7;
    static const uint8_t keys[] = { 0x4F, 0x50, 0x51, 0x52, 0x28, 0x28, 0x49, 0x4C, 0x2E, 0x2D, 0x30, 0x2F, 0x4A, 0x4D };
    for (int i = 0; i < 4000; i++) {
        r = r * 1103515245u + 12345u;
        unsigned v = r >> 16;
        if (v % 50 == 0) key(0x2C, 0);
        else if (v % 11 == 0) key(v & 64 ? 0x1D : 0x1C, 0x01);
        else if (v % 13 == 0) { down(0, 70 + (int)(v % 600), 335); down(0, 70 + (int)(v / 7 % 600), 390); up(); }
        else key(keys[v % sizeof keys], v & 256 ? 0x02 : 0);
        run(1 + (int)(v % 7));
        const seq_clip_t *c = CLIP;
        for (uint16_t e = 0; c && e < c->count; e++) {
            const seq_event_t *n = &c->events[e];
            if (n->tick >= c->length || (e && n->tick < c->events[e - 1].tick) || n->gate == 0 || n->gate > c->length || n->d1 > 127 || n->d2 == 0 || n->d2 > 127) {
                CHECK(0, "step %d: event %u is wrong", i, e);
                return;
            }
        }
    }
    check_screen("87-random"); resync();
}


/* ---- a new part from PATTERN; the chosen part on PLAY ---- */

static int part_of_parts(void) { ui_model_t m; memset(&m, 0, sizeof m); parts_model(&m); return m.part; }

static void test_new_part(void)
{
    uint8_t s, p;
    n_fingers = 0;
    app_usb_status(APP_USB_VBUS | APP_USB_KBD);
    app_init_song(mock_song(10));                                  /* 12 parts */
    run(20);
    key(0x2C, 0); run(5);
    cmd(CTL_PART_SELECT, 4); run(2500); check_screen("88-play-part"); resync();

    tap(400, 450); run(5); CHECK(part_of_parts() == 4, "PARTS opens with it: %d", part_of_parts());
    tap(48, 220); run(5); tap(48, 450); run(5);                    /* another one there, then PLAY */
    sections_selected(&s, &p); CHECK(p == part_of_parts() && p != 4, "PLAY has the one of PARTS: %u", p);

    /* the place after the last part */
    tap(224, 450); run(5);
    sections_choose_pattern(0, 11); run(5);
    key(0x4E, 0); run(2500); check_screen("89-new-part"); resync();
    tap(384, 220); run(5); SAYS("New pattern: Part 13 in Intro, 4 bars, no notes yet");
    CHECK(playing_song()->part_count == 13 && pattern_of(0, 12) && pattern_of(0, 12)->count == 0, "made");
    run(2500); check_screen("90-made"); resync();
    key(0x1D, 0x01); run(5); CHECK(playing_song()->part_count == 12, "one undo step for both");
    sections_choose_pattern(0, 12); run(5);
    key(0x28, 0); run(5); CHECK(playing_song()->part_count == 13 && pattern_of(0, 12)->count == 1, "a note does it too: %s", app_message());
    key(0x4E, 0); run(5); cmd(CTL_RECORD, 0); run(5); CHECK(playing_song()->part_count == 14, "REC too: %s", app_message());
    cmd(CTL_RECORD, 0); run(5);
    tap(384, 220); run(5); CHECK(pattern_of(0, 13) != 0, "a pattern on a part without one: %s", app_message());
    key(0x10, 0); run(5); check_screen("91-menu"); resync();
    tap(450, 80); run(5); CHECK(playing_song()->part_count == 15 && pattern_of(0, 14) == 0, "MENU: New part, %s", app_message());
    key(0x10, 0); run(5); tap(100, 80); run(5); CHECK(pattern_of(0, 14) != 0, "MENU: New pattern, %s", app_message());
    key(0x10, 0); run(5); tap(100, 80); SAYS("There is a pattern here already");
    key(0x4E, 0); key(0x4E, 0); run(5); sections_selected(&s, &p); CHECK(p == 0, "then the first again: %u", p);
    key(0x4B, 0); run(5); sections_selected(&s, &p); CHECK(p == 15, "and back: %u", p);
    tap(48, 450); run(2500); check_screen("92-play-empty"); resync();
    key(0x2C, 0); run(BAR); key(0x2C, 0); run(5);
}


/* ---- STEPS ---- */

#define DR pattern_of(0, 9)
static int hit(uint32_t tick, int n) { for (int i = 0; DR && i < DR->count; i++) if (DR->events[i].tick == tick && DR->events[i].d1 == n) return DR->events[i].d2; return 0; }

static void test_steps(void)
{
    int arg;
    seq_status_t st;
    ctl_cmd_t k = { CTL_KNOB, 0, 0 };
    n_fingers = 0;
    app_usb_status(APP_USB_VBUS | APP_USB_KBD);
    app_init_song(mock_song(10));
    run(20);
    key(0x2C, 0); run(5);
    tap(224, 450); run(5);
    CHECK(ui_hit(100, 140, &arg) == UI_ROLL, "Bass: ROLL");
    sections_choose_pattern(0, 9); run(2500);
    CHECK(ui_hit(100, 120, &arg) == UI_STEP && arg == 1, "Drums: STEPS");
    k.index = 5; k.value = 12; app_command(&k); k.value = -24; app_command(&k); k.value = 12; app_command(&k); run(5);      /* GRID: 1/4, then 1/16 */
    run(2500); check_screen("a0-steps"); resync();
    int bad = 0;
    for (int x = 4; x < 796; x++) for (int y = 112; y < 404; y++) {
        ui_target_t t = ui_hit(x, y, &arg), want = UI_NONE;
        int a = 0;
        if (x >= 708)                    { want = UI_PATTERN_VIEW; a = (y - 112) / 48; if (a > 5) a = 5; }
        else if (y < 232 && x < 708)     { want = UI_STEP; a = (y - 112) / 60 * 8 + (x - 4) / 88; }
        else if (y >= 234 && x < 92)     { want = UI_KEY; a = (y - 234) / 17; }
        else if (y >= 234 && x >= 92 && x < 700) { want = UI_STEP_ROW; a = (y - 234) / 17; }
        else continue;
        if (x >= 708 && y >= 402) continue;
        if (t != want || arg != a) { if (!bad) printf("%d,%d: %d %d\n", x, y, t, arg); bad++; }
    }
    CHECK(bad == 0, "%d points of STEPS give a wrong zone", bad);

    /* one touch makes a hit, another one deletes it */
    uint16_t n = DR->count;
    CHECK(hit(0, 36) == 115 && hit(480, 38) == 115, "what is there");
    tap(224, 140); run(5); SAYS("Kick at 1.1.240"); CHECK(hit(240, 36) == 100 && DR->count == n + 1, "made");
    tap(224, 140); run(5); SAYS("Deleted: Kick at 1.1.240"); CHECK(DR->count == n, "deleted");
    tap(136, 200); run(5); CHECK(hit(1080, 36) == 100, "line 2: %s", app_message());
    hold(224, 200, 650); up(); run(5); CHECK(hit(1200, 36) == 120, "held: accent, %s", app_message());
    hold(224, 200, 650); up(); run(5); CHECK(hit(1200, 36) == 100, "held again: %s", app_message());
    run(1100);
    down(0, 136, 200); down(0, 136, 216); down(0, 136, 224); up(); run(5);
    CHECK(hit(1080, 36) == 88, "dragged down: %d", hit(1080, 36));
    key(0x1D, 0x01); run(5); CHECK(hit(1080, 36) == 100, "one undo step");

    /* other voices: names sound and choose, the small fields */
    down(0, 30, 260); run(5); CHECK(seq_engine_key_held(38), "Snare sounds"); up(); run(5); CHECK(!seq_engine_key_held(38), "and ends");
    tap(312, 140); run(5); CHECK(hit(360, 38) == 100, "Snare: %s", app_message());
    tap(92 + 38 * 5 + 10, 234 + 17 * 3 + 8); run(5); CHECK(hit(600, 42) == 0, "the first touch is the cursor");
    tap(92 + 38 * 5 + 10, 234 + 17 * 3 + 8); run(5); SAYS("HH clos. at 1.2.120"); CHECK(hit(600, 42) == 100, "the second one a hit");
    run(2500); check_screen("a1-voices"); resync();

    /* keys and the fields */
    key(0x4A, 0); key(0x52, 0); key(0x4F, 0); key(0x28, 0); run(5); SAYS("Rim at 1.1.120");
    k.index = 0; k.value = 1; app_command(&k); k.value = 60; app_command(&k); run(5); check_screen("a2-last-drum"); resync();
    k.index = 1; k.value = 100; app_command(&k); k.value = -50; app_command(&k); run(5); run(2500); check_screen("a3-cowbell"); resync();
    hold(48, 80, 650); up(); check_screen("a4-drums"); resync(); tap(100, 80); run(5);
    k.index = 5; k.value = 4; app_command(&k); run(5); run(2500); check_screen("a5-triplets"); resync();      /* 1/16T: 12 steps */
    CHECK(ui_hit(400, 200, &arg) == UI_STEP, "x");
    tap(400, 200); SAYS("The pattern ends here: LENGTH is in RECORD");
    k.value = -4; app_command(&k); run(5);

    /* faders 1..8 = the upper line, or the lower one when the cursor is there */
    ctl_cmd_t f = { CTL_FADER, 33, 0 };
    key(0x4A, 0); run(5);
    app_command(&f); run(5); CHECK(hit(0, 36) == 33, "fader 1: %d", hit(0, 36));
    tap(48, 200); run(5); f.value = 44; f.index = 1; app_command(&f); run(5);
    CHECK(hit(1080, 36) == 44, "fader 2 on line 2: %d", hit(1080, 36));

    /* the same note in ROLL and back */
    tap(136, 260); run(5); tap(750, 130); run(2500); check_screen("a6-roll"); resync();
    tap(750, 180); run(5); CHECK(ui_hit(100, 120, &arg) == UI_STEP, "back");
    tap(750, 320); run(5); CHECK(ui_hit(100, 120, &arg) == UI_STEP, "RECORD keeps STEPS");
    run(2500); check_screen("a7-record"); resync();

    /* recording with the names: the hits are there and playing goes on */
    cmd(CTL_RECORD, 0); key(0x2C, 0);
    while (seq_engine_status(&st), !st.running) run(1);
    n = DR->count;
    run(240); down(0, 30, 234 + 17 * 9 + 5); run(60); up(); run(700); check_screen("a8-recording"); resync();
    run(BAR); cmd(CTL_RECORD, 0); run(20);
    CHECK(DR->count == n + 1, "recorded: %u, %s", DR->count - n, app_message());
    key(0x2C, 0); run(5);

    /* a part without a pattern, with one touch; a melody in STEPS */
    key(0x1F, 0x01); key(0x4C, 0); run(5); tap(224, 450); tap(750, 180); run(5); CHECK(DR == 0, "cleared");
    tap(48, 140); run(5); CHECK(DR && DR->count == 1, "%s", app_message());
    sections_choose_pattern(0, 0); run(5); CHECK(ui_hit(100, 140, &arg) == UI_ROLL, "Bass: ROLL again");
    tap(750, 180); run(2500); check_screen("a9-melody"); resync();
    key(0x52, 0); key(0x28, 0); run(5); CHECK(pattern_of(0, 0)->count == 17, "%s", app_message());

    /* any keys and touches: the pattern stays in order */
    unsigned r = 11;
    static const uint8_t keys[] = { 0x4F, 0x50, 0x51, 0x52, 0x28, 0x28, 0x49, 0x4C, 0x2E, 0x2D, 0x30, 0x2F, 0x4A, 0x4D };
    for (int i = 0; i < 4000; i++) {
        r = r * 1103515245u + 12345u;
        unsigned v = r >> 16;
        if (v % 61 == 0) key(0x2C, 0);
        else if (v % 97 == 0) sections_choose_pattern(0, v & 128 ? 9 : 0);
        else if (v % 11 == 0) key(v & 64 ? 0x1D : 0x1C, 0x01);
        else if (v % 5 == 0) tap(10 + (int)(v % 690), 115 + (int)(v / 3 % 285));
        else if (v % 13 == 0) { f.index = (uint8_t)(v % 8); f.value = (int16_t)(v / 8 % 128); app_command(&f); }
        else key(keys[v % sizeof keys], v & 256 ? 0x02 : 0);
        run(1 + (int)(v % 7));
        for (int p = 0; p < 10; p += 9) {
            const seq_clip_t *c = pattern_of(0, p);
            for (uint16_t e = 0; c && e < c->count; e++) {
                const seq_event_t *x = &c->events[e];
                if (x->tick >= c->length || (e && x->tick < c->events[e - 1].tick) || x->gate == 0 || x->d1 > 127 || x->d2 == 0 || x->d2 > 127) {
                    CHECK(0, "step %d: event %u is wrong", i, e);
                    return;
                }
            }
        }
    }
    check_screen("a99-random"); resync();
}


/* ---- JOB ---- */

static void field_to(int column, int steps) { ctl_cmd_t k = { CTL_KNOB, (int16_t)steps, (uint8_t)column }; app_command(&k); run(2); }
static void field_list(int column, int item) { hold(48 + 88 * column, 80, 650); up(); run(5); tap(item & 1 ? 450 : 100, 80 + 58 * (item / 2)); run(5); }

static void test_job_screen(void)
{
    int arg;
    n_fingers = 0;
    app_usb_status(APP_USB_VBUS | APP_USB_KBD);
    app_init_song(mock_song(10));
    run(20);
    key(0x2C, 0); run(5);
    tap(224, 450); run(5); sections_choose_pattern(0, 0); run(5);
    tap(750, 280); run(2500); check_screen("b0-job"); resync();
    int bad = 0;
    for (int x = 4; x < 708; x++) for (int y = 112; y < 404; y++) {
        ui_target_t t = ui_hit(x, y, &arg), want = UI_NONE;
        int a = 0;
        if (y < 256)                   { want = UI_JOB; a = (y - 112) / 48 * 4 + (x - 4) / 176; }
        else if (y >= 352 && x >= 356) want = UI_EXECUTE;
        if (t != want || arg != a) { if (!bad) printf("%d,%d: %d %d\n", x, y, t, arg); bad++; }
    }
    CHECK(bad == 0, "%d points of JOB give a wrong zone", bad);

    /* every job as it is at the beginning, and back */
    const seq_clip_t *was = pattern_of(0, 0);
    tap(530, 376); run(5); SAYS("QUANTIZE: nothing to change there");
    check_screen("b4-not-done"); resync();
    run(500); check_screen("b5-again"); resync();
    static const char *says[12] = { 0, 0, "TRANSPOSE: 16 changes, Bass in Intro", 0, "GATE TIME: 16 changes, Bass in Intro", "COPY: 16 changes, Bass in Intro",
        "INSERT: 4 bars, Bass in Intro", "DELETE: nothing would be left of Bass, use CLEAR", "SHIFT: 16 changes, Bass in Intro", "CLEAR: 16 changes, Bass in Intro", 0,
        "EXTRACT: 16 changes, Bass in Intro" };
    for (int i = 1; i < 12; i++) {
        if (i == 11) { sections_choose_pattern(0, 1); key(0x4C, 0); sections_choose_pattern(0, 0); run(5); tap(48, 450); key(0x1F, 1); key(0x4F, 0); key(0x4C, 0); sections_choose_pattern(0, 0); tap(224, 450); run(5); CHECK(pattern_of(0, 1) == 0, "Lead is free"); }
        tap(92 + 176 * (i % 4), 136 + 48 * (i / 4)); run(5);
        char name[16]; snprintf(name, sizeof name, "c%02d-job", i);
        run(2500); check_screen(name); resync();
        tap(530, 376); run(5);
        if (says[i]) SAYS(says[i]);
        if (i == 2) { check_screen("b6-done"); resync(); }
        if (i == 5) CHECK(pattern_of(0, 0)->length == 8 * BAR && pattern_of(0, 0)->count == 32, "twice as long");
        if (i == 7) continue;
        CHECK(pattern_of(0, 0) != was, "job %d did something", i);
        if (i == 11) CHECK(pattern_of(0, 1) && pattern_of(0, 1)->count == 16 && pattern_of(0, 0)->count == 0, "the notes are in Lead");
        key(0x1D, 0x01); run(5); CHECK(pattern_of(0, 0) == was, "undo of job %d: %s", i, app_message());
    }

    /* a range, all parts, one drum */
    key(0x1F, 1); tap(224, 450); sections_choose_pattern(0, 9); run(5); tap(750, 280); run(5);
    field_list(0, 2);                                              /* TRANSPOSE */
    field_to(1, 4); field_to(2, -4);                               /* bars 2-3 */
    field_list(4, 1);                                              /* the first drum of the pattern */
    run(2500); check_screen("b1-drum"); resync();
    key(0x28, 0); run(5); SAYS("TRANSPOSE: 4 changes, Drums in Intro");
    key(0x1D, 0x01); run(5);
    field_list(4, 0); field_list(3, 1); run(2500); check_screen("b2-all"); resync();
    const seq_clip_t *drum = pattern_of(0, 9);
    key(0x28, 0); run(5); CHECK(strncmp(app_message(), "TRANSPOSE: ", 11) == 0 && pattern_of(0, 9) == drum && pattern_of(0, 0) != was && pattern_of(0, 2)->events[4].d1 == 56, "%s", app_message());
    key(0x1D, 0x01); run(5); CHECK(pattern_of(0, 0) == was, "all parts = one undo step");
    tap(440, 80); SAYS("DRUMS: hold to choose from a list, or drag up or down");
    tap(664, 80); SAYS("TARGET: not used by TRANSPOSE");

    /* while it plays; not while recording */
    key(0x2C, 0); run(BAR / 2);
    key(0x4F, 0); key(0x28, 0); run(BAR);
    CHECK(seq_engine_running(), "goes on: %s", app_message());
    cmd(CTL_RECORD, 0); run(50); key(0x28, 0); SAYS("End recording first"); cmd(CTL_RECORD, 0); run(5);
    tap(750, 130); run(5); CHECK(ui_hit(100, 140, &arg) == UI_ROLL, "ROLL again");
    tap(750, 280); run(5);

    /* any jobs with any values */
    unsigned r = 3;
    for (int i = 0; i < 3000; i++) {
        r = r * 1103515245u + 12345u;
        unsigned v = r >> 16;
        if (v % 7 == 0) key(v & 64 ? 0x1D : 0x1C, 0x01);
        else if (v % 3 == 0) key(0x28, 0);
        else if (v % 31 == 0) sections_choose_pattern(0, (uint8_t)(v / 31 % 12));
        else field_to((int)(v % 8), (int)(v / 8 % 41) - 20);
        run(1 + (int)(v % 5));
        for (int p = 0; p < 12; p++) {
            const seq_clip_t *c = pattern_of(0, p);
            for (uint16_t e = 0; c && e < c->count; e++) {
                const seq_event_t *x = &c->events[e];
                if (c->length > 64 * BAR || x->tick >= c->length || (e && x->tick < c->events[e - 1].tick) || x->gate == 0 || x->d1 > 127 || x->d2 == 0 || x->d2 > 127) {
                    CHECK(0, "step %d: part %d event %u is wrong", i, p, e);
                    return;
                }
            }
        }
    }
    run(2500); check_screen("b3-random"); resync();
}


/* ---- QUANTIZE and SWING while playing ---- */

static void test_play_fx_screen(void)
{
    n_fingers = 0;
    app_usb_status(APP_USB_VBUS | APP_USB_KBD);
    app_init_song(mock_song(10));
    run(20);
    key(0x2C, 0); run(5);
    tap(224, 450); run(5); sections_choose_pattern(0, 0); run(5);
    tap(750, 130); run(5);
    const seq_clip_t *was = pattern_of(0, 0);
    field_list(4, 4); SAYS("QUANTIZE: Bass plays on 1/16; the notes stay as they are, JOB writes it");
    CHECK(playing_song()->parts[0].quantize == SEQ_PPQN / 4u && pattern_of(0, 0) == was, "the notes stay");
    run(2500); check_screen("q0-roll"); resync();
    key(0x1D, 0x01); run(5); CHECK(playing_song()->parts[0].quantize == 0u, "undo");
    sections_choose_pattern(0, 9); run(5); tap(750, 180); run(5);    /* STEPS of the drums */
    for (int i = 0; i < 8; i++) field_to(7, 1);
    CHECK(playing_song()->parts[9].swing == 58u, "swing %u", playing_song()->parts[9].swing);
    SAYS("SWING: 58% on 1/16, Drums; the notes stay as they are");
    run(2500); check_screen("q1-steps"); resync();
    key(0x1D, 0x01); run(5); CHECK(playing_song()->parts[9].swing == 0u, "turns of a knob = one undo step");
    field_to(7, -3); CHECK(playing_song()->parts[9].swing == 0u, "not under off");
    tap(750, 450);
}

static void test_punch_screen(void)
{
    seq_status_t st;
    ui_model_t m;
    n_fingers = 0;
    app_usb_status(APP_USB_VBUS | APP_USB_KBD);
    app_init_song(mock_song(10));
    run(20);
    tap(224, 450); run(5); sections_choose_pattern(0, 0); run(5);
    tap(750, 320); run(5);                                         /* RECORD */
    const seq_clip_t *was = pattern_of(0, 0);
    field_to(5, 4); SAYS("PUNCH OUT: set PUNCH IN first, then REC takes only those bars");
    field_to(4, 4); SAYS("PUNCH: REC takes only bar 1, the rest stays as it is");
    field_to(4, 4); SAYS("PUNCH: REC takes only bar 2, the rest stays as it is");
    field_to(5, 4); SAYS("PUNCH: REC takes only bars 2 to 3, the rest stays as it is");
    memset(&m, 0, sizeof m); pattern_model(&m);
    CHECK(m.pat_punch_from == BAR && m.pat_punch_to == 3u * BAR && strcmp(m.pat_value[4], "bar 2") == 0 && strcmp(m.pat_value[5], "bar 3") == 0,
          "punch %u..%u, %s, %s", m.pat_punch_from, m.pat_punch_to, m.pat_value[4], m.pat_value[5]);
    field_list(0, 1); SAYS("MODE: Replace, the old notes go away in the first pass");
    run(2500); check_screen("p0-punch"); resync();

    /* recording: a note before PUNCH IN is heard, not taken; the old notes go away only in bars 2 and 3 */
    seq_engine_status(&st);
    if (st.running) { key(0x2C, 0); run(5); }
    key(0x15, 0); SAYS("REC: Bass in Intro, bars 2 to 3, PLAY counts in 1 bar");
    key(0x2C, 0); run(5);
    for (int i = 0; i < 4 * (int)BAR && (seq_engine_status(&st), !st.running); i++) run(1);
    CHECK(st.running, "it plays: %s", app_message());
    if (!st.running) return;
    run(SEQ_PPQN); note(30, 100); run(100); note(30, 0);
    field_to(4, 4); SAYS("PUNCH: end recording first");
    run(BAR + SEQ_PPQN / 2u - SEQ_PPQN - 100u); note(31, 90); run(100); note(31, 0);
    run(2u * BAR);
    cmd(CTL_RECORD, 0); run(5); SAYS("Recorded: 1 note, Bass in Intro");
    key(0x2C, 0); run(5);
    const seq_clip_t *k = pattern_of(0, 0);
    CHECK(k && k->count == was->count - 8u + 1u, "%u notes, %u before", k ? k->count : 0, was->count);
    CHECK(notes_at(k, BAR + SEQ_PPQN / 2u, 31) == 1 && notes_at(k, SEQ_PPQN, 30) == 0, "only the note in bar 2");
    CHECK(notes_at(k, 0, was->events[0].d1) == 1 && notes_at(k, 3u * BAR, was->events[12].d1) == 1, "bars 1 and 4 stay");
    key(0x1D, 0x01); run(5); CHECK(pattern_of(0, 0) == was, "one undo step");
    field_to(4, -8); SAYS("PUNCH: off, REC takes the whole pattern");
    memset(&m, 0, sizeof m); pattern_model(&m);
    CHECK(m.pat_punch_to == 0u && m.pat_later[5] && strcmp(m.pat_value[4], "off") == 0, "off");
    field_list(0, 0);
    tap(750, 450);
}

static void test_step_record(void)
{
    seq_status_t st;
    ui_model_t m;
    n_fingers = 0;
    app_usb_status(APP_USB_VBUS | APP_USB_KBD);
    app_init_song(mock_song(10));
    run(20);
    seq_engine_status(&st);
    if (st.running) { key(0x2C, 0); run(5); }
    tap(224, 450); run(5); sections_choose_pattern(0, 7); run(5);
    tap(750, 130); run(5); field_list(5, 3);                       /* GRID 1/16 */
    tap(750, 320); run(5);                                         /* RECORD */
    key(0x4C, 0); run(5); CHECK(pattern_of(0, 7) == 0, "free");
    field_list(0, 2); SAYS("MODE: Step, REC puts each key at the cursor with LENGTH, then GRID moves it");
    field_to(1, 4); SAYS("COUNT-IN: Step mode does not use it, GRID moves the cursor");
    key(0x15, 0); SAYS("STEP REC: Arp in Intro, each key goes at the cursor, then GRID moves it");
    memset(&m, 0, sizeof m); pattern_model(&m);
    CHECK(m.rec == 3 && m.pat_cursor && !led[2], "step: %d", m.rec);

    /* a key, a chord, a rest with the cursor, all while stopped */
    note(60, 100); run(5); SAYS("C4 at 1.1.000"); note(60, 0); run(5);
    note(64, 90); note(67, 80); run(5); note(64, 0); run(5);
    SAYS("G4 at 1.1.120");
    note(67, 0); run(5);
    const seq_clip_t *k = pattern_of(0, 7);
    CHECK(k && k->count == 3 && notes_at(k, 0, 60) == 1 && notes_at(k, 120, 64) == 1 && notes_at(k, 120, 67) == 1, "%u notes", k ? k->count : 0);
    CHECK(k->events[0].gate == SEQ_PPQN / 4u && k->events[0].d2 == 100, "LENGTH and velocity as played");
    tap(750, 130); run(5);                                         /* ROLL: the cursor keys */
    key(0x4F, 0); run(5);
    note(72, 110); run(5); note(72, 0); run(5);
    CHECK(notes_at(pattern_of(0, 7), 360, 72) == 1, "after a rest");
    run(2500); check_screen("s0-step"); resync();
    key(0x1D, 0x01); run(5); CHECK(pattern_of(0, 7)->count == 3, "undo: the last note");
    key(0x1D, 0x01); run(5); CHECK(pattern_of(0, 7)->count == 1, "undo: the chord at once");
    note(62, 100); run(5); note(62, 0); run(5);
    CHECK(notes_at(pattern_of(0, 7), 480, 62) == 1, "goes on after UNDO, where the cursor is");
    key(0x15, 0); SAYS("STEP REC off: 5 notes");
    note(65, 100); run(5); note(65, 0); run(5);
    CHECK(pattern_of(0, 7)->count == 2, "off: keys only play");
    tap(750, 320); run(5); field_list(0, 0);
    tap(750, 450);
}

static void test_select_notes(void)
{
    seq_status_t st;
    ui_model_t m;
    n_fingers = 0;
    app_usb_status(APP_USB_VBUS | APP_USB_KBD);
    app_init_song(mock_song(10));
    run(20);
    seq_engine_status(&st);
    if (st.running) { key(0x2C, 0); run(5); }
    tap(224, 450); run(5); sections_choose_pattern(0, 0); run(5);
    tap(750, 130); run(5);                                         /* ROLL */
    field_list(5, 3); field_list(7, 1);                            /* GRID 1/16, VIEW 1 bar: a beat = 160 px */
    memset(&m, 0, sizeof m); pattern_model(&m);
    int y = UI_ROLL_Y + UI_ROLL_H * (m.pat_top - 40) + UI_ROLL_H / 2;
    CHECK(m.pat_top >= 40 && m.pat_top - 40 < UI_ROLL_ROWS && m.pat_from == 0u, "E2 in sight: top %d", m.pat_top);
    uint16_t vel = pattern_of(0, 0)->events[0].d2;

    /* a frame over the first two notes */
    hold(70, y - 10, 650); SAYS("SELECT: drag a frame over the notes, or let go to choose this one");
    down(0, 300, y + 10); SAYS("Selected: 2 notes");
    memset(&m, 0, sizeof m); pattern_model(&m);
    CHECK(m.pat_box && m.pat_selected == 2 && m.pat_marked && (m.pat_marked[0] & 7u) == 3u, "frame: %d", m.pat_selected);
    run(2500); check_screen("t0-frame"); resync();
    up(); SAYS("Selected: 2 notes, the fields change them all");

    /* the fields change both */
    field_to(0, 2); SAYS("2 notes: NOTE +2");
    const seq_clip_t *k = pattern_of(0, 0);
    CHECK(notes_at(k, 0, 42) == 1 && notes_at(k, SEQ_PPQN, 42) == 1 && notes_at(k, 2 * SEQ_PPQN, 40) == 1 && k->count == 16, "NOTE");
    field_to(1, 1); SAYS("2 notes: POSITION +1");
    k = pattern_of(0, 0);
    CHECK(notes_at(k, 120, 42) == 1 && notes_at(k, SEQ_PPQN + 120, 42) == 1 && k->count == 16, "POSITION");
    field_to(3, -10); SAYS("2 notes: VELOCITY -10");
    k = pattern_of(0, 0);
    CHECK(k->events[0].d2 == vel - 10 && k->events[1].d2 == vel - 10 && k->events[2].d2 == vel, "VELOCITY %u", k->events[0].d2);
    field_list(2, 8); SAYS("2 notes: LENGTH 1/4");
    k = pattern_of(0, 0);
    CHECK(k->events[0].gate == SEQ_PPQN && k->events[1].gate == SEQ_PPQN && k->events[2].gate == SEQ_PPQN / 2u, "LENGTH");
    run(2500); check_screen("t1-selected"); resync();
    key(0x1D, 0x01); run(5); CHECK(pattern_of(0, 0)->events[0].gate == SEQ_PPQN / 2u, "undo LENGTH");
    memset(&m, 0, sizeof m); pattern_model(&m);
    CHECK(m.pat_selected == 2, "still chosen after UNDO: %d", m.pat_selected);
    key(0x4C, 0); run(5); SAYS("Deleted: 2 notes");
    CHECK(pattern_of(0, 0)->count == 14, "deleted");
    key(0x1D, 0x01); run(5); CHECK(pattern_of(0, 0)->count == 16, "undo delete");

    /* all, a tap for none, one by one with a held finger */
    key(0x04, 0x01); SAYS("Selected: 16 notes, the fields change them all");
    uint16_t n = pattern_of(0, 0)->count;
    tap(620, y - 40); SAYS("Selected: none");
    CHECK(pattern_of(0, 0)->count == n, "a tap only ends it");
    hold(400, y, 650); up(); SAYS("Selected: 1 note, the fields change it");
    hold(400, y, 650); up(); SAYS("Selected: none");

    /* MENU: Select all notes, Delete chosen notes */
    key(0x10, 0); run(5); tap(450, 80 + 58 * 3); run(5); SAYS("Selected: 16 notes, the fields change them all");
    key(0x10, 0); run(5); tap(450, 80 + 58 * 4); run(5); SAYS("Deleted: 16 notes");
    CHECK(pattern_of(0, 0)->count == 0, "all gone");
    key(0x1D, 0x01); run(5); CHECK(pattern_of(0, 0)->count == 16, "undo");
    key(0x10, 0); run(5); tap(100, 80 + 58 * 4); run(5); SAYS("Selected: none");
    tap(750, 450);
}

static ui_model_t list_m;
static const ui_model_t *list_now(void) { memset(&list_m, 0, sizeof list_m); pattern_model(&list_m); return &list_m; }
static const char *list_where(void) { const ui_model_t *m = list_now(); return m->pat_list_sel < 0 ? "" : m->pat_list_rows[m->pat_list_sel].where; }

static void test_list_screen(void)
{
    n_fingers = 0;
    app_usb_status(APP_USB_VBUS | APP_USB_KBD);
    app_init_song(mock_song(10));
    run(20);
    tap(224, 450); run(5); sections_choose_pattern(0, 0); run(5);
    tap(750, 130); run(5);                                          /* ROLL, then LIST */
    tap(750, 226); run(5);
    const ui_model_t *m = list_now();
    CHECK(m->pat_list && m->pat_list_total == 16 && m->pat_list_count == UI_LIST_ROWS && m->pat_list_sel == 0, "16 notes, the first chosen");
    CHECK(strcmp(m->pat_list_rows[0].type, "note") == 0 && strcmp(m->pat_list_rows[0].value, "E2") == 0
          && strcmp(m->pat_list_rows[0].velocity, "120") == 0 && strcmp(m->pat_list_rows[0].length, "240") == 0, "a row");
    CHECK(strcmp(m->pat_label[2], "NOTE") == 0 && strcmp(m->pat_label[3], "VELOCITY") == 0, "labels of a note");

    key(0x51, 0); CHECK(strcmp(list_where(), "1.2.000") == 0, "down: %s", list_where());
    const seq_clip_t *was = pattern_of(0, 0);
    field_to(3, 5); field_to(3, 1);
    CHECK(pattern_of(0, 0)->events[1].d2 == 126u, "velocity %u", pattern_of(0, 0)->events[1].d2);
    key(0x1D, 0x01); run(5); CHECK(pattern_of(0, 0) == was, "turns of a knob = one undo step");

    field_to(1, 1); CHECK(pattern_of(0, 0)->events[1].tick == SEQ_PPQN + SEQ_PPQN / 4u, "POSITION moves by STEP 1/16");
    CHECK(strcmp(list_where(), "1.2.120") == 0, "it stays chosen: %s", list_where());
    key(0x1D, 0x01); run(5);

    field_to(0, 4);                                                 /* TYPE: a CC with the values of the note */
    const seq_event_t *e = &pattern_of(0, 0)->events[1];
    CHECK(e->status == 0xB0u && e->d1 == 40u && e->d2 == 120u && e->gate == 0u, "CC %02X %u %u", e->status, e->d1, e->d2);
    m = list_now();
    CHECK(strcmp(m->pat_label[2], "CONTROL") == 0 && strcmp(m->pat_label[3], "VALUE") == 0 && m->pat_later[4], "labels of a CC");
    CHECK(strcmp(m->pat_list_rows[1].type, "CC 40") == 0, "type %s", m->pat_list_rows[1].type);
    pattern_param(4); SAYS("LENGTH: a CC has none");
    field_to(0, -4); e = &pattern_of(0, 0)->events[1];
    CHECK(e->status == 0x90u && e->d2 == 120u && e->gate == SEQ_PPQN / 2u, "back to the note as it was");
    key(0x1D, 0x01); run(5); CHECK(pattern_of(0, 0) == was, "one undo step");

    field_to(0, 4); field_to(1, -4);                                /* a CC on the position of a note: before it */
    CHECK(pattern_of(0, 0)->events[0].status == 0xB0u && pattern_of(0, 0)->events[1].tick == 0u, "the CC first");
    key(0x1D, 0x01); run(5); key(0x1D, 0x01); run(5); CHECK(pattern_of(0, 0) == was, "two fields, two undo steps");
    key(0x4A, 0); key(0x51, 0);

    key(0x49, 0); SAYS("Inserted: E2 at 1.2.120");
    CHECK(pattern_of(0, 0)->count == 17u && strcmp(list_where(), "1.2.120") == 0, "a copy, STEP later");
    key(0x4C, 0); SAYS("Deleted: E2 at 1.2.120");
    CHECK(pattern_of(0, 0)->count == 16u && strcmp(list_where(), "1.3.000") == 0, "the next one is chosen");

    key(0x4D, 0); m = list_now();
    CHECK(m->pat_list_first == 5 && m->pat_list_sel == UI_LIST_ROWS - 1 && strcmp(list_where(), "4.4.000") == 0, "End");
    key(0x50, 0); CHECK(strcmp(list_where(), "3.1.000") == 0, "left: a bar back, %s", list_where());
    key(0x4A, 0); CHECK(list_now()->pat_list_first == 0 && strcmp(list_where(), "1.1.000") == 0, "Home");
    tap(100, UI_LIST_Y + UI_LIST_H * 3 + 10); CHECK(strcmp(list_where(), "1.4.000") == 0, "a row is tapped");
    SAYS("POSITION: change it with + and −, knob 2, or drag the field");
    tap(300, UI_LIST_Y + UI_LIST_H * 2 + 10);                       /* VELOC. of the third row */
    CHECK(strcmp(list_where(), "1.3.000") == 0 && list_now()->pat_column == 3, "a cell: the event and its field");
    SAYS("VELOCITY: change it with + and −, knob 4, or drag the field");
    was = pattern_of(0, 0);
    tap(660, UI_LIST_Y + 66 * 3 + 30); CHECK(pattern_of(0, 0)->events[2].d2 == 121u, "+");
    tap(660, UI_LIST_Y + 66 * 2 + 30); tap(660, UI_LIST_Y + 66 * 2 + 30); CHECK(pattern_of(0, 0)->events[2].d2 == 119u, "− −");
    key(0x1D, 0x01); run(5); CHECK(pattern_of(0, 0) == was, "+ and − at once: one undo step");
    check_screen("l0-list"); resync();

    tap(660, UI_LIST_Y + 66 + 30); m = list_now();                  /* PAGE down: the chosen one is still in sight */
    CHECK(strcmp(list_where(), "4.1.000") == 0 && m->pat_list_sel == UI_LIST_ROWS - 1 && m->pat_list_first == 2, "page down: %s", list_where());
    hold(660, UI_LIST_Y + 30, 650); up(); run(5); CHECK(strcmp(list_where(), "1.1.000") == 0, "hold PAGE up: the first");
    down(0, 100, UI_LIST_Y + UI_LIST_H * 8 + 10); poll(10);         /* a finger up 3 rows: the rows and the chosen one */
    down(0, 100, UI_LIST_Y + UI_LIST_H * 7 + 4); poll(10);
    down(0, 100, UI_LIST_Y + UI_LIST_H * 5 + 8); poll(10); up(); run(5);
    m = list_now();
    CHECK(m->pat_list_first == 3 && strcmp(list_where(), "1.4.000") == 0 && m->pat_list_sel == 0, "drag: first %d, %s", m->pat_list_first, list_where());
    key(0x4A, 0); key(0x51, 0); key(0x51, 0); key(0x51, 0);

    tap(750, 130); run(5); m = list_now();                          /* the cursor of ROLL is on that note */
    CHECK(!m->pat_list && m->pat_cur_tick == 3u * SEQ_PPQN && m->pat_sel == 3, "ROLL: the same note");
    key(0x4F, 0); tap(750, 226); run(5); CHECK(strcmp(list_where(), "2.1.000") == 0, "and back: %s", list_where());

    hold(100, UI_LIST_Y + 10, 650); up(); run(5);                   /* hold a row: the menu, Insert event */
    tap(100, 80); run(5); SAYS("Inserted: E2 at 1.1.120");
    key(0x1D, 0x01); run(5);

    field_list(6, 3); m = list_now();                               /* FILTER: CC */
    CHECK(m->pat_list_total == 0 && strcmp(m->pat_list_note, "Nothing of this kind: FILTER shows the others") == 0, "no CC");
    pattern_param(1); SAYS("POSITION: there is no event, INSERT makes one");
    field_list(6, 0);
    sections_choose_pattern(0, 12); run(5);
    CHECK(strcmp(list_now()->pat_list_note, "This part is empty: INSERT makes it, with a note") == 0, "an empty part");
    CHECK(list_now()->pat_list, "LIST stays for another part");
    sections_choose_pattern(0, 0); run(5); tap(750, 130); run(5);
    tap(750, 450);
}


/* SONG / CHAIN: ADD, REPEAT, tap twice, START, Insert, Delete, move, AT END */
static void test_chain_screen(void)
{
    seq_status_t st;
    ui_model_t m;
    n_fingers = 0;
    app_usb_status(APP_USB_VBUS | APP_USB_KBD);
    app_init_song(mock_song(10));
    run(20);
    seq_engine_status(&st);
    if (st.running) { key(0x2C, 0); run(5); }
    tap(312, 450); run(5);                                         /* SONG */
    CHECK(edit_song()->chain_count == 0, "no chain yet");
    tap(46, 26); SAYS("CHAIN is empty: choose a section in SECTIONS, then ADD");
    sections_select(0); tap(750, 370); SAYS("CHAIN: step 1 Intro");
    sections_select(1); tap(750, 370); SAYS("CHAIN: step 2 Verse");
    field_to(SONG_P_REPEAT, 1); SAYS("Step 2: Verse 2 times");
    sections_select(3); tap(750, 370); SAYS("CHAIN: step 3 Bridge");
    const seq_song_t *g = edit_song();
    CHECK(g->chain_count == 3 && g->chain[1].section == 1 && g->chain[1].repeats == 2 && g->chain[2].section == 3, "three steps");
    memset(&m, 0, sizeof m); song_model(&m);
    CHECK(m.chain_sel == 2 && strcmp(m.song_value[SONG_P_POSITION], "21") == 0, "Bridge begins at bar 21: %s", m.song_value[SONG_P_POSITION]);
    tap(48, 140); tap(48, 140); SAYS("CHAIN: PLAY begins with step 1 Intro");
    tap(48 + 88 * 2, 80); SAYS("FILL: Coming soon");

    /* START from the chosen step */
    tap(136, 140); tap(46, 26); SAYS("Play: CHAIN from step 2 Verse");
    run(100);
    seq_engine_status(&st);
    CHECK(st.running && st.chain && st.chain_step == 1 && st.section == 1, "the chain plays step 2: %u %u", st.chain_step, st.section);
    run(400); check_screen("chain"); resync();

    /* a copy, delete it, move the step later */
    key(0x49, 0); SAYS("CHAIN: step 2 Verse, a copy");
    CHECK(edit_song()->chain_count == 4, "4 steps");
    key(0x4C, 0); SAYS("CHAIN: step 2 deleted");
    hold(136, 140, 650); up(); run(5);
    tap(500, 140); SAYS("CHAIN: Verse is step 3 now");
    g = edit_song();
    CHECK(g->chain_count == 3 && g->chain[1].section == 3 && g->chain[2].section == 1, "moved");
    key(0x2C, 0); run(5);

    /* AT END, undo */
    field_list(SONG_P_AT_END, 1); SAYS("AT END: the chain begins again");
    CHECK(edit_song()->chain_loop, "loop");
    key(0x1D, 0x01); run(5);
    CHECK(!edit_song()->chain_loop, "undo");
    key(0x29, 0); run(5);
}

/* SONG / TRACKS: Intro 4 bars, Verse 8 bars twice, Bridge */
static ui_model_t *tracks_now(void)
{
    static ui_model_t m;
    memset(&m, 0, sizeof m);
    tracks_model(&m);
    return &m;
}
#define TX(bar) (96 + 19 * (bar) + 9)      /* the middle of a bar on the first page of 32 */
#define TY(row) (140 + 33 * (row) + 16)
#define FIELD(i, text) CHECK(strcmp(tracks_now()->song_value[i], text) == 0, "field %d: %s", i, tracks_now()->song_value[i])

static void test_tracks_screen(void)
{
    seq_status_t st;
    int arg;
    n_fingers = 0;
    app_usb_status(APP_USB_VBUS | APP_USB_KBD);
    app_init_song(mock_song(10));
    run(20);
    seq_engine_status(&st);
    if (st.running) { key(0x2C, 0); run(5); }
    tap(312, 450); tap(750, 226); run(2500); check_screen("d0-tracks-empty"); resync();
    CHECK(ui_hit(300, 200, &arg) == UI_TRACK && arg == 1, "TRACKS is open");
    tap(300, 200); key(0x4F, 0); key(0x28, 0); SAYS("TRACKS: the chain is empty");
    tap(750, 370); SAYS("JOB: the chain is empty");
    tap(46, 26); SAYS("CHAIN is empty: choose a section in SECTIONS, then ADD");

    CHECK(edit_chain_insert(0, 0, 1) && edit_chain_insert(1, 1, 2) && edit_chain_insert(2, 3, 1), "a chain");
    app_edited(); run(5);
    const seq_song_t *g = edit_song();
    int all = SEC(0)->bars + 2 * SEC(1)->bars + SEC(3)->bars;
    CHECK(tracks_now()->track_total == all, "%d bars", tracks_now()->track_total);
    /* what is shown is what is in the patterns, in every bar and each view */
    uint32_t len = seq_song_bar_ticks(g);
    for (int v = 0; v < 3; v++) {
        tracks_choose(TRACKS_P_VIEW, v);
        tracks_move(0, -99, false);
        ui_model_t *m = tracks_now();
        for (int r = 0; r < 8; r++) for (int b = 0; b < m->track_bars; b++) {
            int k = b < 4 ? 0 : b < 20 ? 1 : 2, at = b < 4 ? b : b < 20 ? (b - 4) % 8 : b - 20;
            const seq_clip_t *c = b < all ? g->sections[g->chain[k].section].pattern[r] : NULL;
            uint8_t hits = 0;
            for (int e = 0; c && e < c->count; e++)
                for (uint32_t t = c->events[e].tick; t < (uint32_t)(at + 1) * len; t += c->length)
                    if (t >= (uint32_t)at * len && (c->events[e].status & 0xF0) == 0x90 && c->events[e].d2) hits |= (uint8_t)(1u << ((t - (uint32_t)at * len) * 4 / len));
            CHECK(m->tracks[r][b].pattern == (c != NULL) && m->tracks[r][b].hits == hits, "part %d bar %d: %x, not %x", r + 1, b + 1, m->tracks[r][b].hits, hits);
        }
    }
    tracks_choose(TRACKS_P_VIEW, 1);

    /* choose, a range by a held finger, by Shift and by the fields */
    int row = 0;
    while (row < 7 && !SEC(1)->pattern[row]) row++;
    tap(TX(5), TY(row)); FIELD(TRACKS_P_BAR, "6"); FIELD(TRACKS_P_STEP, "2 Verse");
    hold(TX(5), TY(row), 650); down(0, TX(7), TY(row)); SAYS("Bars 6–8");
    up(); run(5); FIELD(TRACKS_P_FROM, "6"); FIELD(TRACKS_P_TO, "8");
    run(2500); check_screen("d1-tracks"); resync();
    key(0x4F, 0x02); FIELD(TRACKS_P_TO, "9"); FIELD(TRACKS_P_FROM, "6");
    key(0x4F, 0); FIELD(TRACKS_P_FROM, "10");
    field_to(TRACKS_P_FROM, -4); FIELD(TRACKS_P_FROM, "6"); FIELD(TRACKS_P_TO, "10");
    field_to(TRACKS_P_TO, -8); FIELD(TRACKS_P_FROM, "2"); FIELD(TRACKS_P_TO, "2");
    tap(48 + 88 * TRACKS_P_STEP, 80); SAYS("STEP: the step of the chain at this bar, change it in CHAIN");
    field_list(TRACKS_P_VIEW, 0); FIELD(TRACKS_P_VIEW, "16 bar");
    run(2500); check_screen("d2-tracks-16"); resync();
    tap(750, 80); run(2); CHECK(tracks_now()->track_first == 16, "the next page");
    field_list(TRACKS_P_VIEW, 1); FIELD(TRACKS_P_VIEW, "32 bar");
    field_list(TRACKS_P_MUTE, 1); CHECK(seq_engine_muted((uint8_t)row), "muted");
    run(2500); check_screen("d3-tracks-mute"); resync();
    field_list(TRACKS_P_MUTE, 0); CHECK(!seq_engine_muted((uint8_t)row), "plays again");

    /* JOB gets the bars of the pattern: bar 14 is bar 2 of the second Verse */
    int bars = (int)(SEC(1)->pattern[row]->length / len), a = 9 % 8 % bars;
    tap(TX(1), TY(row)); hold(TX(3), TY(row), 650); down(0, TX(4), TY(row)); up(); run(5);
    tap(750, 370); SAYS("JOB: choose bars of one step");
    tap(TX(13), TY(row)); tap(750, 370); run(5);
    CHECK(pattern_jobs() && ui_hit(100, 140, &arg) != UI_TRACK, "JOB is open");
    uint8_t s, p;
    sections_selected(&s, &p);
    CHECK(s == 1 && p == row, "Verse and the part: %u %u", s, p);
    ui_model_t m;
    memset(&m, 0, sizeof m); pattern_model(&m);
    CHECK(strstr(app_message(), "it changes everywhere it plays") && atoi(app_message() + 9) == a + 1, "bar %d: %s", a + 1, app_message());
    run(2500); check_screen("d4-tracks-job"); resync();
    pattern_view(UI_PV_ROLL);

    /* back: the same bar; again = the pattern, BACK goes to CHAIN with the step */
    tap(312, 450); tap(750, 226); run(5); FIELD(TRACKS_P_BAR, "14");
    tap(TX(13), TY(row)); run(5); CHECK(ui_hit(300, 200, &arg) != UI_TRACK, "PATTERN");
    tap(312, 450); tap(750, 226); run(5); key(0x4D, 0); key(0x29, 0); run(5);
    memset(&m, 0, sizeof m); song_model(&m);
    CHECK(ui_hit(100, 140, &arg) == UI_CHAIN_STEP && m.chain_sel == 2, "CHAIN has step 3: %d", m.chain_sel);

    /* it plays: START from the step under the cursor, the green bar */
    tap(750, 226); tap(TX(5), TY(row)); tap(46, 26); SAYS("Play: CHAIN from step 2 Verse");
    seq_engine_status(&st);
    while (seq_engine_status(&st), !st.running) run(1);
    CHECK(tracks_now()->track_play == 4, "bar 5 plays: %d", tracks_now()->track_play + 1);
    run((unsigned)(len * 2)); 
    seq_engine_status(&st);
    CHECK(tracks_now()->track_play == 4 + (st.chain_pass - 1) * 8 + (int)(st.section_pos / st.bar_len), "it follows");
    run(300); check_screen("d5-tracks-play"); resync();
    key(0x2C, 0); run(5);
    CHECK(tracks_now()->track_play == -1, "stopped");

    /* the parts of the other bank, a chain that gets shorter, any keys and touches */
    tap(48, 80); down(0, 300, 380); down(0, 300, 300); up(); run(5);
    CHECK(app_part_bank() == 1 && tracks_now()->track_part >= 8, "parts 9-16");
    unsigned r = 5;
    static const uint8_t keys[] = { 0x4F, 0x50, 0x51, 0x52, 0x4B, 0x4E, 0x4A, 0x4D, 0x2E, 0x2D, 0x2F, 0x30 };
    for (int i = 0; i < 2000; i++) {
        r = r * 1103515245u + 12345u;
        unsigned v = r >> 16;
        if (v % 23 == 0) { if (edit_chain_delete(0)) app_edited(); }
        else if (v % 19 == 0) { if (edit_chain_insert(0, (uint8_t)(v & 1), (uint8_t)(1 + v % 9))) app_edited(); }
        else if (v % 5 == 0) { tap(10 + (int)(v % 690), 142 + (int)(v / 3 % 258)); if (!(ui_hit(300, 200, &arg) == UI_TRACK)) { tap(312, 450); tap(750, 226); } }
        else key(keys[v % sizeof keys], v & 256 ? 0x02 : 0);
        run(1);
        ui_model_t *t = tracks_now();
        int n = t->track_total ? t->track_total : 1;
        if (t->track_from < 0 || t->track_from > t->track_to || t->track_to >= n || t->track_first >= n || t->track_part >= edit_song()->part_count + 8) { CHECK(0, "step %d: out of the chain", i); break; }
    }
    check_screen("d9-tracks-random"); resync();
    app_show_part_bank(0);
    key(0x29, 0); key(0x29, 0); run(5);
}

/* the encoder: areas, places, values, without a touch */
static void enc(int d) { for (; d != 0; d += d > 0 ? -1 : 1) { enc_turned = d > 0 ? 1 : -1; poll(50); } ticks(2); }
static void enc_button(bool on) { enc_down = on; poll(10); poll(30); }
static void push(void) { enc_button(true); poll(50); enc_button(false); poll(20); ticks(2); }
static void push_long(void) { enc_button(true); poll(ENCODER_HOLD_MS); enc_button(false); poll(20); ticks(2); }
static ui_model_t *enc_now(void) { static ui_model_t m; memset(&m, 0, sizeof m); m.pat_cursor = pattern_edits(); encoder_model(&m); return &m; }
#define HINT(text) CHECK(enc_now()->hint && strstr(enc_now()->hint, text), "hint: %s", enc_now()->hint ? enc_now()->hint : "-")
static ui_target_t under(int *arg) { ui_focus_t f = enc_now()->focus; return ui_hit(f.x + f.w / 2, f.y + f.h / 2, arg); }

/* SONG / CONTROL: the same chain, tempo changes, then INIT changes */
static ui_model_t *control_now(void)
{
    static ui_model_t m;
    memset(&m, 0, sizeof m);
    control_model(&m);
    return &m;
}
#define CFIELD(i, text) CHECK(strcmp(control_now()->song_value[i], text) == 0, "field %d: %s", i, control_now()->song_value[i])
static unsigned tempo_now(void) { seq_status_t st; seq_engine_status(&st); return st.tempo_x100; }

#define HAS_TEXT(t) CHECK(strstr(app_message(), t), "message: %s", app_message())
static const seq_init_t *setup_at(int i) { return &edit_song()->inits[i]; }
static void test_control_inits(void)
{
    int arg = 0;
    seq_status_t st;
    tap(TX(5), 366); CFIELD(CONTROL_I_TRACK, "INIT"); CFIELD(CONTROL_I_WHERE, "6.1"); CFIELD(CONTROL_I_SOUND, "—");
    CHECK(control_inits() && edit_song()->init_count == 0, "only chosen");
    tap(TX(5), 366); CHECK(edit_song()->init_count == 1 && setup_at(0)->part == 0, "a change");
    run(3000);
    field_to(CONTROL_I_VOLUME, 1); field_to(CONTROL_I_VOLUME, -10);
    CHECK(setup_at(0)->volume == 91, "volume %u", setup_at(0)->volume); CFIELD(CONTROL_I_VOLUME, "90");
    key(0x1D, 0x01); run(5); CHECK(setup_at(0)->volume == 0, "one undo step"); key(0x1C, 0x01); run(5);
    field_list(CONTROL_I_PAN, 4); CHECK(setup_at(0)->pan == 25, "pan %u", setup_at(0)->pan);
    /* a sound: group, then sound; another list */
    hold(48 + 88 * CONTROL_I_SOUND, 80, 650); up(); run(5); check_screen("f7-init-groups"); resync();
    tap(100, 80 + 58); run(5); check_screen("f7-init-sounds"); resync();
    tap(450, 80); run(5);
    CHECK(setup_at(0)->sound != 0 && setup_at(0)->sound_name[0], "sound"); HAS_TEXT(setup_at(0)->sound_name);
    char was[SEQ_SOUND_BYTES]; strcpy(was, setup_at(0)->sound_name);
    run(1500); field_to(CONTROL_I_SOUND, 4); CHECK(strcmp(was, setup_at(0)->sound_name) != 0, "the next sound");
    hold(48 + 88 * CONTROL_I_SOUND, 80, 650); up(); run(5); tap(450, 80); run(5); check_screen("f7-init-lists"); resync();
    tap(450, 80); run(5); tap(100, 80 + 58); run(5); tap(100, 80); run(5);
    CHECK(strcmp(setup_at(0)->list, sounds_list_name(1)) == 0, "from the other list: %s", setup_at(0)->list);
    field_list(CONTROL_I_SOUND, 0); CHECK(setup_at(0)->sound == 0 && setup_at(0)->volume == 91, "no sound change");
    run(1500); field_to(CONTROL_I_SOUND, 4); CHECK(setup_at(0)->sound != 0, "a sound again");

    /* later: what rules is in brackets; another part; from change to change */
    tap(TX(12), 366); CFIELD(CONTROL_I_VOLUME, "(90)"); field_to(CONTROL_I_WHERE, 2); CFIELD(CONTROL_I_WHERE, "13.3");
    field_to(CONTROL_I_VOLUME, 5); CHECK(edit_song()->init_count == 2 && setup_at(1)->volume == 96 && setup_at(1)->sound == 0 && setup_at(1)->beat == 2, "a new change");
    field_to(CONTROL_I_PART, 4); CFIELD(CONTROL_I_PART, seq_part_name(edit_song(), 1)); CFIELD(CONTROL_I_VOLUME, control_now()->song_value[CONTROL_I_VOLUME]);
    tap(TX(8), 366); field_to(CONTROL_I_REVERB, 1); CHECK(edit_song()->init_count == 3 && setup_at(1)->part == 1 && setup_at(1)->reverb == 41, "part 2");
    key(0x52, 0); CFIELD(CONTROL_I_WHERE, "6.1"); CHECK(control_now()->control_part == 0, "part 1 again");
    key(0x52, 0); SAYS("INIT: no change before this place");
    run(2500); check_screen("f7-init"); resync();
    field_list(CONTROL_I_TRACK, 0); CHECK(!control_inits(), "TEMPO"); field_to(0, 4); CHECK(control_inits(), "INIT");
    hold(TX(8), 366, 650); up(); run(5); check_screen("f7-init-menu"); resync(); tap(100, 80 + 58 * 2); SAYS("VIEW: 64 bar on the screen");
    run(2500); check_screen("f7-init-64"); resync(); control_view_next(); control_view_next();

    /* it plays: the changes go out; the encoder; delete */
    tap(TX(5), 262); tap(46, 26); setup_sent[0] = 0;
    while (seq_engine_status(&st), !st.running) run(1);
    for (int i = 0; i < 400000 && control_now()->track_play < 5; i++) ticks(1);
    run(60); CHECK(strstr(setup_sent, "7=90 ") && strstr(setup_sent, "10=24 ") && strstr(setup_sent, " P"), "sent: %s", setup_sent);
    run(300); check_screen("f7-init-play"); resync();
    key(0x2C, 0); run(5);
    tap(TX(1), 366); run(5); enc(1); push(); enc(1); CFIELD(CONTROL_I_WHERE, "3.2");       /* on from the bar that was touched */
    int n = edit_song()->init_count;
    push(); CHECK(edit_song()->init_count == n + 1 && under(&arg) == UI_PARAM && arg >= CONTROL_I_SOUND, "on a field: %d", arg);
    push(); push_long();
    tap(TX(2), 366); tap(750, 370); CHECK(edit_song()->init_count == n, "deleted: %s", app_message());
    control_track(false); run(5);
    for (int i = 0; i < 3 && edit_song()->init_count > 1; i++) { seq_init_t c = *setup_at(1); if (edit_delete_init(&c)) app_edited(); }
    run(5);
}

static void test_control_screen(void)
{
    seq_status_t st;
    int arg;
    n_fingers = 0;
    app_usb_status(APP_USB_VBUS | APP_USB_KBD);
    app_init_song(mock_song(10));
    run(20);
    seq_engine_status(&st);
    if (st.running) { key(0x2C, 0); run(5); }
    unsigned base = app_tempo();
    tap(312, 450); tap(750, 180); run(2500); check_screen("f0-control-empty"); resync();
    CHECK(ui_hit(300, 160, &arg) == UI_CONTROL && arg == 0, "CONTROL is open");
    tap(300, 160); SAYS("CONTROL: the chain is empty");
    key(0x28, 0); key(0x4C, 0); key(0x4F, 0); key(0x4D, 0); key(0x57, 0); field_to(CONTROL_P_TEMPO, 3); tap(750, 370); SAYS("CONTROL: the chain is empty");
    CHECK(edit_song()->tempo_count == 0, "nothing made");
    CHECK(edit_chain_insert(0, 0, 1) && edit_chain_insert(1, 1, 2) && edit_chain_insert(2, 3, 1), "a chain");
    app_edited(); run(5);
    const seq_song_t *g = edit_song();
    uint32_t len = seq_song_bar_ticks(g);
    int intro = SEC(0)->bars, verse = SEC(1)->bars, all = intro + 2 * verse + SEC(3)->bars;
    CHECK(control_now()->track_total == all && control_now()->track_from == 0, "%d bars", control_now()->track_total);

    /* touch: choose a bar, again: a change there; the field changes it as one undo step */
    tap(TX(5), 160); CFIELD(CONTROL_P_BAR, "6"); CFIELD(CONTROL_P_BEAT, "1"); CFIELD(CONTROL_P_CHANGE, "—/0"); CFIELD(CONTROL_P_STEP, "2 Verse");
    CHECK(edit_song()->tempo_count == 0, "only chosen");
    tap(TX(5), 160); CHECK(edit_song()->tempo_count == 1 && edit_song()->tempos[0].tempo_x100 == base, "a change, the same tempo");
    CFIELD(CONTROL_P_CHANGE, "1/1");
    run(3000);
    field_to(CONTROL_P_FINE, 25); field_to(CONTROL_P_TEMPO, -20); field_to(CONTROL_P_TEMPO, -10);
    CHECK(edit_song()->tempos[0].tempo_x100 == base - 3000 + 25, "%u", edit_song()->tempos[0].tempo_x100);
    CHECK(edit_song()->tempos[0].step == 1 && edit_song()->tempos[0].pass == 1 && edit_song()->tempos[0].bar == 5 - intro, "its place");
    key(0x1D, 0x01); run(5); CHECK(edit_song()->tempos[0].tempo_x100 == base, "one undo step");
    key(0x1C, 0x01); run(5); CHECK(edit_song()->tempos[0].tempo_x100 == base - 2975, "redo");
    CHECK(app_tempo() == base, "the tempo of the project stays");

    /* keys: beat, a new change by + -, DELETE, from change to change */
    key(0x4F, 0); key(0x4F, 0); key(0x4F, 0x02); key(0x4F, 0x02); CFIELD(CONTROL_P_BAR, "8"); CFIELD(CONTROL_P_BEAT, "3");
    key(0x57, 0x02); CHECK(edit_song()->tempo_count == 2 && edit_song()->tempos[1].beat == 2 && edit_song()->tempos[1].tempo_x100 == base - 1975, "+10 BPM");
    key(0x4F, 0x02); key(0x4F, 0x02); CFIELD(CONTROL_P_BAR, "9"); CFIELD(CONTROL_P_BEAT, "1");
    key(0x52, 0); CFIELD(CONTROL_P_CHANGE, "2/2"); key(0x52, 0); CFIELD(CONTROL_P_CHANGE, "1/2");
    key(0x52, 0); SAYS("TEMPO: no change before this place");
    key(0x4A, 0); key(0x51, 0); CFIELD(CONTROL_P_BAR, "6"); key(0x51, 0); CFIELD(CONTROL_P_BAR, "8");
    tap(TX(12), 160); field_to(CONTROL_P_TEMPO, 40);
    run(3000); check_screen("f1-control"); resync();
    field_list(CONTROL_P_VIEW, 0); run(2500); check_screen("f2-control-16"); resync();
    field_list(CONTROL_P_VIEW, 2); run(2500); check_screen("f3-control-64"); resync();
    field_list(CONTROL_P_VIEW, 1);
    tap(TX(7), 160); CFIELD(CONTROL_P_BEAT, "3");               /* the change in that bar */
    hold(TX(7), 160, 650); up(); run(5); check_screen("f4-control-menu"); resync(); tap(500, 80);
    SAYS("TEMPO: change at bar 8 beat 3 deleted"); CHECK(edit_song()->tempo_count == 2, "2 left");
    tap(TX(12), 160); tap(750, 370); SAYS("TEMPO: change at bar 13 beat 1 deleted");
    tap(750, 370); CHECK(edit_song()->tempo_count == 2 && edit_song()->tempos[1].tempo_x100 == base - 2975, "ADD: the tempo that rules there");
    field_to(CONTROL_P_TEMPO, 50);
    tap(300, 210); tap(300, 262); SAYS("SECTIONS: change them in CHAIN"); tap(300, 310); SAYS("CHORDS: change them in CHORDS");
    test_control_inits();


    /* it plays */
    tap(TX(0), 262); tap(46, 26);
    while (seq_engine_status(&st), !st.running) run(1);
    CHECK(tempo_now() == base && !st.tempo_own, "the beginning");
    for (uint32_t i = 0; i < 40u * len && control_now()->track_play < 5; i++) ticks(1);
    ticks(1);      /* fills come between */
    CHECK(tempo_now() == base - 2975, "bar 6: %u", tempo_now());
    run(300); check_screen("f5-control-play"); resync();
    cmd(CTL_TEMPO_DELTA, 500); run(5); CHECK(tempo_now() == base - 2475 && app_tempo() == base && edit_song()->tempos[0].tempo_x100 == base - 2975, "by hand: only now: %u %u", tempo_now(), app_tempo());
    for (uint32_t i = 0; i < 40u * len && control_now()->track_play < 12; i++) ticks(1);
    ticks(1);
    CHECK(tempo_now() == base + 2025, "bar 13: %u", tempo_now());
    key(0x2C, 0); run(5); CHECK(tempo_now() == base, "stopped: %u, not %u", tempo_now(), base);
    cmd(CTL_TEMPO_DELTA, 100); run(5); CHECK(app_tempo() == base + 100, "the project again");
    cmd(CTL_TEMPO_DELTA, -100); run(5);

    /* CHAIN shows it */
    key(0x29, 0); run(5);
    CHECK(ui_hit(100, 140, &arg) == UI_CHAIN_STEP, "CHAIN");
    tap(312, 140); tap(48 + 88 * SONG_P_TEMPO, 80); SAYS("TEMPO: the tempo where the step begins, change it in CONTROL");

    /* the encoder: bar, beat, press: a change and its tempo */
    tap(750, 180); tap(TX(1), 160); run(5);
    enc(1); HINT("encoder: bar");
    enc(1); CFIELD(CONTROL_P_BAR, "4"); push(); enc(1); CFIELD(CONTROL_P_BEAT, "2");
    run(3000); check_screen("f6-control-enc"); resync();
    int n = edit_song()->tempo_count;
    push(); CHECK(edit_song()->tempo_count == n + 1, "a change"); HINT("change, quick");
    enc(-3); CHECK(edit_song()->tempos[0].tempo_x100 == base - 300 && edit_song()->tempos[0].beat == 1, "%u", edit_song()->tempos[0].tempo_x100);
    CHECK(under(&arg) == UI_PARAM && arg == CONTROL_P_TEMPO, "on its field");
    push(); push_long(); key(0x1D, 0x01); run(5);

    /* any keys and touches, the chain changes under it */
    unsigned r = 9;
    static const uint8_t keys[] = { 0x4F, 0x50, 0x51, 0x52, 0x4B, 0x4E, 0x4A, 0x4D, 0x2E, 0x2D, 0x2F, 0x30, 0x28, 0x4C, 0x57, 0x56, 0x2C };
    for (int i = 0; i < 3000; i++) {
        r = r * 1103515245u + 12345u;
        unsigned v = r >> 16;
        if (v % 23 == 0) { if (edit_chain_delete(0)) app_edited(); }
        else if (v % 19 == 0) { if (edit_chain_insert(0, (uint8_t)(v & 1), (uint8_t)(1 + v % 9))) app_edited(); }
        else if (v % 29 == 0) key(v & 256 ? 0x1D : 0x1C, 0x01);
        else if (v % 5 == 0) tap(10 + (int)(v % 690), 142 + (int)(v / 3 % 258));
        else if (v % 7 == 0) field_to((int)(v / 7 % 8), (int)(v / 64 % 9) - 4);
        else key(keys[v % sizeof keys], v & 256 ? 0x02 : 0);
        run(1);
        ui_model_t *t = control_now();
        int total = t->track_total ? t->track_total : 1;
        if (ui_hit(300, 160, &arg) != UI_CONTROL || t->track_from < 0 || t->track_from >= total || t->track_first >= total || t->control_beat >= 4
            || seq_song_validate(edit_song(), NULL) != SEQ_OK) { CHECK(0, "step %d: out of the chain", i); break; }
        for (int k = 0; k < t->tempo_changes; k++) if (t->tempos[k].bar >= t->track_total) { CHECK(0, "a change after the end"); break; }
    }
    check_screen("f9-control-random"); resync();
    if (seq_engine_running()) key(0x2C, 0);
    key(0x29, 0); key(0x29, 0); run(5);
}


static void test_encoder(void)
{
    seq_status_t st;
    int arg;
    n_fingers = 0;
    app_usb_status(0);
    app_init_song(mock_song(10));
    run(20);
    CHECK(enc_now()->focus.w == 0 && !enc_now()->hint, "nothing before it is used");
    enc(1); HINT("area"); run(2500); check_screen("e0-enc-play"); resync();

    /* PLAY: a section and the mute of part 10: rows, then places */
    push(); HINT("like a touch");
    enc(2); CHECK(under(&arg) == UI_SECTION && arg == 1, "section 2: %d", arg);
    push(); CHECK(strstr(app_message(), "Verse") != 0, "%s", app_message());
    push_long(); HINT("area"); enc(1); push(); HINT("row"); enc(1); push(); enc(1);
    CHECK(under(&arg) == UI_PART && arg == 9, "part 10: %d", arg);
    run(2500); check_screen("e1-enc-part"); resync();
    push(); CHECK(seq_engine_muted(9), "muted: %s", app_message()); push();
    enc(40); CHECK(under(&arg) == UI_PART && arg == 15, "it stays in the row: %d", arg);
    push_long(); push_long(); HINT("area");

    /* the tempo, slowly and with a quick turn */
    uint16_t t = app_tempo();
    enc(-2); push(); enc(2); CHECK(under(&arg) == UI_TEMPO, "TEMPO"); push(); HINT("change");
    enc(3); CHECK(app_tempo() == t + 300, "3 BPM: %u", app_tempo());
    enc_turned = -2; poll(50); CHECK(app_tempo() == t - 500, "quick: %u", app_tempo());
    push(); HINT("field"); push_long();
    enc(-1); push(); enc(1); CHECK(under(&arg) == UI_TAB && arg == 1, "tab %d", arg);
    push(); CHECK(ui_hit(48, 160, &arg) == UI_CELL, "SECTIONS"); HINT("area");

    /* SECTIONS: open the pattern of Verse, part 3; make the section longer */
    uint8_t s, p;
    push(); HINT("row"); enc(1); push(); enc(-8); enc(2); push();
    sections_selected(&s, &p); CHECK(s == 1 && p == 2, "chosen: %u %u", s, p);
    push_long(); push_long(); enc(-1); push(); enc(1); push();
    uint8_t bars = SEC(1)->bars;
    enc(2); CHECK(SEC(1)->bars == bars + 2, "LENGTH %u, %s", SEC(1)->bars, app_message());
    run(2500); check_screen("e2-enc-value"); resync();
    push(); push_long(); enc(1); push(); push(); push(); run(5);
    CHECK(pattern_edits() && ui_hit(300, 200, &arg) == UI_ROLL, "PATTERN");

    /* ROLL: time, pitch, a note there and back */
    unsigned n = SEC(1)->pattern[2]->count;
    push(); HINT("time"); enc(2); push(); HINT("pitch"); enc(5);
    run(2500); check_screen("e3-enc-roll"); resync();
    push(); CHECK(SEC(1)->pattern[2]->count == n + 1, "a note: %s", app_message()); HINT("time");
    push(); push(); CHECK(SEC(1)->pattern[2]->count == n, "and without");
    push_long(); HINT("area");

    /* the menu, and BACK from the areas */
    enc(-3); if (under(&arg) != UI_TAB) { while (enc_now()->focus.y != 432) enc(1); }
    push(); enc(8); enc(-1); CHECK(under(&arg) == UI_TAB && arg == 7, "MENU %d", arg);
    push(); HINT("do it"); enc(1); run(2500); check_screen("e4-enc-menu"); resync();
    push_long(); HINT("like a touch"); push_long(); push_long(); run(5);
    CHECK(ui_hit(48, 160, &arg) == UI_CELL, "SECTIONS, where it was opened");
    push_long(); push_long(); run(5);
    CHECK(ui_hit(48, 290, &arg) == UI_PART, "PLAY");

    /* a touch hides it, the first turn only shows it again */
    tap(136, 450); run(5); CHECK(enc_now()->focus.w == 0, "hidden");
    enc(1); HINT("area"); CHECK(under(&arg) == UI_CELL, "the middle");

    /* CHAIN and TRACKS */
    CHECK(edit_chain_insert(0, 0, 1) && edit_chain_insert(1, 1, 2), "a chain"); app_edited();
    tap(312, 450); tap(750, 226); run(5); enc(1); push(); HINT("part"); enc(1); push(); HINT("bar"); enc(6);
    CHECK(tracks_now()->track_part == 3 && tracks_now()->track_from == 6, "part 4 bar 7: %d %d", tracks_now()->track_part, tracks_now()->track_from);
    run(2500); check_screen("e5-enc-tracks"); resync();
    push(); run(5); CHECK(ui_hit(300, 200, &arg) == UI_ROLL, "its pattern");

    /* anything, on every screen: there is always a frame inside the screen or a menu */
    unsigned r = 3, seen = 0;
    seq_engine_status(&st);
    if (!st.running) { key(0x2C, 0); run(5); }
    for (int i = 0; i < 6000; i++) {
        r = r * 1103515245u + 12345u;
        unsigned v = r >> 16;
        if (v % 97 == 0)      tap(48 + 88 * (int)(v / 97 % 6), 450);
        else if (v % 11 == 0) push_long();
        else if (v % 3 == 0)  push();
        else                  { enc_turned = (int)(v / 3 % 7) - 3; poll(20 + v % 30); }
        if (i % 16 == 0) run(1);
        ui_model_t *e = enc_now();
        if (e->focus.w) {
            ui_focus_t f = e->focus;
            if (f.x < 0 || f.y < 0 || f.w < 8 || f.h < 8 || f.x + f.w > 800 || f.y + f.h > 480) { CHECK(0, "step %d: frame %d %d %d %d", i, f.x, f.y, f.w, f.h); break; }
        }
        seen |= 1u << (ui_layout() & 31);
    }
    CHECK(seq_song_validate(edit_song(), &s) == SEQ_OK, "the song is still good");
    int screens = 0;
    for (; seen; seen &= seen - 1) screens++;
    CHECK(screens >= 11, "only %d screens were visited", screens);
    printf("encoder: %d screens\n", screens);
    check_screen("e9-enc-random"); resync();
}

/* a field that was touched is the one the encoder turns; MIXER from PLAY, INIT from MIXER; BACK is the way one came */
static void ctl(int action, int index, int value);
static void test_shortcuts(void)
{
    int arg;
    n_fingers = 0;
    app_usb_status(0);
    app_init_song(mock_song(10)); run(20); cmd(CTL_STOP, 0); run(20);
#define KEY(k) do { key(k, 0); poll(10); } while (0)
#define AT(s) CHECK(app_screen() == (int)(s), "screen %d", app_screen())
#define VOL(p) edit_song()->parts[p].volume

    /* the tempo: a touch, then the encoder at once; PLAY does not take it away, another touch does */
    uint16_t t = app_tempo();
    tap(310, 20); CHECK(app_tempo() == t && enc_now()->focus.w == 0, "only chosen");
    enc(2); CHECK(app_tempo() == t + 200, "the first turn: %u", app_tempo()); HINT("change"); CHECK(under(&arg) == UI_TEMPO, "the frame");
    tap(48, 20); enc(1); CHECK(app_tempo() == t + 300, "after PLAY too: %u", app_tempo());
    down(0, 310, 30); down(0, 310, 14); up(); CHECK(app_tempo() == t + 500, "dragged"); enc(-1); CHECK(app_tempo() == t + 400, "and turned: %u", app_tempo());
    push(); HINT("field"); push_long(); HINT("area");
    tap(310, 20); tap(224, 290); enc(1); CHECK(app_tempo() == t + 400, "another place: only the frame, %u", app_tempo()); tap(224, 290);
    cmd(CTL_STOP, 0); run(20);

    /* any other place: the next one; a list with a cursor moves it */
    tap(224, 290); enc(1); CHECK(under(&arg) == UI_PART && arg == 3, "part 4: %d", arg); push(); CHECK(seq_engine_muted(3), "its mute"); push(); tap(224, 290);
    tap(136, 450); tap(136, 210); enc(1); CHECK(under(&arg) == UI_CELL && arg % 9 == 2, "the next cell: %d", arg);
    tap(48, 450); tap(312, 450); tap(750, 226); poll(10); tap(300, 160); int row = tracks_now()->track_part; enc(1); CHECK(tracks_now()->track_part == row + 1, "TRACKS: %d", tracks_now()->track_part);
    tap(48, 450); poll(700);

    /* PLAY, MIXER, INIT and back */
    AT(UI_SCREEN_PLAY); run(2500); check_screen("sc0-play"); resync();
    tap(750, 450); AT(UI_SCREEN_MIXER); tap(312, 250); run(2500); check_screen("sc1-mixer"); resync();
    uint8_t v = VOL(3);
    enc(1); enc(1); CHECK(VOL(3) && VOL(3) != v, "the fader that was touched: %u", VOL(3)); v = VOL(3);
    down(0, 488, 200); down(0, 488, 190); down(0, 488, 180); up(); poll(50);
    uint8_t w = VOL(5); enc(-3); CHECK(VOL(5) == w - 3 && VOL(3) == v, "the one that was dragged: %u %u", VOL(5), w);
    tap(224, 80); enc(1); enc(1); CHECK(edit_song()->parts[2].pan == 66u, "the upper row: %u", edit_song()->parts[2].pan);
    for (int i = 0; i < 8; i++) CHECK(ui_hit(48 + 88 * i, 340, &arg) == UI_MIX_INIT && arg == i, "INIT %d", i + 1);
    tap(400, 340); AT(UI_SCREEN_INIT); CHECK(app_edited_part() == 4, "part 5: %d", app_edited_part());
    CHECK(!strcmp(app_back_to(), "MIXER"), "%s", app_back_to());
    tap(224, 80); enc(1); w = VOL(4); enc(1); CHECK(VOL(4) == w + 1, "VOLUME on INIT: %u %u", VOL(4), w);
    tap(750, 450); AT(UI_SCREEN_MIXER); CHECK(app_edited_part() == 4, "the same part");
    tap(750, 450); AT(UI_SCREEN_PLAY); tap(750, 450); AT(UI_SCREEN_PLAY);      /* one BACK too many */
    run(700); tap(750, 450); AT(UI_SCREEN_MIXER);
    /* the second bank, an empty place */
    ctl(CTL_PART_BANK_SET, 0, 1); tap(136, 340); AT(UI_SCREEN_INIT); CHECK(app_edited_part() == 9, "part 10: %d", app_edited_part());
    KEY(0x29); AT(UI_SCREEN_MIXER); CHECK(app_part_bank() == 1, "its bank");
    tap(664, 340); AT(UI_SCREEN_MIXER); SAYS("Part 16 is empty"); ctl(CTL_PART_BANK_SET, 0, 0);
    /* keys, and the encoder alone */
    KEY(0x29); AT(UI_SCREEN_PLAY); KEY(0x1B); AT(UI_SCREEN_MIXER); tap(136, 250); KEY(0x0C); AT(UI_SCREEN_INIT); CHECK(app_edited_part() == 1, "I: %d", app_edited_part());
    KEY(0x29); AT(UI_SCREEN_MIXER); enc(1); enc(1); push(); HINT("row"); push(); CHECK(under(&arg) == UI_MIX_INIT && arg == 1, "INIT of the chosen part: %d", arg);
    push(); AT(UI_SCREEN_INIT); enc(1); push_long(); AT(UI_SCREEN_MIXER);
    KEY(0x29); AT(UI_SCREEN_PLAY);

    /* every screen goes back to the one before it */
    tap(136, 450); AT(UI_SCREEN_SECTIONS); tap(224, 450); AT(UI_SCREEN_PATTERN); tap(400, 450); AT(UI_SCREEN_PARTS); tap(750, 182); AT(UI_SCREEN_MIXER);
    tap(224, 450); AT(UI_SCREEN_PATTERN); KEY(0x29); AT(UI_SCREEN_MIXER); KEY(0x29); AT(UI_SCREEN_PARTS); KEY(0x29); AT(UI_SCREEN_SECTIONS); KEY(0x29); AT(UI_SCREEN_PLAY);
    KEY(0x29); AT(UI_SCREEN_PLAY);
    static const struct { int tab, view; ui_screen_t s; } all[] = {
        { 312, 182, UI_SCREEN_CONTROL }, { 312, 230, UI_SCREEN_TRACKS }, { 312, 278, UI_SCREEN_CHORDS }, { 400, 278, UI_SCREEN_HARMONY }, { 400, 230, UI_SCREEN_INIT },
        { 488, 182, UI_SCREEN_METRONOME }, { 488, 230, UI_SCREEN_INPUTS }, { 488, 278, UI_SCREEN_MAPPING }, { 488, 326, UI_SCREEN_DEVICES }, { 488, 374, UI_SCREEN_INFO },
    };
    for (unsigned i = 0; i < sizeof all / sizeof all[0]; i++) {
        tap(all[i].tab, 450); tap(750, all[i].view); AT(all[i].s);
        tap(224, 450); AT(UI_SCREEN_PATTERN); KEY(0x29); AT(all[i].s);
        tap(48, 450); AT(UI_SCREEN_PLAY); KEY(0x29); AT(UI_SCREEN_PLAY);
    }
    tap(750, 380); AT(UI_SCREEN_HANDS); KEY(0x1B); AT(UI_SCREEN_MIXER); KEY(0x29); AT(UI_SCREEN_HANDS); KEY(0x29); AT(UI_SCREEN_PLAY);
    KEY(0x1B); tap(750, 20); AT(UI_SCREEN_DEVICES); KEY(0x29); AT(UI_SCREEN_MIXER); KEY(0x29); AT(UI_SCREEN_PLAY);
    /* however long one walks, BACK ends at PLAY */
    unsigned r = 5;
    for (int i = 0; i < 400; i++) {
        r = r * 1103515245u + 12345u;
        tap(136 + 88 * (int)(r >> 16 & 3), 450); if (r >> 20 & 1) tap(750, 182 + 48 * (int)(r >> 21 & 1));
    }
    int n = 0;
    while (app_screen() != UI_SCREEN_PLAY && n < 40) { KEY(0x29); n++; }
    CHECK(n > 3 && n < 24, "%d times", n);
#undef AT
#undef KEY
#undef VOL
}

/* SECTIONS: the bar CHAIN under the table */
static void test_chain_bar(void)
{
    seq_status_t st;
    int arg;
    n_fingers = 0;
    app_usb_status(APP_USB_VBUS | APP_USB_KBD);
    app_init_song(mock_song(10));
    run(20);
    seq_engine_status(&st);
    if (st.running) { key(0x2C, 0); run(5); }
    tap(136, 450); run(2500);                                      /* SECTIONS */
    check_screen("c0-bar-empty"); resync();

    /* a section of the table, then + */
    tap(750, 160); tap(48, 370); SAYS("CHAIN: step 1 Intro");
    tap(136, 370); SAYS("CHAIN: step 2 Intro");                    /* the table keeps the cursor */
    tap(750, 210); tap(224, 370); SAYS("CHAIN: step 3 Verse");
    tap(400, 370); CHECK(edit_song()->chain_count == 3, "nothing past the +");
    key(0x4D, 0); tap(312, 370); SAYS("CHAIN: a fill is not a step of the chain");
    CHECK(edit_song()->chain_count == 3, "no fill");
    key(0x4A, 0);

    /* choose a step: the fields are those of the chain, the table is as it was */
    uint8_t bars = SEC(0)->bars;
    tap(224, 370); field_to(SONG_P_REPEAT, 2); SAYS("Step 3: Verse 3 times");
    CHECK(SEC(0)->bars == bars && edit_song()->chain[2].repeats == 3, "the step, not the section");
    run(2500); check_screen("c1-bar-step"); resync();
    tap(224, 370); SAYS("CHAIN: PLAY begins with step 3 Verse");
    key(0x2C, 0); run(50);
    seq_engine_status(&st);
    CHECK(st.running && st.chain && st.chain_step == 2 && st.section == 1, "it plays step 3");
    check_screen("c2-bar-plays"); resync();
    key(0x2C, 0); run(5);

    /* keys: Left, Insert, Delete, Up = back in the table; Down from the last row = the bar */
    key(0x50, 0); key(0x49, 0); SAYS("CHAIN: step 2 Intro, a copy");
    key(0x4C, 0); SAYS("CHAIN: step 2 deleted");
    key(0x52, 0); field_to(1, 1); CHECK(SEC(0)->bars == bars + 1, "Up: the fields of the section again");
    key(0x4D, 0); key(0x51, 0); key(0x4C, 0); SAYS("CHAIN: step 1 deleted");
    key(0x1D, 0x01); SAYS("Undo: delete chain step Intro");
    tap(750, 160); key(0x4A, 0);

    /* a tap in the table leaves the bar */
    tap(48, 370); tap(750, 160); field_to(1, -1); CHECK(SEC(0)->bars == bars, "the section");

    /* pages: 9 steps, the + on the second one; the bar follows the chain */
    for (int x = 312; x < 708; x += 88) tap(x, 370);
    CHECK(edit_song()->chain_count == 8, "%u steps", edit_song()->chain_count);
    tap(48, 370); SAYS("CHAIN: step 9 Intro");
    run(2500); check_screen("c3-bar-page-2"); resync();
    tap(750, 370); tap(48, 370); tap(48, 370); SAYS("CHAIN: PLAY begins with step 1 Intro");
    tap(750, 370); tap(48, 370); tap(48, 370); SAYS("CHAIN: PLAY begins with step 9 Intro");
    hold(750, 370, 650); up(); poll(10);
    CHECK(ui_hit(48, 140, &arg) == UI_CHAIN_STEP, "hold the page: SONG");

    /* hidden: the fifth row is back, MENU of SONG shows it again */
    tap(136, 450); poll(10);
    hold(48, 370, 650); up(); poll(10); check_screen("c4-bar-menu"); resync();
    tap(500, 190); SAYS("CHAIN hidden in SECTIONS, SONG has it: MENU there shows it again");
    poll(10); CHECK(ui_hit(48, 370, &arg) == UI_CELL && arg == 36, "five rows");
    run(2500); check_screen("c5-bar-hidden"); resync();
    tap(312, 450); tap(660, 450); poll(10); tap(500, 190); SAYS("CHAIN is under the table in SECTIONS");
    tap(136, 450); poll(10); CHECK(ui_hit(48, 370, &arg) == UI_BAR_STEP, "the bar again");
    key(0x29, 0); run(5);
}

/* SYSTEM / MAPPING: MIDI learn, the file, the priority over the notes */
#define OXY 0x0763, 0x0042
static bool midi(uint8_t port, uint8_t s, uint8_t a, uint8_t b)
{
    bool r = app_midi(OXY, port, s, a, b);
    poll(150);
    return r;
}

static void test_mapping_screen(void)
{
    int arg;
    uint8_t f[2000];
    char want[400];
    n_fingers = 0;
    card_state = STORAGE_READY;
    storage_remove("midimap.txt");
    storage_remove("inputs.txt");
    inputs_init();                                  /* the encoder may have been on INPUTS */
    app_init_song(mock_song(10));
    run(20);
    CHECK(!midi(0, 0x99, 40, 100), "nothing learned: the pad plays");
    tap(488, 450); tap(750, 280); poll(10);                        /* SYSTEM, MAPPING */
    CHECK(ui_hit(100, 130, &arg) == UI_MAP && arg == 1 && ui_hit(690, 300, &arg) == UI_MAP && arg == 39 && ui_hit(300, 340, &arg) == UI_MAP && arg == 43 && ui_hit(700, 340, &arg) == UI_MAP && arg == 47, "the functions");
    CHECK(ui_hit(560, 370, &arg) == UI_MAP && arg == 48 && ui_hit(660, 370, &arg) != UI_MAP, "the one beside the buttons");
    key(0x4D, 0); CHECK(mapping_selected() == 48, "End"); key(0x52, 0); CHECK(mapping_selected() == 46, "up: %d", mapping_selected());
    key(0x51, 0); CHECK(mapping_selected() == 48, "down"); key(0x51, 0); key(0x50, 0); key(0x4F, 0); CHECK(mapping_selected() == 48, "no further: %d", mapping_selected());
    mapping_select(40); key(0x51, 0); CHECK(mapping_selected() == 48, "down from the left: %d", mapping_selected()); mapping_select(47); key(0x51, 0); CHECK(mapping_selected() == 48, "and the right");
    tap(560, 370); CHECK(mapping_learning() && midi(0, 0x99, 50, 90) && !mapping_learning(), "learned, the last one"); SAYS("CHORDS: n50 ch10");
    CHECK(midi(0, 0x89, 50, 0) && midi(0, 0x99, 50, 90), "pressed"); SAYS("CHORDS on: MIDI IN"); CHECK(midi(0, 0x89, 50, 0) && midi(0, 0x99, 50, 90), "again"); SAYS("CHORDS off: all keys play, the patterns as recorded");
    mapping_clear_all(); poll(10);
    CHECK(ui_hit(100, 370, &arg) == UI_MAP_ACTION && arg == 0 && ui_hit(500, 370, &arg) == UI_MAP_ACTION && arg == 2, "the buttons");
    run(2500); check_screen("m0-mapping"); resync();

    /* 8 pads one after another, in an odd order of notes; also let go, pressure, pressed twice */
    static const uint8_t pad[8] = { 40, 41, 42, 43, 36, 37, 38, 82 };
    key(0x4A, 0);                                                  /* Home: whatever was chosen before */
    CHECK(mapping_selected() == 0, "the first one: %d", mapping_selected());
    tap(100, 370);
    for (int i = 0; i < 8; i++) {
        CHECK(midi(0, 0x99, pad[i], 90) && midi(0, 0xA9, pad[i], 50) && midi(0, 0x89, pad[i], 0), "pad %d is taken", i + 1);
        if (i == 0) { SAYS("SECTION 1: n40 ch10"); (void)midi(0, 0x99, 40, 90); SAYS("SECTION 1 has this one, press another for SECTION 2"); }
        if (i == 2) { run(2500); check_screen("m1-learning"); resync(); }
    }
    SAYS("SECTION 8: n82 ch10");
    CHECK(!mapping_learning() && mapping_used() == 8, "the row is full: it ends");
    tap(48, 180); tap(48, 180);                                    /* PLAY: the second tap learns */
    CHECK(mapping_learning() && app_midi(OXY, 2, 0xBF, 115, 127) && app_midi(OXY, 2, 0xBF, 115, 0), "a CC");
    CHECK(app_midi(OXY, 0, 0x90, 60, 90), "a second message at once is not the next one"); SAYS("PLAY: CC115 ch16");
    /* a control that did something else moves */
    tap(136, 230); (void)midi(0, 0x99, 82, 90); SAYS("CANCEL: n82 ch10, taken from SECTION 8");
    key(0x29, 0); CHECK(!mapping_learning() && ui_hit(100, 130, &arg) == UI_MAP, "Esc ends learning only");
    run(2500); check_screen("m2-learned"); resync();

    /* it works, on all screens; the same note on other channels, ports and devices plays */
    key(0x29, 0); key(0x29, 0); poll(10); CHECK(ui_hit(48, 170, &arg) == UI_SECTION, "BACK: FILES, PLAY");
    seq_status_t st;
    seq_engine_status(&st);
    if (st.running) { key(0x2C, 0); run(5); }
    CHECK(midi(0, 0x99, 41, 100), "pad 2"); run(5);
    seq_engine_status(&st); CHECK(st.section == 1, "section 2: %u", st.section);
    CHECK(midi(0, 0x99, 41, 0) && midi(0, 0x89, 41, 0), "let go: nothing");
    CHECK(!midi(0, 0x90, 41, 100) && !midi(1, 0x99, 41, 100) && !app_midi(0x0944, 1, 0, 0x99, 41, 100) && !midi(0, 0xE0, 0, 64), "not ours");
    (void)midi(2, 0xBF, 115, 127); run(5); seq_engine_status(&st); CHECK(st.running, "PLAY");
    (void)midi(0, 0x99, 42, 100); run(3); seq_engine_status(&st); CHECK(st.pending == 2, "waits for section 3");
    (void)midi(0, 0x99, 82, 100); run(3); seq_engine_status(&st); CHECK(st.pending == SEQ_NONE, "CANCEL");
    key(0x2C, 0); run(5);

    /* a USB keyboard while the main loop is busy: ticks go on, app_poll() does not come */
    {
        const usb_in_device_t oxy = { OXY, true, true }, korg = { 0x0944, 0x0117, false, false };
        #define PKT(dev, d, a, b, c, e) usb_in_packet(dev, &d, (const uint8_t[4]){ a, b, c, e }, ms)
        seq_captured_t c;
        while (seq_engine_captured(&c)) { }
        seq_engine_live_part(0);
        seq_engine_request_start(); ticks(1);
        seq_engine_status(&st);
        uint8_t sec = st.section;
        seq_engine_record(sec, 0, BAR, false, 0, 0); ticks(100);
        PKT(0, oxy, 0x09, 0x90, 60, 100); ticks(1);
        CHECK(seq_engine_key_held(60), "heard in the next tick");
        ticks(199); PKT(0, oxy, 0x08, 0x80, 60, 0); ticks(1);
        CHECK(!seq_engine_key_held(60), "and let go");
        int32_t on = -1, off = -1;
        while (seq_engine_captured(&c)) { if (c.d1 == 60) { if (c.status == 0x90) on = c.at; else off = c.at; } }
        CHECK(on >= 0 && off - on == 200, "recorded when it was played: %d %d", (int)on, (int)off);
        seq_engine_record_off(); ticks(1);

        /* learned pads, buttons and controllers of a controller wait for the main loop */
        seq_engine_status(&st);
        PKT(0, oxy, 0x09, 0x99, 42, 100); ticks(1);
        CHECK(!seq_engine_key_held(42), "a learned pad does not play");
        seq_engine_status(&st); CHECK(st.pending == SEQ_NONE, "nothing before the main loop");
        PKT(0, oxy, 0x09, 0x90, 62, 100); ticks(1); CHECK(!seq_engine_key_held(62), "in order after the pad");
        PKT(1, korg, 0x09, 0x90, 64, 100); ticks(1); CHECK(seq_engine_key_held(64), "another device does not wait");
        PKT(0, oxy, 0x08, 0x80, 62, 0);
        usb_in_poll(); ticks(1);
        seq_engine_status(&st); CHECK(st.pending == 2, "the pad: section 3 waits (%u)", st.pending);
        CHECK(!seq_engine_key_held(62), "pressed and let go, not stuck");
        PKT(0, oxy, 0x09, 0x90, 62, 100); ticks(1); CHECK(seq_engine_key_held(62), "the queue is empty: at once again");
        PKT(0, oxy, 0x08, 0x80, 62, 0); PKT(1, korg, 0x08, 0x80, 64, 0);
        PKT(0, oxy, 0x2B, 0xBF, 114, 127); ticks(1);        /* STOP */
        CHECK(seq_engine_running(), "STOP waits"); usb_in_poll(); ticks(1); CHECK(!seq_engine_running(), "STOP");
        usb_in_map(CTL_MIDI_NANOKONTROL2);
        PKT(1, korg, 0x0B, 0xB0, 41, 127); usb_in_poll(); ticks(1); CHECK(seq_engine_running(), "PLAY of nanoKONTROL2");
        ctl_cmd_t stop = { CTL_STOP, 0, 0 };
        usb_in_command(&stop); usb_in_poll(); ticks(1); CHECK(!seq_engine_running(), "the USB keyboard");
        for (int i = 0; i < 1000; i++) PKT(0, oxy, 0x09, 0x99, 41, 0);     /* too many: the rest is lost, nothing else */
        usb_in_poll(); PKT(0, oxy, 0x09, 0x90, 62, 100); ticks(1); CHECK(seq_engine_key_held(62), "and it goes on");
        PKT(0, oxy, 0x08, 0x80, 62, 0); run(5);
        seq_engine_request_start(); run(3);
        (void)midi(0, 0x99, 82, 100); key(0x2C, 0); run(5);
    }

    /* the file; a bad line does no harm; read at power-up */
    poll(1200);
    int32_t n = storage_read("midimap.txt", f, sizeof f - 1u);
    f[n > 0 ? n : 0] = 0;
    snprintf(want, sizeof want, "SECTION 1=0763:0042 0 99 28\r\nSECTION 2=0763:0042 0 99 29\r\n");
    CHECK(n > 0 && strncmp((char *)f, want, strlen(want)) == 0 && strstr((char *)f, "PLAY=0763:0042 2 BF 73\r\n") && !mapping_unsaved(), "file: %s", f);
    static const char file[] = "FILL=0763:0042 0 99 24\nSTOP=1:2 0 20 1\nPLAY=\nXYZ=0 0 0 99 1\nMUTE 1=0763:0042 0 99 FF\nrubbish";
    storage_write("midimap.txt", (const uint8_t *)file, sizeof file - 1u);
    app_init_song(mock_song(10)); run(20);
    CHECK(mapping_used() == 1 && midi(0, 0x99, 0x24, 100), "one good line: %d", mapping_used());

    /* without a card it waits for one */
    card_state = STORAGE_NO_CARD; poll(300);
    tap(488, 450); tap(750, 280); tap(48, 130); tap(48, 130); (void)midi(0, 0x99, 50, 90); tap(100, 370);
    poll(1500); CHECK(mapping_unsaved(), "no card: not saved");
    card_state = STORAGE_READY; poll(300); poll(1200);
    CHECK(!mapping_unsaved() && mapping_used() == 2, "a card: saved, not replaced");
    /* CLEAR, CLEAR ALL */
    tap(48, 130); tap(300, 370); SAYS("SECTION 1: cleared");
    tap(500, 370); poll(10); CHECK(ui_hit(500, 300, &arg) == UI_CONFIRM, "asks"); key(0x4C, 0);
    SAYS("MAPPING: all cleared"); CHECK(!midi(0, 0x99, 0x24, 100), "the pad plays again");

    /* Behringer MOTOR 61 as it was read from it: the transport sends 0 when pressed and 127 when let go, the pads only 127 */
    {
        const usb_in_device_t motor = { .vid = 0x1397, .pid = 0x0061, .keys = true };
        #define CC(n, v) do { PKT(2, motor, 0x0B, 0xB0, n, v); usb_in_poll(); poll(150); } while (0)
        key(0x4A, 0); tap(100, 370);
        CC(55, 127); SAYS("SECTION 1: CC55 ch1"); CC(55, 127); SAYS("SECTION 1 has this one, press another for SECTION 2");
        CC(56, 127); SAYS("SECTION 2: CC56 ch1");
        tap(48, 180);
        CC(124, 0); SAYS("PLAY: CC124 ch1"); CHECK(mapping_selected() == 9, "STOP is next"); CC(124, 127); CHECK(mapping_selected() == 9, "let go");
        CC(123, 0); SAYS("STOP: CC123 ch1"); CC(123, 127); CHECK(mapping_used() == 4 && mapping_learning(), "4: %d", mapping_used());
        tap(100, 370); CHECK(!mapping_learning(), "the end");
        for (int pass = 0; pass < 2; pass++) {
            cmd(CTL_STOP, 0); run(5); CC(56, 127); run(5); seq_engine_status(&st); CHECK(st.section == 1, "pad: section 2, is %u, pending %u, runs %d: %s", st.section, st.pending, st.running, app_message());
            CC(55, 127); run(5); seq_engine_status(&st); CHECK(st.section == 0, "pad: section 1");
            CC(124, 0); run(5); CHECK(seq_engine_running(), "PLAY when pressed"); CC(124, 127); run(5); CHECK(seq_engine_running(), "let go: nothing");
            CC(123, 0); run(5); CHECK(!seq_engine_running(), "STOP when pressed"); CC(123, 127);
            if (pass) break;
            poll(1200); n = storage_read("midimap.txt", f, sizeof f - 1u); f[n > 0 ? n : 0] = 0;
            CHECK(strstr((char *)f, "PLAY=1397:0061 0 B0 7C 1\r\n") && strstr((char *)f, "SECTION 1=1397:0061 0 B0 37\r\n"), "file: %s", f);
            app_init_song(mock_song(10)); run(20); CHECK(mapping_used() == 4, "read back");     /* and once more */
        }
        /* learned before as let go: learning it again puts it right */
        static const char old[] = "PLAY=1397:0061 0 B0 7C\r\n";
        storage_write("midimap.txt", (const uint8_t *)old, sizeof old - 1u); app_init_song(mock_song(10)); run(20);
        tap(488, 450); tap(750, 280); tap(48, 180); tap(100, 370); CC(124, 0); CC(124, 127); tap(100, 370);
        CC(124, 0); run(5); CHECK(seq_engine_running(), "when pressed"); cmd(CTL_STOP, 0); run(5);
        mapping_clear_all(); poll(10);

        /* the same keyboard on MIDI IN (DIN) */
        #define DIN(a, b, c) do { usb_in_din(a, b, c); usb_in_poll(); poll(150); } while (0)
        seq_engine_live_part(0); run(3);
        key(0x4A, 0); tap(100, 370); CHECK(mapping_learning(), "LEARN");
        DIN(0xB0, 55, 127); SAYS("SECTION 1: CC55 ch1"); DIN(0xB0, 56, 127); SAYS("SECTION 2: CC56 ch1");
        run(2500); check_screen("m3-din"); resync();
        tap(48, 180); DIN(0xB0, 124, 0); SAYS("PLAY: CC124 ch1"); DIN(0xB0, 124, 127); DIN(0xB0, 123, 0); SAYS("STOP: CC123 ch1"); DIN(0xB0, 123, 127);
        tap(100, 370); CHECK(!mapping_learning() && mapping_used() == 4, "4: %d", mapping_used());
        char who[24], ch[8], type[12], number[8];
        mapping_info(0, who, ch, type, number); CHECK(!strcmp(who, "MIDI IN") && !strcmp(number, "55"), "%s", who);
        DIN(0xB0, 56, 127); run(5); seq_engine_status(&st); CHECK(st.section == 1, "section 2: %u", st.section);
        DIN(0xB0, 55, 127); run(5); seq_engine_status(&st); CHECK(st.section == 0, "section 1: %u", st.section);
        DIN(0xB0, 124, 0); run(5); CHECK(seq_engine_running(), "PLAY"); DIN(0xB0, 124, 127); DIN(0xB0, 123, 0); run(5); CHECK(!seq_engine_running(), "STOP"); DIN(0xB0, 123, 127);
        CHECK(!app_midi(0x1397, 0x0061, 0, 0xB0, 55, 127), "on USB it is another one");
        /* keys do not wait for the main loop, only behind a learned control, in order */
        usb_in_din(0x90, 60, 100); ticks(1); CHECK(seq_engine_key_held(60), "at once"); usb_in_din(0x80, 60, 0); ticks(1); CHECK(!seq_engine_key_held(60), "let go");
        usb_in_din(0xB0, 55, 127); usb_in_din(0x90, 62, 100); usb_in_din(0x80, 62, 0); usb_in_din(0x90, 64, 100); ticks(1); CHECK(!seq_engine_key_held(64), "after the pad");
        usb_in_poll(); ticks(1); CHECK(!seq_engine_key_held(62) && seq_engine_key_held(64), "in order");
        usb_in_din(0x80, 64, 0); ticks(1); CHECK(!seq_engine_key_held(64), "at once again");
        mapping_clear_all(); poll(10);
    }
    /* leaving the screen ends learning */
    tap(100, 370); CHECK(mapping_learning(), "on"); tap(48, 450); poll(10); CHECK(!mapping_learning(), "off");
    poll(1200); storage_remove("midimap.txt");
}

/* ---- SYSTEM / DEVICES ---- */

static void plug(int device, uint16_t pid, const char *name, const char *serial, uint8_t place, uint8_t outputs)
{
    device_info_t d = { .vid = 0x1111, .pid = pid, .place = place, .outputs = outputs };
    snprintf(d.name, sizeof d.name, "%s", name);
    snprintf(d.serial, sizeof d.serial, "%s", serial);
    devices_attach(device, &d);
    run(20);
}

/* ---- PARTS / HARMONY and the fields of a section ---- */

static void ctl(int action, int index, int value);
#define TOP(i) tap(48 + 88 * (i), 80)
static const seq_rule_t *own_rule(int s, int p) { const seq_song_t *g = app_song(); return g->sections[s].rule[p] ? &g->rules[g->sections[s].rule[p] - 1] : 0; }

static void test_harms(void)
{
    int arg;
    char b[96];
    n_fingers = 0;
    app_init_song(mock_song(10)); run(20); ctl(CTL_STOP, 0, 0); run(20);
    const seq_song_t *g = app_song();
    int n = g->section_count, parts = g->part_count, on = 0;
    for (int i = 0; i < n; i++) CHECK(g->sections[i].harmony == 0, "off at first");

    /* SECTIONS: the two fields */
    tap(136, 450); poll(10); CHECK(ui_hit(100, 160, &arg) == UI_CELL, "SECTIONS");
    uint8_t s0, p0; sections_selected(&s0, &p0);
    TOP(3); SAYS("HARMONY: hold to choose from a list, or drag up or down");
    key(0x57, 0); CHECK(app_song()->sections[s0].harmony == SEQ_HARMONY_ON, "on: %s", app_message()); SAYS("Harmony on, but no part has a rule: PARTS / HARMONY");
    key(0x57, 0); CHECK(app_song()->sections[s0].harmony == SEQ_HARMONY_ROOT, "root");
    TOP(4); key(0x56, 0); { seq_rule_t none = { 0 }; seq_chord_t c = seq_source_chord(&app_song()->sections[s0], &none); CHECK(c.root == 11 && c.type == CHORD_MAJ7, "BMaj7: %d %d", c.root, c.type); }
    seq_chord_t am = { 9, CHORD_MIN7, 7 };
    seq_engine_set_chord(&am); run(5);
    hold(48 + 88 * 4, 80, 700); up(); poll(10); CHECK(ui_hit(100, 80, &arg) == UI_MENU_ITEM, "list of chords"); check_screen("harm0-chords"); resync();
    tap(100, 80); CHECK(app_song()->sections[s0].chord_root == 9 && app_song()->sections[s0].chord_type == CHORD_MIN7 + 1, "as played: %s", app_message());
    poll(2500); check_screen("harm1-sections"); resync();
    sections_choose(UI_P_HARMONY, 3); run(5); on = 0; for (int i = 0; i < n; i++) on += app_song()->sections[i].harmony == SEQ_HARMONY_ON;
    CHECK(on == n - 1 && app_song()->sections[s0].harmony == SEQ_HARMONY_ROOT, "all but the one that has its way: %d", on);
    sections_undo(-1); run(5); on = 0; for (int i = 0; i < n; i++) on += app_song()->sections[i].harmony != 0; CHECK(on == 1, "one step: %d", on);
    seq_engine_set_chord(0); run(5); sections_choose(UI_P_CHORD, 0); SAYS("No chord is played: SYSTEM / INPUTS chooses the keyboard");

    /* PARTS / HARMONY */
    tap(400, 450); tap(750, 274); poll(10); CHECK(ui_hit(100, 130, &arg) == UI_HARM && arg == 0, "HARMONY"); CHECK(harms_section() == -1 && !harms_picks(), "all");
    poll(2500); check_screen("harm2-off"); resync();
    tap(750, 374); CHECK(strstr(app_message(), "USUAL: rules for") != 0, "%s", app_message());
    CHECK(app_song()->parts[0].harm.rule == HARM_BASS && app_song()->parts[1].harm.rule == HARM_MELODY && app_song()->parts[2].harm.rule == HARM_CHORD && app_song()->parts[9].harm.rule == HARM_OFF, "usual");
    tap(750, 374); SAYS("USUAL: every part but the drums has a rule already");
    tap(750, 326); SAYS("All sections: harmony on, follows the chord"); CHECK(harms_on(b, sizeof b) == 2, "%s", b);
    tap(100, 130 + 36); poll(10); CHECK(ui_hit(100, 130, &arg) == UI_HARM, "chosen");
    tap(100, 130 + 36); poll(10); CHECK(ui_hit(100, 80, &arg) == UI_MENU_ITEM, "again: the list"); check_screen("harm3-rules"); resync(); key(0x29, 0); poll(10);
    ctl(CTL_KNOB, HARMS_P_RULE, 4); CHECK(app_song()->parts[1].harm.rule == HARM_CHORD, "knob: %d", app_song()->parts[1].harm.rule);
    ctl(CTL_KNOB, HARMS_P_ROOT, 40); CHECK(app_song()->parts[1].harm.high_root == 12, "B"); ctl(CTL_KNOB, HARMS_P_ROOT, -4); CHECK(app_song()->parts[1].harm.high_root == 11, "Bb");
    ctl(CTL_KNOB, HARMS_P_HELD, 4); CHECK(app_song()->parts[1].harm.held == HARM_HELD_STOP, "held");
    ctl(CTL_KNOB, HARMS_P_SOURCE, 8); CHECK(app_song()->parts[1].harm.from_root == 1 && app_song()->parts[1].harm.from_type == CHORD_MAJ7 + 1, "source"); harms_choose(HARMS_P_SOURCE, CHORD_MIN7 + 1); run(5); harms_value(HARMS_P_SOURCE, 1, b, sizeof b); CHECK(!strcmp(b, "C#m7"), "%s", b);
    /* limits from the keys: silent here */
    TOP(HARMS_P_LOW); SAYS("LOW NOTE: press a key of the MIDI keyboard"); CHECK(harms_picks(), "waits"); note(48, 90); run(10); poll(10); note(48, 0); run(5); CHECK(app_song()->parts[1].harm.low == 48, "low %d", app_song()->parts[1].harm.low);
    TOP(HARMS_P_HIGH); note(40, 90); run(10); poll(10); note(40, 0); run(5); CHECK(app_song()->parts[1].harm.low == 40 && app_song()->parts[1].harm.high == 40, "the other one makes room");
    note(72, 90); run(10); poll(10); note(72, 0); run(5); TOP(HARMS_P_RULE); CHECK(!harms_picks(), "no more");
    /* only over some chords */
    harms_choose(HARMS_P_CHORDS, 1); run(5);
    { seq_chord_t c = { 0, CHORD_MAJ, CHORD_NO_BASS }; const seq_rule_t *r = &app_song()->parts[1].harm; CHECK(harm_plays(r, &c), "C"); c.type = CHORD_7; CHECK(harm_plays(r, &c), "C7"); c.type = CHORD_MIN7; CHECK(!harm_plays(r, &c), "Cm7"); c.type = CHORD_DIM; CHECK(!harm_plays(r, &c), "dim"); }
    harms_change(HARMS_P_CHORDS, 1, VALUE_KEY); run(5); harms_value(HARMS_P_CHORDS, 1, b, sizeof b); CHECK(!strcmp(b, "minor"), "%s", b);
    { seq_chord_t c = { 0, CHORD_MAJ, CHORD_NO_BASS }; const seq_rule_t *r = &app_song()->parts[1].harm; CHECK(!harm_plays(r, &c), "C"); c.type = CHORD_MIN; CHECK(harm_plays(r, &c), "Cm"); c.type = CHORD_SUS2; CHECK(!harm_plays(r, &c), "sus2"); }

    /* a section with a rule of its own */
    TOP(HARMS_P_SECTION); key(0x57, 0); poll(10); CHECK(harms_section() >= 0, "a section"); int s = harms_section();
    CHECK(!own_rule(s, 1), "none yet"); harms_choose(HARMS_P_RULE, 1 + HARM_ARPEGGIO); run(5);
    CHECK(own_rule(s, 1) && own_rule(s, 1)->rule == HARM_ARPEGGIO && own_rule(s, 1)->low == 40 && app_song()->parts[1].harm.rule == HARM_CHORD, "only here, the rest as the part");
    poll(2500); check_screen("harm4-section"); resync(); tap(100, 166); poll(10); check_screen("harm5-list"); resync(); key(0x29, 0); poll(10);
    tap(750, 326); CHECK(app_song()->sections[s].harmony == SEQ_HARMONY_OFF, "%s", app_message()); tap(750, 326); CHECK(app_song()->sections[s].harmony == SEQ_HARMONY_ON, "%s", app_message());
    parts_select(2); run(5); harms_choose(HARMS_P_RULE, 1 + HARM_ARPEGGIO); run(5); CHECK(app_song()->rule_count == 2, "%d rules", app_song()->rule_count);
    parts_select(1); run(5); key(0x4C, 0); run(5); CHECK(!own_rule(s, 1) && app_song()->rule_count == 1 && own_rule(s, 2)->rule == HARM_ARPEGGIO && own_rule(s, 2)->low == 0, "as the part; the other one keeps its own");
    harms_choose(HARMS_P_SECTION, 0); run(5); harms_where(2, b, sizeof b); CHECK(harms_section() == -1 && !strcmp(b, "other in 1"), "%s", b);
    poll(2500); check_screen("harm6-all"); resync();
    CHECK(app_song()->part_count == parts, "parts"); parts_select(1); run(5); key(0x4C, 0); run(5); CHECK(app_song()->parts[1].harm.rule == HARM_OFF && app_song()->parts[1].harm.low == 0, "Delete: off"); tap(576, 450); run(5); CHECK(app_song()->parts[1].harm.low == 40, "UNDO: %s", app_message());

    /* it is heard: the chord moves the bass while it plays */
    seq_chord_t f = { 5, CHORD_MAJ, CHORD_NO_BASS };
    seq_engine_request_start(); run(50); seq_engine_set_chord(&f); run(400);
    /* any touches, with and without a chord, while it plays */
    for (int r = 0; r < 900; r++) {
        int x = rand() % 800, y = 50 + rand() % 350;
        if (rand() % 4 == 0) { hold(x, y, 700); up(); } else if (rand() % 4 == 0) ctl(CTL_KNOB, rand() % 8, rand() % 41 - 20); else tap(x, y);
        if (r % 5 == 0) { seq_chord_t c = { (uint8_t)(rand() % 12), (uint8_t)(rand() % CHORD_TYPES), CHORD_NO_BASS }; seq_engine_set_chord(&c); }
        poll(5);
        CHECK(seq_song_validate(app_song(), 0) == SEQ_OK, "valid");
        if (ui_hit(100, 130, &arg) != UI_HARM && r % 3 == 0) { key(0x29, 0); key(0x29, 0); tap(400, 450); tap(750, 274); }
    }
    check_screen("harm7-random"); resync();
    ctl(CTL_STOP, 0, 0); run(20); seq_engine_set_chord(0); app_init_song(mock_song(10)); run(20);
}

/* ---- SYSTEM / INPUTS ---- */

static void press(uint8_t device, int n, ...)          /* these keys, longer than the fingers need, then none */
{
    int k[8];
    va_list a;
    va_start(a, n);
    for (int i = 0; i < n; i++) seq_engine_input_of(1, device, 0x90, (uint8_t)(k[i] = va_arg(a, int)), 90);
    va_end(a);
    ticks(40); poll(10);
    for (int i = 0; i < n; i++) seq_engine_input_of(1, device, 0x80, (uint8_t)k[i], 0);
    ticks(3); poll(10);
}
static bool chord_is(const char *want)
{
    seq_chord_t c;
    char b[CHORD_NAME_BYTES] = "";
    if (seq_engine_chord(&c)) (void)chord_name(&c, b);
    if (strcmp(b, want)) printf("chord %s\n", b);
    return !strcmp(b, want);
}

static void test_metronome(void)
{
    int arg;
    seq_click_t c;
    char b[80];
    device_info_t synth = { .vid = 0x1111, .pid = 7, .outputs = 1, .name = "SD1000" };
    n_fingers = 0;
    card_state = STORAGE_READY;
    storage_remove("devices.txt");
    app_init_song(mock_song(10)); run(20); cmd(CTL_STOP, 0); run(20);
    seq_engine_click_defaults(&c); seq_engine_set_click(&c);
    devices_attach(0, &synth); poll(10); run(5);
    tap(488, 450); tap(750, 180); poll(10); CHECK(ui_hit(100, 370, &arg) == UI_METRO_TEST && arg == 0, "the screen"); check_screen("metronome0"); resync();
    /* the synthesizer from the list */
    hold(48 + 88 * METRO_P_SYNTH, 80, 700); up(); poll(10); check_screen("metronome1-list"); resync(); CHECK(ui_hit(100, 80, &arg) == UI_MENU_ITEM, "the list");
    key(0x4F, 0); key(0x28, 0); poll(10); SAYS("The metronome plays on SD1000, channel 10");
    seq_engine_get_click(&c); CHECK(!strcmp(devices_name(c.port), "SD1000") && c.port >= 2, "port %u", c.port);
    metronome_line(2, b, sizeof b); CHECK(!strcmp(b, "SD1000, channel 10 and headphones"), "%s", b);
    /* it cannot be deleted then, and it says so when it is away */
    devices_detach(0); poll(10); metronome_line(2, b, sizeof b); CHECK(strstr(b, "NOT PLUGGED IN") != 0, "%s", b); check_screen("metronome2-away"); resync();
    tap(100, 370); SAYS("SD1000 is not plugged in: choose another SYNTH");
    devices_attach(0, &synth); poll(10); run(5); tap(100, 370); SAYS("The first beat of a bar"); check_screen("metronome4"); resync(); tap(500, 370); SAYS("The other beats");
    /* the other fields */
    ctl(CTL_KNOB, METRO_P_BEAT, -2); SAYS("BEAT: D#5  75 Claves"); ctl(CTL_KNOB, METRO_P_LEVEL, -27); seq_engine_get_click(&c); CHECK(c.vel_accent == 100 && c.vel_beat == 71 && c.audio_level == 79 && c.note_beat == 75, "%u %u %u %u", c.vel_accent, c.vel_beat, c.audio_level, c.note_beat);
    ctl(CTL_KNOB, METRO_P_LEVEL, -200); seq_engine_get_click(&c); CHECK(c.vel_accent == 1 && c.vel_beat == 1, "never 0"); ctl(CTL_KNOB, METRO_P_LEVEL, 99);
    ctl(CTL_KNOB, METRO_P_COUNT, 4); SAYS("COUNT-IN: 2 bars"); CHECK(pattern_count_in() == 2, "count-in");
    ctl(CTL_KNOB, METRO_P_OUTPUT, 8); SAYS("Metronome: headphones of the board"); CHECK(!metronome_used(METRO_P_SYNTH), "no synthesizer"); check_screen("metronome3-phones"); resync();
    ctl(CTL_KNOB, METRO_P_OUTPUT, -4); SAYS("Metronome: MIDI: the synthesizer");
    ctl(CTL_KNOB, METRO_P_CLICK, 40); SAYS("CLICK: off"); ctl(CTL_KNOB, METRO_P_CLICK, -40); SAYS("CLICK: only while recording");
    for (int i = 0; i < METRO_PARAMS + 1; i++) key(0x4F, 0);
    CHECK(metronome_param_now() == METRO_P_CLICK || metronome_param_now() == METRO_P_COUNT, "arrows: %d", metronome_param_now());

    /* all of it comes back from the file, on the same synthesizer */
    uint8_t port = c.port;
    key(0x16, 0x01); CHECK(!strncmp(app_message(), "Saved", 5), "%s", app_message());
    char file[96];
    snprintf(file, sizeof file, "%s", app_message() + 7);
    ctl(CTL_KNOB, METRO_P_COUNT, -8); ctl(CTL_KNOB, METRO_P_SYNTH, -40); seq_engine_get_click(&c); CHECK(c.port != port || devices_count() == 1, "another one");
    project_settings_t set;
    const char *error = "";
    char path[128];
    snprintf(path, sizeof path, "%s", file);
    const seq_song_t *g = projects_load(path, &set, &error);
    CHECK(g && set.click.port == port && set.count_in == 2 && set.rec_click && set.click_set && set.click.note_beat == 75, "%s: port %u, count-in %u", error, set.click.port, set.count_in);
    projects_delete(path);
    key(0x29, 0); poll(10); CHECK(ui_hit(100, 370, &arg) != UI_METRO_TEST, "Esc: FILES");

    /* REC, PLAY: two bars are counted on the synthesizer */
    pattern_use_click(&set); tap(312, 450); run(5);
    cmd(CTL_RECORD, 0); cmd(CTL_START_STOP, 0); run(BAR); seq_status_t st; seq_engine_status(&st); CHECK(st.count_in > 0, "it counts: %s", app_message());
    run(BAR + 5); seq_engine_status(&st); CHECK(st.count_in == 0 && st.running, "recording"); cmd(CTL_STOP, 0); run(20);
    pattern_set_count_in(1);
    seq_engine_click_defaults(&c); seq_engine_set_click(&c);
    devices_detach(0); poll(10);
}

static void test_inputs(void)
{
    int arg;
    device_info_t keys = { .vid = 0x0763, .pid = 0x1234, .place = 2, .inputs = 3, .name = "Oxygen Pro Mini" }, synth = { .vid = 0x1111, .pid = 7, .outputs = 1, .name = "Deaf" };
    n_fingers = 0;
    card_state = STORAGE_READY;
    storage_remove("inputs.txt");
    app_usb_status(APP_USB_VBUS);
    app_init_song(mock_song(10)); run(20); cmd(CTL_STOP, 0); run(20);
    tap(488, 450); tap(750, 230); poll(10);
    CHECK(ui_hit(100, 130, &arg) == UI_INPUT && inputs_count() == 1 && !strcmp(inputs_name(0), "MIDI IN"), "only MIDI IN");
    inputs_attach(0, &keys); inputs_attach(1, &synth); poll(10); CHECK(inputs_count() == 2 && inputs_there(1), "%d inputs", inputs_count());
    check_screen("inputs0"); resync();
    press(SEQ_DEVICE_USB, 3, 45, 48, 52); CHECK(chord_is(""), "it gives none");

    /* the second one gives chords */
    tap(100, 180); CHECK(inputs_selected() == 1 && !inputs_at(1)->chords, "chosen"); tap(100, 180); SAYS("Oxygen Pro Mini gives the chords");
    press(SEQ_DEVICE_USB, 4, 45, 48, 52, 43); CHECK(chord_is("Am7"), "Am7"); press(SEQ_DEVICE_DIN, 3, 41, 45, 48); CHECK(chord_is("Am7"), "not MIDI IN");
    press(SEQ_DEVICE_USB, 3, 65, 69, 72); CHECK(chord_is("Am7"), "above the range");
    poll(2500); check_screen("inputs1"); resync();
    /* the range from the keys */
    tap(48 + 88 * INPUTS_P_HIGH, 80); poll(10); SAYS("HIGH KEY of the chords: press a key of the MIDI keyboard"); press(SEQ_DEVICE_USB, 1, 59); CHECK(inputs_at(1)->high == 59 && inputs_at(1)->low == 0, "high %d", inputs_at(1)->high);
    tap(48 + 88 * INPUTS_P_LOW, 80); poll(10); press(SEQ_DEVICE_USB, 1, 36); CHECK(inputs_at(1)->low == 36, "low %d", inputs_at(1)->low); CHECK(chord_is("Am7"), "a limit is no chord");
    poll(400); check_screen("inputs2-pick"); resync();
    /* the method from the list, by a long touch */
    hold(100, 180, 700); up(); poll(10); check_screen("inputs3-list"); resync(); CHECK(ui_hit(100, 80, &arg) == UI_MENU_ITEM, "the list");
    key(0x51, 0); key(0x28, 0); poll(10); CHECK(inputs_at(1)->method != CHORD_FINGERED, "method %d", inputs_at(1)->method);
    ctl(CTL_KNOB, INPUTS_P_METHOD, -40); CHECK(inputs_at(1)->method == CHORD_FINGER_SINGLE, "knob"); ctl(CTL_KNOB, INPUTS_P_METHOD, 12); CHECK(inputs_at(1)->method == CHORD_ON_BASS, "on bass: %d", inputs_at(1)->method);
    press(SEQ_DEVICE_USB, 3, 40, 48, 55); CHECK(chord_is("C/E"), "C/E");
    tap(48 + 88 * INPUTS_P_KEYS, 80); CHECK(inputs_at(1)->plays, "%s", app_message()); tap(48 + 88 * INPUTS_P_KEYS, 80); CHECK(!inputs_at(1)->plays, "%s", app_message());
    /* one key: all keys play, and back as it was */
    key(0x06, 0); SAYS("CHORDS off: all keys play, the patterns as recorded"); run(5); CHECK(!inputs_at(1)->chords && !inputs_at(0)->chords && inputs_at(1)->low == 36 && chord_is(""), "off");
    press(SEQ_DEVICE_USB, 3, 40, 48, 55); CHECK(chord_is(""), "no chord from the left hand");
    key(0x06, 0); SAYS("CHORDS on: Oxygen Pro Mini"); CHECK(inputs_at(1)->chords && !inputs_at(0)->chords && inputs_at(1)->high == 59 && inputs_at(1)->method == CHORD_ON_BASS, "on, the same settings");
    inputs_select(0); tap(48 + 88 * INPUTS_P_CHORDS, 80); key(0x06, 0); CHECK(!inputs_at(0)->chords && !inputs_at(1)->chords, "both off"); key(0x06, 0); CHECK(inputs_at(0)->chords && inputs_at(1)->chords, "both on");
    inputs_select(0); tap(48 + 88 * INPUTS_P_CHORDS, 80); CHECK(!inputs_at(0)->chords, "one off by hand");
    press(SEQ_DEVICE_USB, 3, 40, 48, 55); CHECK(chord_is("C/E"), "C/E again");
    key(0x51, 0); key(0x52, 0); poll(10); CHECK(inputs_selected() == 0, "arrows");
    /* seen on PLAY and elsewhere */
    key(0x29, 0); poll(10); CHECK(ui_hit(100, 130, &arg) == UI_FILE, "Esc: FILES"); tap(48, 450); poll(2500); check_screen("inputs4-play"); resync(); tap(136, 450); poll(2500); check_screen("inputs5-sections"); resync();

    /* the file; it is unplugged and comes back elsewhere */
    poll(1500); CHECK(storage_exists("inputs.txt"), "saved");
    inputs_detach(0); poll(10); CHECK(inputs_count() == 2 && !inputs_there(1), "away, kept");
    app_init_song(mock_song(10)); run(20); CHECK(inputs_count() == 2 && inputs_at(1)->chords && inputs_at(1)->low == 36 && inputs_at(1)->high == 59 && inputs_at(1)->method == CHORD_ON_BASS, "read again");
    CHECK(chord_is(""), "a new song has no chord");
    keys.place = 5; inputs_attach(3, &keys); run(5); press(SEQ_DEVICE_USB + 3, 3, 40, 48, 55); CHECK(inputs_count() == 2 && chord_is("C/E"), "the same one");
    tap(488, 450); tap(750, 230); poll(10); tap(100, 180); tap(100, 180); SAYS("Oxygen Pro Mini gives no chords"); CHECK(chord_is(""), "nobody gives chords: none");
    poll(1500); app_init_song(mock_song(10)); run(20); keys.place = 5; inputs_attach(3, &keys); key(0x06, 0); SAYS("CHORDS on: Oxygen Pro Mini"); CHECK(inputs_at(1)->chords && !inputs_at(0)->chords, "after power-up: the one that was set up");
    tap(488, 450); tap(750, 230); poll(10); inputs_select(1); key(0x06, 0); CHECK(!inputs_at(1)->chords, "off");
    ctl(CTL_KNOB, INPUTS_P_METHOD, -4); ctl(CTL_KNOB, INPUTS_P_METHOD, -4); ctl(CTL_KNOB, INPUTS_P_LOW, -40); ctl(CTL_KNOB, INPUTS_P_HIGH, -5); inputs_detach(3); poll(10); CHECK(inputs_count() == 1, "the usual settings are not kept: %d %d %d", inputs_count(), inputs_at(1)->method, inputs_at(1)->high);
    storage_write("inputs.txt", (const uint8_t *)"K|a|b|1\r\nK|x|X|0|1|9|0|127|0\r\nK|y|Y|0|1|1|60|20|0\r\nzz\r\nK|z|Z|0|1|4|0|127|1", 74);
    app_init_song(mock_song(10)); run(20); CHECK(inputs_count() == 2 && !strcmp(inputs_name(1), "Z"), "only what is right: %d", inputs_count());
    hold(48 + 88 * INPUTS_PARAMS, 80, 700); up(); poll(10); CHECK(ui_hit(100, 80, &arg) != UI_MENU_ITEM, "no list in an empty place");
    /* more than there is room for, and any touches */
    tap(488, 450); tap(750, 230);
    for (int i = 0; i < 40; i++) { keys.pid = (uint16_t)(0x2000 + i); inputs_attach(i % 8, &keys); inputs_tap(inputs_count() - 1); inputs_tap(inputs_count() - 1); poll(5); if (i % 3) inputs_detach(i % 8); }
    CHECK(inputs_count() == INPUTS_MAX, "%d inputs", inputs_count()); tap(750, 80); poll(2500); check_screen("inputs6-many"); resync();
    for (int d = 0; d < 8; d++) inputs_detach(d);
    for (int r = 0; r < 600; r++) {
        int x = rand() % 800, y = 50 + rand() % 350;
        if (rand() % 5 == 0) { hold(x, y, 700); up(); } else tap(x, y);
        if (r % 7 == 0) press(SEQ_DEVICE_DIN, 3, 40 + rand() % 40, 40 + rand() % 40, 90);
        poll(5);
        if (ui_hit(100, 130, &arg) != UI_INPUT) { key(0x29, 0); tap(488, 450); tap(750, 230); }
    }
    check_screen("inputs7-random"); resync();
    storage_remove("inputs.txt"); storage_remove("inputs.tmp");
    card_state = STORAGE_NO_CARD; poll(300); app_init_song(mock_song(10)); run(20);
}

/* SONG / CHORDS */
#define CX(bar) (4 + 176 * ((bar) % 4))
#define CY(bar) (112 + 58 * ((bar) / 4) + 27)
static const char *chart(void)                  /* "1.1 Am7 2.3 D " */
{
    static char b[400];
    char t[CHORD_NAME_BYTES];
    size_t n = 0;
    b[0] = 0;
    chords_refresh();
    for (int i = 0; i < chords_count() && n < sizeof b - 30; i++) n += (size_t)snprintf(b + n, sizeof b - n, "%d.%d %s ", chords_get(i)->bar + 1, chords_get(i)->beat + 1, chords_text(chords_get(i)->c, t));
    return b;
}
#define CHART(t) CHECK(strcmp(chart(), t) == 0, "chart \"%s\", expected \"%s\"", chart(), t)

static void test_chords(void)
{
    int arg;
    device_info_t keys = { .vid = 0x0763, .pid = 0x1234, .place = 2, .inputs = 1, .name = "Oxygen Pro Mini" };
    n_fingers = 0; card_state = STORAGE_READY; storage_remove("inputs.txt");
    app_usb_status(APP_USB_VBUS | APP_USB_KBD);
    app_init_song(mock_song(10)); run(20); cmd(CTL_STOP, 0); run(20);
    tap(312, 450); tap(750, 274); poll(2500);
    CHECK(ui_hit(100, 130, &arg) == UI_CHORD_BAR && arg == 0, "CHORDS is open"); check_screen("ch0-empty"); resync();
    tap(100, 130); SAYS("CHORDS: the chain is empty, add steps in CHAIN"); key(0x28, 0); key(0x4C, 0); key(0x4F, 0); key(0x51, 0); field_to(CHORDS_P_TYPE, 8); tap(750, 370); CHART("");
    CHECK(edit_chain_insert(0, 0, 1) && edit_chain_insert(1, 1, 2) && edit_chain_insert(2, 3, 1), "a chain"); app_edited(); run(5);
    const int intro = SEC(0)->bars, verse = SEC(1)->bars, all = intro + 2 * verse + SEC(3)->bars;
    CHECK(chords_bars() == all && all > 8, "%d bars", all);

    /* touch: the place, again: a chord, again: the list of roots, then of types */
    tap(CX(1) + 100, CY(1)); tap(CX(1) + 100, CY(1)); CHART("2.3 C "); CHECK(strstr(app_message(), "but no section follows") != 0, "%s", app_message());
    edit_set_harmony(SEQ_NONE, SEQ_HARMONY_ON); app_edited(); run(5);
    tap(CX(1) + 100, CY(1)); poll(10); CHECK(ui_hit(100, 80, &arg) == UI_MENU_ITEM, "the roots"); check_screen("ch1-root"); resync();
    for (int i = 0; i < 4; i++) key(0x51, 0); key(0x4F, 0); key(0x28, 0); poll(10); CHART("2.3 A "); CHECK(ui_hit(100, 80, &arg) == UI_MENU_ITEM, "the types"); check_screen("ch2-type"); resync();
    key(0x29, 0); poll(10);
    /* knobs, one undo step; keys */
    run(3000); field_to(CHORDS_P_ROOT, -16); field_to(CHORDS_P_TYPE, 8); field_to(CHORDS_P_BASS, 4); CHECK(edit_song()->chords[0].root == 5 && edit_song()->chords[0].bass == 0, "%s", chart());
    key(0x4C, 0); CHART(""); key(0x1D, 1); CHECK(edit_song()->chord_count == 1, "undo"); key(0x4C, 0); CHART("");
    key(0x4A, 0); { int b, q; chords_cursor(&b, &q); CHECK(b == 0 && q == 0, "Home"); key(0x51, 0); key(0x4F, 0); key(0x4F, 2); chords_cursor(&b, &q); CHECK(b == 5 && q == 1, "arrows %d.%d", b, q); key(0x4A, 0); }

    /* from the keyboard while it stands: one after another, a bar each */
    inputs_attach(0, &keys); poll(10); while (inputs_selected() != 1) inputs_tap(1); if (!inputs_at(1)->chords) inputs_tap(1);
    key(0x15, 0); CHECK(chords_recording(), "%s", app_message());
    press(SEQ_DEVICE_USB, 4, 45, 48, 52, 43); poll(10); press(SEQ_DEVICE_USB, 3, 41, 45, 48); poll(10); press(SEQ_DEVICE_USB, 3, 43, 47, 50); poll(10);
    CHART("1.1 Am7 2.1 F 3.1 G "); poll(2500); check_screen("ch3-rec"); resync();
    /* STEP: 2 beats; N.C. */
    field_to(CHORDS_P_STEP, -4); press(SEQ_DEVICE_USB, 3, 36, 40, 43); poll(10); press(SEQ_DEVICE_USB, 3, 40, 43, 47); poll(10); CHART("1.1 Am7 2.1 F 3.1 G 4.1 C 4.3 Em ");
    key(0x15, 0); CHECK(!chords_recording(), "off"); press(SEQ_DEVICE_USB, 3, 36, 40, 43); poll(10); CHART("1.1 Am7 2.1 F 3.1 G 4.1 C 4.3 Em ");

    /* the same in every pass of the section; one undo step */
    chords_move(-100, 0); chords_move(intro, 0); { int b, q; chords_cursor(&b, &q); chords_move(0, -q); }
    char before[400]; snprintf(before, sizeof before, "%s", chart());
    chords_add(); chords_everywhere(); CHECK(strstr(app_message(), "2 times") != 0, "%s", app_message()); CHECK(strcmp(before, chart()) != 0, "%s", chart());
    run(5); poll(2500); check_screen("ch4-everywhere"); resync();
    key(0x1D, 1); key(0x1D, 1); CHECK(strcmp(before, chart()) == 0, "undo: %s", chart());

    /* while the chain plays: into the nearest beat, what is passed over goes, one undo step */
    seq_status_t st;
    chords_move(-100, 0); { int b, q; chords_cursor(&b, &q); chords_move(0, -q); }
    song_select(0); key(0x15, 0); tap(46, 26); run(20); seq_engine_status(&st); CHECK(st.running && st.chain, "START");
    while (seq_engine_position() < st.bar_len + st.beat_len * 9 / 10) run(1);
    press(SEQ_DEVICE_USB, 3, 38, 42, 45); poll(5); CHECK(strstr(chart(), "1.1 Am7 2.1 F 2.3 D ") == chart() || strstr(chart(), "1.1 Am7 2.1 F 2.2 D ") == chart(), "%s", chart());
    while (seq_engine_position() < st.bar_len * 3 - st.beat_len / 2) run(1);
    press(SEQ_DEVICE_USB, 3, 36, 40, 43); run(5); CHECK(strstr(chart(), "3.1") == 0 && strstr(chart(), "4.1 C ") != 0, "%s", chart());
    ui_invalidate(); run(5); check_screen("ch5-playing"); resync();
    cmd(CTL_STOP, 0); run(20); key(0x15, 0); CHECK(!chords_recording(), "off"); key(0x1D, 1); CHECK(strcmp(before, chart()) == 0, "undo of the take: %s", chart());

    /* CONTROL shows them; leaving ends REC */
    key(0x15, 0); tap(750, 180); poll(2500); CHECK(!chords_recording(), "left"); check_screen("ch6-control"); resync();
    tap(750, 274); poll(10); chords_clear(); CHART(""); key(0x1D, 1); CHECK(strcmp(before, chart()) == 0, "all back");
    hold(CX(0) + 20, CY(0), 700); up(); poll(10); check_screen("ch7-menu"); resync(); key(0x29, 0); poll(10);

    /* any touches, keys, chords and edits */
    for (int r = 0; r < 1500; r++) {
        static const uint8_t k[] = { 0x28, 0x4C, 0x4F, 0x50, 0x51, 0x52, 0x15, 0x4B, 0x4E, 0x2C, 0x49 };
        int x = rand() % 800, y = 50 + rand() % 350, w = rand() % 8;
        if (w == 0) { hold(x, y, 700); up(); } else if (w < 4) tap(x, y); else if (w < 6) app_key(k[rand() % sizeof k], (uint8_t)(rand() % 3)); else field_to(rand() % CHORDS_PARAMS, rand() % 21 - 10);
        if (r % 4 == 0) press(SEQ_DEVICE_USB, 3, 40 + rand() % 19, 40 + rand() % 19, 40 + rand() % 19);
        if (r % 50 == 0) { (void)edit_chain_insert((uint8_t)(rand() % 3), (uint8_t)(rand() % 2), (uint8_t)(1 + rand() % 3)); app_edited(); }
        if (r % 70 == 0 && edit_song()->chain_count > 1) { (void)edit_chain_delete(0); app_edited(); }
        run(5);
        CHECK(seq_song_validate(edit_song(), 0) == SEQ_OK, "a song that is not right");
        if (ui_hit(100, 130, &arg) != UI_CHORD_BAR) { key(0x29, 0); key(0x29, 0); tap(312, 450); tap(750, 274); }
    }
    cmd(CTL_STOP, 0); run(20); check_screen("ch8-random"); resync();
    inputs_detach(0); storage_remove("inputs.txt"); storage_remove("inputs.tmp"); card_state = STORAGE_NO_CARD; poll(300); app_init_song(mock_song(10)); run(20);
}

static int instrument(const char *name)
{
    for (int r = 0; r < devices_count(); r++) if (strcmp(devices_name((uint8_t)devices_at(r)), name) == 0) return devices_at(r);
    return -1;
}

static int output_of(int device, int cable)     /* the MIDI output that goes there */
{
    for (int p = 2; p < (int)SEQ_MIDI_PORTS; p++) if (usb_device[p] == device && usb_cable[p] == cable && midi_out_connected((uint8_t)p)) return p;
    return -1;
}

static void type(const char *t)
{
    for (; *t; t++) app_key(*t == ' ' ? 0x2C : (uint8_t)(0x04 + (*t | 32) - 'a'), *t >= 'A' && *t <= 'Z' ? 0x02 : 0);
    app_key(0x28, 0);
    run(5);
}

static void plays(uint8_t note, const char *want)
{
    notes_sent[0] = 0;
    seq_engine_live_part(0);
    seq_engine_input(0, 0x90, note, 100); ticks(3);
    seq_engine_input(0, 0x80, note, 0); ticks(3);
    CHECK(strcmp(notes_sent, want) == 0, "key %d: \"%s\", expected \"%s\"", note, notes_sent, want);
}

static void test_usb_out(void)
{
    static const struct { uint8_t in[8]; int n; uint8_t out[16]; int m; } t[] = {
        { { 0x99, 36, 100 }, 3, { 0x29, 0x99, 36, 100 }, 4 },
        { { 0xC1, 5, 0xB1, 7, 99 }, 5, { 0x2C, 0xC1, 5, 0, 0x2B, 0xB1, 7, 99 }, 8 },
        { { 0x90, 60, 0xF8, 100, 61, 90 }, 6, { 0x2F, 0xF8, 0, 0, 0x29, 0x90, 60, 100, 0x29, 0x90, 61, 90 }, 12 },    /* clock inside, running status */
        { { 0xF0, 1, 2, 3, 0xF7 }, 5, { 0x24, 0xF0, 1, 2, 0x26, 3, 0xF7, 0 }, 8 },
        { { 0xF0, 1, 0xF7 }, 3, { 0x27, 0xF0, 1, 0xF7 }, 4 }, { { 0xF0, 1, 2, 0xF7 }, 4, { 0x24, 0xF0, 1, 2, 0x25, 0xF7, 0, 0 }, 8 },
        { { 0xF2, 1, 2, 0xF3, 4, 0xF6, 5 }, 7, { 0x23, 0xF2, 1, 2, 0x22, 0xF3, 4, 0, 0x25, 0xF6, 0, 0 }, 12 },
    };
    for (unsigned i = 0; i < sizeof t / sizeof t[0]; i++) {
        usb_out_t s = { 0 };
        uint8_t out[32];
        int m = 0;
        for (int k = 0; k < t[i].n; k++) if (usb_out_byte(&s, 2, t[i].in[k], &out[m])) m += 4;
        CHECK(m == t[i].m && memcmp(out, t[i].out, (size_t)m) == 0, "USB packets %u: %d bytes", i, m);
    }
}

static void test_devices_screen(void)
{
    static uint8_t f[4096], keep[4096];
    int arg;
    storage_remove("devices.txt"); storage_remove("projects/Bossa 01.sq7"); storage_remove("projects/Bossa 01.bak");
    card_state = STORAGE_READY;
    app_init_song(mock_song(4)); run(20);
    if (seq_engine_running()) { key(0x2C, 0); run(5); }
    tap(750, 20); poll(10);
    CHECK(ui_hit(100, 130, &arg) == UI_INSTRUMENT && arg == 0 && ui_hit(400, 180, &arg) == UI_ZONE && arg == 1 && ui_hit(750, 320, &arg) == UI_VIEW && arg == 4, "the zones");
    CHECK(devices_count() == 1 && instrument("OUT-B") < 0, "OUT-A only, the board has no OUT-B: %d", devices_count());
    /* a project that uses OUT-B shows it, not ready, until the last part leaves it */
    seq_part_t on_b = app_song()->parts[1]; on_b.port = SEQ_PORT_OUT_B;
    CHECK(edit_set_part(1, &on_b, "output"), "a part on OUT-B"); app_edited(); run(5);
    CHECK(devices_count() == 2 && instrument("OUT-B") == 1 && !devices_ready(1) && devices_row(1) == 1, "OUT-B is there and away");
    devices_choose(DEV_P_INSTRUMENT, 1); CHECK(devices_selected() == 1, "it can be chosen"); poll(10); run(2500); check_screen("h0-out-b"); resync();
    parts_select(1); parts_choose(UI_PP_PORT, 0); run(5);
    CHECK(app_song()->parts[1].port == 0 && devices_count() == 1 && devices_selected() == 0, "gone again");
    cmd(CTL_UNDO, 0); run(20); CHECK(devices_count() == 2, "UNDO: it is back"); cmd(CTL_UNDO, 0); run(20); CHECK(devices_count() == 1, "as before");
    poll(10);
    run(2500); check_screen("h0-devices"); resync();

    /* each output is an instrument at once */
    plug(0, 0x100, "Ketron SD100", "", 1, 1); plug(1, 0x200, "Volca Beats", "", 2, 1); plug(2, 0x300, "Two Ports", "A|7", 3, 2);
    CHECK(devices_count() == 5 && instrument("Two Ports p2") > 1 && devices_ready((uint8_t)instrument("Ketron SD100")), "five: %d", devices_count());
    int ketron = output_of(0, 0), volca = output_of(1, 0);
    CHECK(ketron > 1 && volca > 1 && output_of(2, 1) > 1, "outputs %d %d", ketron, volca);
    tap(100, 180); tap(48 + 88 * 2, 80); SAYS("Ketron SD100 is an output itself: make a new instrument or a copy");

    /* percussion: Ketron channel 10 up to C1, above it Volca channel 1 two octaves down */
    tap(100, 380); run(5);
    SAYS("New instrument: Instrument");
    int perc = devices_selected();
    hold(100, 130, 650); up(); poll(10); check_screen("h1-menu"); resync();
    CHECK(ui_hit(450, 200, &arg) == UI_MENU_ITEM, "the menu");
    tap(450, 200); poll(10); CHECK(typing_on() && ui_hit(20, 150, &arg) == UI_TYPE && arg == 0, "typing");
    type("Percussions"); SAYS("Instrument: Percussions");
    CHECK(!typing_on() && instrument("Percussions") == perc, "named");
    CHECK(devices_choices(DEV_P_OUTPUT) == 5, "5 outputs without OUT-B");
    devices_choose(DEV_P_OUTPUT, 1); SAYS("OUTPUT: Ketron SD100");
    devices_choose(DEV_P_CHANNEL, 10); SAYS("CHANNEL: 10");
    devices_choose(DEV_P_HIGH, 24); SAYS("HIGH KEY: C1");
    tap(400, 180); run(5); SAYS("Percussions: zone 2, from C#1");
    devices_choose(DEV_P_OUTPUT, 2); devices_choose(DEV_P_CHANNEL, 1);
    devices_choose(DEV_P_TRANSPOSE, 4); SAYS("TRANSP.: -24");
    run(2500); check_screen("h2-percussions"); resync();

    /* a part plays on it */
    parts_select(0); parts_choose(UI_PP_PORT, devices_row((uint8_t)perc)); run(5);
    CHECK(app_song()->parts[0].port == perc, "the part has it"); run(20);
    char a[60], b[60];
    snprintf(a, sizeof a, "%c10 24 ", 'A' + ketron); snprintf(b, sizeof b, "%c1 1 ", 'A' + volca);
    plays(24, a); plays(25, b);
    tap(400, 450); poll(10); run(2500); check_screen("h3-parts"); resync();
    parts_choose(UI_PP_CHANNEL, 3); CHECK(strstr(app_message(), "Percussions has channels of its own") != 0, "channel: %s", app_message());

    /* the name of the part, with the keys on the screen */
    tap(48, 80); poll(10); CHECK(typing_on() && typing_fresh(), "a tap on NAME types it");
    run(2500); check_screen("h4-typing"); resync();
    tap(4 + 79 * 2 + 20, 270); tap(4 + 79 * 3 + 20, 215); tap(4 + 79 * 6 + 20, 215); poll(10);      /* D r u */
    CHECK(strcmp(typing_text(), "Dru") == 0, "typed: %s", typing_text());
    tap(4 + 158 * 2 + 20, 370); CHECK(strcmp(typing_text(), "Dr") == 0, "ERASE: %s", typing_text());
    cmd(CTL_UNDO, 0); cmd(CTL_MENU, 0); CHECK(typing_on() && strcmp(typing_text(), "Dr") == 0, "buttons wait");
    check_screen("h5-typing"); resync();
    app_key(0x18, 0); app_key(0x10, 0); app_key(0x16, 0); app_key(0x2C, 0); tap(4 + 158 * 4 + 20, 370); run(5);
    CHECK(!typing_on() && strcmp(seq_part_name(app_song(), 0), "Drums") == 0, "OK: %s", seq_part_name(app_song(), 0));
    cmd(CTL_UNDO, 0); CHECK(strcmp(seq_part_name(app_song(), 0), "Drums") != 0, "one step back"); cmd(CTL_REDO, 0);
    tap(48, 80); poll(10); app_key(0x04, 0); key(0x51, 0); app_key(0x29, 0); poll(10);
    CHECK(!typing_on() && strcmp(seq_part_name(app_song(), 0), "Drums") == 0, "Esc: as it was");
    tap(48, 80); tap(48, 450); poll(10); CHECK(!typing_on(), "another screen: cancelled");

    /* it cannot go while a part has it; saved by itself */
    tap(750, 20); devices_move(0, -20); CHECK(devices_selected() == perc, "the user's come first");
    CHECK(!devices_may_delete(), "used"); CHECK(strstr(app_message(), "plays on it") != 0, "%s", app_message());
    poll(1200);
    int32_t n = storage_read("devices.txt", f, sizeof f - 1u);
    f[n > 0 ? n : 0] = 0;
    CHECK(strstr((char *)f, "O|1111:0100::0|Ketron SD100|1|0\r\n") && strstr((char *)f, "O|1111:0300:A-7:1|Two Ports p2|3|0\r\n") &&
          strstr((char *)f, "I|Percussions\r\nZ|2|9|0|24|0|0\r\nZ|3|0|25|127|-24|0\r\n"), "file: %s", f);
    memcpy(keep, f, sizeof f);
    key(0x16, 0x01);

    /* power-up: nothing plugged in, then in another order */
    app_init(); run(20);
    CHECK(app_song()->parts[0].port == instrument("Percussions") && instrument("Percussions") > 1, "the project finds it");
    CHECK(!devices_ready(app_song()->parts[0].port), "not plugged in");
    plays(24, "");
    tap(750, 20); devices_move(0, -20); run(2500); check_screen("h6-away"); resync();
    plug(0, 0x200, "Volca Beats", "", 5, 1); plug(1, 0x300, "Two Ports", "A|7", 1, 2); setup_sent[0] = 0; plug(2, 0x100, "Ketron SD100", "", 2, 1);
    ketron = output_of(2, 0); volca = output_of(0, 0);
    snprintf(a, sizeof a, "%c10 24 ", 'A' + ketron); snprintf(b, sizeof b, "%c1 1 ", 'A' + volca);
    plays(24, a); plays(25, b);
    CHECK(devices_count() == 6, "no new ones: %d", devices_count());
    /* unplugged with a key held, back again */
    seq_engine_input(0, 0x90, 24, 100); ticks(3); devices_detach(2); run(20);
    CHECK(output_of(2, 0) < 0, "gone");
    parts_select(0); parts_choose(UI_PP_VOLUME, 3); run(60); setup_sent[0] = 0; plug(3, 0x100, "Ketron SD100", "", 7, 1);
    seq_engine_input(0, 0x80, 24, 0); ticks(3); ketron = output_of(3, 0); snprintf(a, sizeof a, "%c10 24 ", 'A' + ketron); plays(24, a);
    run(60); snprintf(a, sizeof a, "%c10 7=110 ", 'A' + ketron); CHECK(strstr(setup_sent, a) != 0, "a device that comes gets INIT: \"%s\"", setup_sent);

    /* two equal ones without a serial number: by the socket */
    plug(4, 0x400, "Twin", "", 21, 1); plug(5, 0x400, "Twin", "", 22, 1);
    int one = output_of(4, 0), two = output_of(5, 0);
    CHECK(one != two && instrument("Twin 2") > 1, "Twin and Twin 2");
    devices_detach(4); devices_detach(5);
    plug(4, 0x400, "Twin", "", 22, 1); plug(5, 0x400, "Twin", "", 21, 1);
    CHECK(output_of(4, 0) == two && output_of(5, 0) == one, "each in its place");

    /* clock only where the user wants it */
    devices_param(DEV_P_INSTRUMENT); devices_choose(DEV_P_INSTRUMENT, devices_row((uint8_t)instrument("Twin"))); devices_choose(DEV_P_CLOCK, 1);
    SAYS("Twin: gets MIDI clock, Start and Stop");

    /* the project on a device that knows nothing: it brings its instrument */
    poll(1200); storage_remove("devices.txt");
    app_init(); run(20);
    perc = instrument("Percussions");
    CHECK(perc > 1 && app_song()->parts[0].port == perc, "brought by the project");
    plug(0, 0x100, "Ketron SD100", "", 1, 1); plug(1, 0x200, "Volca Beats", "", 2, 1);
    snprintf(a, sizeof a, "%c10 24 ", 'A' + output_of(0, 0)); snprintf(b, sizeof b, "%c1 1 ", 'A' + output_of(1, 0));
    plays(24, a); plays(25, b);

    /* the card says something else about it: the card is right; bad lines do no harm */
    poll(1200);
    static const char other[] = "O|OUT-B|OUT-B|0|1\nO|1111:0100::0|Ketron SD100|1|1\nrubbish|1\nZ|0|0|0|127|0|0\nI|Percussions\nZ|1|4|0|127|12|2\nZ|99|0|0|127|0|0\nZ|0|0|0|300|0|0\nI|\nO||x|0|0";
    storage_write("devices.txt", (const uint8_t *)other, sizeof other - 1u);
    app_init(); run(20); plug(0, 0x100, "Ketron SD100", "", 1, 1);
    snprintf(a, sizeof a, "%c5 36 ", 'A' + output_of(0, 0)); plays(24, a);
    CHECK(app_song()->parts[0].port == instrument("Percussions"), "the same name");

    /* delete: asks; an UNDO that brings back a part of a deleted one does no harm */
    parts_select(0); parts_choose(UI_PP_PORT, devices_row(0)); run(5);
    tap(750, 20); devices_move(0, -20); hold(100, 130, 650); up(); poll(10); tap(100, 140); poll(10);
    CHECK(ui_hit(500, 300, &arg) == UI_CONFIRM, "asks"); key(0x4C, 0); SAYS("Deleted: Percussions");
    cmd(CTL_UNDO, 0); run(20); CHECK(strcmp(devices_name(app_song()->parts[0].port), "?") == 0, "nobody"); plays(24, "");
    tap(400, 450); poll(10); run(2500); check_screen("h7-nobody"); resync();
    (void)devices_do(DEV_NEW); CHECK(devices_selected() != app_song()->parts[0].port, "a new one is not the deleted one");
    parts_choose(UI_PP_PORT, 1); run(5);

    /* a device that will not come back: deleted, also from the card; not while something uses it */
    for (int d = 0; d < 6; d++) devices_detach(d);
    devices_choose(DEV_P_INSTRUMENT, devices_row(0)); CHECK(!devices_may_delete(), "OUT-A stays"); SAYS("OUT-A is a socket of the sequencer, it stays");
    plug(0, 0x700, "Old Synth", "", 9, 1);
    int old = instrument("Old Synth"), n_before = devices_count();
    tap(750, 20); devices_choose(DEV_P_INSTRUMENT, devices_row((uint8_t)old)); devices_choose(DEV_P_CLOCK, 1);
    /* the clock: the button under an output, and the field */
    CHECK(devices_clock((uint8_t)old), "clock is on"); run(5); poll(10);
    tap(400, 180); SAYS("Old Synth: no MIDI clock"); CHECK(!devices_clock((uint8_t)old), "off"); check_screen("clock_off"); resync();
    tap(400, 180); SAYS("Old Synth: gets MIDI clock, Start and Stop"); CHECK(devices_clock((uint8_t)old), "on"); check_screen("clock_on"); resync();
    tap(660, 80); CHECK(!devices_clock((uint8_t)old), "the field: off"); tap(660, 80); CHECK(devices_clock((uint8_t)old) && devices_param_now() == DEV_P_CLOCK, "on");
    CHECK(devices_count() == n_before, "nothing new");
    CHECK(!devices_may_delete(), "plugged in"); SAYS("Old Synth is plugged in: unplug it first");
    devices_detach(0);
    parts_select(0); parts_choose(UI_PP_PORT, devices_row((uint8_t)old)); run(5);
    CHECK(!devices_may_delete() && strstr(app_message(), "plays on it"), "a part: %s", app_message());
    parts_choose(UI_PP_PORT, devices_row(0)); run(5);
    (void)devices_do(DEV_COPY); int copy = devices_selected();
    devices_choose(DEV_P_INSTRUMENT, devices_row((uint8_t)old));
    CHECK(!devices_may_delete(), "a zone"); SAYS("Old Synth: Old Synth 2 has a zone on it");
    devices_choose(DEV_P_INSTRUMENT, devices_row((uint8_t)copy)); CHECK(devices_do(DEV_DELETE), "the copy goes");
    devices_choose(DEV_P_INSTRUMENT, devices_row((uint8_t)old)); poll(10);
    cmd(CTL_MENU, 0); poll(10); tap(100, 140); poll(10); CHECK(ui_hit(500, 300, &arg) == UI_CONFIRM, "asks: %s", app_message());
    check_screen("h9-delete-device"); resync(); key(0x4C, 0); SAYS("Deleted: Old Synth");
    CHECK(instrument("Old Synth") < 0 && devices_count() == n_before - 1, "gone from the list");
    poll(1200); n = storage_read("devices.txt", f, sizeof f - 1u); f[n > 0 ? n : 0] = 0;
    CHECK(n > 0 && !strstr((char *)f, "Old Synth"), "and from the card: %s", f);
    plug(0, 0x700, "Old Synth", "", 9, 1); CHECK(instrument("Old Synth") > 1 && output_of(0, 0) > 1, "plugged in: here again");
    char clock[24]; devices_choose(DEV_P_INSTRUMENT, devices_row((uint8_t)instrument("Old Synth"))); devices_value(DEV_P_CLOCK, clock, sizeof clock); CHECK(strcmp(clock, "off") == 0, "as a new one");

    /* many outputs: at most 16, what nothing uses gives way */
    for (int d = 0; d < 6; d++) devices_detach(d);
    for (int k = 0; k < 40; k++) { char nm[20]; snprintf(nm, sizeof nm, "Dev %d", k); plug(0, (uint16_t)(0x500 + k), nm, "", 1, 1); CHECK(output_of(0, 0) > 1, "device %d has a place", k); devices_detach(0); }
    CHECK(devices_count() <= 18, "%d", devices_count());

    /* the whole screen with the encoder and with nonsense */
    tap(750, 20); poll(10);
    static const uint8_t keys[] = { 0x52, 0x51, 0x50, 0x4F, 0x4B, 0x4E, 0x4A, 0x4D, 0x28, 0x49, 0x4C, 0x2F, 0x30, 0x2D, 0x2E, 0x10, 0x29 };
    uint32_t seed = 5;
    for (int i = 0; i < 1500; i++) {
        seed = seed * 1103515245u + 12345u;
        uint32_t r = seed >> 16;
        if (r % 5 == 0) { enc_turned = (int)(r % 7) - 3; poll(40); }
        else if (r % 5 == 1) { enc_down = true; poll(30); poll(30); enc_down = false; poll(30); poll(30); }
        else if (r % 5 == 2) tap(4 + (int)(r * 7 % 704), 56 + (int)(r * 13 % 344));
        else app_key(keys[r / 5 % sizeof keys], 0);
        if (!typing_on()) { poll(10); if (ui_hit(100, 130, &arg) != UI_INSTRUMENT && ui_hit(100, 130, &arg) != UI_MENU_ITEM && ui_hit(100, 130, &arg) != UI_CONFIRM && r % 9 == 0) { key(0x29, 0); tap(750, 20); } }
        CHECK(devices_selected() >= 0 && devices_name((uint8_t)devices_selected())[0] != '?', "chosen: %d", devices_selected());
        if (i % 250 == 249) { run(2500); check_screen("h8-devices-random"); resync(); }
    }
    typing_cancel(); poll(1200);
    storage_remove("devices.txt"); storage_remove("projects/Bossa 01.sq7"); storage_remove("projects/Bossa 01.bak");
}

/* ---- names of sections and projects ---- */

static void type_name(const char *t) { for (; *t; t++) app_key(*t == ' ' ? 0x2C : *t >= 'a' ? 4 + *t - 'a' : *t >= 'A' ? 4 + *t - 'A' : *t == '/' ? 0x38 : 0x1E + (*t - '1'), *t >= 'A' && *t <= 'Z' ? 0x02 : 0); app_key(0x28, 0); run(5); }

static void test_names(void)
{
    int arg;
    n_fingers = 0;
    card_state = STORAGE_READY;
    app_init_song(mock_song(10)); run(20); cmd(CTL_STOP, 0); run(20);
    /* a section: typed, from the list, taken back */
    tap(136, 450); tap(750, 130); poll(10);
    uint8_t s, p;
    sections_selected(&s, &p);
    char was[48];
    snprintf(was, sizeof was, "%s", seq_section_name(edit_song(), s));
    tap(48, 80); check_screen("name_section"); resync();
    type_name("My verse"); CHECK(!strcmp(seq_section_name(edit_song(), s), "My verse"), "%s", app_message());
    SAYS("Section 1: My verse");
    tap(48, 80); app_key(0x04, 0); app_key(0x29, 0); run(5); CHECK(!strcmp(seq_section_name(edit_song(), s), "My verse"), "Esc keeps it");
    hold(48, 80, 700); up(); poll(10); check_screen("name_list"); resync(); tap(500, 80); SAYS("Section 1: Verse");
    tap(570, 450); CHECK(!strcmp(seq_section_name(edit_song(), s), "My verse"), "UNDO: %s", app_message());
    tap(570, 450); CHECK(!strcmp(seq_section_name(edit_song(), s), was), "UNDO again: %s", app_message());
    /* projects */
    storage_remove("last.txt");
    while (projects_list() > 0) projects_delete(projects_entry(0)->name);
    key(0x16, 0x01); char first[48]; snprintf(first, sizeof first, "%s", app_message() + 7);
    key(0x16, 0x01);                                               /* now it has a .bak */
    tap(488, 450); if (ui_hit(100, 130, &arg) != UI_FILE) tap(750, 130);
    tap(570, 306); check_screen("rename"); resync(); type_name("My song/1"); SAYS("Renamed: My song-1");
    CHECK(projects_list() == 1 && projects_find("My song-1") == 0 && storage_exists("projects/My song-1.bak"), "one file with its backup");
    char last[PROJECT_NAME_BYTES], in[STORAGE_FOLDER_BYTES]; CHECK(projects_last(in, last) && !strcmp(in, "projects") && !strcmp(last, "My song-1"), "opened after power-up: %s", last);
    key(0x16, 0x01); SAYS("Saved: My song-1");
    tap(660, 306); SAYS("Copied: My song-1 01"); CHECK(projects_list() == 2, "a copy");
    /* a name that is taken: asked again */
    tap(570, 306); type_name("My song/1"); CHECK(typing_on() && projects_list() == 2, "taken: %s", typing_title()); check_screen("rename_taken"); resync();
    type_name("Other"); SAYS("Renamed: Other");
    key(0x16, 0x01); SAYS("Saved: My song-1");                    /* the open one keeps its name */
    tap(570, 190); type_name("Other"); CHECK(typing_on(), "SAVE AS does not replace another one");
    type_name("Third"); SAYS("Saved: Third"); CHECK(projects_list() == 3, "three");
    tap(570, 306); type_name("THIRD"); SAYS("Renamed: THIRD"); CHECK(projects_list() == 3 && projects_find("Third") >= 0, "only capital letters");
    key(0x16, 0x01); SAYS("Saved: THIRD");
    while (projects_list() > 0) projects_delete(projects_entry(0)->name);
    storage_remove("last.txt");
    card_state = STORAGE_NO_CARD; poll(300);
}

/* ---- PARTS / MIXER ---- */

static void ctl(int action, int index, int value) { ctl_cmd_t k = { (ctl_action_t)action, (int16_t)value, (uint8_t)index }; app_command(&k); run(30); }

static uint8_t sounds_on(uint8_t key)           /* how many notes a key plays, it is let go again */
{
    uint32_t from = notes_on;
    seq_engine_input(0, 0x90, key, 90); ticks(2);
    CHECK(seq_engine_key_held(key) == (notes_on > from), "held");
    uint32_t n = notes_on - from;
    seq_engine_input(0, 0x80, key, 0); ticks(2);
    return (uint8_t)n;
}

static void test_hands(void)
{
    int arg;
    n_fingers = 0;
    app_usb_status(APP_USB_VBUS | APP_USB_MIDI);
    app_init_song(mock_song(10)); run(20); cmd(CTL_STOP, 0); run(20);
    CHECK(sounds_on(60) == 1, "none is chosen: the part that is edited plays");
    check_screen("hands0-play"); resync();

    /* an empty place: the list of parts at once */
    tap(48, 376); poll(10);
    CHECK(ui_hit(300, 200, &arg) == UI_MENU_ITEM, "the list");
    check_screen("hands1-list"); resync();
    tap(500, 140); poll(10); CHECK(hands_has(0) && hands_at(0)->on && hands_at(0)->part == 3, "R1: %d, %s", hands_at(0)->part, app_message());
    CHECK(ui_hit(300, 200, &arg) == UI_HAND_CARD && arg == 1, "the screen");
    tap(300, 220); poll(10); tap(170, 200); poll(10); CHECK(hands_has(1), "R2: %s", app_message());
    ctl(CTL_KNOB, HANDS_P_OCTAVE, 4); CHECK(hands_at(1)->octave == 1, "octave %d", hands_at(1)->octave);
    ctl(CTL_KNOB, HANDS_P_LOW, 60); CHECK(hands_at(1)->low == 60, "from %d", hands_at(1)->low);
    tap(300, 300); poll(10); tap(500, 200); poll(10); CHECK(hands_has(2), "R3: %s", app_message());
    tap(300, 300); CHECK(!hands_at(2)->on, "a tap of the chosen one: %s", app_message());
    ctl(CTL_KNOB, HANDS_P_HIGH, -40); CHECK(hands_at(2)->high == 87, "to %d", hands_at(2)->high);
    check_screen("hands2-screen"); resync();

    /* the limits from the MIDI keyboard */
    seq_hand_t was = *hands_at(2);
    tap(48 + 88 * HANDS_P_PART, 80); poll(10);
    CHECK(sounds_on(72) > 0 && hands_at(2)->high == 87, "PART is chosen: the keys play");
    tap(48 + 88 * HANDS_P_LOW, 80); poll(10);
    CHECK(sounds_on(48) == 0, "a limit: silent"); poll(10);
    CHECK(hands_at(2)->low == 48 && hands_at(2)->high == 87, "LOW %d: %s", hands_at(2)->low, app_message());
    note(50, 90); ticks(2); poll(10); note(50, 0); ticks(2); CHECK(hands_at(2)->low == 50, "MIDI IN: %d", hands_at(2)->low);
    poll(400); check_screen("hands2b-pick"); resync(); poll(400); check_screen("hands2c-pick"); resync();
    tap(48 + 88 * HANDS_P_HIGH, 80); poll(10);
    (void)sounds_on(84); poll(10); CHECK(hands_at(2)->high == 84 && hands_at(2)->low == 50, "HIGH: %s", app_message());
    (void)sounds_on(40); poll(10); CHECK(hands_at(2)->high == 40 && hands_at(2)->low == 40, "below LOW: %s", app_message());
    hold(48 + 88 * HANDS_P_HIGH, 80, 700); up(); poll(10);
    (void)sounds_on(70); poll(10); CHECK(hands_at(2)->high == 40, "not under the list");
    tap(750, 450); poll(10);
    down(0, 48 + 88 * HANDS_P_HIGH, 80); down(0, 48 + 88 * HANDS_P_HIGH, 40); up(); poll(10);
    CHECK(hands_at(2)->high == 45, "dragged: %d", hands_at(2)->high);
    hold(48 + 88 * HANDS_P_LOW, 80, 700); up(); poll(10); tap(170, 140); poll(10);
    CHECK(hands_at(2)->low != 40, "from the list: %s", app_message());
    tap(48 + 88 * HANDS_P_OCTAVE, 80); poll(10);
    CHECK(sounds_on(72) > 0 && hands_at(2)->low < 45, "OCTAVE is chosen: the keys play");
    ctl(CTL_KNOB, HANDS_P_HIGH, 87 - hands_at(2)->high); ctl(CTL_KNOB, HANDS_P_LOW, was.low - hands_at(2)->low);
    CHECK(hands_at(2)->low == was.low && hands_at(2)->high == was.high, "as before");
    hold(48 + 88 * HANDS_P_OCTAVE, 80, 700); up(); poll(10); check_screen("hands3-octave"); resync();
    tap(750, 450); poll(10); CHECK(ui_hit(300, 200, &arg) == UI_HAND_CARD, "BACK closes the list");
    tap(750, 450); poll(10); CHECK(ui_hit(48, 376, &arg) == UI_HAND, "BACK: PLAY");
    check_screen("hands4-play"); resync();

    /* two play, one below the split, three with R3 */
    CHECK(sounds_on(72) == 2 && sounds_on(48) == 1, "R1 and R2");
    tap(224, 376); CHECK(hands_at(2)->on && sounds_on(72) == 3, "R3 on: %s", app_message());
    ctl(CTL_HAND, 0, 2); ctl(CTL_HAND, 0, 1); ctl(CTL_HAND, 0, 0);
    CHECK(sounds_on(72) == 0, "all off: %s", app_message());
    app_key(0x1E, 0x02); CHECK(hands_at(0)->on, "Shift+1");
    ctl(CTL_HAND, 0, 3); CHECK(!hands_has(3), "%s", app_message());

    /* on PATTERN the edited part alone */
    tap(48, 450); tap(224, 450); poll(20); CHECK(pattern_edits() && sounds_on(72) == 1, "PATTERN");
    tap(48, 450); poll(20);

    /* a part is deleted: the others keep theirs, UNDO brings it back */
    uint8_t p2 = hands_at(1)->part, p3 = hands_at(2)->part;
    CHECK(p2 != 3 && p3 != 3, "different parts: %d %d", p2, p3);
    CHECK(edit_delete_part(2), "deleted"); app_edited(); poll(10);
    CHECK(!hands_has(0) && hands_at(1)->part == (p2 > 3 ? p2 - 1 : p2) && hands_at(2)->part == (p3 > 3 ? p3 - 1 : p3), "they follow");
    tap(570, 450); poll(10); CHECK(hands_has(0) && hands_at(0)->part == 3 && hands_at(1)->part == p2 && hands_at(2)->part == p3, "UNDO: %d", hands_at(0)->part);

    /* the file */
    card_state = STORAGE_READY; poll(2500);
    cmd(CTL_SAVE, 0); poll(20);
    project_settings_t set;
    const char *error = 0;
    CHECK(projects_load(edit_song()->name, &set, &error) != 0 || error != 0, "read");
    project_settings_t h;
    hands_get(&h);
    CHECK(error == 0 && memcmp(h.hands, set.hands, sizeof h.hands) == 0, "saved: %s", error ? error : app_message());

    /* CLEAR */
    hold(48, 376, 700); up(); poll(10); tap(750, 450); poll(10); tap(750, 230); CHECK(!hands_has(0), "CLEAR: %s", app_message());
    tap(750, 450); poll(10);
    app_init_song(mock_song(10)); run(20); cmd(CTL_STOP, 0); run(20);
    CHECK(!hands_has(1), "another song: none");
}

#define HAND_IS(i, p, o) CHECK(hands_at(i)->part == (p) && hands_at(i)->on == (o), "R%d: part %d %s, %s", (i) + 1, hands_at(i)->part, hands_at(i)->on ? "on" : "off", app_message())
#define OTS(i, s) CHECK(hands_set_state(i) == (s), "OTS %d: state %d, %s", (i) + 1, hands_set_state(i), app_message())

static void give_part(int hand, int part) { hands_select(hand); hands_choose(HANDS_P_PART, part); }

static void test_one_touch(void)
{
    int arg;
    char b[64];
    n_fingers = 0;
    app_usb_status(APP_USB_VBUS | APP_USB_KBD | APP_USB_MIDI);
    app_init_song(mock_song(10)); run(20); cmd(CTL_STOP, 0); run(20); tap(48, 450);
    /* empty ones */
    CHECK(ui_hit(400, 376, &arg) == UI_ONE_TOUCH && arg == 0, "the place");
    tap(400, 376); SAYS("OTS 1 is empty: hold it on PLAY to store R1–R4"); OTS(0, HANDS_SET_EMPTY);
    hold(400, 376, 700); up(); SAYS("R1–R4 are empty: choose their parts first");
    /* two are stored by a hold */
    give_part(0, 3); give_part(1, 5); hands_change(HANDS_P_OCTAVE, 1, VALUE_KEY); hands_change(HANDS_P_LOW, 48, VALUE_KEY);
    hold(400, 376, 700); up(); SAYS("Stored in OTS 1: Pad +1"); OTS(0, HANDS_SET_NOW);
    CHECK(ui_hit(400, 376, &arg) == UI_ONE_TOUCH, "PLAY stays");
    give_part(0, 7); OTS(0, HANDS_SET_CHANGED); hands_toggle(1); hold(490, 376, 700); up(); SAYS("Stored in OTS 2: Strings"); OTS(1, HANDS_SET_NOW); OTS(0, HANDS_SET_READY);
    poll(2500); check_screen("ots0-play"); resync();
    /* and recalled by a tap, a key, a pad */
    tap(400, 376); SAYS("OTS 1: Pad +1"); HAND_IS(0, 3, true); HAND_IS(1, 5, true);
    CHECK(hands_at(1)->octave == 1 && hands_at(1)->low == 48, "all of it"); CHECK(sounds_on(72) == 2 && sounds_on(40) == 1, "it plays");
    key(0x23, 0x02); HAND_IS(0, 7, true); HAND_IS(1, 5, false); key(0x22, 0x02); HAND_IS(0, 3, true); ctl(CTL_ONE_TOUCH, 0, 1); HAND_IS(0, 7, true); ctl(CTL_ONE_TOUCH, 0, 3); SAYS("OTS 4 is empty: hold it on PLAY to store R1–R4"); HAND_IS(0, 7, true);
    /* a held key ends on the part it began on */
    ctl(CTL_ONE_TOUCH, 0, 0); hands_toggle(1); poll(2500); check_screen("ots1-changed"); resync(); hands_toggle(1); OTS(0, HANDS_SET_NOW);

    /* a full one asks: the list */
    hold(490, 376, 700); up(); poll(10); CHECK(ui_hit(100, 80, &arg) == UI_MENU_ITEM, "the list"); check_screen("ots2-list"); resync(); key(0x28, 0); poll(10); SAYS("Stored in OTS 2: Pad +1"); hold(48 + 88 * HANDS_P_SET, 80, 700); up(); poll(10); hands_recall(0); poll(10);
    tap(500, 138); poll(10); SAYS("Stored in OTS 2: Pad +1"); OTS(1, HANDS_SET_NOW); check_screen("ots3-screen"); resync();
    hold(48 + 88 * HANDS_P_SET, 80, 700); up(); poll(10); tap(500, 196); poll(10); SAYS("Stored in OTS 3: Pad +1");
    give_part(0, 1); ctl(CTL_KNOB, HANDS_P_SET, -4); SAYS("OTS 2: Pad +1"); ctl(CTL_KNOB, HANDS_P_SET, -8); SAYS("OTS 1: Pad +1"); ctl(CTL_KNOB, HANDS_P_SET, 4); hands_value(HANDS_P_SET, b, sizeof b); CHECK(!strcmp(b, "OTS 2"), "%s", b);
    give_part(0, 1); give_part(1, 2); hands_value(HANDS_P_SET, b, sizeof b); CHECK(!strcmp(b, "OTS 2*"), "%s", b); hands_store(1); SAYS("Stored in OTS 2: Bass +1");
    /* nothing in R1..R4: it empties */
    give_part(0, 0); give_part(1, 0); hands_store(2); SAYS("OTS 3: cleared"); OTS(2, HANDS_SET_EMPTY); hands_store(2); SAYS("R1–R4 are empty: choose their parts first");
    hands_recall(0); tap(750, 450); poll(10); tap(48, 450);

    /* deleted parts and UNDO, also in the sets */
    CHECK(edit_delete_part(1), "Lead is deleted"); app_edited(); poll(10); HAND_IS(0, 2, true); HAND_IS(1, 4, true);
    hands_recall(1); HAND_IS(0, 1, true); CHECK(!hands_has(1), "it has no R2 now"); tap(570, 450); poll(10); hands_recall(0); HAND_IS(0, 3, true); hands_recall(1); HAND_IS(1, 2, true);

    /* two sets on one channel: the one that begins to play sends its sound, once */
    seq_part_t pa = edit_song()->parts[2], pb = edit_song()->parts[0];
    pa.sound = pb.sound = SEQ_SOUND_PROGRAM; pa.program = 48; pb.program = 73; pb.port = pa.port; pb.channel = pa.channel; pa.volume = pb.volume = 0;
    CHECK(edit_set_part(2, &pa, "sound") && edit_set_part(0, &pb, "sound"), "one channel"); app_edited(); hands_recall(0); run(60);
    char w48[16], w73[16];
    snprintf(w48, sizeof w48, "%c%d P48 ", 'A' + pa.port, pa.channel + 1); snprintf(w73, sizeof w73, "%c%d P73 ", 'A' + pa.port, pa.channel + 1);
    setup_sent[0] = 0; hands_recall(1); poll(10); run(60); CHECK(strstr(setup_sent, w73) && !strstr(setup_sent, w48), "OTS 2: %s", setup_sent);
    setup_sent[0] = 0; poll(50); run(60); hands_recall(1); poll(10); run(60); CHECK(setup_sent[0] == 0, "only once: %s", setup_sent);
    hands_recall(0); poll(10); run(60); CHECK(strstr(setup_sent, w48) && !strstr(setup_sent, w73), "OTS 1: %s", setup_sent);
    setup_sent[0] = 0; app_send_levels(0); poll(10); run(60); CHECK(strstr(setup_sent, w73) && strstr(setup_sent, w48) > strstr(setup_sent, w73), "it was sent over: %s", setup_sent);
    setup_sent[0] = 0; tap(570, 450); tap(570, 450); poll(10); run(60); setup_sent[0] = 0; hands_recall(1); poll(10); run(60); CHECK(!strstr(setup_sent, "P"), "channels of their own: nothing: %s", setup_sent);
    hands_recall(0);

    /* OTS LINK: Verse is the first plain section when Intro is an intro, Chorus the second */
    CHECK(edit_set_type(0, SEQ_TYPE_INTRO), "intro"); app_edited(); run(5); hands_recall(0);
    ctl(CTL_KNOB, 0, 0); hands_param(HANDS_P_LINK); SAYS("OTS LINK: Main A brings OTS 1, Main B OTS 2..."); poll(10);
    cmd(CTL_SECTION, 2); run(20); poll(10); OTS(1, HANDS_SET_NOW); cmd(CTL_SECTION, 0); run(20); poll(10); OTS(1, HANDS_SET_NOW);
    cmd(CTL_START, 0); run(50); poll(10); OTS(1, HANDS_SET_NOW);                   /* the intro keeps it */
    seq_status_t st;
    for (int i = 0; i < 40000 && (seq_engine_status(&st), st.section == 0); i++) run(1);
    poll(10); CHECK(st.section == 1, "Verse"); OTS(0, HANDS_SET_NOW);
    hands_toggle(0); cmd(CTL_SECTION, 2); run(5); poll(10); OTS(0, HANDS_SET_CHANGED);      /* not before the section */
    for (int i = 0; i < 40000 && (seq_engine_status(&st), st.section != 2 || st.in_fill); i++) { run(1); if (st.in_fill) CHECK(hands_set_state(0) == HANDS_SET_CHANGED, "not in the fill"); }
    poll(10); OTS(1, HANDS_SET_NOW);
    cmd(CTL_SECTION, 3); for (int i = 0; i < 40000 && (seq_engine_status(&st), st.section != 3); i++) run(1);
    poll(10); OTS(1, HANDS_SET_NOW); cmd(CTL_STOP, 0); run(20);                      /* the third is empty: nothing changes */

    /* the file */
    card_state = STORAGE_READY; poll(2500);
    projects_delete("Bossa 01");
    cmd(CTL_SAVE, 0); poll(20);
    project_settings_t set, now;
    const char *error = 0;
    memset(&now, 0, sizeof now);
    hands_get(&now);
    CHECK(projects_load(edit_song()->name, &set, &error) != 0 && error == 0 && set.set_link && memcmp(set.sets, now.sets, sizeof now.sets) == 0 && memcmp(set.hands, now.hands, sizeof now.hands) == 0, "saved: %s", error ? error : app_message());
    hands_set(&set); OTS(1, HANDS_SET_NOW); OTS(0, HANDS_SET_READY);
    app_init_song(mock_song(10)); run(20);
    OTS(0, HANDS_SET_EMPTY); projects_delete("Bossa 01"); card_state = STORAGE_NO_CARD; poll(300);
}

static void test_mixer(void)
{
    int arg;
    n_fingers = 0;
    app_usb_status(APP_USB_VBUS | APP_USB_MIDI);
    app_init_song(mock_song(10)); run(20); cmd(CTL_STOP, 0); run(20);
    tap(400, 450); tap(750, 184); poll(10);
    CHECK(ui_hit(48, 200, &arg) == UI_MIX && arg == 0, "MIXER is open");
    CHECK(ui_hit(24, 318, &arg) == UI_MIX && ui_hit(24, 322, &arg) == UI_MIX_INIT && ui_hit(24, 362, &arg) == UI_MIX_MUTE, "three rows");
    CHECK(ui_hit(664 + 40, 200, &arg) == UI_MIX && arg == 7 && ui_hit(112, 370, &arg) == UI_MIX_MUTE && arg == 1 && ui_hit(156, 370, &arg) == UI_MIX_LOCK && arg == 1, "columns");
#define MIXP(p) (&edit_song()->parts[p])
    check_screen("mixer"); resync();

    /* a finger: from the volume it has, one undo step */
    seq_part_t v = *MIXP(2);
    v.volume = 101u; v.pan = 65u; v.reverb = 0u; v.chorus = 0u;
    CHECK(edit_set_part(2, &v, "x"), "set"); app_edited(); poll(10);
    down(0, 224, 200); down(0, 224, 190); down(0, 224, 214); poll(30);
    CHECK(MIXP(2)->volume < 101u && MIXP(2)->volume > 70u, "dragged down: %u", MIXP(2)->volume);
    down(0, 224, 420); poll(30); CHECK(MIXP(2)->volume == 1u, "the lowest: %u", MIXP(2)->volume);
    down(0, 224, 0); poll(30); CHECK(MIXP(2)->volume == 128u, "the highest: %u", MIXP(2)->volume);
    up(); poll(30); check_screen("mixer_drag"); resync();
    tap(570, 450); CHECK(MIXP(2)->volume == 101u, "one UNDO: %u", MIXP(2)->volume);
    /* two fingers */
    seq_part_t w = *MIXP(3); w.volume = 101u; CHECK(edit_set_part(3, &w, "x"), "set"); app_edited(); poll(10);
    down(0, 224, 200); down(1, 312, 200); down(0, 224, 210); down(1, 312, 190); down(0, 224, 230); down(1, 312, 180); up(); poll(50);
    CHECK(MIXP(2)->volume < 101u && MIXP(3)->volume > 101u, "two faders: %u %u", MIXP(2)->volume, MIXP(3)->volume);

    /* faders of the controller wait until they pass the volume */
    v = *MIXP(2); v.volume = 81u; CHECK(edit_set_part(2, &v, "x"), "set"); app_edited(); poll(10);
    ctl(CTL_FADER, 2, 20); CHECK(MIXP(2)->volume == 81u, "far away: %u", MIXP(2)->volume);
    check_screen("mixer_catch"); resync();
    ctl(CTL_FADER, 2, 60); CHECK(MIXP(2)->volume == 81u, "not yet");
    ctl(CTL_FADER, 2, 90); CHECK(MIXP(2)->volume == 91u, "caught: %u", MIXP(2)->volume);
    ctl(CTL_FADER, 2, 10); CHECK(MIXP(2)->volume == 11u, "follows: %u", MIXP(2)->volume);
    tap(570, 450); CHECK(MIXP(2)->volume == 81u, "UNDO: %u", MIXP(2)->volume);
    ctl(CTL_FADER, 2, 11); CHECK(MIXP(2)->volume == 81u, "waits again: %u", MIXP(2)->volume);
    ctl(CTL_PART_BANK_SET, 0, 1); ctl(CTL_FADER, 2, 127); ctl(CTL_PART_BANK_SET, 0, 0);
    ctl(CTL_FADER, 2, 126); CHECK(MIXP(2)->volume == 81u, "another bank between: %u", MIXP(2)->volume);

    /* knobs: pan, then reverb, chorus */
    ctl(CTL_KNOB, 2, 5); CHECK(MIXP(2)->pan == 70u, "pan: %u", MIXP(2)->pan);
    tap(750, 326); ctl(CTL_KNOB, 2, 1); CHECK(MIXP(2)->reverb == 41u, "reverb: %u", MIXP(2)->reverb);
    check_screen("mixer_reverb"); resync();
    tap(750, 326); ctl(CTL_KNOB, 2, 1); ctl(CTL_KNOB, 2, 3); CHECK(MIXP(2)->chorus == 24u, "chorus: %u", MIXP(2)->chorus);

    /* the upper row by touch, its list */
    down(0, 224, 80); down(0, 256, 80); up(); poll(10); CHECK(MIXP(2)->chorus > 24u, "the field: %u", MIXP(2)->chorus);
    hold(224, 80, 700); up(); poll(10); check_screen("mixer_list"); resync();
    tap(170, 200); CHECK(MIXP(2)->chorus == 101u, "from the list: %u", MIXP(2)->chorus);
    hold(224, 80, 700); up(); poll(10);
    tap(750, 450); poll(10); CHECK(ui_hit(48, 200, &arg) == UI_MIX, "BACK closes the list only");

    /* what the song or a keyboard sets is shown; the finger begins there */
    v = *MIXP(2); v.volume = 81u; v.pan = 70u; v.reverb = 41u; v.chorus = 101u; CHECK(edit_set_part(2, &v, "x"), "set"); app_edited(); poll(30);
    tap(224, 250); poll(10);
#define KEYS_CC(cc, x) do { seq_engine_input(0, 0xB0, cc, x); ticks(2); poll(10); } while (0)
    KEYS_CC(7, 20); KEYS_CC(10, 127); KEYS_CC(91, 77); KEYS_CC(93, 5);
    CHECK(seq_engine_mix(2, SEQ_MIX_VOLUME) == 21u && MIXP(2)->volume == 81u, "the song is as it was: %u", seq_engine_mix(2, SEQ_MIX_VOLUME));
    poll(300); check_screen("mixer_live"); resync();
    down(0, 224, 200); down(0, 224, 190); down(0, 224, 180); up(); poll(50);
    CHECK(MIXP(2)->volume > 21u && MIXP(2)->volume < 40u && seq_engine_mix(2, SEQ_MIX_VOLUME) == 0u, "from there: %u", MIXP(2)->volume);
    ctl(CTL_KNOB, 2, 1); CHECK(MIXP(2)->chorus == 7u, "the knob too: %u", MIXP(2)->chorus);
    /* LOCK keeps what is heard, then only the fader moves it */
    KEYS_CC(7, 50); tap(244, 370); CHECK(MIXP(2)->lock && MIXP(2)->volume == 51u, "LOCK: %u, %s", MIXP(2)->volume, app_message());
    KEYS_CC(7, 110); KEYS_CC(10, 3); CHECK(seq_engine_mix(2, SEQ_MIX_VOLUME) == 0u && seq_engine_mix(2, SEQ_MIX_PAN) == 4u, "the volume stays, pan does not");
    poll(300); check_screen("mixer_lock"); resync();
    cmd(CTL_UP, 100); CHECK(MIXP(2)->volume == 52u, "the fader: %u", MIXP(2)->volume);
    tap(570, 450); tap(570, 450); CHECK(!MIXP(2)->lock, "UNDO: %s", app_message());
    KEYS_CC(7, 110); CHECK(seq_engine_mix(2, SEQ_MIX_VOLUME) == 111u, "the song again");
    /* RESET also when only the song has moved it */
    v = *MIXP(2); v.volume = 101u; v.pan = 65u; v.reverb = 41u; v.chorus = 21u; CHECK(edit_set_part(2, &v, "x"), "set"); app_edited(); poll(30);
    KEYS_CC(7, 9); tap(750, 374); poll(30); CHECK(seq_engine_mix(2, SEQ_MIX_VOLUME) == 0u, "RESET");
    v.volume = 81u; v.pan = 70u; v.chorus = 101u; CHECK(edit_set_part(2, &v, "x"), "set"); app_edited(); poll(30);
#undef KEYS_CC

    /* choose, mute, RESET */
    tap(224, 250); CHECK(!seq_engine_muted(2), "not muted");
    tap(200, 370); CHECK(seq_engine_muted(2), "MUTE"); tap(200, 370); CHECK(!seq_engine_muted(2), "again");
    /* the same buttons as SOLO */
    CHECK(ui_hit(750, 350, &arg) == UI_MIX_OP && arg == 1 && ui_hit(750, 380, &arg) == UI_MIX_OP && arg == 2, "three buttons");
    tap(112, 370); CHECK(seq_engine_muted(1), "MUTE 2");
    tap(750, 350); SAYS("Buttons: SOLO, only the chosen parts play"); CHECK(!seq_engine_any_solo(), "none yet");
    tap(200, 370); SAYS("Solo: 3 Pad"); CHECK(seq_engine_solo(2) && !seq_engine_muted(2) && seq_engine_silent(0), "SOLO");
    ctl(CTL_MUTE_TOGGLE, 0, 1); SAYS("Solo: 2 Lead"); CHECK(seq_engine_solo(1) && seq_engine_muted(1) && !seq_engine_silent(1), "the controller too");
    poll(300); check_screen("mixer_solo"); resync();
    tap(48, 450); poll(300); check_screen("play_solo"); resync();
    tap(136, 290); SAYS("Unmute: 2 Lead, but SOLO is on"); tap(136, 290); CHECK(seq_engine_solo(1) && seq_engine_muted(1), "PLAY has MUTE");
    tap(400, 450); poll(300); check_screen("parts_solo"); resync(); tap(750, 182);
    CHECK(ui_hit(200, 370, &arg) == UI_MIX_MUTE, "MIXER again");
    tap(112, 370); SAYS("Solo off: 2 Lead"); tap(200, 370); SAYS("Solo off: 3 Pad, all play but the muted ones"); CHECK(!seq_engine_silent(0) && seq_engine_silent(1), "as before");
    tap(200, 370); tap(750, 350); SAYS("Buttons: MUTE, solo is off"); CHECK(!seq_engine_any_solo() && seq_engine_muted(1), "the mute has stayed");
    tap(112, 370); SAYS("Unmute: 2 Lead"); tap(224, 250);
    tap(750, 374); CHECK(MIXP(2)->volume == 101u && MIXP(2)->pan == 65u && MIXP(2)->reverb == 41u && MIXP(2)->chorus == 21u, "RESET: %s", app_message());
    tap(570, 450); CHECK(MIXP(2)->volume == 81u && MIXP(2)->pan == 70u, "UNDO of RESET");

    /* keys */
    tap(224, 250);
    cmd(CTL_UP, 100); CHECK(MIXP(2)->volume == 82u, "Up: %u", MIXP(2)->volume);
    cmd(CTL_DOWN, -1000); CHECK(MIXP(2)->volume == 72u, "Shift+Down: %u", MIXP(2)->volume);
    cmd(CTL_PARAM, 1); cmd(CTL_VALUE_DELTA, 100); CHECK(MIXP(2)->pan == 71u, "+ on PAN: %u", MIXP(2)->pan);
    cmd(CTL_RIGHT, 1); cmd(CTL_VALUE_DELTA, -100); CHECK(MIXP(2)->pan == 71u, "the next part");
    /* an empty place does nothing */
    int parts = edit_song()->part_count;
    if (parts % 8) {
        ctl(CTL_PART_BANK_SET, 0, parts / 8);
        int c = parts % 8;
        tap(48 + 88 * c, 250); down(0, 48 + 88 * c, 200); down(0, 48 + 88 * c, 260); up(); tap(750, 374); tap(48 + 88 * c, 370); poll(30);
        check_screen("mixer_empty"); resync();
        ctl(CTL_PART_BANK_SET, 0, 0);
    }
    CHECK(edit_song()->part_count == parts, "no new part");

    /* PLAY: faders and knobs work there too */
    tap(48, 450);
    int pan = MIXP(2)->pan;
    ctl(CTL_KNOB, 2, -3); CHECK(MIXP(2)->pan == pan - 3, "PLAY pan: %u", MIXP(2)->pan);
    ctl(CTL_FADER, 2, 0); ctl(CTL_FADER, 2, 127); CHECK(MIXP(2)->volume == 128u, "PLAY volume: %u", MIXP(2)->volume);
    check_screen("play_faders"); resync();
#undef MIXP
    app_usb_status(0);
}

/* ---- FILES / IMPORT ---- */

static uint8_t midi_bytes[8192];
static uint32_t midi_n;
static void mb(int n, ...) { va_list a; va_start(a, n); while (n--) midi_bytes[midi_n++] = (uint8_t)va_arg(a, int); va_end(a); }

/* 32 bars: Bass on 2 with a change of the sound in bar 17, Drums on 10, 100 BPM; bars 1-8 come again */
static void make_midi(void)
{
    midi_n = 0;
    memcpy(midi_bytes, "MThd\0\0\0\6\0\1\0\2\1\xE0", 14); midi_n = 14;
    for (int t = 0; t < 2; t++) {
        memcpy(midi_bytes + midi_n, "MTrk\0\0\0\0", 8); midi_n += 8;
        uint32_t from = midi_n;
        int ch = t ? 9 : 1;
        if (t == 0) { mb(7, 0, 0xFF, 0x51, 3, 0x09, 0x27, 0xC0); mb(8, 0, 0xFF, 3, 4, 0x42, 0x61, 0x73, 0x73); mb(3, 0, 0xC1, 33); mb(4, 0, 0xB1, 7, 99); }
        for (int b = 0; b < 32; b++) {
            if (t == 0 && b == 16) mb(3, 0, 0xC1, 38);
            mb(4, 0, 0x90 | ch, t ? 36 : b < 16 ? 40 : 45, 100); mb(5, 0x8F, 0x00, 0x80 | ch, t ? 36 : b < 16 ? 40 : 45, 0);
            mb(4, 0, 0xB0 | ch, 1, 0); mb(4, 0, 0xFF, 1, 0);
        }
        mb(4, 0, 0xFF, 0x2F, 0);
        uint32_t len = midi_n - from;
        midi_bytes[from - 1] = (uint8_t)len; midi_bytes[from - 2] = (uint8_t)(len >> 8);
    }
}

/* a bar of set-up, Main A with a bass over Cmaj7, Main B, a fill; the rule of the bass in CASM */
static void make_style(void)
{
    midi_n = 0;
    memcpy(midi_bytes, "MThd\0\0\0\6\0\0\0\1\1\xE0MTrk\0\0\0\0", 22); midi_n = 22;
    mb(8, 0, 0xFF, 6, 4, 'S', 'F', 'F', '1'); mb(3, 0, 0xCA, 38); mb(4, 0, 0xB9, 0, 127); mb(4, 0, 0xBA, 7, 90);
    static const char *const name[4] = { "Main A", "Main B", "Fill In AA", "Ending A" };
    for (int s = 0; s < 4; s++) {
        mb(4, s ? 0 : 0x8F, s ? 0xFF : 0, s ? 6 : 0xFF, s ? (int)strlen(name[s]) : 6);
        if (s == 0) mb(1, (int)strlen(name[s]));
        for (const char *c = name[s]; *c; c++) mb(1, *c);
        mb(8, 0, 0x9A, 36, 100, 0, 0x99, 36, 100); mb(9, 0x8F, 0, 0x8A, 36, 0, 0, 0x89, 36, 0);
    }
    mb(4, 0, 0xFF, 0x2F, 0);
    uint32_t len = midi_n - 22;
    midi_bytes[21] = (uint8_t)len; midi_bytes[20] = (uint8_t)(len >> 8);
    static const uint8_t casm[] = "CASM\0\0\0\x54" "CSEG\0\0\0\x4C" "Sdec\0\0\0\x21" "Main A,Main B,Fill In AA,Ending A"
                                  "Ctab\0\0\0\x1B\x0A" "Bass    \x0A\1\x0F\xFF\3\xFF\xFF\xFF\xFF\0\2\0\3\7\x1C\x3C\2\0";
    memcpy(midi_bytes + midi_n, casm, sizeof casm - 1u); midi_n += (uint32_t)sizeof casm - 1u;
    /* One Touch: strings and, an octave higher, a flute; then a piano */
    static const uint8_t ots[] = "OTSc\0\0\0\x45" "MTrk\0\0\0\x2A" "\0\xC0\x30\0\xB0\7\x50\0\xC1\x49\0\xF0\x09\x43\x73\1\x50\x08\1\0\x7F\xF7\0\xF0\x09\x43\x73\1\x50\x08\1\3\x41\xF7\0\xB1\7\x40\0\xFF\x2F\0"
                                 "MTrk\0\0\0\x0B" "\0\xC0\0\0\xB0\7\x64\0\xFF\x2F\0";
    memcpy(midi_bytes + midi_n, ots, sizeof ots - 1u); midi_n += (uint32_t)sizeof ots - 1u;
}

static void test_import_style(void)
{
    int arg;
    char v[40];
    make_style();
    n_fingers = 0;
    card_state = STORAGE_READY;
    storage_write("ymstyle/Slow Waltz.STY", midi_bytes, midi_n); storage_write("ymstyle/other.S453.sty", midi_bytes, midi_n); storage_write("ymstyle/read me.txt", (const uint8_t *)"no", 2); storage_write("ymstyle/bad.sty", (const uint8_t *)"no music", 8);
    app_init_song(mock_song(10)); run(20); cmd(CTL_STOP, 0); run(20);
    tap(488, 450); tap(570, 250); CHECK(import_count() == 0, "MIDI files"); check_screen("import_none"); resync();
    tap(570, 250); CHECK(import_count() == 3 && !strcmp(import_file(2)->name, "Slow Waltz.STY"), "%d styles", import_count()); check_screen("import_styles"); resync();
    tap(570, 250); poll(10); CHECK(import_count() == 3 && ui_hit(100, 130, &arg) == UI_FILE, "projects"); tap(570, 360); CHECK(strcmp(app_message(), "DELETE is only for projects") != 0, "%s", app_message()); key(0x29, 0); poll(10);
    tap(48, 450); tap(660, 450); poll(10); check_screen("menu_play"); resync(); key(0x29, 0);
    /* what was shown last comes first, also after power-up and with another card; then the other files, then the projects */
    tap(488, 450); tap(570, 250); CHECK(import_count() == 3 && !strcmp(import_folder(), "ymstyle"), "styles at once");
    tap(570, 250); CHECK(import_count() == 0 && !strcmp(import_folder(), "midi"), "MIDI after them"); tap(570, 250); tap(570, 360); CHECK(strcmp(app_message(), "DELETE is only for projects") != 0, "projects");
    tap(570, 250); CHECK(!strcmp(import_folder(), "midi"), "MIDI was the last one"); tap(570, 250);
    app_init_song(mock_song(10)); run(20); cmd(CTL_STOP, 0); run(20);
    tap(488, 450); tap(570, 250); CHECK(import_count() == 3 && !strcmp(import_folder(), "ymstyle"), "after power-up"); tap(750, 450);
    card_state = STORAGE_NO_CARD; poll(300); card_state = STORAGE_READY; poll(300); run(5);
    tap(570, 250); CHECK(!strcmp(import_folder(), "ymstyle"), "the card again");
    /* a file that was touched: the encoder goes to the next one, a press opens it */
    tap(100, 130); enc(1); CHECK(under(&arg) == UI_FILE && arg == 1, "the next one: %d", arg); check_screen("import_enc"); resync();
    enc(5); CHECK(under(&arg) == UI_FILE && arg == 2, "the last one: %d", arg); enc(-1);
    tap(100, 230); enc(-2); CHECK(under(&arg) == UI_FILE && arg == 0, "the first: %d", arg);
    push(); poll(10); SAYS("bad.sty: not a Yamaha style"); CHECK(ui_hit(100, 130, &arg) == UI_FILE, "the list");
    tap(100, 130); poll(10); if (ui_hit(100, 130, &arg) == UI_FILE) tap(100, 130);
    SAYS("bad.sty: not a Yamaha style");
    tap(100, 230); poll(10); if (ui_hit(100, 130, &arg) == UI_FILE) tap(100, 230);
    CHECK(ui_hit(100, 130, &arg) == UI_IMPORT_PART && import_is_style() && import_parts() == 2 && import_problem() == 0, "%d parts", import_parts());
    check_screen("import_style"); resync();
    import_value(IMPORT_SECTIONS, v, sizeof v); CHECK(!strcmp(v, "4"), "%s sections", v);
    CHECK(import_param_now() == IMPORT_OUTPUT, "OUTPUT"); key(0x30, 0); CHECK(import_param_now() == IMPORT_SOUNDS, "no SPLIT"); tap(136, 80); CHECK(import_param_now() == IMPORT_SOUNDS, "nor by touch");
    key(0x57, 0); import_value(IMPORT_SOUNDS, v, sizeof v); CHECK(!strcmp(v, "Yamaha"), "%s", v); key(0x56, 0); import_value(IMPORT_SOUNDS, v, sizeof v); CHECK(!strcmp(v, "GM"), "%s", v);
    tap(750, 130);
    run(30); SAYS("Imported: Slow Waltz, START plays Main A, SAVE makes the file");
    const seq_song_t *g = edit_song();
    CHECK(app_track_count() == 5 && g->section_count == 4 && g->chain_count == 0 && g->sections[0].fill == 3 && g->sections[3].is_fill && g->sections[2].kind == SEQ_TYPE_ENDING, "%u sections", g->section_count);
    int b = !strcmp(g->parts[0].name, "Bass") ? 0 : 1;
    CHECK(g->parts[b].harm.rule == HARM_BASS && g->parts[b].channel == 10 && g->parts[b].program == 38 && g->parts[b].sound_name[0] && g->parts[!b].channel == 9, "bass: %s", g->parts[b].sound_name);
    CHECK(hands_set_state(0) == HANDS_SET_NOW && hands_set_state(1) == HANDS_SET_READY && hands_set_state(2) == HANDS_SET_EMPTY, "One Touch");
    CHECK(hands_at(0)->on && hands_at(0)->part == 3 && hands_at(1)->on && hands_at(1)->part == 4 && hands_at(1)->octave == 1 && g->parts[2].program == 48 && g->parts[3].program == 73 && !strcmp(g->parts[2].name, g->parts[2].sound_name), "R1 %s, R2 %s", g->parts[2].name, g->parts[3].name);
    run(2500); check_screen("import_style_song"); resync();
    tap(48, 450); poll(10); check_screen("import_style_play"); resync(); CHECK(sounds_on(72) == 2, "two voices"); tap(490, 376); CHECK(hands_at(0)->part == 5 && sounds_on(72) == 1, "OTS 2: %s", app_message()); tap(136, 450);
    key(0x16, 0x01); SAYS("Saved: Slow Waltz"); app_init(); run(20); CHECK(edit_song()->section_count == 4 && edit_song()->parts[b].harm.rule == HARM_BASS, "opened again");
    FILE *f = bmp_dir && getenv("STY") ? fopen(getenv("STY"), "rb") : 0;      /* a real one for the pictures */
    if (f) {
        static uint8_t big[400000];
        uint32_t n = (uint32_t)fread(big, 1, sizeof big, f);
        fclose(f);
        storage_write("ymstyle/a real one.sty", big, n);
        tap(488, 450); tap(570, 250); key(0x4A, 0); key(0x28, 0); poll(2500); check_screen("import_real_style"); resync();
        key(0x28, 0); run(20); key(0x4C, 0); run(2500); check_screen("import_real_style_song"); resync();
        tap(400, 450); poll(10); check_screen("import_real_style_parts"); resync();
        storage_remove("ymstyle/a real one.sty");
    }
    storage_remove("ymstyle/Slow Waltz.STY"); storage_remove("ymstyle/other.S453.sty"); storage_remove("ymstyle/read me.txt"); storage_remove("ymstyle/bad.sty"); storage_remove("import.txt"); projects_delete("Slow Waltz"); storage_remove("last.txt");
    card_state = STORAGE_NO_CARD; poll(300);
}

static void test_import(void)
{
    int arg;
    seq_status_t st;
    make_midi();
    n_fingers = 0;
    card_state = STORAGE_READY;
    storage_write("midi/Zebra.MID", midi_bytes, midi_n); storage_write("midi/my song.mid", midi_bytes, midi_n); storage_write("midi/._my song.mid", midi_bytes, 9); storage_write("midi/text.mid", (const uint8_t *)"no music", 8);
    app_init_song(mock_song(10)); run(20); cmd(CTL_STOP, 0); run(20);
    /* the list */
    tap(488, 450); tap(570, 250); check_screen("import_files"); resync();
    CHECK(import_count() == 3 && !strcmp(import_file(0)->name, "my song.mid") && !strcmp(import_file(2)->name, "Zebra.MID"), "%d files", import_count());
    tap(100, 180); tap(100, 180); SAYS("text.mid: not a MIDI file"); CHECK(ui_hit(100, 130, &arg) == UI_FILE, "still the list");
    tap(570, 360); SAYS("DELETE is only for projects");
    key(0x29, 0); poll(10); tap(100, 130); poll(10); CHECK(storage_exists("midi/my song.mid"), "Esc: the projects");
    tap(660, 450); tap(100, 200); poll(10);                                        /* MENU: Import is not there, only on PLAY and FILES */
    key(0x29, 0); tap(48, 450); tap(660, 450); tap(100, 190); poll(10); CHECK(ui_hit(100, 130, &arg) == UI_FILE, "MENU: Import a MIDI file");
    tap(100, 130); poll(10); if (ui_hit(100, 130, &arg) == UI_FILE) tap(100, 130);
    CHECK(ui_hit(100, 130, &arg) == UI_IMPORT_PART && import_parts() == 2 && import_taken() == 2, "the file: %d parts", import_parts());
    check_screen("import"); resync();
    /* fields and parts */
    char v[40];
    import_value(IMPORT_SECTIONS, v, sizeof v); CHECK(!strcmp(v, "2"), "%s sections", v);
    import_value(IMPORT_TEMPO, v, sizeof v); CHECK(!strcmp(v, "100.00"), "tempo %s", v);
    hold(136, 80, 700); up(); poll(10); check_screen("import_split"); resync(); tap(500, 80); poll(10);
    import_value(IMPORT_SPLIT, v, sizeof v); CHECK(!strcmp(v, "markers") && import_problem() != 0, "split %s", v);
    check_screen("import_error"); resync(); tap(750, 130); SAYS("IMPORT: no markers in this file");
    key(0x57, 0); key(0x57, 0); poll(10); CHECK(import_problem() == 0, "+: %s", import_problem() ? import_problem() : "");
    tap(750, 260); CHECK(import_taken() == 0 && import_problem() != 0, "NONE"); tap(750, 200); CHECK(import_taken() == 2, "ALL");
    tap(130, 130); CHECK(import_taken() == 1, "Drums left out"); tap(130, 130);
    key(0x4F, 0); key(0x4F, 0); key(0x4C, 0); poll(10); CHECK(import_taken() == 1, "Delete leaves it out"); key(0x49, 0); CHECK(import_taken() == 2, "Insert takes it");
    hold(136, 80, 700); up(); poll(10); tap(100, 80); poll(10);                    /* auto */
    /* it asks when something would be lost, then the song is there */
    int parts = app_track_count();                                 /* the tap on the list may have opened a project */
    cmd(CTL_TEMPO_DELTA, 700); key(0x2C, 0); run(20);
    tap(750, 130); check_screen("import_ask"); resync(); key(0x28, 0); key(0x29, 0); run(20); CHECK(app_track_count() == parts && parts != 2, "not without Delete: %d, %s", app_track_count(), app_message());
    CHECK(ui_hit(100, 130, &arg) == UI_IMPORT_PART, "back in the file");
    tap(750, 130); key(0x4C, 0); run(30); SAYS("Imported: my song, START plays it, SAVE makes the file");
    const seq_song_t *g = edit_song();
    CHECK(app_track_count() == 2 && g->section_count == 2 && g->chain_count == 2 && g->chain[0].repeats == 2 && g->init_count == 1 && app_tempo() == 10000, "the song: %u sections, %u steps", g->section_count, g->chain_count);
    CHECK(!strcmp(g->parts[0].sound_name, "Finger Bass") || strstr(g->parts[0].sound_name, "Bass"), "the sound: %s", g->parts[0].sound_name);
    CHECK(g->inits[0].sound_name[0] && g->parts[0].volume == 100 && g->parts[1].channel == 9, "%s", g->inits[0].sound_name);
    CHECK(ui_hit(100, 130, &arg) == UI_CHAIN_STEP, "CHAIN is open"); run(2500); check_screen("import_song"); resync();
    seq_engine_status(&st); CHECK(!st.running, "it waits");
    key(0x2C, 0); run(200); seq_engine_status(&st); CHECK(st.running && st.chain && st.chain_step == 0, "START plays the chain");
    ticks(16 * 1920); run(20); seq_engine_status(&st); CHECK(st.chain && st.chain_step == 1 && st.section == 1, "step 2");
    ticks(16 * 1920); run(20); seq_engine_status(&st); CHECK(!st.running, "and ends");
    key(0x16, 0x01); SAYS("Saved: my song"); CHECK(projects_find("my song") >= 0, "it is a project");
    app_init(); run(20); SAYS("Opened: my song"); CHECK(edit_song()->chain_count == 2 && edit_song()->init_count == 1, "opened again");
    /* the card is taken out while the file is open: it is in memory */
    tap(488, 450); tap(570, 250); tap(100, 130); poll(10); if (ui_hit(100, 130, &arg) == UI_FILE) tap(100, 130);
    CHECK(ui_hit(100, 130, &arg) == UI_IMPORT_PART, "open");
    card_state = STORAGE_NO_CARD; poll(300); tap(750, 130); run(30); SAYS("Imported: my song 01, START plays it, SAVE makes the file");
    tap(488, 450); tap(570, 250); SAYS("IMPORT: no card");
    /* a real one for the pictures */
    FILE *f = bmp_dir ? fopen("C:/Windows/Media/onestop.mid", "rb") : 0;
    if (f) {
        static uint8_t big[200000];
        uint32_t n = (uint32_t)fread(big, 1, sizeof big, f);
        fclose(f);
        card_state = STORAGE_READY; storage_write("midi/a real one.mid", big, n); poll(300);
        tap(488, 450); tap(570, 250); key(0x4A, 0); key(0x28, 0); poll(2500); check_screen("import_real"); resync();
        key(0x28, 0); run(20); key(0x4C, 0); run(2500); check_screen("import_real_song"); resync();
        tap(400, 450); poll(10); check_screen("import_real_parts"); resync();
        storage_remove("midi/a real one.mid");
    }
    card_state = STORAGE_READY; poll(300);
    storage_remove("midi/Zebra.MID"); storage_remove("midi/my song.mid"); storage_remove("midi/._my song.mid"); storage_remove("midi/text.mid"); projects_delete("my song"); storage_remove("last.txt");
    card_state = STORAGE_NO_CARD; poll(300);
}

/* ---- folders in FILES ---- */

static const char *row_name(int i) { const projects_entry_t *e = projects_entry(i); return e ? e->name : "-"; }
static const char *last_text(void)
{
    static char t[STORAGE_PATH_BYTES];
    int32_t n = storage_read("last.txt", (uint8_t *)t, sizeof t - 1u);
    t[n > 0 ? n : 0] = 0;
    return t;
}

static void test_folders(void)
{
    static uint8_t a[PROJECT_MAX_FILE], b[PROJECT_MAX_FILE];
    make_midi();
    n_fingers = 0;
    card_state = STORAGE_READY;
    storage_remove("last.txt");
    app_init_song(mock_song(10)); run(20); cmd(CTL_STOP, 0); run(20);
    while (projects_list() > 0) projects_delete(row_name(0));
    strcpy(made[0], "projects/Jazz"); strcpy(made[1], "projects/ballads"); strcpy(made[2], "projects/Jazz/Slow"); strcpy(made[3], "projects/.hidden");
    key(0x16, 0x01); tap(488, 450); tap(570, 190); type_name("Bossa"); SAYS("Saved: Bossa"); key(0x16, 0x01);
    projects_delete("Bossa 01"); tap(48, 450);
    CHECK(!strcmp(last_text(), "Bossa"), "last: %s", last_text());

    /* folders come first; a tap chooses, another one opens */
    tap(488, 450); run(5);
    CHECK(projects_list() == 3 && !strcmp(row_name(0), "ballads") && !strcmp(row_name(1), "Jazz") && !strcmp(row_name(2), "Bossa"), "%s %s %s", row_name(0), row_name(1), row_name(2));
    tap(100, 180); check_screen("folders-root"); resync();
    tap(570, 306); SAYS("RENAME is only for projects"); tap(660, 306); SAYS("COPY is only for projects"); tap(570, 360); SAYS("DELETE is only for projects");
    CHECK(!strcmp(projects_folder(), "projects"), "still there");
    tap(100, 180); CHECK(!strcmp(projects_folder(), "projects/Jazz") && projects_count() == 2 && !strcmp(row_name(0), "..") && !strcmp(row_name(1), "Slow"), "in %s", projects_folder());
    key(0x51, 0); key(0x28, 0); run(5); CHECK(!strcmp(projects_folder(), "projects/Jazz/Slow") && projects_count() == 1, "Enter: %s", projects_folder());
    check_screen("folders-empty"); resync();

    /* SAVE stays with the file it has, SAVE AS makes one here */
    key(0x16, 0x01); SAYS("Saved: Bossa"); CHECK(!strcmp(projects_folder(), "projects/Jazz/Slow") && !storage_exists("projects/Jazz/Slow/Bossa.sq7"), "SAVE: %s", projects_folder());
    tap(570, 190); check_screen("folders-save-as"); resync(); type_name("Bossa"); SAYS("Saved: Jazz/Slow/Bossa");
    CHECK(storage_exists("projects/Jazz/Slow/Bossa.sq7") && storage_exists("projects/Bossa.sq7") && !strcmp(last_text(), "Jazz/Slow/Bossa"), "two of one name; last: %s", last_text());
    check_screen("folders-deep"); resync();
    int32_t n = storage_read("projects/Bossa.sq7", a, sizeof a);
    cmd(CTL_TEMPO_DELTA, 500);

    /* Esc and ".." go up to the folder one was in */
    key(0x29, 0); run(5); CHECK(!strcmp(projects_folder(), "projects/Jazz") && !strcmp(row_name(1), "Slow"), "Esc: %s", projects_folder());
    key(0x28, 0); run(5); CHECK(!strcmp(projects_folder(), "projects/Jazz/Slow"), "Slow was chosen: %s", projects_folder());
    tap(100, 130); tap(100, 130); if (!strcmp(projects_folder(), "projects/Jazz/Slow")) tap(100, 130);
    CHECK(strcmp(projects_folder(), "projects/Jazz/Slow") != 0, "..: %s", projects_folder());
    while (strchr(projects_folder(), '/')) { key(0x29, 0); run(5); }
    int arg; CHECK(ui_hit(100, 130, &arg) == UI_FILE, "still FILES");

    /* the open one is saved in its folder, the other of this name stays as it was */
    key(0x16, 0x01); SAYS("Saved: Jazz/Slow/Bossa");
    CHECK(!strcmp(projects_folder(), "projects") && storage_read("projects/Bossa.sq7", b, sizeof b) == n && !memcmp(a, b, (size_t)n), "the other one is untouched");
    CHECK(storage_exists("projects/Jazz/Slow/Bossa.bak"), "with a backup");
    tap(100, 230); tap(100, 230); check_screen("folders-other"); resync();
    while (projects_folder()[8]) { key(0x29, 0); run(5); }

    /* power-up: the last project and its folder, also after a save that was cut */
    projects_set_last("projects/Jazz/Slow", "Bossa");
    CHECK(storage_rename("projects/Jazz/Slow/Bossa.sq7", "projects/Jazz/Slow/Bossa.tmp"), "cut");
    app_init(); run(20); SAYS("Opened: Bossa"); CHECK(!strcmp(projects_folder(), "projects/Jazz/Slow") && storage_exists("projects/Jazz/Slow/Bossa.sq7") && !storage_exists("projects/Jazz/Slow/Bossa.tmp"), "in %s", projects_folder());
    tap(488, 450); run(5); tap(570, 306); if (typing_on()) { type_name("Tune"); SAYS("Renamed: Tune"); } else CHECK(false, "RENAME: %s", app_message());
    CHECK(!strcmp(last_text(), "Jazz/Slow/Tune") && storage_exists("projects/Bossa.sq7"), "last: %s", last_text());
    key(0x16, 0x01); SAYS("Saved: Jazz/Slow/Tune");

    /* the folder is gone: back to the first one, and SAVE does not touch a file of the same name */
    CHECK(storage_rename("projects/Jazz/Slow/Tune.sq7", "projects/Tune.sq7") && storage_remove("projects/Jazz/Slow/Tune.bak"), "moved");
    made[0][0] = made[2][0] = 0;
    card_state = STORAGE_NO_CARD; poll(300); card_state = STORAGE_READY; poll(300); run(5);
    CHECK(!strcmp(projects_folder(), "projects"), "back in %s", projects_folder());
    key(0x16, 0x01); SAYS("Saved: Tune 01"); CHECK(!strcmp(last_text(), "Tune 01"), "last: %s", last_text());
    projects_set_last("projects/Gone", "Tune");
    app_init(); run(20); SAYS("Tune: cannot read the file"); CHECK(!seq_engine_running(), "the demo waits for PLAY"); cmd(CTL_START, 0); run(5); CHECK(seq_engine_running(), "and plays"); cmd(CTL_STOP, 0); run(5); CHECK(!strcmp(projects_folder(), "projects"), "in %s", projects_folder());

    /* MIDI files and styles have their own folders */
    storage_write("midi/Pop/one.mid", midi_bytes, midi_n); storage_write("midi/two.mid", midi_bytes, midi_n); storage_write("midi/Pop/Old/three.mid", midi_bytes, midi_n);
    cmd(CTL_STOP, 0); run(20);
    tap(488, 450); tap(570, 250); run(5); CHECK(import_count() == 2 && import_file(0)->folder && !strcmp(import_file(1)->name, "two.mid"), "%d rows", import_count());
    tap(100, 130); run(5); if (!strcmp(import_folder(), "midi")) tap(100, 130);
    CHECK(!strcmp(import_folder(), "midi/Pop") && import_count() == 3 && !strcmp(import_file(1)->name, "Old") && !strcmp(import_file(2)->name, "one.mid"), "in %s", import_folder());
    check_screen("folders-midi"); resync();
    tap(100, 230); tap(100, 230); run(5); CHECK(ui_hit(100, 130, &arg) == UI_IMPORT_PART && import_parts() == 2, "the file: %s", app_message());
    key(0x29, 0); run(5); CHECK(!strcmp(import_folder(), "midi/Pop") && ui_hit(100, 130, &arg) == UI_FILE, "back in the folder");
    tap(570, 250); run(5); CHECK(!strcmp(import_folder(), "ymstyle"), "styles: %s", import_folder());
    tap(570, 250); tap(570, 250); tap(570, 250); run(5); CHECK(!strcmp(import_folder(), "midi/Pop"), "MIDI again: %s", import_folder());
    key(0x29, 0); run(5); CHECK(!strcmp(import_folder(), "midi"), "Esc: %s", import_folder());
    key(0x29, 0); run(5); check_screen("folders-back"); resync(); CHECK(!strcmp(projects_folder(), "projects"), "the projects");

    /* a path that is too long */
    char deep[STORAGE_FOLDER_BYTES] = "projects", name[60];
    memset(name, 'x', 59); name[59] = 0;
    CHECK(folder_enter(deep, name) && folder_enter(deep, name) && !folder_enter(deep, name) && strlen(deep) == 128, "%d", (int)strlen(deep));

    storage_remove("midi/Pop/one.mid"); storage_remove("midi/two.mid"); storage_remove("midi/Pop/Old/three.mid");
    memset(made, 0, sizeof made);
    projects_go("projects");
    projects_delete("Tune"); projects_delete("Tune 01"); projects_delete("Bossa"); storage_remove("last.txt");
    card_state = STORAGE_NO_CARD; poll(300);
}

/* ---- the picture at start, SYSTEM / INFO ---- */

void board_info(board_info_t *i)
{
    i->board = "STM32H7S78-DK"; i->cpu = "STM32H7S7"; i->cpu_mhz = 600; i->usb_devices = 3; i->usb_mv = 5080;
}

static uint16_t splash_picture[BOARD_FB_W * BOARD_FB_H];
static bool splash_on(void) { return diff(front, splash_picture) < 0; }

static void test_splash(void)
{
    int arg;
    memset(splash_picture, 0x55, sizeof splash_picture);
    splash_draw(splash_picture);
    uint32_t white = 0, unset = 0;
    for (int i = 0; i < 800 * 480; i++) { white += splash_picture[i] == 0xFFFF; unset += splash_picture[i] == 0x5555; }
    CHECK(unset == 0 && white > 20000 && splash_picture[0] == SPLASH_BG && splash_picture[800 * 480 - 1] == SPLASH_BG, "the picture fills the screen: %u white, %u not drawn", white, unset);

    /* it is there before the project is, stays 2.5 s and the message comes after it */
    card_state = STORAGE_NO_CARD; n_fingers = 0;
    app_splash(); CHECK(splash_on(), "shown at once"); save("splash", front);
    app_init_song(mock_song(10)); app_say("Opened: test");
    run(2400); CHECK(splash_on(), "still there"); CHECK(seq_engine_running(), "the music does not wait");
    run(200); CHECK(!splash_on(), "gone"); SAYS("Opened: test"); check_screen("after_splash");
    run(1700); SAYS("Opened: test");
    /* the display is not ready at first */
    fb_busy = true; app_splash(); fb_busy = false; poll(10); CHECK(splash_on(), "shown later");
    /* a finger ends it and does nothing else */
    bool plays = seq_engine_running();
    down(0, 40, 20); poll(10); CHECK(!splash_on() && seq_engine_running() == plays, "a finger ends it");
    poll(700); up(); poll(10); CHECK(seq_engine_running() == plays, "and is not a tap");
    tap(40, 20); run(20); CHECK(seq_engine_running() != plays, "the next one is");
    /* so do the button of the encoder and its turning */
    app_splash(); enc_down = true; poll(10); poll(700); enc_down = false; poll(10);
    CHECK(!splash_on() && ui_hit(100, 290, &arg) == UI_PART, "the encoder ends it, no menu");
    /* a key that plays does its work, one for a screen does not */
    app_splash(); plays = seq_engine_running(); key(0x2C, 0); run(20); CHECK(!splash_on() && seq_engine_running() != plays, "Space");
    uint16_t t = app_tempo(); app_splash(); key(0x52, 0); poll(10); CHECK(!splash_on() && app_tempo() == t, "Up");
    button = true; plays = seq_engine_running(); app_splash(); run(60); button = false; run(60);
    CHECK(!splash_on() && seq_engine_running() != plays, "USER");
}

/* PLAY with more than 16 sections */
static void test_sixteen(void)
{
    seq_status_t st;
    int arg;
    app_init_song(mock_song(10)); run(20); cmd(CTL_STOP, 0); run(20);
    tap(136, 450); sections_select(0);
    while (seq_slot_count(edit_song()) < 20) { uint8_t was = edit_song()->section_count; key(0x10, 0); key(0x28, 0); run(3); if (edit_song()->section_count == was) break; }
    uint8_t chosen, part;
    CHECK(seq_slot_count(edit_song()) == 20, "%u sections: %s", seq_slot_count(edit_song()), app_message());
    tap(48, 450); cmd(CTL_SECTION, 0); run(2500); check_screen("s0-play"); resync();
    CHECK(ui_hit(400, 240, &arg) == UI_SECTION && arg == 12, "the second row");
    tap(400, 240); run(20); seq_engine_status(&st); CHECK(st.section == seq_slot_section(edit_song(), 12), "section 13: %u", st.section);
    cmd(CTL_SECTION, 1); run(20); seq_engine_status(&st); CHECK(st.section == seq_slot_section(edit_song(), 9), "the keys follow the row: %u", st.section);
    tap(750, 230); SAYS("Sections 17–24"); tap(750, 230); SAYS("Sections 25–32 are empty"); run(2500); check_screen("s1-play-17"); resync();
    tap(300, 170); run(20); seq_engine_status(&st); CHECK(st.section == seq_slot_section(edit_song(), 19), "section 20: %u", st.section);
    hold(300, 170, 700); up(); poll(10); sections_selected(&chosen, &part); CHECK(ui_hit(750, 160, &arg) == UI_CELL && chosen == seq_slot_section(edit_song(), 19), "hold: SECTIONS with it"); tap(48, 450);
    hold(750, 170, 700); up(); SAYS("Sections 1–8"); tap(750, 170); SAYS("Sections 17–24"); tap(750, 170); SAYS("Sections 1–8");
    app_init_song(mock_song(10)); run(20);
}

static void test_intro(void)
{
    seq_status_t st;
    int arg;
    char b[64];
    n_fingers = 0;
    app_usb_status(APP_USB_VBUS | APP_USB_KBD);
    app_init_song(mock_song(10)); run(20); cmd(CTL_STOP, 0); run(20);
    tap(136, 450); sections_select(0);
    /* TYPE and NEXT from their lists */
    hold(48 + 88 * UI_P_TYPE, 80, 700); up(); poll(10); check_screen("in0-type"); resync(); key(0x4F, 0); key(0x28, 0); poll(10);
    CHECK(SEC(0)->kind == SEQ_TYPE_INTRO, "%s", app_message()); snprintf(b, sizeof b, "Intro: intro, once, then %s", seq_section_name(edit_song(), seq_section_next(edit_song(), 0))); SAYS(b);
    hold(48 + 88 * UI_P_FILL, 80, 700); up(); poll(10); CHECK(ui_hit(100, 80, &arg) == UI_MENU_ITEM, "NEXT"); check_screen("in1-next"); resync(); key(0x51, 0); key(0x28, 0); poll(10);
    CHECK(SEC(0)->next == 2, "%s", app_message()); SAYS("After Intro: Chorus");
    ctl(CTL_KNOB, UI_P_FILL, -4); CHECK(SEC(0)->next == 1, "knob: %s", app_message()); ctl(CTL_KNOB, UI_P_FILL, -4); CHECK(SEC(0)->next == SEQ_NONE, "%s", app_message()); ctl(CTL_KNOB, UI_P_FILL, 4); run(3000);
    sections_select(5); ctl(CTL_KNOB, UI_P_TYPE, 8); CHECK(SEC(5)->kind == SEQ_TYPE_ENDING, "%s", app_message()); SAYS("Outro: ending, once, then stop"); ctl(CTL_KNOB, UI_P_TYPE, 4); CHECK(SEC(5)->is_fill && SEC(5)->kind == 0, "%s", app_message()); ctl(CTL_KNOB, UI_P_TYPE, -4); CHECK(SEC(5)->kind == SEQ_TYPE_ENDING, "back");
    sections_select(0); poll(2500); check_screen("in2-sections"); resync();
    /* they play */
    tap(48, 450); cmd(CTL_SECTION, 0); cmd(CTL_START, 0); run(200); poll(2500); check_screen("in3-play"); resync();
    seq_engine_status(&st); CHECK(st.running && st.section == 0, "the intro");
    uint32_t len = st.section_len;
    while (seq_engine_status(&st), st.section == 0 && seq_engine_position() < 2 * len) run(1);
    CHECK(st.running && !st.in_fill && st.section == 1 && seq_engine_position() <= len + 5, "then Verse without its fill");
    cmd(CTL_SECTION, 5); while (seq_engine_status(&st), st.running && st.section != 5) run(1);
    run(50); poll(2500); check_screen("in4-ending"); resync();
    for (uint32_t i = 0; i < 100000 && seq_engine_running(); i++) run(1);
    seq_engine_status(&st); CHECK(!st.running && st.section == 1, "it stopped, next time Verse: %u", st.section);
    app_init_song(mock_song(10)); run(20);
}

/* PLAY / STOP in the corner: the chain in SONG, sections elsewhere */
static void test_transport(void)
{
    static const int views[4] = { 130, 180, 226, 274 };
    seq_status_t st;
    int arg;
    n_fingers = 0;
    app_usb_status(APP_USB_VBUS | APP_USB_KBD);
    app_init_song(mock_song(10)); run(20); cmd(CTL_STOP, 0); run(20);
    CHECK(edit_chain_insert(0, 0, 1) && edit_chain_insert(1, 1, 2) && edit_chain_insert(2, 3, 1), "a chain"); app_edited(); run(5);
    for (int v = 0; v < 4; v++) {
        tap(312, 450); tap(750, views[v]); song_select(1); run(5);
        CHECK(ui_hit(750, 322, &arg) == UI_NONE && ui_hit(750, 370, &arg) == UI_SONG_OP, "no START in view %d", v);
        tap(46, 26); SAYS("Play: CHAIN from step 2 Verse"); run(20); seq_engine_status(&st); CHECK(st.running && st.chain && st.chain_step == 1, "view %d: the chain", v);
        if (v == 0) { poll(2500); check_screen("tr-song"); resync(); }
        tap(46, 26); SAYS("Stop"); run(20); seq_engine_status(&st); CHECK(!st.running && !st.chain, "view %d: stopped", v);
        key(0x2C, 0); run(20); seq_engine_status(&st); CHECK(st.running && st.chain, "Space"); key(0x2C, 0); run(20);
        cmd(CTL_START, 0); run(20); seq_engine_status(&st); CHECK(st.running && st.chain, "Start of a controller"); cmd(CTL_STOP, 0); run(20);
    }
    static const int tabs[] = { 48, 136, 224, 400, 488 };
    for (int t = 0; t < 5; t++) {
        tap(312, 450); song_select(2); seq_engine_chain(2); run(5);        /* chosen, not played */
        tap(tabs[t], 450); run(5); tap(46, 26); run(20); seq_engine_status(&st);
        CHECK(st.running && !st.chain && st.section == 3, "tab %d: sections, %d %d", t, st.chain, st.section);
        tap(46, 26); run(20); seq_engine_status(&st); CHECK(!st.running, "stopped");
    }
    /* a section plays: the button stops it also in SONG; Start of a controller goes over to the chain */
    tap(48, 450); tap(46, 26); run(20); tap(312, 450); tap(46, 26); run(20); seq_engine_status(&st); CHECK(!st.running, "it stops in SONG");
    tap(48, 450); tap(46, 26); run(20); tap(312, 450); song_select(1); cmd(CTL_START, 0); SAYS("CHAIN: step 2 Verse comes next"); cmd(CTL_STOP, 0); run(20);
    app_init_song(mock_song(10)); run(20);
}

static void test_info_screen(void)
{
    int arg;
    card_state = STORAGE_READY; n_fingers = 0;
    app_init_song(mock_song(10)); run(20);
    CHECK(strlen(version_built()) == 16 && version_built()[4] == '-' && version_built()[13] == ':' && !memcmp(version_built(), "20", 2), "built %s", version_built());
    tap(488, 450); tap(750, 380); check_screen("info");
    CHECK(ui_hit(750, 380, &arg) == UI_VIEW && arg == 5 && ui_hit(100, 130, &arg) == UI_NONE && ui_hit(500, 380, &arg) == UI_NONE, "the zones");
    /* the clock goes on, only its cell is drawn */
    ui_invalidate(); poll(1000); poll(1000); poll(1000); max_px = 0; poll(1000); poll(10); CHECK(max_px > 0 && max_px < 60000, "%u pixels a second", max_px);
    uint16_t t = app_tempo(); key(0x52, 0); key(0x28, 0); key(0x4C, 0); poll(10);
    CHECK(app_tempo() == t && ui_hit(750, 380, &arg) == UI_VIEW && ui_hit(100, 130, &arg) == UI_NONE, "arrows, Enter, Delete: nothing");
    key(0x29, 0); poll(10); CHECK(ui_hit(100, 130, &arg) == UI_FILE, "Esc: FILES");
    tap(750, 380); tap(750, 280); CHECK(ui_hit(48, 130, &arg) == UI_MAP, "to another view");
    tap(750, 380); tap(48, 450); CHECK(ui_hit(100, 290, &arg) == UI_PART, "PLAY");
    app_audio_status(false); card_state = STORAGE_NO_CARD; poll(300);
    tap(488, 450); tap(750, 380); check_screen("info_errors"); app_audio_status(true);
}

int main(int argc, char **argv)
{
    if (argc == 3 && strcmp(argv[1], "--bmp") == 0) bmp_dir = argv[2];
    test_screens();
    test_commands();
    test_zones();
    test_touch();
    test_projects();
    test_sections();
    test_part_screen();
    test_init_screen();
    test_card_lists();
    test_pattern_screen();
    test_pattern_notes();
    test_new_part();
    test_steps();
    test_job_screen();
    test_play_fx_screen();
    test_list_screen();
    test_punch_screen();
    test_step_record();
    test_select_notes();
    test_chain_screen();
    test_chain_bar();
    test_tracks_screen();
    test_control_screen();
    test_encoder();
    test_shortcuts();
    test_mapping_screen();
    test_usb_out();
    test_devices_screen();
    test_names();
    test_mixer();
    test_hands();
    test_one_touch();
    test_metronome();
    test_inputs();
    test_harms();
    test_chords();
    test_import();
    test_folders();
    test_import_style();
    test_splash();
    test_transport();
    test_intro();
    test_sixteen();
    test_info_screen();
    card_state = STORAGE_NO_CARD;
    app_init();                             /* the built-in demo */
    run(500);
    check_screen("demo");
    printf(failures ? "%d FAILURE(S)\n" : "ALL UI TESTS PASSED\n", failures);
    return failures ? 1 : 0;
}
