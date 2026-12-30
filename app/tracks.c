/*
 * tracks.c - see tracks.h.
 */
#include "tracks.h"
#include "app_priv.h"
#include "song.h"
#include "pattern.h"
#include "seq_engine.h"
#include <stdio.h>
#include <string.h>

static const uint8_t views[3] = { 16, 32, 64 };     /* bars on the screen */
static const char *const view_name[3] = { "16 bar", "32 bar", "64 bar" };
static const char *const label[UI_PARAMS] = { "PART", "BAR", "FROM", "TO", "STEP", "PATTERN", "MUTE", "VIEW" };

static int  part, bar;              /* the cursor; bars from 0 at the beginning of the chain */
static int  from, to;               /* the range, with the cursor in it */
static int  anchor;                 /* its end that stays */
static bool marking;
static int  first;                  /* the bar at the left edge, a multiple of the view */
static int  view = 1;
static int  param = TRACKS_P_BAR;
static int  played = -1;            /* the page that played: the screen follows when it turns */
static struct { int param, sum; value_source_t from; } turn = { -1, 0, VALUE_KEY };

/* what is on the screen, counted again only when something changed */
static ui_track_bar_t cells[UI_TRACK_ROWS][UI_TRACK_BARS];
static struct { int first, view, bank; } drawn;
static bool dirty = true;

void tracks_reset(void)
{
    part = bar = from = to = anchor = first = 0;
    marking = false;
    played = turn.param = -1;
    dirty = true;
}

void tracks_edited(void) { dirty = true; }

/* ---- what plays in a bar -------------------------------------------------------- */

/* bit per quarter of the bar in which a note begins */
static uint8_t hits_of(const seq_clip_t *c, uint32_t at, uint32_t bar_len)
{
    uint8_t hits = 0u;
    uint32_t pos = c->length ? at % c->length : 0u, done = 0u;
    while (c->length != 0u && done < bar_len && hits != 0x0Fu) {
        uint32_t n = c->length - pos < bar_len - done ? c->length - pos : bar_len - done;     /* to its end, then again */
        int lo = 0, hi = c->count;
        while (lo < hi) {
            int mid = (lo + hi) / 2;
            if (c->events[mid].tick < pos) lo = mid + 1; else hi = mid;
        }
        for (; lo < c->count && c->events[lo].tick < pos + n; lo++) {
            const seq_event_t *e = &c->events[lo];
            if ((e->status & 0xF0u) == 0x90u && e->d2 != 0u) hits |= (uint8_t)(1u << ((done + e->tick - pos) * 4u / bar_len));
        }
        done += n;
        pos = 0u;
    }
    return hits;
}

static void count_cells(int bank)
{
    const seq_song_t *g = app_song();
    if (!dirty && drawn.first == first && drawn.view == view && drawn.bank == bank) return;
    memset(cells, 0, sizeof cells);
    uint32_t len = seq_song_bar_ticks(g);
    for (int b = 0; b < views[view]; b++) {
        song_place_t p;
        if (!song_place(first + b, &p)) break;
        for (int r = 0; r < UI_TRACK_ROWS && bank * 8 + r < g->part_count; r++) {
            const seq_clip_t *c = g->sections[p.section].pattern[bank * 8 + r];
            cells[r][b].step = p.start == first + b;
            if (c == NULL) continue;
            cells[r][b].pattern = true;
            cells[r][b].hits = hits_of(c, (uint32_t)p.bar * len, len);
        }
    }
    drawn.first = first;
    drawn.view = view;
    drawn.bank = bank;
    dirty = false;
}

/* ---- cursor ---------------------------------------------------------------- */

static void fix(void)
{
    int n = song_bars(), parts = app_song()->part_count;
    if (n < 1) n = 1;
    if (bar >= n) bar = n - 1;
    if (from >= n) from = n - 1;
    if (to >= n) to = n - 1;
    if (anchor >= n) anchor = n - 1;
    if (part / 8 != app_part_bank()) part = app_part_bank() * 8 + part % 8;     /* another bank was chosen */
    if (part >= parts) part = app_part_bank() * 8 < parts ? parts - 1 : app_part_bank() * 8;
    if (first >= n) first = (n - 1) / views[view] * views[view];
}

/* the cursor goes to bar b, the range from the anchor to it or only that bar */
static void set_bar(int b, bool mark)
{
    int n = song_bars();
    if (b >= n) b = n - 1;
    if (b < 0) b = 0;
    bar = b;
    if (!mark) anchor = b;
    from = anchor < b ? anchor : b;
    to = anchor < b ? b : anchor;
    first = b / views[view] * views[view];
    song_place_t p;
    if (song_place(b, &p)) song_select(p.step);       /* CHAIN has the same step chosen */
}

static void set_part(int p)
{
    int n = app_song()->part_count;
    part = p < 0 ? 0 : p >= n ? n - 1 : p;
    app_show_part_bank((uint8_t)(part / 8));
}

static int bar_at(int x)
{
    int b = (x - UI_TRACK_X) / (UI_TRACK_WIDTH / views[view]);
    if (x < UI_TRACK_X) b = 0;
    return first + (b >= views[view] ? views[view] - 1 : b);
}

void tracks_open(void)
{
    const seq_song_t *g = app_song();
    uint8_t s, p;
    sections_selected(&s, &p);
    if (p < g->part_count) set_part(p);
    int k = song_selected();
    song_place_t now;
    if (song_place(bar, &now) && now.step == k) { set_bar(bar, false); return; }
    set_bar(song_first_bar(k), false);
}

void tracks_move(int parts, int bars, bool mark)
{
    fix();
    if (parts) set_part(part + parts);
    if (bars)  set_bar(bar + bars, mark);
}

void tracks_end(int dir) { set_bar(dir < 0 ? 0 : song_bars() - 1, false); }

void tracks_page(int dir)
{
    int pages = (song_bars() + views[view] - 1) / views[view];
    if (pages <= 1) { app_say("TRACKS: all bars are on the screen"); return; }
    int f = (first / views[view] + dir + pages) % pages * views[view];
    set_bar(f + bar % views[view], false);
    first = f;
}

void tracks_part(int row)
{
    int p = app_part_bank() * 8 + row;
    if (p >= app_song()->part_count) { app_say("Part %d is empty", p + 1); return; }
    set_part(p);
}

bool tracks_tap(int row, int x)
{
    if (marking) { marking = false; return false; }
    int p = app_part_bank() * 8 + row, b = bar_at(x);
    if (x < UI_TRACK_X - 4 || p >= app_song()->part_count) { tracks_part(row); return false; }
    if (b >= song_bars()) return false;
    if (p == part && b == bar && from == to) return tracks_open_pattern();
    set_part(p);
    set_bar(b, false);
    return false;
}

void tracks_mark(int row, int x)
{
    if (marking || x < UI_TRACK_X - 4 || app_part_bank() * 8 + row >= app_song()->part_count || bar_at(x) >= song_bars()) return;
    tracks_part(row);
    set_bar(bar_at(x), false);
    marking = true;
    app_say("Bar %d: move the finger to choose more, then JOB", bar + 1);
}

void tracks_mark_drag(int x)
{
    int page = first;
    set_bar(bar_at(x), true);
    first = page;
    app_say("Bars %d–%d", from + 1, to + 1);
}

void tracks_mark_end(void) { marking = false; }
bool tracks_marking(void)  { return marking; }

/* ---- to PATTERN --------------------------------------------------------------- */

bool tracks_open_pattern(void)
{
    song_place_t p;
    fix();
    if (!song_place(bar, &p) || part >= app_song()->part_count) { app_say("TRACKS: the chain is empty"); return false; }
    sections_choose_pattern(p.section, (uint8_t)part);
    return true;
}

bool tracks_job(void)
{
    const seq_song_t *g = app_song();
    song_place_t p, q;
    fix();
    if (!song_place(from, &p) || !song_place(to, &q)) { app_say("JOB: the chain is empty"); return false; }
    if (part >= g->part_count) { app_say("JOB: choose a part"); return false; }
    const seq_clip_t *c = g->sections[p.section].pattern[part];
    if (c == NULL) { app_say("JOB: %s has no pattern in %s", seq_part_name(g, (uint8_t)part), seq_section_name(g, p.section)); return false; }
    if (q.step != p.step) { app_say("JOB: choose bars of one step"); return false; }
    if (pattern_armed()) { app_say("JOB: end recording first"); return false; }
    /* bars of the song to bars of the pattern: it repeats in the section, the section in the step */
    uint32_t len = seq_song_bar_ticks(g);
    int bars = (int)((c->length + len - 1u) / len), n = to - from + 1, a = p.bar % bars, b = a + n - 1;
    bool again = p.bar + n > g->sections[p.section].bars;           /* the range goes on in the next repeat */
    if (c->length % len != 0u || again || b >= bars) { a = 0; b = bars - 1; }
    sections_choose_pattern(p.section, (uint8_t)part);
    pattern_job_range(a, b);
    if (a == b) app_say("JOB: bar %d of the pattern, it changes everywhere it plays", a + 1);
    else        app_say("JOB: bars %d–%d of the pattern, they change everywhere it plays", a + 1, b + 1);
    return true;
}

/* ---- fields -------------------------------------------------------------------- */

void tracks_model(ui_model_t *m)
{
    const seq_song_t *g = app_song();
    fix();
    int now = song_play_bar();
    int page = now < 0 ? -1 : now / views[view] * views[view];
    if (page >= 0 && page != played && !marking) first = page;
    played = page;
    count_cells(app_part_bank());

    m->tracks = cells;
    m->track_first = first;
    m->track_bars = views[view];
    m->track_total = song_bars();
    m->track_part = part;
    m->track_from = from;
    m->track_to = to;
    m->track_play = now;
    m->song_param = param;
    song_place_t p;
    bool on = song_place(bar, &p), there = part < g->part_count;
    const seq_clip_t *c = on && there ? g->sections[p.section].pattern[part] : NULL;
    uint32_t len = seq_song_bar_ticks(g);
    for (int i = 0; i < UI_PARAMS; i++) {
        char *b = m->song_value[i];
        size_t n = sizeof m->song_value[i];
        m->song_label[i] = label[i];
        m->song_later[i] = false;
        switch (i) {
        case TRACKS_P_PART:    snprintf(b, n, "%d %s", part + 1, there ? seq_part_name(g, (uint8_t)part) : "—"); break;
        case TRACKS_P_BAR:     snprintf(b, n, "%d", bar + 1); break;
        case TRACKS_P_FROM:    snprintf(b, n, "%d", from + 1); break;
        case TRACKS_P_TO:      snprintf(b, n, "%d", to + 1); break;
        case TRACKS_P_STEP:    if (on) snprintf(b, n, "%d %s", p.step + 1, seq_section_name(g, p.section)); else snprintf(b, n, "—"); break;
        case TRACKS_P_PATTERN:
            if (c == NULL)                snprintf(b, n, "none");
            else if (c->length % len == 0u) snprintf(b, n, "%lu bar", (unsigned long)(c->length / len));
            else                          snprintf(b, n, "%lu.%lu bar", (unsigned long)(c->length / len), (unsigned long)(c->length % len * 10u / len));
            break;
        case TRACKS_P_MUTE:    snprintf(b, n, "%s", there && seq_engine_muted((uint8_t)part) ? "ON" : "off"); break;
        default:               snprintf(b, n, "%s", view_name[view]); break;
        }
    }
}

static bool shown_only(int p)
{
    if (p == TRACKS_P_STEP)    { app_say("STEP: the step of the chain at this bar, change it in CHAIN"); return true; }
    if (p == TRACKS_P_PATTERN) { app_say("PATTERN: tap the bar again to open it"); return true; }
    return false;
}

void tracks_param(int p)
{
    if (p >= 0 && p < UI_PARAMS && !shown_only(p)) param = p;
}

void tracks_next_param(int dir)
{
    do param = (param + dir + UI_PARAMS) % UI_PARAMS; while (param == TRACKS_P_STEP || param == TRACKS_P_PATTERN);
}

static void set_mute(bool on)
{
    if (part >= app_song()->part_count) { app_say("Part %d is empty", part + 1); return; }
    seq_engine_set_mute((uint8_t)part, on);
    app_say("%s: %d %s%s", on ? "Mute" : "Unmute", part + 1, seq_part_name(app_song(), (uint8_t)part), seq_engine_any_solo() ? ", but SOLO is on" : "");
}

static void set_view(int v)
{
    view = v < 0 ? 0 : v > 2 ? 2 : v;
    first = bar / views[view] * views[view];
}

static void set_range(int a, int b)
{
    set_bar(a, false);
    set_bar(b, true);
}

void tracks_change(int p, int steps, value_source_t source)
{
    if (p < 0) p = param;
    if (p >= UI_PARAMS || shown_only(p)) return;
    fix();
    param = p;
    int div = (p >= TRACKS_P_BAR && p <= TRACKS_P_TO) || source == VALUE_KEY ? 1 : source == VALUE_KNOB ? 4 : 3;
    if (turn.param != p || turn.from != source || (turn.sum > 0) != (steps > 0)) turn.sum = 0;
    turn.param = p;
    turn.from = source;
    turn.sum += steps;
    int d = turn.sum / div;
    turn.sum -= d * div;
    if (d == 0) return;
    switch (p) {
    case TRACKS_P_PART: set_part(part + d); break;
    case TRACKS_P_BAR:  set_bar(bar + d, false); break;
    case TRACKS_P_FROM: { int a = from + d < 0 ? 0 : from + d; set_range(to > a ? to : a, a); break; }      /* the cursor is at the end that moves */
    case TRACKS_P_TO:   { int b = to + d < 0 ? 0 : to + d; set_range(from < b ? from : b, b); break; }
    case TRACKS_P_MUTE: set_mute(d > 0); break;
    default:            set_view(view + d); break;
    }
}

int tracks_choices(int p)
{
    return p == TRACKS_P_PART ? app_song()->part_count : p == TRACKS_P_MUTE ? 2 : p == TRACKS_P_VIEW ? 3 : 0;
}

void tracks_choice(int p, int i, ui_menu_item_t *item)
{
    item->off = item->red = false;
    item->name = p == TRACKS_P_PART ? seq_part_name(app_song(), (uint8_t)i) : p == TRACKS_P_MUTE ? (i ? "ON" : "off") : view_name[i];
    item->now = i == (p == TRACKS_P_PART ? part : p == TRACKS_P_MUTE ? (part < app_song()->part_count && seq_engine_muted((uint8_t)part)) : view);
}

void tracks_choose(int p, int i)
{
    param = p;
    if (p == TRACKS_P_PART)      set_part(i);
    else if (p == TRACKS_P_MUTE) set_mute(i != 0);
    else                         set_view(i);
}

const char *tracks_choice_title(int p) { return p == TRACKS_P_PART ? "PART" : p == TRACKS_P_MUTE ? "MUTE of the part" : "VIEW: bars on the screen"; }
