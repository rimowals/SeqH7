/*
 * metronome.c - see metronome.h.
 */
#include "metronome.h"
#include "app_priv.h"
#include "devices.h"
#include "pattern.h"
#include "seq_engine.h"
#include <stdio.h>
#include <string.h>

const char *const metronome_param_name[METRO_PARAMS] = { "CLICK", "COUNT-IN", "OUTPUT", "SYNTH", "CHANNEL", "ACCENT", "BEAT", "LEVEL" };
static const char *const output_name[3] = { "both", "MIDI", "phones" };
static const char *const output_long[3] = { "both: synthesizer and headphones", "MIDI: the synthesizer", "headphones of the board" };
static const uint8_t output_mask[3] = { SEQ_CLICK_OUT_MIDI | SEQ_CLICK_OUT_AUDIO, SEQ_CLICK_OUT_MIDI, SEQ_CLICK_OUT_AUDIO };

static int param = METRO_P_CLICK;
static struct { int param, sum; value_source_t from; } turn;

static seq_click_t now(void) { seq_click_t c; seq_engine_get_click(&c); return c; }
static int limit(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

static int output_of(const seq_click_t *c)
{
    for (int i = 0; i < 3; i++) if (c->outputs == output_mask[i]) return i;
    return 0;
}

static int get(int p)
{
    seq_click_t c = now();
    switch (p) {
    case METRO_P_CLICK:   return pattern_click_mode();
    case METRO_P_COUNT:   return pattern_count_in();
    case METRO_P_OUTPUT:  return output_of(&c);
    case METRO_P_SYNTH:   return devices_row(c.port);
    case METRO_P_CHANNEL: return c.channel;
    case METRO_P_ACCENT:  return c.note_accent;
    case METRO_P_BEAT:    return c.note_beat;
    default:              return c.vel_accent;
    }
}

static int choices(int p)
{
    switch (p) {
    case METRO_P_CLICK: case METRO_P_COUNT: case METRO_P_OUTPUT: return 3;
    case METRO_P_SYNTH:   return devices_count();
    case METRO_P_CHANNEL: return 16;
    default:              return 128;
    }
}

static const char *note_text(int note, char *b, size_t n)
{
    const char *drum = now().channel == 9u ? pattern_drum_name(note) : 0;
    if (drum) snprintf(b, n, "%s  %d %s", ui_note_name(note), note, drum);
    else      snprintf(b, n, "%s  %d", ui_note_name(note), note);
    return b;
}

static void set(int p, int v)
{
    char b[48];
    seq_click_t c = now(), was = c;
    v = limit(v, p == METRO_P_LEVEL ? 1 : 0, choices(p) - 1);
    switch (p) {
    case METRO_P_CLICK:   pattern_set_click_mode(v); return;
    case METRO_P_COUNT:   pattern_set_count_in(v); return;
    case METRO_P_OUTPUT:  c.outputs = output_mask[v]; break;
    case METRO_P_SYNTH:   v = devices_at(v); if (v < 0) return; c.port = (uint8_t)v; break;
    case METRO_P_CHANNEL: c.channel = (uint8_t)v; break;
    case METRO_P_ACCENT:  c.note_accent = (uint8_t)v; break;
    case METRO_P_BEAT:    c.note_beat = (uint8_t)v; break;
    default:                                    /* one level for all of it */
        c.vel_accent = (uint8_t)v;
        c.vel_beat = (uint8_t)limit((v * 90 + 63) / 127, 1, 127);
        c.audio_level = (uint8_t)limit((v * 100 + 63) / 127, 1, 127);
        break;
    }
    if (memcmp(&was, &c, sizeof c) != 0) {
        seq_engine_set_click(&c);
        app_unsaved();
        seq_engine_test_click(p != METRO_P_BEAT);
    }
    if (p == METRO_P_OUTPUT)     app_say("Metronome: %s", output_long[output_of(&c)]);
    else if (p == METRO_P_SYNTH) app_say(devices_ready(c.port) ? "The metronome plays on %s, channel %u" : "%s, channel %u: it is not plugged in", devices_name(c.port), c.channel + 1u);
    else if (p == METRO_P_ACCENT || p == METRO_P_BEAT) app_say("%s: %s", metronome_param_name[p], note_text(v, b, sizeof b));
    else { metronome_value(p, b, sizeof b); app_say("Metronome: %s %s", metronome_param_name[p], b); }
}

int  metronome_param_now(void) { return param; }
bool metronome_there(void)     { return devices_ready(now().port); }

bool metronome_used(int p)
{
    return p < METRO_P_SYNTH || p == METRO_P_LEVEL || (now().outputs & SEQ_CLICK_OUT_MIDI) != 0u;
}

void metronome_value(int p, char *b, size_t n)
{
    int v = get(p);
    b[0] = 0;
    switch (p) {
    case METRO_P_CLICK:   snprintf(b, n, "%s", pattern_click_name[v]); break;
    case METRO_P_COUNT:   snprintf(b, n, "%s", pattern_count_name[v]); break;
    case METRO_P_OUTPUT:  snprintf(b, n, "%s", output_name[v]); break;
    case METRO_P_SYNTH:   snprintf(b, n, "%s", devices_name(now().port)); break;
    case METRO_P_CHANNEL: snprintf(b, n, "%d", v + 1); break;
    case METRO_P_ACCENT:
    case METRO_P_BEAT:    snprintf(b, n, "%s", ui_note_name(v)); break;
    case METRO_P_LEVEL:   snprintf(b, n, "%d", v); break;
    default:              break;
    }
}

void metronome_param(int p)
{
    if (p < 0 || p >= METRO_PARAMS) return;
    param = p;
    app_say("%s: hold to choose from a list, or drag up or down", metronome_param_name[p]);
}

void metronome_next_param(int dir) { param = (param + (dir > 0 ? 1 : METRO_PARAMS - 1)) % METRO_PARAMS; }

void metronome_change(int p, int steps, value_source_t from)
{
    if (p < 0) p = param;
    if (p >= METRO_PARAMS || steps == 0) return;
    param = p;
    int div = p >= METRO_P_ACCENT || from == VALUE_KEY ? 1 : from == VALUE_KNOB ? 4 : 3;
    if (turn.param != p || turn.from != from || (turn.sum > 0) != (steps > 0)) turn.sum = 0;
    turn.param = p;
    turn.from = from;
    turn.sum += steps;
    int d = turn.sum / div;
    turn.sum -= d * div;
    if (d != 0) set(p, get(p) + d);
}

int metronome_choices(int p) { return p < 0 || p >= METRO_PARAMS ? 0 : choices(p); }

void metronome_choice(int p, int i, ui_menu_item_t *item)
{
    static char t[UI_MENU_MAX][48];
    char *b = t[i % (int)UI_MENU_MAX];
    memset(item, 0, sizeof *item);
    item->name = b;
    item->now = get(p) == i;
    switch (p) {
    case METRO_P_CLICK:   item->name = pattern_click_name[i]; break;
    case METRO_P_COUNT:   item->name = pattern_count_name[i]; break;
    case METRO_P_OUTPUT:  item->name = output_long[i]; break;
    case METRO_P_SYNTH: {
        int k = devices_at(i);
        snprintf(b, sizeof t[0], k >= 0 && !devices_ready((uint8_t)k) ? "%s  (away)" : "%s", k < 0 ? "?" : devices_name((uint8_t)k));
        break;
    }
    case METRO_P_CHANNEL: snprintf(b, sizeof t[0], i == 9 ? "%d  drums" : "%d", i + 1); break;
    case METRO_P_LEVEL:   snprintf(b, sizeof t[0], "%d", i); break;
    default:              (void)note_text(i, b, sizeof t[0]); break;
    }
}

void metronome_choose(int p, int i) { param = p; set(p, i); }

void metronome_test(bool accent)
{
    seq_click_t c = now();
    if (seq_engine_running()) { app_say("STOP first, then the click can be tried"); return; }
    seq_engine_test_click(accent);
    if ((c.outputs & SEQ_CLICK_OUT_MIDI) && !devices_ready(c.port)) app_say("%s is not plugged in: choose another SYNTH", devices_name(c.port));
    else app_say("%s", accent ? "The first beat of a bar" : "The other beats");
}

void metronome_line(int line, char *b, size_t n)
{
    static const char *const click[3] = { "only while recording", "always when the sequencer plays", "never" };
    static const char *const count[3] = { "recording starts at once", "1 bar of clicks, then it starts", "2 bars of clicks, then it starts" };
    seq_click_t c = now();
    char v[48];
    switch (line) {
    case 0:  snprintf(b, n, "%s", count[pattern_count_in()]); break;
    case 1:  snprintf(b, n, "%s", click[pattern_click_mode()]); break;
    case 2:
        if (!(c.outputs & SEQ_CLICK_OUT_MIDI)) snprintf(b, n, "headphones of the board");
        else snprintf(b, n, "%s, channel %u%s%s", devices_name(c.port), c.channel + 1u, c.outputs & SEQ_CLICK_OUT_AUDIO ? " and headphones" : "", devices_ready(c.port) ? "" : ": NOT PLUGGED IN");
        break;
    default:
        snprintf(b, n, "%s", note_text(c.note_accent, v, sizeof v));
        { size_t k = strlen(b); snprintf(b + k, n - k, "  /  %s", note_text(c.note_beat, v, sizeof v)); }
        break;
    }
}
