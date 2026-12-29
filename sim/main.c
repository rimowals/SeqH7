/*
 * sim/main.c - SeqH7 simulator for Windows.
 *
 * A window that stands in for the STM32H7S78-DK:
 *   - LCD 800x480 (RGB565 frame buffer drawn by app/),
 *   - LEDs LD1..LD4 and the USER button,
 *   - MIDI OUT to any Windows port (GS Wavetable, loopMIDI, USB interface)
 *     or "none", plus a monitor of everything sent.
 * A time-critical thread plays the role of TIM2 and calls seq_engine_tick()
 * on absolute deadlines. app/ and core/ are the same files as on the board.
 *
 * Instrument definitions: every Cakewalk/SONAR .ins file found in the
 * folder "instruments" (next to seqsim.exe, or in the repository root) is
 * loaded with core/src/ins.c - the same reader the board will use. Pick a
 * definition for the port (and separately for channel 10) in the menu; the
 * choice is remembered per port in seqsim.ini. The monitor then shows patch,
 * drum note and controller names.
 *
 * Keys: the same map as a USB keyboard on the board (core/src/ctl_map.c).
 *       The mouse on the LCD is a finger on the touch panel.
 *       Backspace = clear the MIDI monitor. The USER button: mouse.
 * The "device" click plays on the PC sound card (on the board: codec + headset jack).
 * OUT-A and OUT-B both go to the selected Windows port.
 * A Korg nanoKONTROL / nanoKONTROL2 plugged into the PC is found by its name
 * (checked every second) and works as on the board.
 * Command line: seqsim [--port N]      MIDI OUT port, -1 = none
 *                      [--in NAME]     MIDI IN whose name contains NAME, instead of nanoKONTROL
 *                      [--keys NAME]   MIDI IN that plays notes (a keyboard, loopMIDI), also in the menu
 *                      [--nk1|--nk2]   show the controller as connected and use that map
 *                      [--mock N]      test song like the UX mockups, N sections
 *                      [--card DIR]    folder that plays the memory card (default: sdcard next to the program)
 *                      [--no-card]     empty card slot
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mmsystem.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#include "seq_config.h"
#include "seq_engine.h"
#include "seq_port.h"
#include "midi_out.h"
#include "board.h"
#include "app.h"
#include "usb_in.h"
#include "ctl_map.h"
#include "ins.h"
#include "mock_song.h"
#include "storage_win.h"
#include "devices.h"
#include "typing.h"
#include "usb_out.h"

/* ---- layout ----------------------------------------------------------------- */

#define LCD_X     16
#define LCD_Y     16
#define PANEL_X   (LCD_X + (int)BOARD_FB_W + 20)
#define PANEL_W   320
#define WIN_W     (PANEL_X + PANEL_W + 16)
#define WIN_H     (LCD_Y + (int)BOARD_FB_H + 16)

#define ID_PORT_BASE  1000          /* menu: 1000 = none, 1001+N = port N */
#define ID_DEF_ALL    2000          /* menu: 2000 = none, 2001+K = instrument K */
#define ID_DEF_CH10   6000
#define ID_RELOAD     9000
#define ID_KEYS_BASE  9100          /* menu: 9100 = none, 9101+N = MIDI IN N */
#define TIMER_ID      1
#define TIMER_MIDI_IN 2

/* ---- board.h implementation ----------------------------------------------- */

static uint16_t      fb[BOARD_FB_W * BOARD_FB_H];
static volatile bool led_state[BOARD_LED_COUNT];
static volatile bool button_down;           /* space key or mouse */
static HWND          main_wnd;
static volatile bool fb_dirty;

void board_led(uint8_t idx, bool on)
{
    if (idx < BOARD_LED_COUNT) led_state[idx] = on;
}

bool      board_button(void)   { return button_down; }
void     *board_memory(uint32_t n)
{
    static void *mem;
    if (!mem) mem = calloc(1, n);
    return mem;
}
static int  wheel;                          /* the mouse wheel is the encoder, its button too */
static bool wheel_down;
int board_encoder(bool *pressed)
{
    int d = wheel / WHEEL_DELTA;
    wheel -= d * WHEEL_DELTA;
    *pressed = wheel_down;
    return d;
}
void      board_info(board_info_t *i)
{
    i->board = "Windows simulator";
    i->cpu = "PC";
    i->cpu_mhz = 0;
    i->usb_devices = -1;
    i->usb_mv = 0;
}
uint32_t  board_millis(void)   { return (uint32_t)GetTickCount64(); }
uint16_t *board_fb(void)       { return fb; }
void      board_fb_flush(void) { fb_dirty = true; }

static bool finger_down;                    /* left mouse button on the LCD = one finger */
static int  finger_x, finger_y;
int board_touch(board_touch_t t[BOARD_TOUCH_MAX])
{
    if (!finger_down) return 0;
    t[0].id = 0;
    t[0].x = (int16_t)finger_x;
    t[0].y = (int16_t)finger_y;
    return 1;
}

static void finger_at(LPARAM lp)            /* outside the LCD: its nearest edge */
{
    int x = (short)LOWORD(lp) - LCD_X, y = (short)HIWORD(lp) - LCD_Y;
    finger_x = x < 0 ? 0 : x >= (int)BOARD_FB_W ? (int)BOARD_FB_W - 1 : x;
    finger_y = y < 0 ? 0 : y >= (int)BOARD_FB_H ? (int)BOARD_FB_H - 1 : y;
}

/* ---- instrument definitions (.ins) ------------------------------------------- */

static unsigned char ins_mem[8u << 20];     /* on the board this goes to PSRAM */
static ins_db_t      ins_db;
static char          ins_dir[MAX_PATH];
static unsigned      ins_files;
static volatile LONG def_all = INS_NONE;    /* instrument for channels 1-16 */
static volatile LONG def_ch10 = INS_NONE;   /* override for channel 10 */
static char          ini_path[MAX_PATH];

static bool dir_exists(const char *d)
{
    DWORD a = GetFileAttributesA(d);
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}

static void load_instruments(void)
{
    char exe[MAX_PATH], base[MAX_PATH], try_dir[MAX_PATH];
    static const char *rel[] = { "instruments", "..\\instruments", "..\\..\\instruments",
                                 "..\\..\\..\\instruments" };
    GetModuleFileNameA(NULL, exe, MAX_PATH);
    strcpy(base, exe);
    char *slash = strrchr(base, '\\');
    if (slash) slash[1] = 0;
    snprintf(ini_path, sizeof ini_path, "%sseqsim.ini", base);

    ins_dir[0] = 0;
    for (unsigned i = 0; i < sizeof rel / sizeof rel[0]; i++) {
        snprintf(try_dir, sizeof try_dir, "%s%s", base, rel[i]);
        if (dir_exists(try_dir)) { GetFullPathNameA(try_dir, MAX_PATH, ins_dir, NULL); break; }
    }

    ins_db_init_auto(&ins_db, ins_mem, sizeof ins_mem);
    ins_files = 0;
    if (!ins_dir[0]) return;

    char pattern[MAX_PATH];
    snprintf(pattern, sizeof pattern, "%s\\*.ins", ins_dir);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        char path[MAX_PATH];
        snprintf(path, sizeof path, "%s\\%s", ins_dir, fd.cFileName);
        FILE *f = fopen(path, "rb");
        if (!f) continue;
        ins_parser_t prs_ins;               /* streamed line by line, as from the SD card */
        char line[1024];
        ins_parse_begin(&prs_ins, &ins_db);
        while (fgets(line, sizeof line, f)) ins_parse_line(&prs_ins, line);
        ins_parse_end(&prs_ins);
        fclose(f);
        ins_files++;
    } while (FindNextFileA(h, &fd));
    FindClose(h);
}

static int32_t instr_for(uint8_t ch)
{
    return (ch == 9 && def_ch10 != INS_NONE) ? (int32_t)def_ch10 : (int32_t)def_all;
}

/* ini: [port name] all=<instrument> ch10=<instrument> */
static void defs_load(const char *port)
{
    char v[256];
    GetPrivateProfileStringA(port, "all", "", v, sizeof v, ini_path);
    def_all = v[0] ? ins_find(&ins_db, v) : INS_NONE;
    GetPrivateProfileStringA(port, "ch10", "", v, sizeof v, ini_path);
    def_ch10 = v[0] ? ins_find(&ins_db, v) : INS_NONE;
}

static void defs_save(const char *port)
{
    WritePrivateProfileStringA(port, "all", def_all != INS_NONE ? ins_name(&ins_db, def_all) : "", ini_path);
    WritePrivateProfileStringA(port, "ch10", def_ch10 != INS_NONE ? ins_name(&ins_db, def_ch10) : "", ini_path);
}

/* What each channel is set to, followed from the messages sent. */
static volatile uint8_t ch_msb[16], ch_lsb[16], ch_prog[16];
static volatile LONG    ch_used;            /* bit per channel that played a note */

/* ---- MIDI OUT: Windows port + monitor -------------------------------------- */

static HMIDIOUT       midi_handle;
static CRITICAL_SECTION midi_lock;          /* port switch vs. tick thread */
static int            midi_port = 0;        /* -1 = none */
static char           midi_port_name[MAXPNAMELEN] = "(brak)";

#define MON_LINES 256u
typedef struct { uint32_t tick; uint16_t n; uint8_t b[3], msb, lsb, prog; } mon_entry_t;
static mon_entry_t    mon[MON_LINES];
static volatile LONG  mon_head;             /* written by tick thread only */
static volatile LONG  mon_clear_at;
static volatile LONG  clocks_sent;

static void track_channel(const uint8_t *m)
{
    uint8_t ch = m[0] & 0x0Fu;
    switch (m[0] & 0xF0u) {
    case 0xB0: if (m[1] == 0) ch_msb[ch] = m[2]; else if (m[1] == 32) ch_lsb[ch] = m[2]; break;
    case 0xC0: ch_prog[ch] = m[1]; break;
    case 0x90: if (m[2]) InterlockedOr(&ch_used, 1L << ch); break;
    default: break;
    }
}

static void monitor_add(const uint8_t *m, uint16_t n)
{
    mon_entry_t *e = &mon[(uint32_t)mon_head % MON_LINES];
    uint8_t ch = m[0] & 0x0Fu;
    e->tick = seq_engine_position();
    e->n = n;
    memset(e->b, 0, sizeof e->b);
    memcpy(e->b, m, n < 3 ? n : 3);
    e->msb = ch_msb[ch];                    /* channel state at that moment, for names */
    e->lsb = ch_lsb[ch];
    e->prog = ch_prog[ch];
    InterlockedIncrement(&mon_head);
}

static void midi_emit(const uint8_t *m, uint8_t n)
{
    if (m[0] < 0xF0u) track_channel(m);
    if (m[0] == 0xF8u) {
        InterlockedIncrement(&clocks_sent); /* clocks are counted, not listed */
    } else {
        monitor_add(m, n);
    }
    EnterCriticalSection(&midi_lock);
    if (midi_handle) {
        DWORD w = (DWORD)m[0] | (n > 1 ? (DWORD)m[1] << 8 : 0u) | (n > 2 ? (DWORD)m[2] << 16 : 0u);
        midiOutShortMsg(midi_handle, w);
    }
    LeaveCriticalSection(&midi_lock);
}

/* SysEx: collected and sent as one long message (Ketron/GS setup, later). */
static uint8_t  sx_buf[1024];
static uint16_t sx_len;

static void emit_sysex(void)
{
    monitor_add(sx_buf, sx_len);
    EnterCriticalSection(&midi_lock);
    if (midi_handle) {
        MIDIHDR h;
        memset(&h, 0, sizeof h);
        h.lpData = (LPSTR)sx_buf;
        h.dwBufferLength = sx_len;
        if (midiOutPrepareHeader(midi_handle, &h, sizeof h) == MMSYSERR_NOERROR) {
            if (midiOutLongMsg(midi_handle, &h, sizeof h) == MMSYSERR_NOERROR) {
                for (int i = 0; i < 500 && !(h.dwFlags & MHDR_DONE); i++) Sleep(0);
            }
            midiOutUnprepareHeader(midi_handle, &h, sizeof h);
        }
    }
    LeaveCriticalSection(&midi_lock);
}

/* byte stream -> messages */
static struct { uint8_t status, data[2], have, need; bool sysex; } prs;

static uint8_t data_len(uint8_t s)
{
    if ((s & 0xF0u) == 0xC0u || (s & 0xF0u) == 0xD0u) return 1;
    if ((s & 0xF0u) == 0xF0u) return (s == 0xF2u) ? 2 : (s == 0xF1u || s == 0xF3u) ? 1 : 0;
    return 2;
}

static void parse_byte(uint8_t b)
{
    if (b >= 0xF8u) { midi_emit(&b, 1); return; }
    if (b == 0xF0u) { prs.sysex = true; prs.status = 0; sx_len = 0; sx_buf[sx_len++] = b; return; }
    if (b == 0xF7u) {
        if (prs.sysex && sx_len < sizeof sx_buf) { sx_buf[sx_len++] = b; emit_sysex(); }
        prs.sysex = false;
        return;
    }
    if (prs.sysex && !(b & 0x80u)) {
        if (sx_len < sizeof sx_buf) sx_buf[sx_len++] = b;
        return;
    }
    if (b & 0x80u) {
        prs.sysex = false;
        prs.status = b;
        prs.have = 0;
        prs.need = data_len(b);
        if (prs.need == 0) midi_emit(&b, 1);
        return;
    }
    if (prs.sysex || prs.status == 0) return;
    prs.data[prs.have++] = b;
    if (prs.have == prs.need) {
        uint8_t m[3] = { prs.status, prs.data[0], prs.data[1] };
        midi_emit(m, (uint8_t)(1 + prs.need));
        prs.have = 0;
    }
}

/* Same contract as the UART on the board: take a buffer, report completion
 * later (from tx_service, like a TX-complete interrupt). */
static const uint8_t *tx_data[SEQ_MIDI_PORTS];
static uint16_t       tx_len[SEQ_MIDI_PORTS];
static bool           tx_busy[SEQ_MIDI_PORTS];

void seq_port_midi_tx(uint8_t port, const uint8_t *data, uint16_t len)
{
    if (port >= SEQ_MIDI_PORTS) return;
    tx_data[port] = data;
    tx_len[port]  = len;
    tx_busy[port] = true;
}

/* Other Windows MIDI ports as USB devices (--usb NAME, may come several times). */
#define USB_MAX 8
static HMIDIOUT  usb_handle[USB_MAX];
static int       usb_count;
static int8_t    usb_of[SEQ_MIDI_PORTS];     /* device + 1 */
static usb_out_t usb_made[SEQ_MIDI_PORTS];

void board_midi_out(uint8_t port, int device, uint8_t cable)
{
    (void)cable;
    memset(&usb_made[port], 0, sizeof usb_made[port]);
    usb_of[port] = (int8_t)(device + 1);
}

static void usb_byte(uint8_t p, uint8_t b)
{
    uint8_t k[4];
    if (!usb_out_byte(&usb_made[p], 0u, b, k) || (k[0] & 15u) == 4u) return;
    if (usb_of[p] > 0) midiOutShortMsg(usb_handle[usb_of[p] - 1], (DWORD)k[1] | (DWORD)k[2] << 8 | (DWORD)k[3] << 16);
}

static void usb_open(const char *want)
{
    for (UINT i = 0; i < midiOutGetNumDevs() && usb_count < USB_MAX; i++) {
        MIDIOUTCAPSA caps;
        if (midiOutGetDevCapsA(i, &caps, sizeof caps) != MMSYSERR_NOERROR || !strstr(caps.szPname, want)) continue;
        if (midiOutOpen(&usb_handle[usb_count], i, 0, 0, CALLBACK_NULL) != MMSYSERR_NOERROR) continue;
        device_info_t d = { .vid = caps.wMid, .pid = caps.wPid, .place = (uint8_t)i, .outputs = 1u };
        snprintf(d.name, sizeof d.name, "%s", caps.szPname);
        snprintf(d.serial, sizeof d.serial, "%.16s", caps.szPname);     /* Windows gives the same numbers to all */
        devices_attach(usb_count++, &d);
        return;
    }
}

/* Ports are drained one after another, each to the end, so a message split
 * at the ring-buffer wrap reaches the parser in one piece. */
static void tx_service(void)
{
    for (uint8_t p = 0; p < SEQ_MIDI_PORTS; p++) {
        while (tx_busy[p]) {
            for (uint16_t i = 0; i < tx_len[p]; i++) if (p < 2u) parse_byte(tx_data[p][i]); else usb_byte(p, tx_data[p][i]);
            tx_busy[p] = false;
            midi_out_tx_done(p);
        }
    }
}

static void open_port(int port)
{
    EnterCriticalSection(&midi_lock);
    if (midi_handle) {
        midiOutReset(midi_handle);
        midiOutClose(midi_handle);
        midi_handle = 0;
    }
    midi_port = -1;
    strcpy(midi_port_name, "(brak - tylko monitor)");
    if (port >= 0 && midiOutOpen(&midi_handle, (UINT)port, 0, 0, CALLBACK_NULL) == MMSYSERR_NOERROR) {
        MIDIOUTCAPSA caps;
        midi_port = port;
        if (midiOutGetDevCapsA((UINT)port, &caps, sizeof caps) == MMSYSERR_NOERROR) {
            strcpy(midi_port_name, caps.szPname);
        }
    } else {
        midi_handle = 0;
    }
    LeaveCriticalSection(&midi_lock);
    defs_load(midi_port_name);
}

/* ---- MIDI IN: nanoKONTROL -------------------------------------------------- */

static HMIDIIN in_handle;
static char    in_want[64] = "nanoKONTROL";
static char    in_name[MAXPNAMELEN];
static int     in_force;                    /* --nk1 / --nk2 */

/* A MIDI keyboard on another MIDI IN: its messages go straight to the engine
 * from the driver's thread (learned controls: through usb_in_poll()), like the DIN input on the board. */
static HMIDIIN keys_handle;
static char    keys_name[MAXPNAMELEN];

static void CALLBACK keys_message(HMIDIIN h, UINT msg, DWORD_PTR user, DWORD_PTR m, DWORD_PTR t)
{
    (void)h; (void)user; (void)t;
    if (msg == MIM_DATA) usb_in_din((uint8_t)m, (uint8_t)(m >> 8), (uint8_t)(m >> 16));
}

static void keys_open(int i)
{
    MIDIINCAPSA caps;
    if (keys_handle) {
        midiInStop(keys_handle);
        midiInClose(keys_handle);
        keys_handle = 0;
        keys_name[0] = 0;
    }
    if (i < 0 || midiInGetDevCapsA((UINT)i, &caps, sizeof caps) != MMSYSERR_NOERROR) return;
    if (midiInOpen(&keys_handle, (UINT)i, (DWORD_PTR)keys_message, 0, CALLBACK_FUNCTION) == MMSYSERR_NOERROR) {
        strcpy(keys_name, caps.szPname);
        midiInStart(keys_handle);
    } else {
        keys_handle = 0;
    }
}

/* Called every second: open the controller when it appears, close it when it
 * is gone. Messages arrive in the window procedure (MM_MIM_DATA). */
static void midi_in_scan(HWND w)
{
    MIDIINCAPSA caps;
    UINT n = midiInGetNumDevs(), found = n;
    for (UINT i = 0; i < n && found == n; i++) {
        if (midiInGetDevCapsA(i, &caps, sizeof caps) == MMSYSERR_NOERROR && strstr(caps.szPname, in_want)) found = i;
    }
    if (in_handle && found == n) {
        midiInClose(in_handle);
        in_handle = 0;
    } else if (!in_handle && found < n) {
        midiInGetDevCapsA(found, &caps, sizeof caps);
        if (midiInOpen(&in_handle, found, (DWORD_PTR)w, 0, CALLBACK_WINDOW) == MMSYSERR_NOERROR) {
            strcpy(in_name, caps.szPname);
            ctl_set_midi_map(in_force == 2 || (!in_force && strstr(in_name, "KONTROL2")) ? CTL_MIDI_NANOKONTROL2 : CTL_MIDI_NANOKONTROL);
            midiInStart(in_handle);
        } else {
            in_handle = 0;
        }
    }
    app_usb_status((uint8_t)(APP_USB_VBUS | APP_USB_DEV | APP_USB_KBD | (in_handle || in_force ? APP_USB_MIDI : 0) |
                             (keys_handle ? APP_USB_KEYS : 0)));
}

/* ---- "TIM2" ----------------------------------------------------------------- */

static volatile LONG quit;
static LARGE_INTEGER qpf;
static volatile LONG late_max_us;

static int64_t now_us(void)
{
    LARGE_INTEGER c;
    QueryPerformanceCounter(&c);
    return (int64_t)(c.QuadPart / qpf.QuadPart) * 1000000 +
           (int64_t)(c.QuadPart % qpf.QuadPart) * 1000000 / qpf.QuadPart;
}

/* ---- metronome sound (SEQ_CLICK_OUT_AUDIO) ----------------------------------
 * Stands in for the board's codec + headset jack. A continuous waveOut stream
 * of small buffers keeps the delay constant (~AUD_BUFS x AUD_FRAMES samples,
 * about 46 ms) instead of the random delay of one-shot sounds; the click is
 * mixed in at the next buffer (granularity ~6 ms). */

#define AUD_RATE    44100
#define AUD_FRAMES  256
#define AUD_BUFS    8
#define CLICK_LEN   (AUD_RATE * 30 / 1000)      /* 30 ms */

static int16_t       click_snd[2][CLICK_LEN];   /* 0 = beat, 1 = accent */
static volatile LONG click_req;                 /* 0 none, 1 beat, 2 accent */
static volatile LONG click_level = 100;
static HWAVEOUT      aud_out;
static HANDLE        aud_event, aud_thread;
static WAVEHDR       aud_hdr[AUD_BUFS];
static int16_t       aud_buf[AUD_BUFS][AUD_FRAMES];

void seq_port_click(bool accent, uint8_t level)
{
    InterlockedExchange(&click_level, level);
    InterlockedExchange(&click_req, accent ? 2 : 1);
}

static void render_clicks(void)
{
    for (int k = 0; k < 2; k++) {
        double f = k ? 1760.0 : 1100.0, ph = 0.0;
        for (int i = 0; i < CLICK_LEN; i++) {
            double env = exp(-(double)i / (AUD_RATE * 0.006));      /* ~6 ms decay */
            click_snd[k][i] = (int16_t)(sin(ph) * env * 30000.0);
            ph += 2.0 * 3.14159265358979 * f / AUD_RATE;
        }
    }
}

static DWORD WINAPI audio_thread(LPVOID arg)
{
    (void)arg;
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
    int voice = -1, vpos = 0;
    int32_t gain = 0;
    while (!quit) {
        WaitForSingleObject(aud_event, 20);
        for (int b = 0; b < AUD_BUFS; b++) {
            WAVEHDR *h = &aud_hdr[b];
            if (!(h->dwFlags & WHDR_DONE)) continue;
            LONG r = InterlockedExchange(&click_req, 0);
            if (r) { voice = (int)r - 1; vpos = 0; gain = (int32_t)click_level; }
            for (int i = 0; i < AUD_FRAMES; i++) {
                int32_t s = 0;
                if (voice >= 0) {
                    s = click_snd[voice][vpos] * gain / 127;
                    if (++vpos >= CLICK_LEN) voice = -1;
                }
                aud_buf[b][i] = (int16_t)s;
            }
            h->dwFlags &= ~(DWORD)WHDR_DONE;
            waveOutWrite(aud_out, h, sizeof *h);
        }
    }
    return 0;
}

static void audio_start(void)
{
    render_clicks();
    WAVEFORMATEX wf = { 0 };
    wf.wFormatTag = WAVE_FORMAT_PCM;
    wf.nChannels = 1;
    wf.nSamplesPerSec = AUD_RATE;
    wf.wBitsPerSample = 16;
    wf.nBlockAlign = 2;
    wf.nAvgBytesPerSec = AUD_RATE * 2;
    aud_event = CreateEventA(NULL, FALSE, FALSE, NULL);
    if (waveOutOpen(&aud_out, WAVE_MAPPER, &wf, (DWORD_PTR)aud_event, 0, CALLBACK_EVENT) != MMSYSERR_NOERROR) {
        aud_out = 0;                        /* no sound card: MIDI click still works */
        return;
    }
    for (int b = 0; b < AUD_BUFS; b++) {
        memset(aud_buf[b], 0, sizeof aud_buf[b]);
        aud_hdr[b].lpData = (LPSTR)aud_buf[b];
        aud_hdr[b].dwBufferLength = sizeof aud_buf[b];
        waveOutPrepareHeader(aud_out, &aud_hdr[b], sizeof aud_hdr[b]);
        waveOutWrite(aud_out, &aud_hdr[b], sizeof aud_hdr[b]);
    }
    aud_thread = CreateThread(NULL, 0, audio_thread, NULL, 0, NULL);
}

static void audio_stop(void)
{
    if (!aud_out) return;
    WaitForSingleObject(aud_thread, INFINITE);
    waveOutReset(aud_out);
    for (int b = 0; b < AUD_BUFS; b++) waveOutUnprepareHeader(aud_out, &aud_hdr[b], sizeof aud_hdr[b]);
    waveOutClose(aud_out);
    CloseHandle(aud_event);
}

static DWORD WINAPI tick_thread(LPVOID arg)
{
    (void)arg;
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
    int64_t deadline = now_us() + seq_engine_period_us();
    while (!quit) {
        int64_t left = deadline - now_us();
        if (left > 2000) { Sleep(1); continue; }
        while ((left = deadline - now_us()) > 0) YieldProcessor();
        if (-left > late_max_us) late_max_us = (LONG)-left;
        uint32_t next = seq_engine_tick();
        tx_service();
        deadline += next;
        if (now_us() - deadline > 100000) {
            deadline = now_us();            /* PC was suspended: do not race to catch up */
        }
    }
    return 0;
}

/* ---- drawing ----------------------------------------------------------------- */

static void draw_text(HDC dc, int x, int y, COLORREF c, const char *s)
{
    SetTextColor(dc, c);
    TextOutA(dc, x, y, s, (int)strlen(s));
}

static void format_msg(char *out, size_t n, const mon_entry_t *e)
{
    static const char *names[12] = { "C","C#","D","D#","E","F","F#","G","G#","A","A#","B" };
    uint8_t s = e->b[0], hi = s & 0xF0u, ch = s & 0x0Fu;
    int32_t ins = instr_for(ch);
    uint32_t bar = e->tick / (4u * SEQ_PPQN) + 1u, beat = (e->tick / SEQ_PPQN) % 4u + 1u;
    uint32_t sub = e->tick % SEQ_PPQN;
    char what[96], nm[64];
    if (s == 0xFAu)      snprintf(what, sizeof what, "START");
    else if (s == 0xFCu) snprintf(what, sizeof what, "STOP");
    else if (s == 0xFBu) snprintf(what, sizeof what, "CONTINUE");
    else if (s == 0xF0u) snprintf(what, sizeof what, "SysEx %u B  %02X %02X..", e->n, e->b[1], e->b[2]);
    else if (hi == 0x90u || hi == 0x80u) {
        bool on = hi == 0x90u && e->b[2];
        bool named = ins_note_name(&ins_db, ins, e->msb, e->lsb, e->prog, e->b[1], nm, sizeof nm);
        if (!named) snprintf(nm, sizeof nm, "%s%d", names[e->b[1] % 12], e->b[1] / 12 - 1);
        if (on) snprintf(what, sizeof what, "ch%-2u ON  %.22s v%u", ch + 1u, nm, e->b[2]);
        else    snprintf(what, sizeof what, "ch%-2u off %.22s", ch + 1u, nm);
    }
    else if (hi == 0xB0u) {
        if (ins_ctrl_name(&ins_db, ins, e->b[1], nm, sizeof nm))
            snprintf(what, sizeof what, "ch%-2u %.20s=%u", ch + 1u, nm, e->b[2]);
        else
            snprintf(what, sizeof what, "ch%-2u CC%u=%u", ch + 1u, e->b[1], e->b[2]);
    }
    else if (hi == 0xC0u) {
        if (!ins_patch_name(&ins_db, ins, e->msb, e->lsb, e->b[1], nm, sizeof nm)) nm[0] = 0;
        snprintf(what, sizeof what, "ch%-2u PC%u %.22s", ch + 1u, e->b[1], nm);
    }
    else if (hi == 0xE0u) snprintf(what, sizeof what, "ch%-2u bend %d", ch + 1u, (int)((e->b[2] << 7) | e->b[1]) - 8192);
    else snprintf(what, sizeof what, "%02X %02X %02X", e->b[0], e->b[1], e->b[2]);
    snprintf(out, n, "%3u.%u.%02u %s", bar, beat, sub, what);
}

static void paint(HDC dc, RECT *rc)
{
    HBRUSH bg = CreateSolidBrush(RGB(32, 34, 40));
    FillRect(dc, rc, bg);
    DeleteObject(bg);
    SetBkMode(dc, TRANSPARENT);

    /* LCD */
    BITMAPINFO *bi = (BITMAPINFO *)_alloca(sizeof(BITMAPINFOHEADER) + 3 * sizeof(DWORD));
    memset(bi, 0, sizeof(BITMAPINFOHEADER));
    bi->bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi->bmiHeader.biWidth = (LONG)BOARD_FB_W;
    bi->bmiHeader.biHeight = -(LONG)BOARD_FB_H;        /* top-down */
    bi->bmiHeader.biPlanes = 1;
    bi->bmiHeader.biBitCount = 16;
    bi->bmiHeader.biCompression = BI_BITFIELDS;
    ((DWORD *)bi->bmiColors)[0] = 0xF800;
    ((DWORD *)bi->bmiColors)[1] = 0x07E0;
    ((DWORD *)bi->bmiColors)[2] = 0x001F;
    SetDIBitsToDevice(dc, LCD_X, LCD_Y, BOARD_FB_W, BOARD_FB_H, 0, 0, 0, BOARD_FB_H, fb, bi, DIB_RGB_COLORS);

    HFONT font = CreateFontA(16, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0,
                             CLEARTYPE_QUALITY, FIXED_PITCH, "Consolas");
    HGDIOBJ old_font = SelectObject(dc, font);
    char buf[160];
    int x = PANEL_X, y = LCD_Y;

    /* LEDs */
    static const COLORREF on_col[BOARD_LED_COUNT] = { RGB(40, 220, 80), RGB(255, 160, 20), RGB(240, 40, 40), RGB(60, 120, 255) };
    static const char *led_name[BOARD_LED_COUNT] = { "LD1", "LD2", "LD3", "LD4" };
    for (unsigned i = 0; i < BOARD_LED_COUNT; i++) {
        COLORREF c = led_state[i] ? on_col[i] : RGB(60, 60, 66);
        HBRUSH b = CreateSolidBrush(c);
        HGDIOBJ ob = SelectObject(dc, b);
        Ellipse(dc, x + (int)i * 70, y, x + (int)i * 70 + 22, y + 22);
        SelectObject(dc, ob);
        DeleteObject(b);
        draw_text(dc, x + (int)i * 70 + 28, y + 3, RGB(180, 180, 190), led_name[i]);
    }
    y += 40;

    /* USER button */
    RECT br = { x, y, x + 140, y + 36 };
    HBRUSH bb = CreateSolidBrush(button_down ? RGB(30, 90, 200) : RGB(70, 72, 84));
    FillRect(dc, &br, bb);
    DeleteObject(bb);
    draw_text(dc, x + 22, y + 10, RGB(255, 255, 255), "USER (mysz)");
    y += 52;

    uint16_t t = app_tempo();
    snprintf(buf, sizeof buf, "%s   %u.%02u BPM", seq_engine_running() ? "PLAY" : "STOP", t / 100u, t % 100u);
    draw_text(dc, x, y, RGB(255, 255, 255), buf); y += 20;
    uint32_t pos = seq_engine_position();
    snprintf(buf, sizeof buf, "takt %u  miara %u  tik %u", pos / (4u * SEQ_PPQN) + 1u, (pos / SEQ_PPQN) % 4u + 1u, pos % SEQ_PPQN);
    draw_text(dc, x, y, RGB(200, 200, 210), buf); y += 20;
    {
        char sec[96];
        app_section_text(sec, sizeof sec);
        snprintf(buf, sizeof buf, "sekcja: %s", sec);
        draw_text(dc, x, y, RGB(255, 220, 120), buf); y += 20;
        char clk[48];
        app_click_text(clk, sizeof clk);
        snprintf(buf, sizeof buf, "metronom: %s", clk);
        draw_text(dc, x, y, RGB(255, 220, 120), buf); y += 20;
    }
    snprintf(buf, sizeof buf, "mute: ");
    for (uint8_t i = 0; i < app_track_count(); i++) {
        size_t l = strlen(buf);
        snprintf(buf + l, sizeof buf - l, "%u%s ", i + 1u, app_track_muted(i) ? "M" : "-");
    }
    draw_text(dc, x, y, RGB(200, 200, 210), buf); y += 20;
    snprintf(buf, sizeof buf, "zegar F8: %ld  zgubione: %u", (long)clocks_sent, (unsigned)(midi_out_dropped(0) + midi_out_dropped(1)));
    draw_text(dc, x, y, RGB(200, 200, 210), buf); y += 20;
    snprintf(buf, sizeof buf, "spoznienie tiku max: %ld us", (long)late_max_us);
    draw_text(dc, x, y, RGB(200, 200, 210), buf); y += 20;
    snprintf(buf, sizeof buf, "MIDI OUT: %.30s", midi_port_name);
    draw_text(dc, x, y, RGB(120, 200, 255), buf); y += 18;
    snprintf(buf, sizeof buf, "def: %.31s", def_all != INS_NONE ? ins_name(&ins_db, def_all) : "(brak)");
    draw_text(dc, x, y, RGB(120, 200, 255), buf); y += 18;
    snprintf(buf, sizeof buf, "MIDI IN: %.30s", in_handle ? in_name : "(brak nanoKONTROL)");
    draw_text(dc, x, y, RGB(120, 200, 255), buf); y += 18;
    if (def_ch10 != INS_NONE) {
        snprintf(buf, sizeof buf, "ch10: %.30s", ins_name(&ins_db, def_ch10));
        draw_text(dc, x, y, RGB(120, 200, 255), buf); y += 18;
    }
    y += 6;

    /* what each playing channel is set to */
    for (uint8_t ch = 0; ch < 16; ch++) {
        if (!(ch_used & (1L << ch))) continue;
        char nm[64];
        int32_t ins = instr_for(ch);
        if (!ins_patch_name(&ins_db, ins, ch_msb[ch], ch_lsb[ch], ch_prog[ch], nm, sizeof nm)) nm[0] = 0;
        snprintf(buf, sizeof buf, "ch%-2u %3u/%-3u %3u %.20s", ch + 1u, ch_msb[ch], ch_lsb[ch], ch_prog[ch], nm);
        draw_text(dc, x, y, RGB(230, 200, 255), buf); y += 17;
    }
    y += 8;

    /* monitor: newest at the top */
    draw_text(dc, x, y, RGB(255, 210, 90), "Monitor MIDI (Backspace = wyczysc)"); y += 20;
    LONG head = mon_head, from = mon_clear_at;
    for (LONG i = head - 1; i >= from && i >= head - (LONG)MON_LINES && y < WIN_H - 20; i--) {
        format_msg(buf, sizeof buf, &mon[(uint32_t)i % MON_LINES]);
        draw_text(dc, x, y, RGB(170, 230, 170), buf);
        y += 17;
    }

    SelectObject(dc, old_font);
    DeleteObject(font);
}

/* ---- window ------------------------------------------------------------------ */

static void build_menu(HWND w)
{
    HMENU bar = CreateMenu(), ports = CreatePopupMenu(), help = CreatePopupMenu();
    AppendMenuA(ports, MF_STRING | (midi_port < 0 ? MF_CHECKED : 0), ID_PORT_BASE, "(brak - tylko monitor)");
    UINT n = midiOutGetNumDevs();
    for (UINT i = 0; i < n; i++) {
        MIDIOUTCAPSA caps;
        if (midiOutGetDevCapsA(i, &caps, sizeof caps) == MMSYSERR_NOERROR) {
            char item[80];
            snprintf(item, sizeof item, "%u: %s", i, caps.szPname);
            AppendMenuA(ports, MF_STRING | ((int)i == midi_port ? MF_CHECKED : 0), ID_PORT_BASE + 1 + i, item);
        }
    }
    HMENU keys_in = CreatePopupMenu();
    AppendMenuA(keys_in, MF_STRING | (keys_handle ? 0 : MF_CHECKED), ID_KEYS_BASE, "(brak)");
    n = midiInGetNumDevs();
    for (UINT i = 0; i < n && i < 64; i++) {
        MIDIINCAPSA caps;
        char item[80];
        if (midiInGetDevCapsA(i, &caps, sizeof caps) != MMSYSERR_NOERROR) continue;
        snprintf(item, sizeof item, "%u: %s", i, caps.szPname);
        AppendMenuA(keys_in, MF_STRING | (keys_handle && strcmp(caps.szPname, keys_name) == 0 ? MF_CHECKED : 0), ID_KEYS_BASE + 1 + i, item);
    }
    HMENU defs = CreatePopupMenu(), d10 = CreatePopupMenu();
    AppendMenuA(defs, MF_STRING | (def_all == INS_NONE ? MF_CHECKED : 0), ID_DEF_ALL, "(brak)");
    AppendMenuA(d10, MF_STRING | (def_ch10 == INS_NONE ? MF_CHECKED : 0), ID_DEF_CH10, "(jak pozostale kanaly)");
    for (uint32_t k = 0; k < ins_count(&ins_db) && k < 2900; k++) {
        UINT brk = (k > 0 && k % 40 == 0) ? MF_MENUBARBREAK : 0;
        AppendMenuA(defs, MF_STRING | brk | ((LONG)k == def_all ? MF_CHECKED : 0), ID_DEF_ALL + 1 + k, ins_name(&ins_db, (int32_t)k));
        AppendMenuA(d10, MF_STRING | brk | ((LONG)k == def_ch10 ? MF_CHECKED : 0), ID_DEF_CH10 + 1 + k, ins_name(&ins_db, (int32_t)k));
    }
    AppendMenuA(defs, MF_SEPARATOR, 0, NULL);
    char info[MAX_PATH + 64];
    snprintf(info, sizeof info, "Wczytaj ponownie (%u plikow .ins)", ins_files);
    AppendMenuA(defs, MF_STRING, ID_RELOAD, info);
    snprintf(info, sizeof info, "Folder: %.200s", ins_dir[0] ? ins_dir : "brak folderu 'instruments'");
    AppendMenuA(defs, MF_STRING | MF_GRAYED, 0, info);
    if (ins_db.errors || ins_db.unresolved) {
        snprintf(info, sizeof info, "Uwagi: %u bledow, %u brakujacych list", (unsigned)ins_db.errors, (unsigned)ins_db.unresolved);
        AppendMenuA(defs, MF_STRING | MF_GRAYED, 0, info);
    }

    static const char *keys[] = {
        "Spacja = start / stop,  Ctrl+Spacja = wszystkie nuty off",
        "F1..F8 = sekcja 1-8 w banku,  F9 / F10 = bank sekcji",
        "F11 = fill,  Delete = anuluj zadanie,  strzalki lewo / prawo = sekcja",
        "1..8 = mute partii w banku,  9 / 0 = bank partii",
        "+ / -, strzalki gora / dol = tempo (Shift 10, Ctrl 0.01)",
        "SECTIONS, PARTS: strzalki, Enter, Insert, Delete, [ ] = pole, + / - = zmiana",
        "Ctrl+Z / Ctrl+Y = cofnij / ponow,  Ctrl+C / X / V = pattern,  M = menu",
        "R = nagrywanie,  PATTERN: strzalki = takty i nuty, PgUp / PgDn = partia",
        "T = zmiana na takcie / na koncu sekcji,  K = metronom,  L = wyjscia metronomu",
        "Ctrl+1..6 = ekrany,  Esc = wstecz,  Backspace = czysc monitor",
    };
    for (unsigned i = 0; i < sizeof keys / sizeof keys[0]; i++) AppendMenuA(help, MF_STRING | MF_GRAYED, 0, keys[i]);
    AppendMenuA(bar, MF_POPUP, (UINT_PTR)ports, "MIDI &OUT");
    AppendMenuA(bar, MF_POPUP, (UINT_PTR)keys_in, "MIDI &IN");
    AppendMenuA(bar, MF_POPUP, (UINT_PTR)defs, "&Definicja");
    AppendMenuA(bar, MF_POPUP, (UINT_PTR)d10, "Definicja ch&10");
    AppendMenuA(bar, MF_POPUP, (UINT_PTR)help, "&Klawisze");
    HMENU old = GetMenu(w);
    SetMenu(w, bar);
    if (old) DestroyMenu(old);
}

/* Windows virtual key -> HID usage code, as a USB keyboard would send */
static uint8_t hid_usage(WPARAM vk)
{
    if (vk >= 'A' && vk <= 'Z')         return (uint8_t)(0x04 + (vk - 'A'));
    if (vk >= '1' && vk <= '9')         return (uint8_t)(0x1E + (vk - '1'));
    if (vk >= VK_F1 && vk <= VK_F12)    return (uint8_t)(0x3A + (vk - VK_F1));
    switch (vk) {
    case '0':            return 0x27;
    case VK_BACK:        return 0x2A;
    case VK_OEM_1:       return 0x33;
    case VK_OEM_7:       return 0x34;
    case VK_OEM_COMMA:   return 0x36;
    case VK_OEM_PERIOD:  return 0x37;
    case VK_OEM_2:       return 0x38;
    case VK_RETURN:      return 0x28;
    case VK_ESCAPE:      return 0x29;
    case VK_SPACE:       return 0x2C;
    case VK_OEM_MINUS:   return 0x2D;
    case VK_OEM_PLUS:    return 0x2E;
    case VK_OEM_4:       return 0x2F;                   /* [ ] */
    case VK_OEM_6:       return 0x30;
    case VK_INSERT:      return 0x49;
    case VK_HOME:        return 0x4A;
    case VK_PRIOR:       return 0x4B;
    case VK_DELETE:      return 0x4C;
    case VK_END:         return 0x4D;
    case VK_NEXT:        return 0x4E;
    case VK_RIGHT:       return 0x4F;
    case VK_LEFT:        return 0x50;
    case VK_DOWN:        return 0x51;
    case VK_UP:          return 0x52;
    case VK_SUBTRACT:    return 0x56;
    case VK_ADD:         return 0x57;
    default:             return 0;
    }
}

static void key_down(WPARAM vk, bool repeat)
{
    uint8_t mods = 0;
    if (GetKeyState(VK_CONTROL) & 0x8000) mods |= 0x01;
    if (GetKeyState(VK_SHIFT) & 0x8000)   mods |= 0x02;
    if (vk == VK_BACK && !typing_on()) { mon_clear_at = mon_head; return; }
    /* the board sees no key repeat; here it is handy for the tempo */
    ctl_cmd_t c;
    if (!repeat || typing_on() || (ctl_from_hid_key(hid_usage(vk), mods, &c) && (c.action == CTL_VALUE_DELTA || c.action == CTL_UP || c.action == CTL_DOWN))) app_key(hid_usage(vk), mods);
}

static LRESULT CALLBACK wnd_proc(HWND w, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_TIMER:
        if (wp == TIMER_MIDI_IN) {
            midi_in_scan(w);
            return 0;
        }
        usb_in_poll();
        app_poll();                         /* like the main loop on the board */
        InvalidateRect(w, NULL, FALSE);
        return 0;
    case WM_SYSKEYDOWN:                     /* F10 comes here */
        if (wp != VK_F10) break;
        key_down(wp, (lp & (1L << 30)) != 0);
        return 0;
    case WM_SYSKEYUP:
        if (wp != VK_F10) break;
        return 0;
    case WM_KEYDOWN:
        key_down(wp, (lp & (1L << 30)) != 0);
        return 0;
    case MM_MIM_DATA: {
        ctl_cmd_t c;
        if (app_midi(0, 0, 0, (uint8_t)lp, (uint8_t)(lp >> 8), (uint8_t)(lp >> 16))) return 0;
        if ((lp & 0xF0) != 0xB0) seq_engine_input(0u, (uint8_t)lp, (uint8_t)(lp >> 8), (uint8_t)(lp >> 16));
        else if (ctl_from_midi((uint8_t)lp, (uint8_t)(lp >> 8), (uint8_t)(lp >> 16), board_millis(), &c)) app_command(&c);
        return 0;
    }
    case WM_LBUTTONDOWN: {
        int x = (short)LOWORD(lp), y = (short)HIWORD(lp);
        if (x >= PANEL_X && x < PANEL_X + 140 && y >= LCD_Y + 40 && y < LCD_Y + 76) {
            button_down = true;
            SetCapture(w);
        } else if (x >= LCD_X && x < LCD_X + (int)BOARD_FB_W && y >= LCD_Y && y < LCD_Y + (int)BOARD_FB_H) {
            finger_at(lp);
            finger_down = true;
            SetCapture(w);
            app_poll();                     /* a click shorter than the timer period counts too */
        }
        return 0;
    }
    case WM_MOUSEWHEEL:                     /* towards you = clockwise, like going down a page */
        wheel -= (short)HIWORD(wp);
        return 0;
    case WM_MBUTTONDOWN:
        wheel_down = true;
        SetCapture(w);
        return 0;
    case WM_MBUTTONUP:
        wheel_down = false;
        ReleaseCapture();
        return 0;
    case WM_MOUSEMOVE:
        if (finger_down) finger_at(lp);
        return 0;
    case WM_LBUTTONUP:
        if (finger_down) finger_at(lp);
        if (finger_down) app_poll();
        ReleaseCapture();                   /* WM_CAPTURECHANGED follows */
        return 0;
    case WM_CAPTURECHANGED:
        button_down = wheel_down = false;
        if (finger_down) {
            finger_down = false;
            app_poll();
        }
        return 0;
    case WM_COMMAND: {
        int id = LOWORD(wp);
        if (id >= ID_PORT_BASE && id <= ID_PORT_BASE + 64) {
            open_port(id - ID_PORT_BASE - 1);
        } else if (id >= ID_KEYS_BASE && id <= ID_KEYS_BASE + 64) {
            keys_open(id - ID_KEYS_BASE - 1);
            midi_in_scan(w);
        } else if (id >= ID_DEF_ALL && id < ID_DEF_CH10) {
            def_all = id - ID_DEF_ALL - 1;
            defs_save(midi_port_name);
        } else if (id >= ID_DEF_CH10 && id < ID_RELOAD) {
            def_ch10 = id - ID_DEF_CH10 - 1;
            defs_save(midi_port_name);
        } else if (id == ID_RELOAD) {
            def_all = def_ch10 = INS_NONE;      /* indexes change on reload */
            load_instruments();
            defs_load(midi_port_name);
        }
        build_menu(w);
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(w, &ps);
        RECT rc;
        GetClientRect(w, &rc);
        HDC mem = CreateCompatibleDC(dc);       /* double buffer: no flicker */
        HBITMAP bmp = CreateCompatibleBitmap(dc, rc.right, rc.bottom);
        HGDIOBJ ob = SelectObject(mem, bmp);
        paint(mem, &rc);
        BitBlt(dc, 0, 0, rc.right, rc.bottom, mem, 0, 0, SRCCOPY);
        SelectObject(mem, ob);
        DeleteObject(bmp);
        DeleteDC(mem);
        EndPaint(w, &ps);
        fb_dirty = false;
        return 0;
    }
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcA(w, msg, wp, lp);
}

int WINAPI WinMain(HINSTANCE inst, HINSTANCE prev, LPSTR cmd, int show)
{
    (void)prev;
    int port = 0;
    const char *p = strstr(cmd, "--port");
    if (p) port = atoi(p + 6);
    p = strstr(cmd, "--in ");
    if (p) sscanf(p + 5, "%63s", in_want);
    if (strstr(cmd, "--nk1")) in_force = 1;
    if (strstr(cmd, "--nk2")) in_force = 2;
    if (in_force) ctl_set_midi_map(in_force == 1 ? CTL_MIDI_NANOKONTROL : CTL_MIDI_NANOKONTROL2);

    InitializeCriticalSection(&midi_lock);
    QueryPerformanceFrequency(&qpf);
    timeBeginPeriod(1);
    load_instruments();
    open_port(port);

    char card[MAX_PATH];
    GetModuleFileNameA(NULL, card, MAX_PATH - 8);
    strcpy(strrchr(card, 92) + 1, "sdcard");
    p = strstr(cmd, "--card ");
    bool own = p && sscanf(p + 7, "%259s", card) == 1;
    if (!strstr(cmd, "--no-card")) storage_win_root(card, !own);

    app_splash();
    p = strstr(cmd, "--mock");
    if (p) app_init_song(mock_song(atoi(p + 6)));
    else   app_init();                      /* same call as in main.c on the board */

    for (p = cmd; (p = strstr(p, "--usb ")) != NULL; p += 6) {
        char want[64];
        if (sscanf(p + 6, "%63s", want) == 1) usb_open(want);
    }

    WNDCLASSA wc = { 0 };
    wc.lpfnWndProc = wnd_proc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.lpszClassName = "SeqH7Sim";
    RegisterClassA(&wc);

    RECT r = { 0, 0, WIN_W, WIN_H };
    AdjustWindowRect(&r, WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX, TRUE);
    main_wnd = CreateWindowA("SeqH7Sim", "SeqH7 - symulator STM32H7S78-DK",
                             WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
                             CW_USEDEFAULT, CW_USEDEFAULT, r.right - r.left, r.bottom - r.top,
                             NULL, NULL, inst, NULL);
    build_menu(main_wnd);
    ShowWindow(main_wnd, show);

    audio_start();                          /* metronome sound, like the board's codec */
    HANDLE th = CreateThread(NULL, 0, tick_thread, NULL, 0, NULL);   /* "TIM2 start" */
    SetTimer(main_wnd, TIMER_ID, 10, NULL);
    SetTimer(main_wnd, TIMER_MIDI_IN, 1000, NULL);
    midi_in_scan(main_wnd);

    p = strstr(cmd, "--keys ");
    char want[64];
    if (p && sscanf(p + 7, "%63s", want) == 1) {
        for (UINT i = 0; i < midiInGetNumDevs(); i++) {
            MIDIINCAPSA caps;
            if (midiInGetDevCapsA(i, &caps, sizeof caps) == MMSYSERR_NOERROR && strstr(caps.szPname, want)) { keys_open((int)i); break; }
        }
        build_menu(main_wnd);
    }

    MSG m;
    while (GetMessageA(&m, NULL, 0, 0) > 0) {
        TranslateMessage(&m);
        DispatchMessageA(&m);
    }

    if (in_handle) midiInClose(in_handle);
    keys_open(-1);
    seq_engine_request_stop();               /* note-offs + 0xFC before closing */
    Sleep(30);
    quit = 1;
    WaitForSingleObject(th, INFINITE);
    audio_stop();
    open_port(-1);
    timeEndPeriod(1);
    DeleteCriticalSection(&midi_lock);
    return 0;
}
