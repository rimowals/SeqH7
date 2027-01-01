/*
 * app.c - controls, messages, LEDs and the state shown on the display.
 * Drawing itself is in ui.c.
 *
 * LED map: LD1 green  = playing
 *          LD2 orange = every beat
 *          LD3 red    = on while recording; blinks fast for 2 s after MIDI bytes were dropped or a card error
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
#include "projects.h"
#include "sections.h"
#include "parts.h"
#include "mixer.h"
#include "hands.h"
#include "inputs.h"
#include "metronome.h"
#include "harms.h"
#include "chords.h"
#include "song.h"
#include "tracks.h"
#include "control.h"
#include "pattern.h"
#include "sounds.h"
#include "mapping.h"
#include "devices.h"
#include "import.h"
#include "typing.h"
#include "midi_route.h"
#include "encoder.h"
#include "song_edit.h"
#include "app_priv.h"
#include "splash.h"
#include <stdio.h>
#include <string.h>
#include <stdarg.h>

#define DEBOUNCE_MS   20u
#define FLASH_TICKS   (SEQ_PPQN / 8u)
#define UI_PERIOD_MS  8u          /* state is compared with the screen this often */
#define ACT_PERIOD_MS 50u         /* MIDI activity: at most 20 times a second */
#define MESSAGE_MS    2000u
#define NOTICE_MS     5000u
#define SPLASH_MS     2500u
#define CARD_MS       250u        /* how often the card slot is looked at */
#define PART_BANKS    (SEQ_MAX_PARTS / CTL_BANK_SIZE)

static const seq_song_t *song;
static uint16_t     tempo = 12000u;
static uint8_t      section_bank, part_bank;

static bool         btn_raw_last, btn_stable;
static uint32_t     btn_changed_ms;

static bool         splash, splash_drawn;           /* the picture at start */
static bool         splash_touch, splash_press;     /* what ended it is still held, and does nothing else */
static uint32_t     splash_at;
static uint32_t     memory_kb;                      /* external memory in use */

static char         message[96];
static uint32_t     message_at;
static const char  *notice, *notice2;
static uint32_t     notice_at;

/* MIDI activity, followed per instrument and channel (stage 1: two parts on the
 * same channel show the same) */
static uint8_t      act_seen[SEQ_INSTRUMENTS][16];
static uint8_t      act_level[SEQ_INSTRUMENTS][16];   /* 0..UI_LEVEL_MAX, fades out */
static uint32_t     act_at;

static uint8_t      usb_flags;
static bool         audio_failed, touch_panel;
static uint32_t     dropped_seen, error_at;
static bool         error_recent;

/* project */
static char         project[PROJECT_NAME_BYTES];    /* its name = name of the file */
static char         project_in[STORAGE_FOLDER_BYTES]; /* the folder of that file */
static bool         saved;                          /* it is a file on the card */
static bool         unsaved;                        /* tempo, switch mode or metronome changed since then */
static storage_state_t card;
static uint32_t     card_at, free_mb;
static ui_screen_t  screen;
static int          file_sel, midi_sel;
static bool         midi_files;                     /* FILES shows them, not the projects */
static bool         styles;                         /* and these are Yamaha styles; IMPORT opens what was shown last */
static bool         both_shown;                     /* MIDI files and styles: the projects are next */

/* a project read from the card waits for the engine to stop */
static const seq_song_t  *opening;
static char               opening_in[STORAGE_FOLDER_BYTES];
static project_settings_t opening_set;
static enum { FROM_CARD = 0, FROM_NOTHING, FROM_MIDI } opening_from;

static enum { ASK_NOTHING = 0, ASK_OPEN, ASK_DELETE, ASK_UNLEARN, ASK_NEW, ASK_INSTRUMENT, ASK_IMPORT } ask;
static bool         ask_destructive;
static char         ask_name[PROJECT_NAME_BYTES], ask_title[96];
static const char  *ask_line1, *ask_line2;

static bool           menu_open;
static ui_menu_item_t menu[UI_MENU_MAX];
static int            menu_count, menu_sel;
static int            choice = -1;                  /* the menu is a list of values of this field */
static int            choice_page, choice_count;

static uint8_t      start_soon = SEQ_NONE;          /* start when the engine has taken this section */

static ui_model_t   model;
static uint32_t     ui_at;

/* ---- messages ------------------------------------------------------------- */

#define say app_say
void app_say(const char *fmt, ...)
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

/* ---- changes of the song (song_edit.h) ------------------------------------- */

const seq_song_t *app_song(void) { return song; }
void app_unsaved(void) { unsaved = true; }

uint8_t app_edited_part(void)
{
    if (screen == UI_SCREEN_PARTS || screen == UI_SCREEN_INIT || screen == UI_SCREEN_MIXER || screen == UI_SCREEN_HARMONY) return model.part;
    uint8_t s, p;
    sections_selected(&s, &p);
    return p;
}

static void send_cc(const seq_part_t *p, seq_mix_t what, uint8_t value, int before)
{
    static const uint8_t cc[SEQ_MIX_COUNT] = { 7u, 10u, 91u, 93u };
    if (value == before || (value == 0u && before < 0)) return;      /* the instrument keeps what it has */
    seq_engine_mix_own((uint8_t)(p - song->parts), what);
    if (value != 0u) seq_engine_send_cc(p->port, p->channel, cc[what], (uint8_t)(value - 1u));
}

void app_send_mix(uint8_t part, seq_mix_t what)
{
    if (part >= song->part_count) return;
    const seq_part_t *p = &song->parts[part];
    send_cc(p, what, what == SEQ_MIX_PAN ? p->pan : what == SEQ_MIX_REVERB ? p->reverb : what == SEQ_MIX_CHORUS ? p->chorus : p->volume, -1);
}

/* Sends what is set in INIT of a part and differs from `was` (0 = all of it). */
static void send_init(const seq_part_t *p, const seq_part_t *was)
{
    bool same = was && was->sound == p->sound && was->msb == p->msb && was->lsb == p->lsb && was->program == p->program;
    if (p->sound != 0u && !same) {
        if (p->sound & SEQ_SOUND_MSB) seq_engine_send_cc(p->port, p->channel, 0u, p->msb);
        if (p->sound & SEQ_SOUND_LSB) seq_engine_send_cc(p->port, p->channel, 32u, p->lsb);
        seq_engine_send_program(p->port, p->channel, p->program);
    }
    send_cc(p, SEQ_MIX_VOLUME, p->volume, was ? was->volume : -1);
    send_cc(p, SEQ_MIX_PAN, p->pan, was ? was->pan : -1);
    send_cc(p, SEQ_MIX_REVERB, p->reverb, was ? was->reverb : -1);
    send_cc(p, SEQ_MIX_CHORUS, p->chorus, was ? was->chorus : -1);
}

void app_edited(void)
{
    seq_status_t st;
    seq_engine_status(&st);
    const seq_song_t *was = song;
    song = edit_song();
    seq_engine_change_song(song, edit_map(), edit_part_map());
    unsaved = true;
    hands_moved(edit_part_map());
    pattern_edited(edit_map(), edit_part_map());
    tracks_edited();
    /* the instruments get a new sound, volume... at once */
    const uint8_t *moved = edit_part_map();
    for (uint8_t p = 0; p < song->part_count; p++) {
        uint8_t old = 0u;
        while (old < was->part_count && moved[old] != p) old++;
        const seq_part_t *a = old < was->part_count ? &was->parts[old] : 0, *b = &song->parts[p];
        send_init(b, a && a->port == b->port && a->channel == b->channel ? a : 0);
    }
    /* the section it would start with is gone (only possible while stopped) */
    if (!st.running && st.section < SEQ_MAX_SECTIONS && edit_map()[st.section] == SEQ_NONE) {
        seq_engine_request_section(seq_slot_section(song, 0));
    }
    while (section_bank > 0u && section_bank * CTL_BANK_SIZE >= seq_slot_count(song)) section_bank--;
}

bool app_sections_free(const uint8_t *map, const char *what)
{
    seq_status_t st;
    seq_engine_status(&st);
    if (!st.running) return true;
    const uint8_t used[4] = { st.section, st.pending, st.in_fill ? st.fill_target : SEQ_NONE, st.in_fill ? st.fill_from : SEQ_NONE };
    for (int i = 0; i < 4; i++) {
        if (used[i] >= SEQ_MAX_SECTIONS || map[used[i]] != SEQ_NONE) continue;
        say("%s: %s %s", what, sec_name(used[i]), i == 0 ? "plays now" : "is waiting to play");
        return false;
    }
    return true;
}

void app_send_levels(uint8_t p)
{
    if (p < song->part_count) send_init(&song->parts[p], 0);
    hands_unsent();
}

static void send_all_levels(void)
{
    for (uint8_t p = 0; p < song->part_count; p++) app_send_levels(p);
}

uint8_t app_part_bank(void) { return part_bank; }
void    app_show_part_bank(uint8_t bank) { part_bank = bank; }

/* ---- controls ------------------------------------------------------------ */

static bool plays_song(void);

/* It starts what the screen is about: the chain in SONG, sections everywhere else. */
static void transport(bool start)
{
    if (opening) return;                    /* the song is being replaced */
    if (start) {
        seq_status_t st;
        seq_engine_status(&st);
        if (st.count_in) return;
        if (!st.running && pattern_start()) return;
        if (plays_song() && !(st.running && st.chain)) {
            if (song_start()) seq_engine_request_start();
            return;
        }
        if (!st.running) {
            if (st.chain) seq_engine_request_section(st.section);       /* the chain was only chosen */
            seq_engine_request_start();
        }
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
    seq_status_t st;
    seq_engine_status(&st);
    if (st.tempo_own) {                     /* a change in the chain rules: this does not touch the song */
        int v = (int)st.tempo_x100 + delta_x100;
        if (v < (int)SEQ_TEMPO_MIN_X100) v = (int)SEQ_TEMPO_MIN_X100;
        if (v > (int)SEQ_TEMPO_MAX_X100) v = (int)SEQ_TEMPO_MAX_X100;
        seq_engine_bend_tempo((uint16_t)v);
        say("Tempo: %d.%02d until the next change or STOP, CONTROL has the changes", v / 100, v % 100);
        return;
    }
    int t = (int)tempo + delta_x100;
    if (t < (int)SEQ_TEMPO_MIN_X100) t = (int)SEQ_TEMPO_MIN_X100;
    if (t > (int)SEQ_TEMPO_MAX_X100) t = (int)SEQ_TEMPO_MAX_X100;
    if (t != (int)tempo) unsaved = true;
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

void app_start_section(uint8_t s)
{
    if (opening) return;
    if (seq_section_is_fill(song, s)) {
        say("%s is a fill: it plays before a change of section", sec_name(s));
        return;
    }
    bool playing = seq_engine_running();
    request_section(s);
    if (!playing) start_soon = s;           /* the engine takes the section first */
}

static void start_waiting(void)
{
    seq_status_t st;
    if (start_soon == SEQ_NONE) return;
    seq_engine_status(&st);
    if (!st.running && !opening && st.section != start_soon) return;
    start_soon = SEQ_NONE;
    if (!st.running && !opening) transport(true);
}

/* PLAY shows two banks: the place on the screen as a slot, as a part */
static uint8_t shown_slot(int i) { return (uint8_t)(section_bank / 2u * UI_PLAY_ITEMS + (unsigned)i); }
static uint8_t shown_part(int i) { return (uint8_t)(part_bank / 2u * UI_PLAY_ITEMS + (unsigned)i); }

static void request_slot(uint8_t slot)
{
    uint8_t s = seq_slot_section(song, slot);
    if (s == SEQ_NONE) say("Section %u is empty", slot + 1u);
    else               request_section(s);
}

static void section_button(int button)          /* 0..7 in the bank */
{
    request_slot((uint8_t)(section_bank * CTL_BANK_SIZE + (unsigned)button));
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

/* PLAY: the next or the previous 16 */
static void step_section_page(int dir)
{
    int pages = (seq_slot_count(song) + UI_PLAY_ITEMS - 1) / UI_PLAY_ITEMS;
    if (pages > 1) section_bank = (uint8_t)((section_bank / 2 + pages + dir) % pages * 2);
    step_section_bank(0);
}

/* PLAY: a row for the keys, or, when it has them already, the next 16 */
static void tap_section_bank(int row)
{
    uint8_t bank = (uint8_t)(section_bank / 2u * 2u + (unsigned)row);
    unsigned from = bank * CTL_BANK_SIZE;
    if (bank == section_bank) { step_section_page(1); return; }
    if (from >= seq_slot_count(song)) { say("Sections %u–%u are empty", from + 1u, from + CTL_BANK_SIZE); return; }
    section_bank = bank;
    step_section_bank(0);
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

static bool on_mixer(void);

static void mute_part(uint8_t p)
{
    if (p >= song->part_count) {
        say("Part %u is empty", p + 1u);
        return;
    }
    if (on_mixer() && mixer_solos()) { mixer_solo(p); return; }
    bool on = !seq_engine_muted(p);
    seq_engine_set_mute(p, on);
    say("%s: %u %s%s", on ? "Mute" : "Unmute", p + 1u, seq_part_name(song, p), seq_engine_any_solo() ? ", but SOLO is on" : "");
}

static void toggle_switch_mode(void)
{
    bool bar = seq_engine_switch_mode() != SEQ_SWITCH_BAR;
    seq_engine_set_switch_mode(bar ? SEQ_SWITCH_BAR : SEQ_SWITCH_END);
    unsaved = true;
    say("Switch: at %s", bar ? "next bar" : "section end");
}

static const char *click_outputs(const seq_click_t *c)
{
    return c->outputs == (SEQ_CLICK_OUT_MIDI | SEQ_CLICK_OUT_AUDIO) ? "MIDI + headphones"
         : c->outputs == SEQ_CLICK_OUT_MIDI ? "MIDI only" : "headphones only";
}

void app_set_click(bool on)
{
    seq_click_t c;
    seq_engine_get_click(&c);
    if (c.enabled == on) return;
    c.enabled = on;
    seq_engine_set_click(&c);
    unsaved = true;
}

static void toggle_click(void)
{
    seq_click_t c;
    seq_engine_get_click(&c);
    c.enabled = !c.enabled;
    seq_engine_set_click(&c);
    unsaved = true;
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
    unsaved = true;
    say("Metronome: %s%s", click_outputs(&c), c.enabled ? "" : "  (K = on)");
}

/* ---- projects ------------------------------------------------------------- */

static void failed(const char *what, const char *why)
{
    say("%s: %s", what, why);
    error_at = board_millis();
    error_recent = true;
}

/* The folder FILES shows is the one of the open project. */
static bool project_here(void) { return projects_same_name(project_in, projects_folder()); }

static void read_list(const char *select)
{
    if (projects_list() < 0) failed("Card", "cannot read the folder");
    int i = projects_find(select);
    if (i >= 0) file_sel = i;
    if (file_sel >= projects_count()) file_sel = projects_count() - 1;
    if (file_sel < 0) file_sel = 0;
    (void)import_list(styles);
    if (midi_sel >= import_count()) midi_sel = 0;
    free_mb = storage_free_mb();
}

static char lists_trouble[120];

/* The .ins files on the card: lists of sounds for INIT. */
static int read_lists(void)
{
    int n = sounds_load_card(lists_trouble, sizeof lists_trouble);
    menu_open = false;                      /* it may show names of the old lists */
    parts_new_lists();
    return n;
}

static bool card_ready(const char *what)
{
    if (card == STORAGE_READY) return true;
    failed(what, card == STORAGE_ERROR ? "the card cannot be read" : "no card");
    return false;
}

/* as: another name for it, NULL = the one it has */
static void save_project(const char *as)
{
    static seq_song_t copy;                 /* the song with the mutes set now */
    project_settings_t set;
    char name[PROJECT_NAME_BYTES];
    if (opening || !card_ready("SAVE")) return;

    copy = *song;
    for (uint8_t p = 0; p < copy.part_count; p++) copy.parts[p].mute = seq_engine_muted(p);
    set.tempo_x100 = tempo;
    set.switch_mode = seq_engine_switch_mode();
    pattern_get_click(&set);
    hands_get(&set);

    /* A new file goes to the folder FILES shows, one that is a file already stays in its own. Not
     * on this card: like a new one. */
    char shown[STORAGE_FOLDER_BYTES];
    strcpy(shown, projects_folder());
    if (!as && saved && !project_here()) {
        if (storage_exists(project_in)) projects_go(project_in);
        else                            saved = false;
    }

    /* a project that is not a file yet never replaces one that is */
    if (as)         strcpy(name, as);
    else if (saved) strcpy(name, project);
    else            projects_free_name(project, false, name);
    copy.name = name;
    const char *error = projects_save(name, &copy, &set);
    if (error) {
        read_list(project);
        failed("NOT SAVED", error);
        return;
    }
    strcpy(project, name);
    strcpy(project_in, projects_folder());
    saved = true;
    unsaved = false;
    projects_set_last(project_in, project);
    projects_go(shown);
    read_list(project_here() ? project : "");
    const char *in = strchr(project_in, '/');
    say("Saved: %.40s%s%s", in ? in + 1 : "", in ? "/" : "", project);
}

static char old_name[PROJECT_NAME_BYTES];      /* the file RENAME is for */

static void type_file_name(const char *title, const char *text, void (*done)(const char *))
{
    typing_open(title, text, PROJECT_NAME_BYTES, done);
}

/* false: the name is taken, another one is typed */
static bool new_name(const char *text, char name[PROJECT_NAME_BYTES], void (*done)(const char *))
{
    char t[PROJECT_NAME_BYTES + 32u];
    projects_clean_name(text, name);
    if (!projects_exists(name)) return true;
    snprintf(t, sizeof t, "There is a project %.30s, another name:", name);
    type_file_name(t, name, done);
    return false;
}

static void save_as_done(const char *text)
{
    char name[PROJECT_NAME_BYTES];
    if (opening || !card_ready("SAVE AS") || !new_name(text, name, save_as_done)) return;
    save_project(name);
}

static void save_as(void)
{
    char name[PROJECT_NAME_BYTES];
    if (opening || !card_ready("SAVE AS")) return;
    char title[64];
    const char *in = strrchr(projects_folder(), '/');
    projects_free_name(project, saved, name);
    if (in) snprintf(title, sizeof title, "Save as a new project in %.24s, its name", in + 1);
    type_file_name(in ? title : "Save as a new project, its name", name, save_as_done);
}

static void rename_done(const char *text)
{
    char name[PROJECT_NAME_BYTES], last[PROJECT_NAME_BYTES], in[STORAGE_FOLDER_BYTES];
    if (opening || !card_ready("RENAME")) return;
    projects_clean_name(text, name);
    if (strcmp(name, old_name) == 0) return;
    if (!projects_same_name(name, old_name) && !new_name(text, name, rename_done)) return;
    const char *error = projects_rename(old_name, name);
    if (error) {
        read_list(old_name);
        failed("RENAME", error);
        return;
    }
    if (projects_last(in, last) && strcmp(last, old_name) == 0 && projects_same_name(in, projects_folder())) projects_set_last(in, name);
    if (saved && project_here() && strcmp(project, old_name) == 0) strcpy(project, name);     /* the one that is open */
    read_list(name);
    say("Renamed: %s", name);
}

static void rename_file(void)
{
    const projects_entry_t *e = projects_entry(file_sel);
    if (opening || !card_ready("RENAME")) return;
    if (e == 0) { say("RENAME: no project chosen"); return; }
    snprintf(old_name, sizeof old_name, "%.47s", e->name);
    type_file_name("New name of the project", old_name, rename_done);
}

static void copy_file(void)
{
    const projects_entry_t *e = projects_entry(file_sel);
    char from[PROJECT_NAME_BYTES], to[PROJECT_NAME_BYTES];
    if (opening || !card_ready("COPY")) return;
    if (e == 0) { say("COPY: no project chosen"); return; }
    snprintf(from, sizeof from, "%.47s", e->name);
    projects_free_name(from, true, to);
    const char *error = projects_copy(from, to);
    read_list(error ? from : to);
    if (error) failed("COPY", error);
    else       say("Copied: %s", to);
}

static void open_project(const char *name)
{
    const char *error;
    const seq_song_t *s = projects_load(name, &opening_set, &error);
    if (s == 0) { failed(name, error); return; }
    strcpy(opening_in, projects_folder());
    opening = s;                            /* finish_open() goes on when the engine has stopped */
    opening_from = FROM_CARD;
}

static void new_project(void)
{
    opening = projects_empty(&opening_set);
    opening_from = FROM_NOTHING;
}

static void import_project(void)
{
    const char *error;
    const seq_song_t *s = import_song(&opening_set, &error);
    if (s == 0) { failed("IMPORT", error); return; }
    opening = s;
    opening_from = FROM_MIDI;
}

/* The metronome of a file that does not say where: on the synthesizer of the drums, there it is heard. */
static void find_click(project_settings_t *s)
{
    for (uint8_t p = 0; !s->click_set && p < song->part_count; p++) {
        if (song->parts[p].channel != 9u) continue;
        s->click.port = song->parts[p].port;
        s->click.channel = 9u;
        s->click_set = true;
    }
}

static void use_settings(const project_settings_t *s)
{
    tempo = s->tempo_x100;
    seq_engine_set_tempo(tempo);
    seq_engine_set_switch_mode(s->switch_mode);
    pattern_use_click(s);
    hands_set(s);
}

static void show_tab(int tab);

static void finish_open(void)
{
    if (opening == 0) return;
    if (seq_engine_running()) {
        seq_engine_request_stop();
        return;
    }
    const seq_song_t *s = opening;
    opening = 0;
    if (!seq_engine_set_song(s)) {
        failed("OPEN", "cannot play this project");
        return;
    }
    if (opening_from != FROM_NOTHING) projects_use();
    typing_cancel();
    song = edit_load(s);                    /* s is in use until here, not the version this overwrites */
    (void)seq_engine_set_song(song);
    devices_new_song();
    sections_reset();
    parts_reset();
    harms_reset();
    mixer_reset();
    song_reset();
    tracks_reset();
    control_reset();
    chords_reset();
    pattern_reset();
    send_all_levels();
    if (screen == UI_SCREEN_SECTION) screen = UI_SCREEN_SECTIONS;
    sections_layer(false);
    menu_open = false;
    find_click(&opening_set);
    use_settings(&opening_set);
    snprintf(project, sizeof project, "%s", s->name);
    if (opening_from == FROM_CARD) strcpy(project_in, opening_in);
    saved = opening_from == FROM_CARD;
    unsaved = opening_from == FROM_MIDI;
    section_bank = part_bank = 0u;
    if (opening_from == FROM_MIDI) {
        midi_files = false;
        if (import_is_style()) {
            show_tab(1);
            say("Imported: %s, START plays %s, SAVE makes the file", project, seq_section_name(song, 0));
            return;
        }
        show_tab(3);
        if (song->chain_count > 1u) seq_engine_chain(0);        /* START plays all of it */
        say("Imported: %s, START plays it, SAVE makes the file", project);
        return;
    }
    if (opening_from == FROM_NOTHING) { say("%s: empty, SAVE makes the file", project); return; }
    projects_set_last(project_in, project);
    say("Opened: %s", project);
}

static void ask_open(void)
{
    const projects_entry_t *e = projects_entry(file_sel);
    if (opening || !card_ready("OPEN")) return;
    if (e == 0) { say("OPEN: no project chosen"); return; }
    if (!unsaved && !seq_engine_running()) {
        open_project(e->name);
        return;
    }
    snprintf(ask_name, sizeof ask_name, "%.47s", e->name);
    snprintf(ask_title, sizeof ask_title, "Open \"%s\"?", ask_name);
    ask_line1 = unsaved ? "Changes of the project that is open now are not saved and will be lost." : "The song will stop.";
    ask_line2 = unsaved && seq_engine_running() ? "The song will stop." : "";
    ask_destructive = unsaved;
    ask = ASK_OPEN;
}

static void ask_new(void)
{
    if (opening) return;
    if (!unsaved && !seq_engine_running()) { new_project(); return; }
    snprintf(ask_title, sizeof ask_title, "New empty project?");
    ask_line1 = unsaved ? "Changes of the project that is open now are not saved and will be lost." : "The song will stop.";
    ask_line2 = unsaved && seq_engine_running() ? "The song will stop." : "";
    ask_destructive = unsaved;
    ask = ASK_NEW;
}

/* The instrument most parts play on now. */
static uint8_t usual_output(void)
{
    uint8_t best = 0u;
    int most = 0;
    for (uint8_t p = 0; p < song->part_count; p++) {
        int n = 0;
        for (uint8_t q = 0; q < song->part_count; q++) n += song->parts[q].port == song->parts[p].port;
        if (n > most) { most = n; best = song->parts[p].port; }
    }
    return best;
}

static void look_in(void)                       /* the file chosen in the list */
{
    const storage_file_t *f = import_file(midi_sel);
    if (opening || !card_ready("IMPORT")) return;
    if (f == 0) { say("IMPORT: no %s chosen", styles ? "style" : "MIDI file"); return; }
    const char *error = import_open(midi_sel, usual_output());
    if (error) { failed(f->name, error); return; }
    screen = UI_SCREEN_IMPORT;
}

#define IMPORT_VIEW "import.txt"                /* on the card: "midi" or "styles" */

static void read_import_view(void)
{
    char b[8];
    int32_t n = storage_read(IMPORT_VIEW, (uint8_t *)b, sizeof b);
    styles = n >= 6 && memcmp(b, "styles", 6) == 0;
    midi_sel = 0;
}

static void show_midi_files(bool on, bool of_styles)
{
    if (on && opening) return;                  /* reading the list uses the memory it is in */
    if (on && !card_ready("IMPORT")) return;
    if (on && styles != of_styles) {
        midi_sel = 0;
        styles = of_styles;
        (void)storage_write(IMPORT_VIEW, (const uint8_t *)(styles ? "styles" : "midi"), styles ? 6u : 4u);
    }
    both_shown = on && midi_files;
    if (on) read_list("");                      /* files may be new in the simulator */
    midi_files = on;
}

static void ask_import(void)
{
    if (opening) return;
    if (import_problem()) { failed("IMPORT", import_problem()); return; }
    if (!unsaved && !seq_engine_running()) { import_project(); return; }
    snprintf(ask_title, sizeof ask_title, "Import \"%.40s\" as a new project?", import_name());
    ask_line1 = unsaved ? "Changes of the project that is open now are not saved and will be lost." : "The song will stop.";
    ask_line2 = unsaved && seq_engine_running() ? "The song will stop." : "";
    ask_destructive = unsaved;
    ask = ASK_IMPORT;
}

static void ask_delete(void)
{
    const projects_entry_t *e = projects_entry(file_sel);
    if (opening || !card_ready("DELETE")) return;
    if (e == 0) { say("DELETE: no project chosen"); return; }
    snprintf(ask_name, sizeof ask_name, "%.47s", e->name);
    snprintf(ask_title, sizeof ask_title, "Delete file \"%s\"?", ask_name);
    ask_line1 = "UNDO cannot restore a deleted file.";
    ask_line2 = "The backup of its previous version (.bak) is deleted too.";
    ask_destructive = true;
    ask = ASK_DELETE;
}

static void answer(bool yes)
{
    int what = ask;
    ask = ASK_NOTHING;
    if (!yes || what == ASK_NOTHING) return;
    if (what == ASK_INSTRUMENT) {
        (void)devices_do(DEV_DELETE);
    } else if (what == ASK_UNLEARN) {
        mapping_clear_all();
    } else if (what == ASK_NEW) {
        new_project();
    } else if (what == ASK_IMPORT) {
        import_project();
    } else if (what == ASK_OPEN) {
        if (card_ready("OPEN")) open_project(ask_name);
    } else if (card_ready("DELETE")) {
        bool ok = projects_delete(ask_name);
        if (project_here() && strcmp(ask_name, project) == 0) {       /* still in memory, SAVE brings it back */
            saved = false;
            unsaved = true;
        }
        read_list("");
        if (ok) say("Deleted: %s", ask_name);
        else    failed("DELETE", "card error");
    }
}

static void ask_unlearn(void)
{
    int n = mapping_used();
    if (n == 0) { say("MAPPING: nothing learned"); return; }
    mapping_learn(false);
    snprintf(ask_title, sizeof ask_title, "Clear all %d learned control%s?", n, n == 1 ? "" : "s");
    ask_line1 = "UNDO cannot restore them.";
    ask_line2 = "The built-in functions of the controllers stay.";
    ask_destructive = true;
    ask = ASK_UNLEARN;
}

static void ask_instrument(void)
{
    if (!devices_may_delete()) return;
    snprintf(ask_title, sizeof ask_title, "Delete %s \"%s\"?", devices_direct() ? "device" : "instrument", devices_name((uint8_t)devices_selected()));
    ask_line1 = "UNDO cannot restore it.";
    ask_line2 = devices_direct() ? "It comes back when you plug it in, or open a project that plays on it." : "A project that has it brings it back when it is opened.";
    ask_destructive = true;
    ask = ASK_INSTRUMENT;
}

static void map_action(int a)
{
    if (a == 0)      mapping_learn(!mapping_learning());
    else if (a == 1) mapping_clear();
    else             ask_unlearn();
}

static void move_file(int d)
{
    int *sel = midi_files ? &midi_sel : &file_sel, n = midi_files ? import_count() : projects_count(), i = *sel + d;
    if (i >= n) i = n - 1;
    *sel = i < 0 ? 0 : i;
}

static void next_page(void)
{
    int *sel = midi_files ? &midi_sel : &file_sel, i = (*sel / UI_FILE_ROWS + 1) * UI_FILE_ROWS;
    *sel = i < (midi_files ? import_count() : projects_count()) ? i : 0;
}

/* The row chosen in FILES is a folder, or "..". */
static bool on_folder(void)
{
    const projects_entry_t *e = midi_files ? 0 : projects_entry(file_sel);
    const storage_file_t *f = midi_files ? import_file(midi_sel) : 0;
    return card == STORAGE_READY && ((e && e->folder) || (f && f->folder));
}

static void enter_folder(void)
{
    if (opening) return;                        /* reading the list uses the memory it is in */
    int row = midi_files ? import_enter(midi_sel) : projects_enter(file_sel);
    if (row < 0) { say("This folder is too deep"); return; }
    if (midi_files) midi_sel = row; else file_sel = row;
}

/* false: it is the first one */
static bool leave_folder(void)
{
    if (screen != UI_SCREEN_FILES || card != STORAGE_READY || !strchr(midi_files ? import_folder() : projects_folder(), '/')) return false;
    if (opening) return true;
    int row = midi_files ? import_up() : projects_up();
    if (row >= 0) { if (midi_files) midi_sel = row; else file_sel = row; }
    return true;
}

static void file_action(int a)
{
    if (on_folder()) {
        if (a == UI_OPEN) { enter_folder(); return; }
        if (!midi_files && (a == UI_RENAME || a == UI_COPY || a == UI_DELETE)) { say("%s is only for projects", a == UI_RENAME ? "RENAME" : a == UI_COPY ? "COPY" : "DELETE"); return; }
    }
    switch (a) {
    case UI_OPEN:    if (midi_files) look_in(); else ask_open(); break;
    case UI_IMPORT:  show_midi_files(!midi_files || !both_shown, midi_files != styles); break;
    case UI_SAVE:    save_project(NULL); break;
    case UI_SAVE_AS: save_as(); break;
    case UI_RENAME:  if (midi_files) say("RENAME is only for projects"); else rename_file(); break;
    case UI_COPY:    if (midi_files) say("COPY is only for projects"); else copy_file(); break;
    case UI_DELETE:  if (midi_files) say("DELETE is only for projects"); else ask_delete(); break;
    case UI_NEW:     ask_new(); break;
    default:         say("%s: Coming soon", ui_file_action_name[a]); break;
    }
}

static void check_card(uint32_t now)
{
    if ((uint32_t)(now - card_at) < CARD_MS || opening) return;
    card_at = now;
    storage_state_t s = storage_state();
    if (s == card) return;
    card = s;
    if (s != STORAGE_READY && ask != ASK_NOTHING) ask = ASK_NOTHING;
    if (s != STORAGE_READY) midi_files = false;
    if (s == STORAGE_READY) {
        notice = 0;
        int n = read_lists();
        if (lists_trouble[0]) failed("Lists", lists_trouble);
        else if (n)           say("Card ready: %d list%s of sounds", n, n == 1 ? "" : "s");
        else                  say("Card ready");
        read_import_view();
        read_list(project_here() ? project : "");
        mapping_card();
        devices_card();
        inputs_card();
    } else if (s == STORAGE_ERROR) {
        failed("Card", "cannot be read, FAT32 or exFAT needed");
    } else {
        notice = "CARD REMOVED";
        notice2 = "the song plays on from memory";
        notice_at = now;
    }
}

/* ---- menu ----------------------------------------------------------------- */

static void show_tab(int tab);

/* The last command is always PANIC, the one before it REDO. */
static const struct { const char *name; section_op_t op; } section_menu[] = {
    { "New section", SEC_NEW },             { "New fill", SEC_NEW_FILL },
    { "Duplicate section", SEC_DUPLICATE }, { "Start section", SEC_START },
    { "Clear section", SEC_CLEAR },         { "Delete section", SEC_DELETE },
    { "Copy pattern", SEC_COPY },           { "Paste pattern", SEC_PASTE },
    { "Cut pattern", SEC_CUT },             { "Clear pattern", SEC_ERASE },
};
#define SECTION_MENU (int)(sizeof section_menu / sizeof section_menu[0])

static bool on_parts(void) { return screen == UI_SCREEN_PARTS || screen == UI_SCREEN_INIT || screen == UI_SCREEN_MIXER || screen == UI_SCREEN_HARMONY; }
static bool on_harm(void)  { return screen == UI_SCREEN_HARMONY; }
static bool on_mixer(void) { return screen == UI_SCREEN_MIXER; }
/* the field in this column of the row at the top */
static int  part_field(int i) { return on_mixer() ? mixer_param() : screen == UI_SCREEN_INIT ? ui_init_row[i] : i; }

static bool on_pattern(void) { return screen == UI_SCREEN_PATTERN; }
/* a step chosen in the bar of SECTIONS works like one in SONG */
static bool on_bar(void) { return screen == UI_SCREEN_SECTIONS && song_bar_focus(); }
static bool on_tracks(void) { return screen == UI_SCREEN_TRACKS; }
static bool on_control(void) { return screen == UI_SCREEN_CONTROL; }
static bool on_chords(void) { return screen == UI_SCREEN_CHORDS; }
static bool on_devices(void) { return screen == UI_SCREEN_DEVICES; }
static bool on_hands(void) { return screen == UI_SCREEN_HANDS; }
static bool on_inputs(void) { return screen == UI_SCREEN_INPUTS; }
static bool on_metro(void)  { return screen == UI_SCREEN_METRONOME; }
static bool on_import(void) { return screen == UI_SCREEN_IMPORT; }
static bool on_song(void) { return screen == UI_SCREEN_SONG || on_bar(); }
static bool plays_song(void) { return on_song() || on_tracks() || on_control() || on_chords(); }
static bool on_sections(void) { return !on_bar() && (screen == UI_SCREEN_SECTIONS || screen == UI_SCREEN_SECTION); }

static const struct { const char *name; part_op_t op; } part_menu[] = {
    { "New part", PART_NEW },               { "Delete part", PART_DELETE },
    { "Rename part", PART_RENAME },         { "Mute or unmute part", PART_MUTE },   { "Unmute all parts", PART_UNMUTE_ALL },
    { "Send INIT", PART_SEND },             { "No sound", PART_NO_SOUND },
    { "Lock or unlock volume", PART_LOCK }, { "Solo on or off", PART_SOLO },
};
#define PART_MENU (int)(sizeof part_menu / sizeof part_menu[0])

static const char *const device_menu[] = {      /* the last one is not of devices_op_t */
    "New instrument", "Copy instrument", "Delete instrument", "Add zone", "Delete zone", "Rename instrument"
};
#define DEVICE_MENU (int)(sizeof device_menu / sizeof device_menu[0])

#define OP_NEW_PATTERN (section_op_t)-1
#define OP_NEW_PART    (section_op_t)-2
static const struct { const char *name; section_op_t op; } pattern_menu[] = {
    { "New pattern", OP_NEW_PATTERN },      { "New part", OP_NEW_PART },
    { "Copy pattern", SEC_COPY },           { "Paste pattern", SEC_PASTE },
    { "Cut pattern", SEC_CUT },             { "Clear pattern", SEC_ERASE },
    { "Start section", SEC_START },
};
#define PATTERN_MENU (int)(sizeof pattern_menu / sizeof pattern_menu[0])

static void menu_add(const char *name, bool on)
{
    menu[menu_count++] = (ui_menu_item_t){ name, !on, false, false };
}

static void toggle_menu(void)
{
    if (ask != ASK_NOTHING || typing_on()) return;
    menu_open = !menu_open;
    choice = -1;
    if (!menu_open) return;
    menu_count = menu_sel = 0;
    if (on_sections()) {
        for (int i = 0; i < SECTION_MENU; i++) menu_add(section_menu[i].name, true);
    } else if (on_parts()) {
        for (int i = 0; i < PART_MENU; i++) menu_add(part_menu[i].name, true);
    } else if (on_devices()) {
        for (int i = 0; i < DEVICE_MENU; i++) menu_add(device_menu[i], i < 2 || !devices_direct() || (i == DEV_DELETE && !devices_ready((uint8_t)devices_selected())));
    } else if (on_song()) {
        bool step = song_has_step();
        menu_add("Insert a copy of the step", step);
        menu_add("Delete step", step);
        menu_add("Move step earlier", step);
        menu_add("Move step later", step);
        menu_add("Add the chosen section", true);
        menu_add(song_bar_shown() ? "Hide chain in SECTIONS" : "Show chain in SECTIONS", true);
    } else if (on_chords()) {
        menu_add("Add a chord", !chords_has());
        menu_add("Delete the chord", chords_has());
        menu_add("Previous chord", true);
        menu_add("Next chord", true);
        menu_add("In every such section", true);
        menu_add("Delete all chords", song->chord_count > 0);
    } else if (on_control()) {
        menu_add(control_inits() ? "Add an INIT change" : "Add a tempo change", !control_has());
        menu_add(control_inits() ? "Delete the INIT change" : "Delete the tempo change", control_has());
        menu_add("Previous change", true);
        menu_add("Next change", true);
        menu_add("View: 16, 32 or 64 bars", true);
    } else if (on_pattern()) {
        if (pattern_lists()) { menu_add("Insert event", true); menu_add("Delete event", true); }
        for (int i = 0; i < PATTERN_MENU; i++) menu_add(pattern_menu[i].name, true);
        if (pattern_selects()) { menu_add("Select all notes", true); menu_add("Select none", pattern_selected() > 0); menu_add("Delete chosen notes", pattern_selected() > 0); }
    } else {
        menu_add("Save project", card == STORAGE_READY);
        menu_add("Save as a new project", card == STORAGE_READY);
        menu_add("Open a project", card == STORAGE_READY);
        menu_add("New empty project", true);
        menu_add("Import a MIDI file", card == STORAGE_READY);
        menu_add("Import a Yamaha style", card == STORAGE_READY);
        menu_add("Unmute all parts", true);
        menu_add("Right hand: R1-R4", true);
    }
    menu_add("Redo", edit_undo_map(1) != 0);
    menu_add("PANIC: all notes off", true);
    menu[menu_count - 1].red = true;
}

/* ---- a list of values in place of the menu ---- */

#define CHOICE_ROWS (choice_count > UI_MENU_MAX ? UI_MENU_MAX - 1 : UI_MENU_MAX)

static void choice_get(int param, int i, ui_menu_item_t *item)
{
    if (on_harm())         harms_choice(param, i, item);
    else if (on_parts())   parts_choice(param, i, item);
    else if (on_pattern()) pattern_choice(param, i, item);
    else if (on_tracks())  tracks_choice(param, i, item);
    else if (on_control()) control_choice(param, i, item);
    else if (on_chords())  chords_choice(param, i, item);
    else if (on_devices()) devices_choice(param, i, item);
    else if (on_hands())   hands_choice(param, i, item);
    else if (on_inputs())  inputs_choice(param, i, item);
    else if (on_metro())   metronome_choice(param, i, item);
    else if (on_import())  import_choice(param, i, item);
    else if (on_song())    song_choice(param, i, item);
    else                   sections_choice(param, i, item);
}

static void fill_choices(void)
{
    int first = choice_page * CHOICE_ROWS;
    menu_count = menu_sel = 0;
    for (int i = first; i < choice_count && i < first + CHOICE_ROWS; i++) {
        choice_get(choice, i, &menu[menu_count]);
        if (menu[menu_count].now) menu_sel = menu_count;
        menu_count++;
    }
    if (choice_count > UI_MENU_MAX) menu_add("More…", true);
}

/* true when the field has a list, or said why not */
static bool open_choices(int param)
{
    if (ask != ASK_NOTHING) return false;
    if (on_harm()) {
        choice_count = harms_choices(param);
        if (choice_count == 0) return true;             /* it said why */
    } else if (on_parts()) {
        choice_count = parts_choices(param);
        if (choice_count == 0 || model.part >= song->part_count) return false;
        parts_param(param);
    } else if (on_pattern()) {
        choice_count = pattern_choices(param);
        if (choice_count == 0) return false;
        pattern_param(param);
    } else if (on_tracks()) {
        choice_count = tracks_choices(param);
        if (choice_count == 0) return false;
        tracks_param(param);
    } else if (on_control()) {
        choice_count = control_choices(param);
        if (choice_count == 0) return false;
        control_param(param);
    } else if (on_chords()) {
        choice_count = chords_choices(param);
        if (choice_count == 0) return false;
    } else if (on_hands()) {
        choice_count = hands_choices(param);
        if (choice_count == 0) return true;
    } else if (on_metro()) {
        choice_count = metronome_choices(param);
        if (choice_count == 0) return true;
    } else if (on_inputs()) {
        choice_count = inputs_choices(param);
        if (choice_count == 0) return true;
    } else if (on_devices()) {
        choice_count = devices_choices(param);
        if (choice_count == 0) return true;             /* it said why */
        devices_param(param);
    } else if (on_import()) {
        choice_count = import_choices(param);
        if (choice_count == 0) return true;             /* it only shows something */
        import_param(param);
    } else if (on_song()) {
        choice_count = song_choices(param);
        if (choice_count == 0) return false;
        song_param(param);
    } else {
        if (param != UI_P_NAME && param != UI_P_TYPE && param != UI_P_FILL && param != UI_P_HARMONY && param != UI_P_CHORD) return false;
        sections_param(param);
        choice_count = sections_choices(param);
        if (choice_count == 0) return true;
    }
    choice = param;
    choice_page = 0;
    menu_open = true;
    message[0] = 0;
    for (int i = 0; i < choice_count; i++) {        /* the page with the value set now */
        ui_menu_item_t it;
        choice_get(param, i, &it);
        if (it.now) choice_page = i / CHOICE_ROWS;
    }
    fill_choices();
    return true;
}

static void undo(int dir)
{
    if (ask != ASK_NOTHING || opening || typing_on()) return;
    menu_open = false;
    pattern_finish();                       /* then undo takes back the recording */
    const seq_song_t *was = song;
    sections_undo(dir);
    if (song != was && dir < 0) hands_undone();
    if (song != was) parts_moved(edit_part_map(), was->part_count);
}

/* RIGHT HAND or INPUTS waits for a key that is to be a limit */
static bool hands_pick(void)
{
    return !menu_open && ask == ASK_NOTHING && !opening && model.rec == 0 && ((on_hands() && hands_picks()) || (on_inputs() && inputs_picks()) || (on_harm() && harms_picks()));
}

static void open_hands(int i)                   /* i >= 0: with the list of parts for it */
{
    if (ask != ASK_NOTHING || opening) return;
    if (screen != UI_SCREEN_PLAY && screen != UI_SCREEN_HANDS) show_tab(0);
    if (screen != UI_SCREEN_HANDS) hands_first_param();         /* no key is taken until a limit is chosen */
    screen = UI_SCREEN_HANDS;
    if (i < 0) return;
    hands_select(i);
    (void)open_choices(HANDS_P_PART);
}

static void menu_do(int i)
{
    if (i >= menu_count) return;
    if (choice >= 0) {
        if (choice_count > UI_MENU_MAX && i == menu_count - 1) {
            choice_page = (choice_page + 1) * CHOICE_ROWS < choice_count ? choice_page + 1 : 0;
            fill_choices();
            return;
        }
        menu_open = false;
        i += choice_page * CHOICE_ROWS;
        if (on_harm())         harms_choose(choice, i);
        else if (on_parts())   parts_choose(choice, i);
        else if (on_pattern()) pattern_choose(choice, i);
        else if (on_tracks())  tracks_choose(choice, i);
        else if (on_control()) { if (control_choose(choice, i)) (void)open_choices(choice); }
        else if (on_chords())  { if (chords_choose(choice, i)) (void)open_choices(chords_param_now()); }
        else if (on_devices()) devices_choose(choice, i);
        else if (on_hands())   hands_choose(choice, i);
        else if (on_inputs())  inputs_choose(choice, i);
        else if (on_metro())   metronome_choose(choice, i);
        else if (on_import())  import_choose(choice, i);
        else if (on_song())    song_choose(choice, i);
        else                   sections_choose(choice, i);
        return;
    }
    menu_open = false;
    if (i == menu_count - 1) {
        seq_engine_request_panic();
        say("PANIC: all notes off");
    } else if (i == menu_count - 2) {
        undo(1);
    } else if (on_parts()) {
        if (part_menu[i].op == PART_RENAME) parts_rename(); else parts_do(part_menu[i].op);
    } else if (on_devices()) {
        if (i == DEV_DELETE) ask_instrument(); else if (i == DEVICE_MENU - 1) devices_type_name(); else (void)devices_do((devices_op_t)i);
    } else if (on_song()) {
        if (i == 0) song_insert(); else if (i == 1) song_delete(); else if (i == 2) song_shift(-1); else if (i == 3) song_shift(1); else if (i == 4) song_add(); else song_bar_show(!song_bar_shown());
    } else if (on_chords()) {
        if (i == 0) (void)chords_add(); else if (i == 1) chords_delete(); else if (i == 4) chords_everywhere(); else if (i == 5) chords_clear(); else chords_next(i == 2 ? -1 : 1);
    } else if (on_control()) {
        if (i == 0) (void)control_add(); else if (i == 1) control_delete(); else if (i == 4) control_view_next(); else control_next(i == 2 ? -1 : 1);
    } else if (on_sections()) {
        sections_do(section_menu[i].op);
    } else if (on_pattern()) {
        if (pattern_lists() && i < 2) { if (i == 0) pattern_insert(); else pattern_delete(); return; }
        if (pattern_lists()) i -= 2;
        if (i >= PATTERN_MENU) {            /* after them: several notes in ROLL */
            i -= PATTERN_MENU;
            if (i == 0) pattern_select_all(); else if (i == 1) pattern_select_none(); else if (pattern_selected() > 0) pattern_delete();
            return;
        }
        if (pattern_menu[i].op == OP_NEW_PATTERN)   pattern_new();
        else if (pattern_menu[i].op == OP_NEW_PART) pattern_new_part();
        else                                        sections_do(pattern_menu[i].op);
    } else if (i == 0) {
        save_project(NULL);
    } else if (i == 1) {
        save_as();
    } else if (i == 2) {
        show_tab(5);
    } else if (i == 3) {
        ask_new();
    } else if (i == 4) {
        show_tab(5);
        show_midi_files(true, false);
    } else if (i == 5) {
        show_tab(5);
        show_midi_files(true, true);
    } else if (i == 7) {
        open_hands(-1);
    } else {
        for (uint8_t p = 0; p < song->part_count; p++) { seq_engine_set_mute(p, false); seq_engine_set_solo(p, false); }
        say("All parts play");
    }
}

static void menu_key(int action)
{
    int i = menu_sel + (action == CTL_LEFT ? -1 : action == CTL_RIGHT ? 1 : action == CTL_UP ? -2 : action == CTL_DOWN ? 2 : 0);
    if (i >= 0 && i < menu_count) menu_sel = i;
    if (action == CTL_ENTER) menu_do(menu_sel);
}

/* ---- screens -------------------------------------------------------------- */

/* The screens one came through, the last one at the end, each only once. PLAY is the
 * bottom: nothing is before it. */
#define WAY_MAX 24
#define BACK_TWICE_MS 600u                      /* BACK on the way to PLAY: a tap more is not for MIXER */
static ui_screen_t way[WAY_MAX], last_screen;
static int         way_count;
static uint32_t    play_at;                     /* BACK has led to PLAY */

/* Another screen since the last call? Called before everything that may change it again. */
static void follow_way(void)
{
    if (screen == last_screen) return;
    int n = 0;
    if (screen != UI_SCREEN_PLAY) {
        for (int i = 0; i < way_count; i++) if (way[i] != screen && way[i] != last_screen) way[n++] = way[i];
        if (last_screen != UI_SCREEN_IMPORT && n < WAY_MAX) way[n++] = last_screen;       /* its file is not kept */
    }
    way_count = n;
    last_screen = screen;
}

int app_screen(void) { return (int)screen; }

const char *app_back_to(void)
{
    follow_way();
    static const char *const name[] = { "PLAY", "FILES", "SECTIONS", "SECTION", "PARTS", "INIT", "PATTERN", "SONG", "MAPPING", "TRACKS", "CONTROL", "DEVICES", "INFO", "IMPORT", "MIXER", "RIGHT HAND", "INPUTS", "HARMONY", "CHORDS", "METRONOME" };
    return name[way_count ? way[way_count - 1] : UI_SCREEN_PLAY];
}

static void show_tab(int tab)
{
    typing_cancel();
    ask = ASK_NOTHING;
    menu_open = false;
    midi_files = tab == 5 && on_import();               /* back to their list */
    if (tab == 5 && screen != UI_SCREEN_FILES && card == STORAGE_READY) {
        int i = project_here() ? projects_find(project) : -1;
        if (i >= 0) file_sel = i;
    }
    if (on_parts() && tab != 4 && (tab == 2 || !pattern_armed())) {      /* one chosen part on all screens */
        uint8_t s, p;
        sections_selected(&s, &p);
        sections_choose_pattern(s, model.part);
    } else if (!on_parts() && tab == 4) {
        uint8_t s, p;
        sections_selected(&s, &p);
        if (p < song->part_count) parts_select(p);
    }
    if (tab == 2) {                         /* the pattern one was looking at */
        uint8_t s, p;
        seq_status_t st;
        seq_engine_status(&st);
        sections_selected(&s, &p);
        if (screen == UI_SCREEN_PLAY && !pattern_armed())   sections_choose_pattern(st.section, p);
    }
    if (tab == 4) parts_view(false);
    screen = tab == 2 ? UI_SCREEN_PATTERN : tab == 5 ? UI_SCREEN_FILES : tab == 1 ? UI_SCREEN_SECTIONS : tab == 4 ? UI_SCREEN_PARTS : tab == 3 ? UI_SCREEN_SONG : UI_SCREEN_PLAY;
    sections_layer(false);
    song_bar_leave();
}

static void open_devices(void)
{
    if (ask != ASK_NOTHING) return;
    show_tab(5);
    screen = UI_SCREEN_DEVICES;
}

static void open_mixer(void)
{
    if (!on_parts()) show_tab(4);               /* with the part chosen elsewhere */
    screen = UI_SCREEN_MIXER;
    parts_view(false);
}

static void open_harmony(void)
{
    if (!on_harm()) harms_first_param();        /* no key is taken until a limit is chosen */
    screen = UI_SCREEN_HARMONY;
    parts_view(false);
}

static void open_init(void)
{
    if (!on_parts()) show_tab(4);
    screen = UI_SCREEN_INIT;
    parts_view(true);
}

static void open_layer(void)
{
    screen = UI_SCREEN_SECTION;
    sections_layer(true);
}

/* as its button does */
static void open_screen(ui_screen_t s)
{
    switch (s) {
    case UI_SCREEN_FILES:     show_tab(5); break;
    case UI_SCREEN_SECTIONS:  show_tab(1); break;
    case UI_SCREEN_SECTION:   show_tab(1); open_layer(); break;
    case UI_SCREEN_PARTS:     show_tab(4); break;
    case UI_SCREEN_INIT:      open_init(); break;
    case UI_SCREEN_MIXER:     open_mixer(); break;
    case UI_SCREEN_HARMONY:   if (!on_parts()) show_tab(4); open_harmony(); break;
    case UI_SCREEN_PATTERN:   show_tab(2); break;
    case UI_SCREEN_SONG:      show_tab(3); break;
    case UI_SCREEN_TRACKS:    show_tab(3); tracks_open(); screen = s; break;
    case UI_SCREEN_CONTROL:   show_tab(3); control_open(); screen = s; break;
    case UI_SCREEN_CHORDS:    show_tab(3); chords_open(); screen = s; break;
    case UI_SCREEN_INPUTS:    show_tab(5); inputs_first_param(); screen = s; break;
    case UI_SCREEN_DEVICES: case UI_SCREEN_METRONOME: case UI_SCREEN_MAPPING: case UI_SCREEN_INFO:
                              show_tab(5); screen = s; break;
    case UI_SCREEN_HANDS:     show_tab(0); hands_first_param(); screen = s; break;
    default:                  show_tab(0); break;
    }
}

static void back(void)
{
    follow_way();
    if (ask != ASK_NOTHING) answer(false);
    else if (menu_open)     menu_open = false;
    else if (typing_on())   typing_cancel();
    else if (screen == UI_SCREEN_MAPPING && mapping_learning()) mapping_learn(false);
    else if (leave_folder()) { }
    else if (screen == UI_SCREEN_FILES && midi_files) show_tab(5);          /* the projects */
    else {
        ui_screen_t to = way_count ? way[way_count - 1] : UI_SCREEN_PLAY;
        if (way_count) way_count--;
        open_screen(to);
        last_screen = screen;
    }
    if (screen == UI_SCREEN_PLAY) play_at = board_millis();
}

static void record(void)
{
    if (ask != ASK_NOTHING || opening || typing_on()) return;
    if (on_chords()) { if (!menu_open) chords_param(CHORDS_P_REC); return; }
    if (!on_pattern() && !pattern_armed()) show_tab(2);
    pattern_record();
}

static void pattern_keys(const struct ctl_cmd *cmd)
{
    int v = cmd->value;
    uint8_t s, p;
    if (pattern_jobs()) {
        switch (cmd->action) {
        case CTL_UP:     pattern_job_move(0, -1); return;
        case CTL_DOWN:   pattern_job_move(0, 1); return;
        case CTL_LEFT:   pattern_job_move(-1, 0); return;
        case CTL_RIGHT:  pattern_job_move(1, 0); return;
        case CTL_ENTER:  pattern_execute(); return;
        case CTL_DELETE: case CTL_INSERT: case CTL_FIRST: case CTL_LAST: return;
        default:         break;
        }
    }
    if (pattern_lists()) {                  /* LIST: the chosen event; Shift: a page */
        int far = v >= 1000 || v <= -1000 ? UI_LIST_ROWS : 1;
        switch (cmd->action) {
        case CTL_UP:     pattern_list_move(-far); return;
        case CTL_DOWN:   pattern_list_move(far); return;
        case CTL_LEFT:   pattern_list_bar(-1); return;
        case CTL_RIGHT:  pattern_list_bar(1); return;
        case CTL_FIRST:  pattern_list_end(-1); return;
        case CTL_LAST:   pattern_list_end(1); return;
        case CTL_INSERT: pattern_insert(); return;
        case CTL_DELETE: pattern_delete(); return;
        default:         break;
        }
    }
    if (pattern_edits()) {                  /* ROLL: the cursor; Shift: an octave, a bar */
        int far = v >= 1000 || v <= -1000 ? 12 : 1;
        switch (cmd->action) {
        case CTL_UP:     pattern_cursor(0, 0, far); return;
        case CTL_DOWN:   pattern_cursor(0, 0, -far); return;
        case CTL_LEFT:   pattern_cursor(v ? 0 : -1, v ? -1 : 0, 0); return;
        case CTL_RIGHT:  pattern_cursor(v ? 0 : 1, v ? 1 : 0, 0); return;
        case CTL_FIRST:  pattern_cursor_end(-1); return;
        case CTL_LAST:   pattern_cursor_end(1); return;
        case CTL_ENTER:  pattern_toggle(); return;
        case CTL_INSERT: pattern_insert(); return;
        case CTL_DELETE: pattern_delete(); return;
        default:         break;
        }
    }
    switch (cmd->action) {
    case CTL_UP:          pattern_scroll(1); break;
    case CTL_DOWN:        pattern_scroll(-1); break;
    case CTL_LEFT:        pattern_page(-1); break;
    case CTL_RIGHT:       pattern_page(1); break;
    case CTL_PAGE:        pattern_next_part(v); break;
    case CTL_FIRST:       pattern_end(-1); break;
    case CTL_LAST:        pattern_end(1); break;
    case CTL_ENTER:       pattern_model(&model); (void)open_choices(model.pat_column); break;
    case CTL_DELETE:      sections_selected(&s, &p); sections_choose_pattern(s, p); sections_do(SEC_ERASE); break;
    case CTL_COPY:        sections_do(SEC_COPY); break;
    case CTL_CUT:         sections_do(SEC_CUT); break;
    case CTL_PASTE:       sections_do(SEC_PASTE); break;
    case CTL_PARAM:       pattern_next_param(v); break;
    case CTL_KNOB:        pattern_change(cmd->index, v, VALUE_KNOB); break;
    case CTL_VALUE_DELTA: pattern_change(-1, v / 100 ? v / 100 : v > 0 ? 1 : -1, VALUE_KEY); break;
    default:              break;
    }
}

static void section_key(const struct ctl_cmd *cmd)
{
    int v = cmd->value;
    switch (cmd->action) {
    case CTL_UP:          sections_move(0, -1); break;
    case CTL_DOWN:        sections_move(0, 1); break;
    case CTL_LEFT:        sections_move(-1, 0); break;
    case CTL_RIGHT:       sections_move(1, 0); break;
    case CTL_PAGE:        sections_page(v); break;
    case CTL_FIRST:       sections_end(-1); break;
    case CTL_LAST:        sections_end(1); break;
    case CTL_ENTER:       if (sections_enter()) open_layer(); break;
    case CTL_INSERT:      sections_do(SEC_INSERT); break;
    case CTL_DELETE:      sections_do(SEC_ERASE); break;
    case CTL_COPY:        sections_do(SEC_COPY); break;
    case CTL_CUT:         sections_do(SEC_CUT); break;
    case CTL_PASTE:       sections_do(SEC_PASTE); break;
    case CTL_PARAM:       sections_next_param(v); break;
    case CTL_KNOB:        sections_change(cmd->index, v, VALUE_KNOB); break;
    case CTL_VALUE_DELTA: sections_change(-1, v / 100 ? v / 100 : v > 0 ? 1 : -1, VALUE_KEY); break;
    default:              break;
    }
}

static void song_key(const struct ctl_cmd *cmd)
{
    int v = cmd->value;
    switch (cmd->action) {
    case CTL_UP:          if (on_bar()) song_bar_leave(); else song_move(0, -1); break;
    case CTL_DOWN:        if (!on_bar()) song_move(0, 1); break;
    case CTL_LEFT:        song_move(-1, 0); break;
    case CTL_RIGHT:       song_move(1, 0); break;
    case CTL_PAGE:        song_page(v); break;
    case CTL_FIRST:       song_end(-1); break;
    case CTL_LAST:        song_end(1); break;
    case CTL_ENTER:       (void)open_choices(SONG_P_SECTION); break;
    case CTL_INSERT:      song_insert(); break;
    case CTL_DELETE:      song_delete(); break;
    case CTL_PARAM:       song_next_param(v); break;
    case CTL_KNOB:        song_change(cmd->index, v, VALUE_KNOB); break;
    case CTL_VALUE_DELTA: song_change(-1, v / 100 ? v / 100 : v > 0 ? 1 : -1, VALUE_KEY); break;
    default:              break;
    }
}

static void part_key(const struct ctl_cmd *cmd)
{
    int v = cmd->value;
    if (on_mixer()) {
        parts_model(&model);
        int cell = model.part % 8, steps = v / 100 ? v / 100 : v > 0 ? 1 : -1;
        switch (cmd->action) {
        case CTL_UP:          mixer_focus(true); mixer_change(cell, UI_PP_VOLUME, v / 100 ? v / 100 : 1); return;
        case CTL_DOWN:        mixer_focus(true); mixer_change(cell, UI_PP_VOLUME, v / 100 ? v / 100 : -1); return;
        case CTL_LEFT:        parts_next(-1); return;
        case CTL_RIGHT:       parts_next(1); return;
        case CTL_ENTER:       (void)open_choices(mixer_param()); return;
        case CTL_DELETE:      mixer_defaults(model.part); return;
        case CTL_PARAM:       mixer_next_param(v); return;
        case CTL_KNOB:        mixer_knob(cmd->index, v); return;
        case CTL_VALUE_DELTA: mixer_change(cell, mixer_param(), steps); return;
        case CTL_INSERT:      return;
        default:              break;
        }
    }
    if (on_harm()) {
        switch (cmd->action) {
        case CTL_UP:          parts_next(-1); return;
        case CTL_DOWN:        parts_next(1); return;
        case CTL_LEFT:        harms_next_param(-1); return;
        case CTL_RIGHT:       harms_next_param(1); return;
        case CTL_ENTER:       (void)open_choices(harms_param_now()); return;
        case CTL_DELETE:      harms_clear(); return;
        case CTL_PARAM:       harms_next_param(v); return;
        case CTL_KNOB:        harms_change(cmd->index, v, VALUE_KNOB); return;
        case CTL_VALUE_DELTA: harms_change(-1, v / 100 ? v / 100 : v > 0 ? 1 : -1, VALUE_KEY); return;
        case CTL_INSERT:      return;
        default:              break;
        }
    }
    if (screen == UI_SCREEN_INIT) {
        switch (cmd->action) {
        case CTL_UP:      parts_change(UI_PP_SOUND, -2, VALUE_KEY); return;
        case CTL_DOWN:    parts_change(UI_PP_SOUND, 2, VALUE_KEY); return;
        case CTL_LEFT:    parts_change(UI_PP_SOUND, -1, VALUE_KEY); return;
        case CTL_RIGHT:   parts_change(UI_PP_SOUND, 1, VALUE_KEY); return;
        case CTL_PAGE:    parts_next(v); return;
        case CTL_FIRST:   parts_first_sound(-1); return;
        case CTL_LAST:    parts_first_sound(1); return;
        case CTL_DELETE:  parts_do(PART_NO_SOUND); return;
        default:          break;
        }
    }
    switch (cmd->action) {
    case CTL_UP:          parts_move(0, -1); break;
    case CTL_DOWN:        parts_move(0, 1); break;
    case CTL_LEFT:        parts_move(-1, 0); break;
    case CTL_RIGHT:       parts_move(1, 0); break;
    case CTL_PAGE:        parts_page(v); break;
    case CTL_FIRST:       parts_end(-1); break;
    case CTL_LAST:        parts_end(1); break;
    case CTL_ENTER:
        parts_model(&model);
        if (model.part == song->part_count)       parts_do(PART_NEW);
        else if (!open_choices(model.part_param)) parts_param(model.part_param);
        break;
    case CTL_INSERT:      parts_do(PART_NEW); break;
    case CTL_DELETE:      parts_do(PART_DELETE); break;
    case CTL_PARAM:       parts_next_param(v); break;
    case CTL_KNOB:        parts_change(part_field(cmd->index), v, VALUE_KNOB); break;
    case CTL_VALUE_DELTA: parts_change(-1, v / 100 ? v / 100 : v > 0 ? 1 : -1, VALUE_KEY); break;
    default:              break;
    }
}

/* the pattern under the cursor, or JOB with the chosen bars */
static void leave_tracks(bool job)
{
    if (job ? tracks_job() : tracks_open_pattern()) screen = UI_SCREEN_PATTERN;
}

static void tracks_key(const struct ctl_cmd *cmd)
{
    int v = cmd->value;
    switch (cmd->action) {
    case CTL_UP:          tracks_move(-1, 0, false); break;
    case CTL_DOWN:        tracks_move(1, 0, false); break;
    case CTL_LEFT:        tracks_move(0, -1, v != 0); break;
    case CTL_RIGHT:       tracks_move(0, 1, v != 0); break;
    case CTL_PAGE:        tracks_page(v); break;
    case CTL_FIRST:       tracks_end(-1); break;
    case CTL_LAST:        tracks_end(1); break;
    case CTL_ENTER:       leave_tracks(false); break;
    case CTL_PARAM:       tracks_next_param(v); break;
    case CTL_KNOB:        tracks_change(cmd->index, v, VALUE_KNOB); break;
    case CTL_VALUE_DELTA: tracks_change(-1, v / 100 ? v / 100 : v > 0 ? 1 : -1, VALUE_KEY); break;
    default:              break;
    }
}

static void control_key(const struct ctl_cmd *cmd)
{
    int v = cmd->value, p = control_param_now();
    switch (cmd->action) {
    case CTL_UP:          control_next(-1); break;
    case CTL_DOWN:        control_next(1); break;
    case CTL_LEFT:        control_move(v ? 0 : -1, v ? -1 : 0); break;
    case CTL_RIGHT:       control_move(v ? 0 : 1, v ? 1 : 0); break;
    case CTL_PAGE:        control_page(v); break;
    case CTL_FIRST:       control_end(-1); break;
    case CTL_LAST:        control_end(1); break;
    case CTL_ENTER:
    case CTL_INSERT:      (void)control_add(); break;
    case CTL_DELETE:      control_delete(); break;
    case CTL_PARAM:       control_next_param(v); break;
    case CTL_KNOB:        control_change(cmd->index, v, VALUE_KNOB); break;
    case CTL_VALUE_DELTA:
        if (!control_inits() && p == CONTROL_P_TEMPO) control_tempo(v);          /* 1, 10 or 0.01 BPM like everywhere */
        else                      control_change(-1, v / 100 ? v / 100 : v > 0 ? 1 : -1, VALUE_KEY);
        break;
    default:              break;
    }
}

static void chords_key(const struct ctl_cmd *cmd)
{
    int v = cmd->value;
    switch (cmd->action) {
    case CTL_UP:          chords_move(-CHORDS_IN_ROW, 0); break;
    case CTL_DOWN:        chords_move(CHORDS_IN_ROW, 0); break;
    case CTL_LEFT:        chords_move(v ? 0 : -1, v ? -1 : 0); break;
    case CTL_RIGHT:       chords_move(v ? 0 : 1, v ? 1 : 0); break;
    case CTL_PAGE:        (void)chords_page(v); break;
    case CTL_FIRST:       chords_end(-1); break;
    case CTL_LAST:        chords_end(1); break;
    case CTL_ENTER:       if (chords_has()) (void)open_choices(CHORDS_P_ROOT); else (void)chords_add(); break;
    case CTL_INSERT:      (void)chords_add(); break;
    case CTL_DELETE:      chords_delete(); break;
    case CTL_PARAM:       chords_next_param(v); break;
    case CTL_KNOB:        chords_change(cmd->index, v, VALUE_KNOB); break;
    case CTL_VALUE_DELTA: chords_change(-1, v / 100 ? v / 100 : v > 0 ? 1 : -1, VALUE_KEY); break;
    default:              break;
    }
}

static void device_key(const struct ctl_cmd *cmd)
{
    int v = cmd->value;
    switch (cmd->action) {
    case CTL_UP:          devices_move(0, -1); break;
    case CTL_DOWN:        devices_move(0, 1); break;
    case CTL_LEFT:        devices_move(-1, 0); break;
    case CTL_RIGHT:       devices_move(1, 0); break;
    case CTL_PAGE:        devices_page(v); break;
    case CTL_FIRST:       devices_move(0, -devices_row((uint8_t)devices_selected())); break;
    case CTL_LAST:        devices_move(0, devices_count() - 1 - devices_row((uint8_t)devices_selected())); break;
    case CTL_ENTER:       (void)open_choices(devices_param_now()); break;
    case CTL_INSERT:      (void)devices_do(devices_direct() ? DEV_NEW : DEV_ADD_ZONE); break;
    case CTL_DELETE:      (void)devices_do(DEV_DELETE_ZONE); break;
    case CTL_PARAM:       devices_next_param(v); break;
    case CTL_KNOB:        devices_change(cmd->index, v, VALUE_KNOB); break;
    case CTL_VALUE_DELTA: devices_change(-1, v / 100 ? v / 100 : v > 0 ? 1 : -1, VALUE_KEY); break;
    default:              break;
    }
}

static void metronome_key(const struct ctl_cmd *cmd)
{
    int v = cmd->value;
    switch (cmd->action) {
    case CTL_UP:          metronome_change(-1, 1, VALUE_KEY); break;
    case CTL_DOWN:        metronome_change(-1, -1, VALUE_KEY); break;
    case CTL_LEFT:        metronome_next_param(-1); break;
    case CTL_RIGHT:       metronome_next_param(1); break;
    case CTL_ENTER:       (void)open_choices(metronome_param_now()); break;
    case CTL_PARAM:       metronome_next_param(v); break;
    case CTL_KNOB:        metronome_change(cmd->index, v, VALUE_KNOB); break;
    case CTL_VALUE_DELTA: metronome_change(-1, v / 100 ? v / 100 : v > 0 ? 1 : -1, VALUE_KEY); break;
    default:              break;
    }
}

static void inputs_key(const struct ctl_cmd *cmd)
{
    int v = cmd->value;
    switch (cmd->action) {
    case CTL_UP:          inputs_select(inputs_selected() - 1); break;
    case CTL_DOWN:        inputs_select(inputs_selected() + 1); break;
    case CTL_LEFT:        inputs_next_param(-1); break;
    case CTL_RIGHT:       inputs_next_param(1); break;
    case CTL_PAGE:        (void)inputs_page(v); break;
    case CTL_FIRST:       inputs_select(0); break;
    case CTL_LAST:        inputs_select(inputs_count() - 1); break;
    case CTL_ENTER:       (void)open_choices(inputs_param_now()); break;
    case CTL_PARAM:       inputs_next_param(v); break;
    case CTL_KNOB:        inputs_change(cmd->index, v, VALUE_KNOB); break;
    case CTL_VALUE_DELTA: inputs_change(-1, v / 100 ? v / 100 : v > 0 ? 1 : -1, VALUE_KEY); break;
    default:              break;
    }
}

static void hands_key(const struct ctl_cmd *cmd)
{
    int v = cmd->value, i = hands_selected();
    switch (cmd->action) {
    case CTL_UP:          if (i > 0) hands_select(i - 1); break;
    case CTL_DOWN:        if (i + 1 < (int)SEQ_HANDS) hands_select(i + 1); break;
    case CTL_LEFT:        hands_next_param(-1); break;
    case CTL_RIGHT:       hands_next_param(1); break;
    case CTL_FIRST:       hands_select(0); break;
    case CTL_LAST:        hands_select((int)SEQ_HANDS - 1); break;
    case CTL_ENTER:       (void)open_choices(hands_param_now()); break;
    case CTL_DELETE:      hands_clear(); break;
    case CTL_PARAM:       hands_next_param(v); break;
    case CTL_KNOB:        hands_change(cmd->index, v, VALUE_KNOB); break;
    case CTL_VALUE_DELTA: hands_change(-1, v / 100 ? v / 100 : v > 0 ? 1 : -1, VALUE_KEY); break;
    default:              break;
    }
}

static void import_key(const struct ctl_cmd *cmd)
{
    int v = cmd->value, at = import_cursor();
    bool taken = false;
    const char *name;
    uint8_t channel;
    uint32_t notes;
    switch (cmd->action) {
    case CTL_UP:          import_move(0, -1); break;
    case CTL_DOWN:        import_move(0, 1); break;
    case CTL_LEFT:        import_move(-1, 0); break;
    case CTL_RIGHT:       import_move(1, 0); break;
    case CTL_ENTER:       ask_import(); break;
    case CTL_INSERT:
    case CTL_DELETE:      if (import_part(at, &taken, &name, &channel, &notes) && taken == (cmd->action == CTL_DELETE)) import_tap(at); break;
    case CTL_PARAM:       import_next_param(v); break;
    case CTL_KNOB:        import_change(cmd->index, v, VALUE_KNOB); break;
    case CTL_VALUE_DELTA: import_change(-1, v / 100 ? v / 100 : v > 0 ? 1 : -1, VALUE_KEY); break;
    default:              break;
    }
}

static void map_key(const struct ctl_cmd *cmd)
{
    switch (cmd->action) {
    case CTL_UP:     mapping_move(0, -1); break;
    case CTL_DOWN:   mapping_move(0, 1); break;
    case CTL_LEFT:   mapping_move(-1, 0); break;
    case CTL_RIGHT:  mapping_move(1, 0); break;
    case CTL_FIRST:  mapping_select(0); break;
    case CTL_LAST:   mapping_select(MAPPING_COUNT - 1); break;
    case CTL_ENTER:  map_action(0); break;
    case CTL_DELETE: map_action(1); break;
    default:         break;
    }
}

/* Keys that depend on the screen. */
static void key(const struct ctl_cmd *cmd)
{
    if (ask != ASK_NOTHING) {
        if (cmd->action == (ask_destructive ? CTL_DELETE : CTL_ENTER)) answer(true);
        return;
    }
    if (menu_open)     { menu_key(cmd->action); return; }
    if (on_sections()) { section_key(cmd); return; }
    if (on_parts())    { part_key(cmd); return; }
    if (on_pattern())  { pattern_keys(cmd); return; }
    if (on_song())     { song_key(cmd); return; }
    if (on_tracks())   { tracks_key(cmd); return; }
    if (on_control())  { control_key(cmd); return; }
    if (on_chords())   { chords_key(cmd); return; }
    if (on_devices())  { device_key(cmd); return; }
    if (on_hands())    { hands_key(cmd); return; }
    if (on_inputs())   { inputs_key(cmd); return; }
    if (on_metro())    { metronome_key(cmd); return; }
    if (on_import())   { import_key(cmd); return; }
    if (screen == UI_SCREEN_MAPPING) { map_key(cmd); return; }
    if (screen == UI_SCREEN_INFO) return;
    bool play = screen == UI_SCREEN_PLAY;
    switch (cmd->action) {
    case CTL_KNOB:   if (play && !opening) mixer_change(cmd->index, UI_PP_PAN, cmd->value); break;
    case CTL_VALUE_DELTA: nudge_tempo(cmd->value); break;
    case CTL_PAGE:   if (play) set_part_bank(part_bank + cmd->value); else move_file(cmd->value * UI_FILE_ROWS); break;
    case CTL_FIRST:  if (play) set_part_bank(0); else move_file(-PROJECTS_MAX); break;
    case CTL_LAST:   if (play) set_part_bank((int)PART_BANKS - 1); else move_file(PROJECTS_MAX); break;
    case CTL_UP:     if (play) nudge_tempo(cmd->value); else move_file(-1); break;
    case CTL_DOWN:   if (play) nudge_tempo(cmd->value); else move_file(1); break;
    case CTL_LEFT:   if (play) step_section(-1); else move_file(-UI_FILE_ROWS); break;
    case CTL_RIGHT:  if (play) step_section(1); else move_file(UI_FILE_ROWS); break;
    case CTL_ENTER:  if (!play) file_action(UI_OPEN); break;
    case CTL_DELETE: if (play) cancel_request(); else file_action(UI_DELETE); break;
    default:         break;
    }
}

static void splash_show(void)
{
    uint16_t *fb = splash_drawn ? 0 : board_fb();
    if (fb == 0) return;
    splash_draw(fb);
    board_fb_flush();
    splash_drawn = true;
}

void app_splash(void)
{
    splash = true;
    splash_drawn = false;
    splash_at = board_millis();
    splash_show();
}

static void splash_end(void)
{
    splash = false;
    message_at = notice_at = board_millis();            /* what was said meanwhile was not seen */
    ui_invalidate();
}

/* While a name is typed: what would change the song or the screen under it. */
static bool waits_for_name(int action)
{
    switch (action) {
    case CTL_RECORD: case CTL_SAVE: case CTL_UNDO: case CTL_REDO: case CTL_MENU: case CTL_SELECT_ALL: case CTL_FADER: case CTL_PART_SELECT:
    case CTL_UP: case CTL_DOWN: case CTL_LEFT: case CTL_RIGHT: case CTL_ENTER: case CTL_DELETE:
    case CTL_INSERT: case CTL_COPY: case CTL_CUT: case CTL_PASTE: case CTL_PARAM: case CTL_KNOB:
    case CTL_VALUE_DELTA: case CTL_PAGE: case CTL_FIRST: case CTL_LAST: case CTL_MIXER: case CTL_INIT: return true;
    default: return false;
    }
}

void app_key(uint8_t usage, uint8_t modifiers)
{
    ctl_cmd_t c;
    if (typing_on())                                    typing_hid(usage, modifiers);
    else if (ctl_from_hid_key(usage, modifiers, &c))    app_command(&c);
}

void app_command(const struct ctl_cmd *cmd)
{
    if (splash) {
        splash_end();
        if (waits_for_name(cmd->action)) return;        /* it was not meant for a screen that was not seen */
    }
    if (typing_on() && waits_for_name(cmd->action)) return;
    follow_way();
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
    case CTL_RECORD:        record(); break;
    case CTL_HAND:          if (!opening) hands_toggle(cmd->value); break;
    case CTL_ONE_TOUCH:     if (!opening) hands_recall(cmd->value); break;
    case CTL_CHORDS_TOGGLE: inputs_toggle(); break;
    case CTL_FADER:
        if (on_pattern() && !pattern_jobs()) { if (ask == ASK_NOTHING && !menu_open) pattern_fader(cmd->index, cmd->value); }
        else if (!opening) mixer_fader(cmd->index, (uint8_t)cmd->value);
        break;
    case CTL_PART_SELECT: {
        uint8_t s, p;
        sections_selected(&s, &p);
        p = (uint8_t)(part_bank * CTL_BANK_SIZE + (unsigned)cmd->value);
        if (p == song->part_count && on_pattern()) {
            sections_choose_pattern(s, p);
            say("Part %u: not there yet", p + 1u);
            break;
        }
        if (p >= song->part_count) { say("Part %u is empty", p + 1u); break; }
        sections_choose_pattern(s, p);
        parts_select(p);
        say("Part: %u %s", p + 1u, seq_part_name(song, p));
        break;
    }
    case CTL_PART_BANK:     set_part_bank(part_bank + cmd->value); break;
    case CTL_PART_BANK_SET: set_part_bank(cmd->value); break;
    case CTL_SWITCH_MODE:   toggle_switch_mode(); break;
    case CTL_CLICK_TOGGLE:  toggle_click(); break;
    case CTL_CLICK_OUTPUT:  cycle_click_output(); break;
    case CTL_TAB:           show_tab(cmd->value); break;
    case CTL_BACK:          back(); break;
    case CTL_MIXER:         if (ask == ASK_NOTHING) { menu_open = false; open_mixer(); } break;
    case CTL_INIT:          if (ask == ASK_NOTHING) { menu_open = false; open_init(); } break;
    case CTL_SAVE:          if (ask == ASK_NOTHING) save_project(NULL); break;
    case CTL_UNDO:          undo(-1); break;
    case CTL_REDO:          undo(1); break;
    case CTL_MENU:          toggle_menu(); break;
    case CTL_SELECT_ALL:    if (on_pattern()) pattern_select_all(); break;
    case CTL_UP: case CTL_DOWN: case CTL_LEFT: case CTL_RIGHT: case CTL_ENTER: case CTL_DELETE:
    case CTL_INSERT: case CTL_COPY: case CTL_CUT: case CTL_PASTE: case CTL_PARAM: case CTL_KNOB:
    case CTL_VALUE_DELTA: case CTL_PAGE: case CTL_FIRST: case CTL_LAST:
                            key(cmd); break;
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
    if (target == UI_KEY) {
        pattern_key(arg, true);
        return true;
    }
    if (target == UI_MIX_MUTE) { mute_part((uint8_t)(part_bank * 8 + arg)); return true; }
    if (target == UI_MIX_LOCK) { mixer_lock((uint8_t)(part_bank * 8 + arg)); return true; }
    if (target == UI_MIX) {
        int x, y;
        touch_point(&x, &y);
        mixer_drag_begin(arg, x, y);
        return false;                       /* a tap, a hold or a swipe is still possible */
    }
    if (!seq_engine_running()) return false;
    if (target == UI_SECTION) { request_slot(shown_slot(arg)); return true; }
    if (target == UI_PART)    { mute_part(shown_part(arg)); return true; }
    if (target == UI_HAND && arg < (int)SEQ_HANDS && hands_has(arg)) { hands_toggle(arg); return true; }
    return false;
}

static void on_tap(ui_target_t target, int arg)
{
    int x, y;
    follow_way();
    switch (target) {
    case UI_POSITION:     say("Go to position: Coming soon"); break;
    case UI_TEMPO:        say("Tempo: turn the encoder, or drag: up = faster, down = slower"); break;
    case UI_PROJECT:      show_tab(screen == UI_SCREEN_PLAY ? 5 : 0); break;
    case UI_SWITCH:       toggle_switch_mode(); break;
    case UI_CLICK:        toggle_click(); break;
    case UI_DEVICES:      open_devices(); break;
    case UI_INSTRUMENT:   devices_tap(arg); break;
    case UI_ZONE:         devices_tap_zone(arg); break;
    case UI_INPUT:        inputs_tap(inputs_first() + arg); break;
    case UI_METRO_TEST:   metronome_test(arg == 0); break;
    case UI_TYPE:         typing_tap(arg); break;
    case UI_NEXT:         cancel_request(); break;
    case UI_FILL:         request_fill(); break;
    case UI_SECTION:      request_slot(shown_slot(arg)); break;
    case UI_SECTION_BANK: tap_section_bank(arg); break;
    case UI_PART:         mute_part(shown_part(arg)); break;
    case UI_HAND:         if (arg >= (int)SEQ_HANDS) open_hands(-1); else if (hands_has(arg)) hands_toggle(arg); else open_hands(arg); break;
    case UI_ONE_TOUCH:    if (!opening) hands_recall(arg); break;
    case UI_HAND_CARD:    if (hands_has(arg)) hands_tap(arg); else open_hands(arg); break;
    case UI_HAND_OP:      if (arg == 0) (void)open_choices(HANDS_P_PART); else if (arg == 1) hands_toggle(hands_selected()); else hands_clear(); break;
    case UI_PART_BANK:                              /* as tap_section_bank() */
        arg += part_bank / 2 * 2;
        set_part_bank(arg == part_bank ? (part_bank / 2 + 1) * 2 : arg);
        break;
    case UI_TAB:
        if (arg < 6)       show_tab(arg);
        else if (arg == 6) undo(-1);
        else if (arg == 7) toggle_menu();
        else if (screen != UI_SCREEN_PLAY || menu_open || ask != ASK_NOTHING || typing_on()) back();
        else if ((uint32_t)(board_millis() - play_at) >= BACK_TWICE_MS) open_mixer();
        break;
    case UI_FILE: {
        int now = midi_files ? midi_sel : file_sel, i = now / UI_FILE_ROWS * UI_FILE_ROWS + arg;
        if (i == now)                                               file_action(UI_OPEN);
        else if (midi_files ? import_file(i) != 0 : projects_entry(i) != 0) move_file(i - now);
        break;
    }
    case UI_FILE_PAGE:    next_page(); break;
    case UI_FILE_ACTION:  file_action(arg); break;
    case UI_IMPORT_PART:  import_tap(arg); break;
    case UI_IMPORT_OP:    if (arg == 0) ask_import(); else if (arg == 3) back(); else import_take(arg == 1); break;
    case UI_MAP:          if (arg == mapping_selected()) map_action(0); else mapping_select(arg); break;
    case UI_MAP_ACTION:   map_action(arg); break;
    case UI_VIEW:         if (arg == 0) show_tab(5); else if (arg == 1) screen = UI_SCREEN_METRONOME; else if (arg == 2) { if (!on_inputs()) inputs_first_param(); screen = UI_SCREEN_INPUTS; } else if (arg == 3) screen = UI_SCREEN_MAPPING; else if (arg == 4) screen = UI_SCREEN_DEVICES; else if (arg == 5) screen = UI_SCREEN_INFO; break;
    case UI_CONFIRM:      answer(arg == 1); break;
    case UI_CHAIN_STEP:   song_tap(arg); break;
    case UI_SONG_VIEW:
        if (arg == 0)      show_tab(3);
        else if (arg == 1) { if (!on_control()) control_open(); screen = UI_SCREEN_CONTROL; }
        else if (arg == 2) { if (!on_tracks()) tracks_open(); screen = UI_SCREEN_TRACKS; }
        else               { if (!on_chords()) chords_open(); screen = UI_SCREEN_CHORDS; }
        break;
    case UI_TRACK:        touch_point(&x, &y); if (tracks_tap(arg, x)) screen = UI_SCREEN_PATTERN; break;
    case UI_CONTROL:      touch_point(&x, &y); control_tap(arg, x); break;
    case UI_CHORD_BAR:    touch_point(&x, &y); if (chords_tap(arg, x)) (void)open_choices(CHORDS_P_ROOT); break;
    case UI_SONG_OP:      if (on_chords()) { if (chords_has()) chords_delete(); else (void)chords_add(); } else if (on_tracks()) leave_tracks(true); else if (on_control()) { if (control_has()) control_delete(); else (void)control_add(); } else song_add(); break;
    case UI_MIX:          mixer_focus(true); parts_select((uint8_t)(part_bank * 8 + arg)); break;
    case UI_MIX_INIT:
        arg += part_bank * 8;
        if (arg >= song->part_count) { say("Part %d is empty", arg + 1); break; }
        parts_select((uint8_t)arg);
        open_init();
        break;
    case UI_MIX_MUTE:     mute_part((uint8_t)(part_bank * 8 + arg)); break;       /* the encoder */
    case UI_MIX_LOCK:     mixer_lock((uint8_t)(part_bank * 8 + arg)); break;
    case UI_HARM:         if (part_bank * 8 + arg == model.part && model.part < song->part_count) (void)open_choices(HARMS_P_RULE); else if (part_bank * 8 + arg < song->part_count) parts_select((uint8_t)(part_bank * 8 + arg)); else say("Part %d is empty", part_bank * 8 + arg + 1); break;
    case UI_HARM_OP:      if (arg == 0) harms_switch(); else harms_usual(); break;
    case UI_MIX_OP:       if (arg == 0) mixer_next_knobs(); else if (arg == 1) mixer_next_buttons(); else { parts_model(&model); mixer_defaults(model.part); } break;
    case UI_PARAM:        if (on_mixer()) { parts_select((uint8_t)(part_bank * 8 + arg)); mixer_focus(false); } else if (on_harm()) harms_param(arg); else if (on_parts()) { if (part_field(arg) == UI_PP_NAME) parts_rename(); else parts_param(part_field(arg)); } else if (on_devices()) devices_tap_param(arg); else if (on_hands()) hands_param(arg); else if (on_inputs()) inputs_param(arg); else if (on_metro()) metronome_param(arg); else if (on_import()) import_param(arg); else if (on_pattern()) pattern_param(arg); else if (on_tracks()) tracks_param(arg); else if (on_control()) control_param(arg); else if (on_chords()) chords_param(arg); else if (on_song()) song_param(arg); else if (arg == UI_P_NAME) sections_rename(); else sections_param(arg); break;
    case UI_PATTERN_VIEW: pattern_view(arg); break;
    case UI_RULER:        pattern_page(arg < UI_ROLL_COLUMNS / 2 ? -1 : 1); break;
    case UI_ROLL:
        if (pattern_boxing()) { pattern_select_end(false); break; }
        touch_point(&x, &y);
        pattern_tap(x, y);
        break;
    case UI_STEP:         pattern_step(arg); break;
    case UI_JOB:          pattern_job(arg); break;
    case UI_EXECUTE:      pattern_execute(); break;
    case UI_STEP_ROW:     touch_point(&x, &y); pattern_step_row(arg, x); break;
    case UI_LIST_ROW:     touch_point(&x, &y); (void)pattern_list_tap(arg, ui_list_column(x)); break;
    case UI_LIST_BUTTON:
        if (arg < 2) pattern_list_move(arg ? UI_LIST_ROWS - 1 : 1 - UI_LIST_ROWS);
        else         pattern_change(-1, arg == 2 ? -1 : 1, VALUE_KEY);
        break;
    case UI_LANE:
        touch_point(&x, &y);
        if (pattern_edits()) pattern_paint(x, y, true);
        else                 say("Velocity: choose ROLL to change it");
        break;
    case UI_PART_CELL:    parts_tap(arg); break;
    case UI_PART_OP:      parts_do((part_op_t)arg); break;
    case UI_PART_VIEW:
        if (arg == 0)      show_tab(4);
        else if (arg == 1) open_mixer();
        else if (arg == 2) open_init();
        else               open_harmony();
        break;
    case UI_SOUND_GROUP:  parts_group(arg); break;
    case UI_SOUND:        parts_tap_sound(arg); break;
    case UI_INIT_OP:      parts_do(arg ? PART_NO_SOUND : PART_SEND); break;
    case UI_BAR_STEP:     song_bar_tap(arg); break;
    case UI_BAR_PAGE:     song_bar_page(1); break;
    case UI_CORNER:       if (on_import()) break; else if (on_devices()) devices_page(1); else if (on_inputs()) { if (!inputs_page(1)) inputs_select(0); } else if (on_metro()) break; else if (on_tracks()) tracks_page(1); else if (on_control()) control_page(1); else if (on_chords()) { if (!chords_page(1)) chords_end(-1); } else if (screen == UI_SCREEN_SONG) song_page(1); else if (screen == UI_SCREEN_SECTION) sections_page(1); else if (screen == UI_SCREEN_INIT) parts_next(1); else if (on_pattern()) pattern_next_part(1); else set_part_bank(part_bank + 1); break;
    case UI_CELL:
        if (on_bar()) { song_bar_leave(); sections_pick(arg / 9, arg % 9); break; }      /* back to the table */
        if (sections_tap(arg / 9, arg % 9)) open_layer();
        break;
    case UI_LAYER_PART:   sections_tap_part(arg); break;
    case UI_SECTION_OP: {
        static const section_op_t op[4] = { SEC_START, SEC_DUPLICATE, SEC_CLEAR, SEC_DELETE };
        sections_do(op[arg]);
        break;
    }
    case UI_MENU_ITEM:    menu_do(arg); break;
    default:              break;
    }
}

static bool on_hold(ui_target_t target, int arg)
{
    follow_way();
    switch (target) {
    case UI_ROLL: {
        int x, y;
        touch_point(&x, &y);
        (void)pattern_select_hold(x, y);
        return false;                       /* the finger goes on: TOUCH_MOVE draws the frame */
    }
    case UI_TRACK: {
        int x, y;
        touch_point(&x, &y);
        tracks_mark(arg, x);
        return false;                       /* the same */
    }
    case UI_CONTROL: {
        int x, y;
        touch_point(&x, &y);
        if (control_pick(arg, x)) toggle_menu();
        return true;
    }
    case UI_CHORD_BAR: {
        int x, y;
        touch_point(&x, &y);
        if (chords_pick(arg, x)) toggle_menu();
        return true;
    }
    case UI_CLICK:        cycle_click_output(); return true;
    case UI_STEP:         pattern_step_accent(arg); return true;
    case UI_LIST_ROW:     if (!pattern_list_tap(arg, -1)) return false; toggle_menu(); return true;
    case UI_LIST_BUTTON:  if (arg >= 2) return false; pattern_list_end(arg ? 1 : -1); return true;
    case UI_SECTION_BANK: step_section_page(-1); return true;
    case UI_SECTION:
        sections_select(seq_slot_section(song, shown_slot(arg)));
        show_tab(1);
        return true;
    case UI_MIX:          parts_select((uint8_t)(part_bank * 8 + arg)); mixer_focus(true); toggle_menu(); return true;
    case UI_PARAM:
        if (on_mixer()) { parts_select((uint8_t)(part_bank * 8 + arg)); mixer_focus(false); (void)open_choices(mixer_param()); return true; }
        return open_choices(on_parts() && !on_harm() ? part_field(arg) : arg);
    case UI_CORNER:
        if (screen == UI_SCREEN_SONG)      song_page(-1);
        else if (on_import())              return false;
        else if (on_devices())             devices_page(-1);
        else if (on_inputs())              (void)inputs_page(-1);
        else if (on_tracks())              tracks_page(-1);
        else if (on_control())             control_page(-1);
        else if (on_chords())              (void)chords_page(-1);
        else if (on_pattern())             pattern_next_part(-1);
        else if (screen == UI_SCREEN_INIT) parts_next(-1);
        else                               return false;
        return true;
    case UI_BAR_STEP:     if (song_bar_pick(arg)) toggle_menu(); return true;
    case UI_BAR_PAGE:     show_tab(3); return true;
    case UI_CELL:         song_bar_leave(); sections_pick(arg / 9, arg % 9); toggle_menu(); return true;
    case UI_CHAIN_STEP:   song_pick(arg); toggle_menu(); return true;
    case UI_LAYER_PART:   if (arg != model.sel_part) sections_tap_part(arg); toggle_menu(); return true;
    case UI_INSTRUMENT:
        if (arg == DEVICES_ROWS || devices_at(devices_first() + arg) < 0) return false;
        devices_tap(arg);
        toggle_menu();
        return true;
    case UI_ZONE: {
        bool there;
        char a[80], b[80];
        if (!devices_zone_text(arg, a, b, sizeof a, &there)) return false;
        devices_tap_zone(arg);
        toggle_menu();
        return true;
    }
    case UI_TAB:          if (arg != 6) return false; undo(1); return true;
    case UI_HAND:         if (arg >= (int)SEQ_HANDS) return false; open_hands(arg); return true;
    case UI_HAND_CARD:    open_hands(arg); return true;
    case UI_ONE_TOUCH:
        if (opening) return false;
        if (hands_set_state(arg) == HANDS_SET_EMPTY) { hands_store(arg); return true; }
        open_hands(-1);                         /* it holds something: ask */
        (void)open_choices(HANDS_P_SET);
        if (menu_open) menu_sel = 2 * arg + 1;  /* "Store in" of this one */
        return true;
    case UI_INPUT:
        if (inputs_first() + arg >= inputs_count()) return false;
        inputs_select(inputs_first() + arg);
        (void)open_choices(INPUTS_P_METHOD);
        return true;
    case UI_PART:         arg = shown_part(arg); show_tab(4); if (arg < song->part_count) parts_select((uint8_t)arg); return true;
    case UI_HARM:
        if (part_bank * 8 + arg >= song->part_count) return false;
        parts_select((uint8_t)(part_bank * 8 + arg));
        (void)open_choices(HARMS_P_RULE);
        return true;
    case UI_PART_CELL:
        if (part_bank * 8 + arg >= song->part_count) return false;
        parts_tap(arg);
        toggle_menu();
        return true;
    default:              return false;         /* still a tap when the finger goes up */
    }
}

static bool touched(touch_event_t e, ui_target_t target, int arg, int steps)
{
    static bool painting;
    static int list_y;                      /* LIST: where the finger was when the rows moved last */
    int x, y;
    switch (e) {
    case TOUCH_DOWN: encoder_hide(target == UI_TRANSPORT); painting = false; touch_point(&x, &list_y); return on_down(target, arg);
    case TOUCH_MOVE:
        if (target == UI_MIX) { touch_point(&x, &y); return mixer_drag(arg, x, y); }
        if (target == UI_LIST_ROW) {          /* a row of the screen = a row of the list */
            touch_point(&x, &y);
            int rows = (list_y - y) / UI_LIST_H;
            if (rows == 0) return painting;
            pattern_list_drag(rows);
            list_y -= rows * UI_LIST_H;
            painting = true;
            return true;
        }
        if (target == UI_TRACK && tracks_marking()) {
            touch_point(&x, &y);
            tracks_mark_drag(x);
            return true;
        }
        if (target == UI_ROLL && pattern_boxing()) {
            touch_point(&x, &y);
            pattern_select_drag(x, y);
            return true;
        }
        if (target != UI_LANE || !pattern_edits()) return false;
        touch_point(&x, &y);
        pattern_paint(x, y, !painting);
        painting = true;
        return true;
    case TOUCH_TAP:  on_tap(target, arg); return true;
    case TOUCH_HOLD: return on_hold(target, arg);
    case TOUCH_UP:
        if (target == UI_KEY) pattern_key(arg, false);
        if (pattern_boxing()) pattern_select_end(true);
        tracks_mark_end();
        return true;
    case TOUCH_SWIPE_Y:
        if (target == UI_ROLL || target == UI_LANE) { pattern_scroll(-6 * steps); return true; }
        if (target == UI_STEP || target == UI_STEP_ROW) { pattern_voices(10 * steps); return true; }
        if (target == UI_SOUND) { parts_sound_page(steps); return true; }
        if (target == UI_INSTRUMENT) { devices_page(steps); return true; }
        if (target == UI_CHAIN_STEP) { song_move(0, steps); return true; }
        if (target != UI_CELL && target != UI_TRACK) return false;
        if (target == UI_TRACK) { set_part_bank(part_bank + steps); return true; }
        song_bar_leave();
        sections_page(steps);
        return true;
    case TOUCH_SWIPE_X:
        if (target == UI_ROLL || target == UI_LANE || target == UI_RULER || target == UI_STEP || target == UI_STEP_ROW) { pattern_page(steps); return true; }
        if (target == UI_BAR_STEP) { song_bar_page(steps); return true; }
        if (target == UI_TRACK) { tracks_page(steps); return true; }
        if (target == UI_CONTROL) { control_page(steps); return true; }
        if (target == UI_CHORD_BAR) { (void)chords_page(steps); return true; }
        if (target != UI_CELL && target != UI_PART_CELL && target != UI_MIX && target != UI_HARM) return false;
        set_part_bank(part_bank + steps);
        return true;
    case TOUCH_DRAG:
        if (target == UI_PARAM) {
            if (on_mixer())        { mixer_focus(false); parts_select((uint8_t)(part_bank * 8 + arg)); mixer_knob(arg, steps); }
            else if (on_harm())    harms_change(arg, steps, VALUE_DRAG);
            else if (on_parts())   parts_change(part_field(arg), steps, VALUE_DRAG);
            else if (on_pattern()) pattern_change(arg, steps, VALUE_DRAG);
            else if (on_tracks())  tracks_change(arg, steps, VALUE_DRAG);
            else if (on_control()) control_change(arg, steps, VALUE_DRAG);
            else if (on_chords())  chords_change(arg, steps, VALUE_DRAG);
            else if (on_devices()) devices_change(arg, steps, VALUE_DRAG);
            else if (on_hands())   hands_change(arg, steps, VALUE_DRAG);
            else if (on_inputs())  inputs_change(arg, steps, VALUE_DRAG);
            else if (on_metro())   metronome_change(arg, steps, VALUE_DRAG);
            else if (on_import())  import_change(arg, steps, VALUE_DRAG);
            else if (on_song())    song_change(arg, steps, VALUE_DRAG);
            else                   sections_change(arg, steps, VALUE_DRAG);
            return true;
        }
        if (target == UI_STEP) return pattern_step_drag(arg, steps);
        if (target != UI_TEMPO) return false;
        nudge_tempo(steps * 100);
        return true;
    }
    return false;
}

static bool on_touch(touch_event_t e, ui_target_t target, int arg, int steps)
{
    bool used = touched(e, target, arg, steps);
    if (used && (e == TOUCH_DOWN || e == TOUCH_TAP || e == TOUCH_HOLD || e == TOUCH_DRAG || e == TOUCH_MOVE)) encoder_touched(target, arg);
    return used;
}

/* ---- encoder ---------------------------------------------------------------- */

void encoder_do_tap(ui_target_t target, int arg)
{
    if (target == UI_TRANSPORT) transport(!seq_engine_running());
    else if (target == UI_CHORD_BAR) { if (chords_tap(arg, -1)) (void)open_choices(CHORDS_P_ROOT); }
    else                        on_tap(target, arg);
}

void encoder_do_key(int row, bool down) { pattern_key(row, down); }
void encoder_do_back(void)              { back(); }

void encoder_do_value(ui_target_t target, int arg, int steps)
{
    if (target == UI_TEMPO)  nudge_tempo(steps * 100);
    if (target == UI_MIX)    mixer_change(arg, UI_PP_VOLUME, steps);
    if (target != UI_PARAM)  return;
    if (on_mixer())          mixer_knob(arg, steps);
    else if (on_harm())      harms_change(arg, steps, VALUE_KEY);
    else if (on_parts())     parts_change(part_field(arg), steps, VALUE_KEY);
    else if (on_pattern())   pattern_change(arg, steps, VALUE_KEY);
    else if (on_tracks())    tracks_change(arg, steps, VALUE_KEY);
    else if (on_control())   control_change(arg, steps, VALUE_KEY);
    else if (on_chords())    chords_change(arg, steps, VALUE_KEY);
    else if (on_devices())   devices_change(arg, steps, VALUE_KEY);
    else if (on_hands())     hands_change(arg, steps, VALUE_KEY);
    else if (on_inputs())    inputs_change(arg, steps, VALUE_KEY);
    else if (on_metro())     metronome_change(arg, steps, VALUE_KEY);
    else if (on_import())    import_change(arg, steps, VALUE_KEY);
    else if (on_song())      song_change(arg, steps, VALUE_KEY);
    else                     sections_change(arg, steps, VALUE_KEY);
}

bool encoder_do_page(ui_target_t target, int dir)
{
    int page = (midi_files ? midi_sel : file_sel) / UI_FILE_ROWS + dir;
    switch (target) {
    case UI_CELL: {
        int row = sections_cell() / 9, here = 0;
        uint8_t order[SEQ_MAX_SECTIONS], s, p;
        seq_section_order(song, order);
        sections_selected(&s, &p);
        while (order[here] != s) here++;
        here = here - row + dir * sections_rows();          /* the first one of that page */
        if (here < 0 || here >= song->section_count) return false;
        song_bar_leave();
        sections_page(dir);
        return true;
    }
    case UI_CHAIN_STEP: {
        int first = model.chain_first + dir * UI_CHAIN_TILES;
        if (first < 0 || first > song->chain_count || first >= (int)SEQ_MAX_STEPS) return false;
        song_page(dir);
        return true;
    }
    case UI_FILE:
        if (page < 0 || page * UI_FILE_ROWS >= (midi_files ? import_count() : projects_count())) return false;
        if (midi_files) midi_sel = page * UI_FILE_ROWS; else file_sel = page * UI_FILE_ROWS;
        return true;
    case UI_INSTRUMENT: {
        int first = devices_first() + dir * DEVICES_ROWS;
        if (first < 0 || first >= devices_count()) return false;
        devices_page(dir);
        return true;
    }
    case UI_INPUT: return inputs_page(dir);
    case UI_CHORD_BAR: return chords_page(dir);
    case UI_MIX:
    case UI_HARM:
    case UI_PART_CELL:
        if (part_bank + dir < 0 || (part_bank + dir) * 8 > song->part_count || part_bank + dir >= (int)PART_BANKS) return false;
        set_part_bank(part_bank + dir);
        return true;
    default: return false;
    }
}

bool encoder_do_moved(ui_target_t target, int arg)
{
    if (target != UI_FILE) return true;
    int *sel = midi_files ? &midi_sel : &file_sel, i = *sel / UI_FILE_ROWS * UI_FILE_ROWS + arg;      /* as Up and Down */
    if (i >= (midi_files ? import_count() : projects_count())) return false;
    *sel = i;
    return true;
}

int encoder_do_selected(ui_target_t target)
{
    switch (target) {
    case UI_CELL:       return sections_cell();
    case UI_CHAIN_STEP: return model.chain_sel - model.chain_first;
    case UI_CHORD_BAR: { int b, q; chords_cursor(&b, &q); return b - chords_first(); }
    case UI_MIX:
    case UI_MIX_INIT:
    case UI_HARM:
    case UI_PART_CELL:  return model.part % 8;
    case UI_FILE:       return (midi_files ? midi_sel : file_sel) % UI_FILE_ROWS;
    case UI_MAP:        return mapping_selected();
    case UI_INSTRUMENT: return devices_row((uint8_t)devices_selected()) - devices_first();
    case UI_ZONE:       return devices_zone();
    case UI_HAND_CARD:  return hands_selected();
    case UI_INPUT:      return inputs_selected() - inputs_first();
    default:            return -1;
    }
}

void encoder_do_cursor(ui_target_t target, int axis, int steps)
{
    if (target == UI_LIST_ROW)      pattern_list_move(steps);
    else if (target == UI_TRACK)    tracks_move(axis ? 0 : steps, axis ? steps : 0, false);
    else if (target == UI_CONTROL)  control_move(axis ? 0 : steps, axis ? steps : 0);
    else if (!pattern_edits())      pattern_page(steps > 0 ? 1 : -1);
    else                            pattern_cursor(axis ? 0 : steps, 0, axis ? steps : 0);
}

bool encoder_do_cursor_press(ui_target_t target, int axis)
{
    if (target == UI_CONTROL) return axis == 0 || control_add();
    if (axis == 0) return target == UI_TRACK || pattern_edits();
    if (target == UI_TRACK) { follow_way(); leave_tracks(false); return true; }
    pattern_toggle();
    return false;
}

int encoder_do_modal(void) { return ask != ASK_NOTHING ? 2 : menu_open ? 1 : 0; }

void encoder_do_menu(int steps, bool press)
{
    menu_sel += steps;
    if (menu_sel < 0) menu_sel = 0;
    if (menu_sel >= menu_count) menu_sel = menu_count - 1;
    if (press) menu_do(menu_sel);
}

bool app_midi(uint16_t vid, uint16_t pid, uint8_t port, uint8_t status, uint8_t d1, uint8_t d2)
{
    const mapping_source_t from = { vid, pid, port };
    const uint8_t m[3] = { status, d1, d2 };
    ctl_cmd_t c;
    mapping_result_t r = mapping_midi(&from, m, board_millis(), &c);
    if (r == MAPPING_COMMAND) app_command(&c);
    return r != MAPPING_PASS;
}

void app_usb_status(uint8_t flags)
{
    uint8_t gone = usb_flags & (uint8_t)~flags;
    uint8_t come = flags & (uint8_t)~usb_flags;
    usb_flags = flags;
    if ((gone & APP_USB_KEYS) != 0u) {
        seq_engine_release_input();
        say("MIDI keyboard disconnected");
    } else if ((come & APP_USB_KEYS) != 0u) {
        say("MIDI keyboard connected");
    }
    if ((gone & APP_USB_MIDI) != 0u) {
        ctl_set_midi_map(ctl_midi_map());      /* forget held buttons and knob positions */
        mixer_forget();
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
    for (uint8_t p = 0; p < SEQ_INSTRUMENTS; p++) {
        for (uint8_t ch = 0; ch < 16u; ch++) {
            uint8_t seen = route_activity(p, ch);
            uint32_t l = act_level[p][ch];
            l = l > 8u ? l * 3u / 4u : 0u;
            if (seen != act_seen[p][ch]) {
                uint32_t hit = 10u + route_last_velocity(p, ch) * (UI_LEVEL_MAX - 10u) / 127u;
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
    if (splash) {
        splash_show();
        if ((uint32_t)(now - splash_at) < SPLASH_MS) return;
        splash_end();
        now = board_millis();
    }
    if (message[0] && (uint32_t)(now - message_at) >= MESSAGE_MS) message[0] = 0;
    if (notice && (uint32_t)(now - notice_at) >= NOTICE_MS) notice = 0;

    model.back_to = app_back_to();
    model.screen = screen;
    model.typing = typing_on();
    sections_model(&model);
    parts_model(&model);
    mixer_model(&model);
    pattern_model(&model);
    song_model(&model);
    if (on_tracks()) tracks_model(&model);
    if (on_control()) control_model(&model);
    if (on_control() || on_chords()) chords_refresh();
    seq_chord_t chord;
    model.chord[0] = 0;
    model.chord_waits = seq_engine_chord_waits();
    if (seq_engine_chord(&chord)) (void)chord_name(&chord, model.chord);
    model.hands_pick = hands_pick() ? 1u + (now / 400u & 1u) : 0u;
    model.menu = menu_open ? menu : 0;
    /* a closed list leaves its number: a field of the screen it was on */
    model.menu_title = !menu_open || choice < 0 ? 0 : on_harm() ? harms_choice_title(choice) : on_parts() ? parts_choice_title(choice) : on_pattern() ? pattern_choice_title(choice) : on_tracks() ? tracks_choice_title(choice) : on_control() ? control_choice_title(choice) : on_chords() ? chords_choice_title(choice) : on_hands() ? hands_choice_title(choice) : on_inputs() ? inputs_choice_title(choice) : on_metro() ? metronome_param_name[choice] : on_devices() ? devices_choice_title(choice) : on_import() ? import_choice_title(choice) : on_song() ? song_choice_title(choice) : sections_choice_title(choice);
    model.menu_count = menu_count;
    model.menu_sel = menu_sel;
    model.confirm.title = ask != ASK_NOTHING ? ask_title : 0;
    model.confirm.line1 = ask_line1;
    model.confirm.line2 = ask_line2;
    model.confirm.button = ask == ASK_DELETE ? "DELETE FILE" : ask == ASK_UNLEARN ? "CLEAR ALL" : ask == ASK_INSTRUMENT ? "DELETE" : ask == ASK_IMPORT ? (ask_destructive ? "DISCARD, IMPORT" : "IMPORT") : ask == ASK_NEW ? (ask_destructive ? "DISCARD, NEW" : "NEW PROJECT") : ask_destructive ? "DISCARD AND OPEN" : "OPEN";
    model.confirm.destructive = ask_destructive;
    model.project = project;
    model.saved = saved;
    model.unsaved = unsaved;
    model.card = card;
    model.free_mb = free_mb;
    model.memory_kb = memory_kb;
    model.seconds = now / 1000u;
    model.dropped = 0u;
    for (uint8_t p = 0; p < SEQ_MIDI_PORTS; p++) model.dropped += midi_out_dropped(p);
    model.file = midi_files ? midi_sel : file_sel;
    model.midi = midi_files;
    model.folder = midi_files ? import_folder() : projects_folder();
    model.here = project_here();
    model.styles = styles;
    model.both_shown = both_shown;
    model.song = song;
    seq_engine_status(&model.st);
    if (model.st.song != song) return;      /* changed a moment ago: section numbers of two versions */
    model.has_change = seq_engine_change(&model.change);
    model.switch_mode = seq_engine_switch_mode();
    seq_engine_get_click(&model.click);
    model.tempo_x100 = model.st.tempo_x100;
    model.mute_mask = model.own_mute = model.solo_mask = 0u;
    for (uint8_t p = 0; p < song->part_count; p++) {
        const seq_part_t *part = &song->parts[p];
        if (seq_engine_silent(p)) model.mute_mask |= 1ul << p;
        if (seq_engine_muted(p))  model.own_mute  |= 1ul << p;
        if (seq_engine_solo(p))   model.solo_mask |= 1ul << p;
        model.level[p] = act_level[part->port][part->channel];
    }
    model.section_bank = section_bank;
    model.part_bank = part_bank;
    model.touch = touch_panel;
    model.keyboard = (usb_flags & APP_USB_KBD) != 0u;
    model.controller = (usb_flags & APP_USB_MIDI) != 0u;
    model.controller2 = ctl_midi_map() == CTL_MIDI_NANOKONTROL2;
    model.midi_in = (usb_flags & APP_USB_KEYS) != 0u || seq_engine_input_count() != 0u;
    model.audio_failed = audio_failed;
    model.message = message;
    model.notice = notice;
    model.notice2 = notice2;
    encoder_model(&model);
    ui_draw(&model);
}

/* ---- main ------------------------------------------------------------------ */

static void setup(const seq_song_t *s)
{
    typing_cancel();
    song = edit_load(s);
    devices_new_song();
    sections_reset();
    parts_reset();
    harms_reset();
    mixer_reset();
    song_reset();
    tracks_reset();
    control_reset();
    chords_reset();
    sections_layer(false);
    menu_open = false;
    start_soon = SEQ_NONE;
    snprintf(project, sizeof project, "%s", s->name ? s->name : "Project");
    saved = unsaved = false;
    ask = ASK_NOTHING;
    opening = 0;
    screen = last_screen = UI_SCREEN_PLAY;
    way_count = 0;
    section_bank = part_bank = 0u;
    message[0] = 0;
    notice = 0;
    midi_out_init();
    seq_engine_init();
    pattern_reset();
    hands_set(NULL);
    seq_engine_set_tempo(tempo);
    devices_apply();
    inputs_apply();
    seq_engine_set_song(song);
    send_all_levels();
    for (uint8_t i = 0; i < BOARD_LED_COUNT; i++) {
        board_led(i, false);
    }
    touch_reset();
    encoder_reset();
    ui_invalidate();
}

static void setup_card(void)
{
    size_t patterns = (pattern_memory_size() + 31u) & ~(size_t)31u;
    size_t n = projects_memory_size(), lists = sounds_memory_size();
    uint32_t all = (uint32_t)(n + lists + edit_memory_size() + patterns + import_memory_size());
    uint8_t *mem = board_memory(all);
    memory_kb = mem ? all / 1024u : 0u;
    projects_init(mem);
    devices_init();
    inputs_init();
    size_t edits = edit_memory_size();
    sounds_init(mem ? mem + n : 0);
    edit_init(mem ? mem + n + lists : 0);
    pattern_init(mem ? mem + n + lists + edits : 0);
    import_init(mem ? mem + n + lists + edits + patterns : 0);
    file_sel = midi_sel = 0;
    midi_files = styles = both_shown = false;
    card = storage_state();
    card_at = board_millis();
    lists_trouble[0] = 0;
    strcpy(project_in, STORAGE_PROJECTS);
    if (card == STORAGE_READY) {
        char name[PROJECT_NAME_BYTES], in[STORAGE_FOLDER_BYTES];
        if (projects_last(in, name) && storage_exists(in)) projects_go(in);
        read_import_view();
        read_list("");
        (void)read_lists();
        mapping_card();
        devices_card();
        inputs_card();
    }
}

void app_init_song(const seq_song_t *s)
{
    setup_card();
    setup(s);
    seq_engine_request_start();             /* play at power-up */
}

void app_init(void)
{
    char name[PROJECT_NAME_BYTES], in[STORAGE_FOLDER_BYTES];
    project_settings_t set;
    const char *error = "cannot read the file";
    setup_card();
    bool last = card == STORAGE_READY && projects_last(in, name);
    const seq_song_t *s = last && projects_same_name(in, projects_folder()) ? projects_load(name, &set, &error) : 0;
    if (s == 0) {
        setup(demo_song());                 /* it waits for PLAY, as a project does */
        if (last)                  failed(name, error);
        else if (lists_trouble[0]) failed("Lists", lists_trouble);
        return;
    }
    projects_use();
    setup(s);
    use_settings(&set);
    strcpy(project_in, in);
    saved = true;
    file_sel = projects_find(project);
    if (file_sel < 0) file_sel = 0;
    if (lists_trouble[0]) failed("Lists", lists_trouble);
    else                  say("Opened: %s", project);
}

static void leds(uint32_t now)
{
    seq_status_t st;
    seq_engine_status(&st);
    uint32_t tick = st.position ? st.position - 1u : 0u;    /* last processed tick */
    bool fast = ((now / 100u) & 1u) != 0u;

    uint32_t dropped = midi_out_dropped(0) + midi_out_dropped(1);
    if (dropped != dropped_seen) {
        dropped_seen = dropped;
        error_at = now;
        error_recent = true;
    } else if (error_recent && (uint32_t)(now - error_at) >= 2000u) {
        error_recent = false;
    }
    board_led(0, st.running);
    board_led(1, st.running && (tick % st.beat_len) < FLASH_TICKS);
    board_led(2, error_recent ? fast : pattern_recording());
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
        if (raw) {
            if (splash) splash_end();
            transport(!seq_engine_running());
        }
    }
    if (ctl_midi_hold(now, &cmd)) app_command(&cmd);

    board_touch_t fingers[BOARD_TOUCH_MAX];
    int n = board_touch(fingers);
    if (n < 0) touch_reset();                   /* a panel that stops answering is not a tap */
    touch_panel = n >= 0;
    if (splash && n > 0) { splash_end(); splash_touch = true; }
    if (n <= 0)            splash_touch = false;
    if (splash_touch)      n = 0;
    touch_update(fingers, n > 0 ? n : 0, now, on_touch);

    bool pressed = false;
    int detents = board_encoder(&pressed);
    if (splash && (detents != 0 || pressed)) { splash_end(); splash_press = true; }
    if (splash_press) {
        splash_press = pressed;
        detents = 0;
        pressed = false;
    }
    encoder_poll(now, detents, pressed);

    uint8_t sec, part;
    sections_selected(&sec, &part);
    parts_model(&model);
    if (!opening) mixer_poll(now);
    if (!opening) hands_follow(&model.st);
    /* where a part is edited one hears that part, elsewhere those of the right hand */
    pattern_poll(on_parts() && !on_mixer() ? model.part : on_pattern() ? part : SEQ_NONE);
    chords_poll(on_chords());
    seq_engine_pick(hands_pick());
    int key = seq_engine_picked();
    if (on_hands())       hands_picked(key);
    else if (on_inputs()) inputs_picked(key);
    else if (on_harm())   harms_picked(key);
    if (sections_open_pattern()) show_tab(2);
    check_card(now);
    mapping_task(now, card == STORAGE_READY, screen == UI_SCREEN_MAPPING);
    devices_task(now, card == STORAGE_READY);
    inputs_task(now, card == STORAGE_READY);
    finish_open();
    start_waiting();

    leds(now);
    update_activity(now);
    draw(now);
}
