/*
 * smf_test.c - MIDI files as projects (core/inc/smf.h). Files made here are read, built and
 * played by the engine; every note must come at the time it has in the file.
 *
 * smf_test FILE.mid...  does the same with real files and says what became of them.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "smf.h"
#include "midi_out.h"
#include "seq_engine.h"

static int failures;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); failures++; } } while (0)

/* ---- the engine: what it sends, with the time ---- */

typedef struct { double ms; uint8_t st, d1, d2; } sent_t;
static sent_t   sent[1 << 18];
static int      n_sent;
static double   now_ms;
static int      tx_busy[SEQ_MIDI_PORTS];

void seq_port_midi_tx(uint8_t port, const uint8_t *b, uint16_t n)
{
    static uint8_t st, d[2], have;
    for (uint16_t i = 0; i < n; i++) {
        if (b[i] >= 0xF8u) continue;
        if (b[i] >= 0x80u) { st = b[i]; have = 0u; continue; }
        d[have++] = b[i];
        if (have < ((st & 0xE0u) == 0xC0u ? 1u : 2u)) continue;
        have = 0u;
        if (n_sent < (int)(sizeof sent / sizeof sent[0])) { sent_t x = { now_ms, st, d[0], d[1] }; sent[n_sent++] = x; }
    }
    tx_busy[port] = 1;
}
void seq_port_click(bool a, uint8_t l) { (void)a; (void)l; }

static void play(const seq_song_t *g, uint16_t tempo)
{
    seq_status_t st;
    midi_out_init();
    route_init();
    seq_engine_init();
    seq_engine_set_tempo(tempo);
    CHECK(seq_engine_set_song(g), "the engine takes the song");
    n_sent = 0;
    now_ms = 0.0;
    seq_engine_chain(0);
    seq_engine_request_start();
    for (uint32_t i = 0; i < 40000000u; i++) {
        uint32_t us = seq_engine_tick();
        for (int p = 0; p < (int)SEQ_MIDI_PORTS; p++) while (tx_busy[p]) { tx_busy[p] = 0; midi_out_tx_done((uint8_t)p); }
        if (i > 1u) { seq_engine_status(&st); if (!st.running) return; }
        now_ms += us / 1000.0;
    }
    CHECK(false, "the song does not end");
}

/* ---- the same from the events that were read ---- */

typedef struct { double ms; uint8_t ch, key, vel; } note_t;
static note_t want[1 << 16], got[1 << 18];

static double time_of(const smf_t *s, uint32_t tick)
{
    double ms = 0.0, us = 500000.0;
    uint32_t at = 0u;
    for (int i = 0; i < s->tempo_count && s->tempo[i].tick < tick; i++) {
        ms += (s->tempo[i].tick - at) * us / SEQ_PPQN / 1000.0;
        at = s->tempo[i].tick;
        us = s->tempo[i].us;
    }
    return ms + (tick - at) * us / SEQ_PPQN / 1000.0;
}

static int by_note(const void *a, const void *b)        /* key by key, then time */
{
    const note_t *x = a, *y = b;
    int d = (x->ch << 7 | x->key) - (y->ch << 7 | y->key);
    return d ? d : x->ms < y->ms ? -1 : x->ms > y->ms ? 1 : x->vel - y->vel;
}

static smf_t          smf;
static project_pool_t pool, again;
static uint8_t        file[PROJECT_MAX_FILE], image[PROJECT_MAX_FILE];

static double worst_at;
static double compare(const char *name, uint16_t tempo)
{
    int n = 0, k = 0;
    double worst = 0.0;
    play(&pool.song, tempo);
    for (uint32_t i = 0; i < smf.count; i++) {
        const smf_event_t *e = &smf.ev[i];
        if (e->status != 0x90u) continue;
        note_t x = { time_of(&smf, e->tick), smf.part[e->part].channel, e->d1, e->d2 };
        want[n++] = x;
    }
    for (int i = 0; i < n_sent; i++) {
        if ((sent[i].st & 0xF0u) != 0x90u || sent[i].d2 == 0u) continue;
        note_t x = { sent[i].ms, (uint8_t)(sent[i].st & 15u), sent[i].d1, sent[i].d2 };
        got[k++] = x;
    }
    CHECK(n == k, "%s: %d notes in the file, %d played", name, n, k);
    qsort(want, (size_t)n, sizeof want[0], by_note);
    qsort(got, (size_t)k, sizeof got[0], by_note);
    for (int i = 0; i < n && i < k; i++) {
        if (want[i].ch != got[i].ch || want[i].key != got[i].key) { CHECK(false, "%s: note %d is another one", name, i); break; }
        double d = fabs(want[i].ms - got[i].ms);
        if (d > worst) { worst = d; worst_at = want[i].ms; }
    }
    return worst;
}

static smf_err_t build(uint8_t split, uint32_t take, bool sounds, project_settings_t *set)
{
    smf_options_t o = { take, split, sounds, 0u };
    memset(set, 0, sizeof *set);
    seq_engine_click_defaults(&set->click);
    smf_err_t e = smf_build(&smf, &o, &pool, set);
    if (e != SMF_OK) return e;
    uint8_t where = 0u;
    seq_err_t v = seq_song_validate(&pool.song, &where);
    CHECK(v == SEQ_OK, "the song breaks a rule: %s at %u", seq_err_name(v), where);
    project_settings_t t;
    size_t n = project_write(&pool.song, set, image, sizeof image);
    CHECK(n > 0u && project_read(image, n, &again, &t) == PROJECT_OK && again.song.chain_count == pool.song.chain_count, "it can be saved");
    return e;
}

/* ---- files made here ---- */

static size_t at, track_at;
static void b1(unsigned v) { file[at++] = (uint8_t)v; }
static void b2(unsigned v) { b1(v >> 8); b1(v); }
static void b4(unsigned v) { b2(v >> 16); b2(v); }
static void bytes(const char *s, size_t n) { memcpy(file + at, s, n); at += n; }
static void head(unsigned format, unsigned tracks, unsigned div) { at = 0; bytes("MThd", 4); b4(6); b2(format); b2(tracks); b2(div); }
static void delta(unsigned v) { if (v >> 14) b1(0x80u | v >> 14); if (v >> 7) b1(0x80u | (v >> 7 & 127u)); b1(v & 127u); }
static void track(void) { bytes("MTrk", 4); track_at = at; b4(0); }
static void meta(unsigned d, unsigned type, const char *s, unsigned n) { delta(d); b1(0xFF); b1(type); delta(n); bytes(s, n); }
static void tempo(unsigned d, unsigned us) { char b[3] = { (char)(us >> 16), (char)(us >> 8), (char)us }; meta(d, 0x51, b, 3); }
static void end(void) { meta(0, 0x2F, "", 0); size_t n = at - track_at - 4u, was = at; at = track_at; b4((unsigned)n); at = was; }
static void ev(unsigned d, unsigned st, unsigned d1, unsigned d2) { delta(d); b1(st); b1(d1); if ((st & 0xE0) != 0xC0) b1(d2); }

static void test_format1(void)
{
    project_settings_t set;
    /* 96 ticks per quarter; 3/4, 90 BPM; 24 bars: 8 bars of music three times, the third one different in one part */
    head(1, 3, 96);
    track(); meta(0, 0x58, "\3\2\30\10", 4); tempo(0, 666667); meta(0, 0x03, "Song", 4); end();
    track(); meta(0, 0x03, "Bass", 4); ev(0, 0xB1, 7, 90); ev(0, 0xB1, 0, 8); ev(0, 0xC1, 33, 0); ev(0, 0xB1, 1, 5);
    for (int b = 0; b < 24; b++) {
        ev(0, 0x91, 36, 100); delta(48); b1(36); b1(0);                       /* running status, off as velocity 0 */
        ev(48, 0x91, b == 20 ? 41 : 40, 80); ev(96, 0x81, b == 20 ? 41 : 40, 64); ev(96, 0xB1, 1, 5);
    }
    end();
    track(); meta(0, 0x03, "Lead \xC5\x81 \xFF", 9);
    for (int b = 0; b < 24; b++) { ev(0, 0x92, 60, 1); ev(288, 0x82, 60, 0); }
    end();
    CHECK(smf_read(file, at, &smf) == SMF_OK, "it is read");
    CHECK(smf.format == 1 && smf.tracks == 3 && smf.meter_num == 3 && smf.meter_den == 4 && smf.bars == 24 && smf.notes == 72 && !smf.cut && !smf.meter_changes,
          "%u bars, %u notes", (unsigned)smf.bars, (unsigned)smf.notes);
    CHECK(smf.part_count == 2 && !strcmp(smf.part[0].name, "Bass") && smf.part[0].channel == 1 && smf.part[0].notes == 48 && smf.part[0].sound == (SEQ_SOUND_PROGRAM | SEQ_SOUND_MSB) &&
          smf.part[0].msb == 8 && smf.part[0].program == 33 && !strcmp(smf.part[1].name, "Lead \xC5\x81 ?"), "the parts: %s, %s", smf.part[0].name, smf.part[1].name);
    CHECK(build(SMF_AUTO, ~0u, true, &set) == SMF_OK, "it is built");
    const seq_song_t *g = &pool.song;
    CHECK(set.tempo_x100 == 9000 && g->tempo_count == 0 && g->part_count == 2 && g->parts[0].volume == 91 && g->parts[0].program == 33, "tempo %u", set.tempo_x100);
    CHECK(g->section_count == 2 && g->chain_count == 2 && g->chain[0].repeats == 2 && g->sections[0].bars == 8 && !strcmp(g->sections[1].name, "Bar 17"), "%u sections", g->section_count);
    CHECK(g->sections[0].pattern[1] == g->sections[1].pattern[1] && g->sections[0].pattern[0] != g->sections[1].pattern[0] && g->sections[0].pattern[1]->count == 8, "one pattern for the same music");
    CHECK(g->sections[0].pattern[1]->events[0].gate == 1440 && g->sections[0].pattern[1]->length == 8 * 1440, "ticks");
    double d = compare("format 1", set.tempo_x100);
    CHECK(d < 3.0, "a note is %.1f ms off", d);
    CHECK(build(4, ~0u, true, &set) == SMF_OK && g->section_count == 2 && g->chain_count == 2 && g->chain[0].repeats == 5, "4 bars: %u sections, %u steps", g->section_count, g->chain_count);
    CHECK(compare("4 bars", set.tempo_x100) < 3.0, "played from the repeats");
    CHECK(build(SMF_AUTO, 2u, false, &set) == SMF_OK && g->part_count == 1 && g->section_count == 1 && g->chain[0].repeats == 3 && !strcmp(g->parts[0].name, "Lead \xC5\x81 ?"), "one part taken");
    CHECK(build(SMF_AUTO, 1u, false, &set) == SMF_OK && g->parts[0].sound == 0 && g->parts[0].volume == 91, "without sounds");
    CHECK(build(SMF_AUTO, 0u, true, &set) == SMF_NO_PARTS && build(SMF_MARKERS, ~0u, true, &set) == SMF_NO_MARKERS, "nothing to do");
}

static void test_format0(void)
{
    project_settings_t set;
    /* one track, two channels, markers, tempo and sounds that change, a fade-out, SysEx */
    head(0, 1, 480);
    track(); tempo(0, 500000);
    delta(0); b1(0xF0); delta(5); bytes("\x7E\x7F\x09\x01\xF7", 5);
    meta(0, 0x06, "Intro", 5);
    ev(0, 0xC0, 5, 0); ev(0, 0xC9, 0, 0);
    for (int b = 0; b < 16; b++) {
        if (b == 4 || b == 12) meta(0, 0x06, "Verse", 5);
        if (b == 8) { meta(0, 0x06, "Chorus", 6); tempo(0, 400000); }
        if (b == 10) ev(0, 0xC0, 48, 0);
        if (b == 14) tempo(0, 1000000);
        if (b == 15) ev(0, 0xB0, 7, 20);
        for (int q = 0; q < 4; q++) { ev(0, 0x90, 60 + q, 90); ev(0, 0x99, 36, 100); ev(240, 0x89, 36, 0); ev(240, 0x80, 60 + q, 0); }
    }
    end();
    CHECK(smf_read(file, at, &smf) == SMF_OK && smf.part_count == 2 && smf.bars == 16 && smf.marker_count == 4, "read, %u markers", smf.marker_count);
    CHECK(build(SMF_AUTO, ~0u, true, &set) == SMF_OK && smf.split == SMF_MARKERS, "by markers");
    const seq_song_t *g = &pool.song;
    CHECK(!strcmp(g->parts[0].name, "Channel 1") && !strcmp(g->parts[1].name, "Drums") && g->parts[1].channel == 9, "names");
    CHECK(g->section_count == 4 && !strcmp(g->sections[0].name, "Intro") && !strcmp(g->sections[1].name, "Verse") && !strcmp(g->sections[2].name, "Chorus") && !strcmp(g->sections[3].name, "Verse 2"), "%u sections", g->section_count);
    CHECK(set.tempo_x100 == 12000 && g->tempo_count == 2 && g->tempos[0].step == 2 && g->tempos[0].tempo_x100 == 15000 && g->tempos[1].step == 3 && g->tempos[1].bar == 2 && g->tempos[1].tempo_x100 == 6000, "tempo changes");
    CHECK(g->init_count == 1 && g->inits[0].step == 2 && g->inits[0].bar == 2 && g->inits[0].program == 48 && g->inits[0].part == 0, "the sound changes");
    double d = compare("format 0", set.tempo_x100);
    CHECK(d < 3.0, "a note is %.1f ms off", d);
    /* the volume of the end does not stay for the next time */
    int volume = -1, faded = -1;
    for (int i = 0; i < n_sent; i++) if (sent[i].st == 0xB0 && sent[i].d1 == 7) { if (volume < 0) volume = sent[i].d2; faded = sent[i].d2; }
    CHECK(volume == 100 && faded == 20, "volume %d at the beginning, %d at the end", volume, faded);
}

static void test_limits(void)
{
    project_settings_t set;
    /* 40 tracks: more than parts, so by channel; every bar is different: 8 bars would be 75 sections */
    head(1, 40, 24);
    for (int t = 0; t < 40; t++) {
        track();
        for (int b = 0; b < 600; b++) { ev(0, 0x90u | (unsigned)(t % 16), 20u + (unsigned)((b * 7 + t) % 90), 1u + (unsigned)(b % 127)); ev(96, 0x80u | (unsigned)(t % 16), 20u + (unsigned)((b * 7 + t) % 90), 0); }
        end();
    }
    CHECK(smf_read(file, at, &smf) == SMF_OK && smf.part_count == 16 && smf.notes == 24000 && smf.bars == 600, "%u parts, %u notes, %u bars", smf.part_count, (unsigned)smf.notes, (unsigned)smf.bars);
    CHECK(build(SMF_AUTO, ~0u, true, &set) == SMF_OK && smf.split == 16 && pool.song.section_count == 38, "split %u", smf.split);
    CHECK(build(8, ~0u, true, &set) == SMF_SECTIONS, "too many");
    /* a tempo that changes all the time */
    head(0, 1, 480);
    track(); ev(0, 0x90, 60, 100);
    for (int i = 0; i < 1200; i++) tempo(240, 400000u + (unsigned)(i % 97) * 2000u);
    ev(0, 0x80, 60, 0); end();
    CHECK(smf_read(file, at, &smf) == SMF_OK && build(SMF_AUTO, ~0u, true, &set) == SMF_OK && pool.song.tempo_count > 40 && pool.song.tempo_count <= SEQ_MAX_TEMPOS, "%u changes", pool.song.tempo_count);
    /* a meter that SeqH7 does not have, one that changes */
    head(0, 1, 480); track(); meta(0, 0x58, "\4\2\30\10", 4); ev(0, 0x90, 60, 100); meta(1920, 0x58, "\2\2\30\10", 4); ev(960, 0x80, 60, 0); end();
    CHECK(smf_read(file, at, &smf) == SMF_OK && smf.meter_changes && smf.meter_num == 4 && smf.bars == 2, "the meter changes");
    /* a loop whose last note is a little too long, a note without an end */
    head(0, 1, 480); track(); ev(0, 0x90, 60, 100); ev(1930, 0x80, 60, 0); end();
    CHECK(smf_read(file, at, &smf) == SMF_OK && smf.bars == 1, "%u bars", (unsigned)smf.bars);
    head(0, 1, 480); track(); ev(0, 0x90, 60, 100); ev(480, 0x90, 60, 90); ev(480, 0x90, 62, 90); meta(480, 0x2F, "", 0); end();
    CHECK(smf_read(file, at, &smf) == SMF_OK && smf.ev[0].gate == 480 && smf.ev[1].gate == 960 && smf.ev[2].gate == 480, "ends");
    /* SMPTE: 25 frames of 40, a second = 1000 */
    head(0, 1, 0xE728); track(); ev(1000, 0x90, 60, 100); ev(1000, 0x80, 60, 0); end();
    CHECK(smf_read(file, at, &smf) == SMF_OK && smf.ev[0].tick == 960 && smf.ev[0].gate == 960, "SMPTE");
    /* others */
    head(0, 1, 480); track(); ev(0, 0xC0, 1, 0); end();
    CHECK(smf_read(file, at, &smf) == SMF_NO_NOTES, "no notes");
    head(2, 1, 480); CHECK(smf_read(file, at, &smf) == SMF_FORMAT_2, "format 2");
    CHECK(smf_read((const uint8_t *)"SEQH7PRJ and more", 17, &smf) == SMF_NOT_MIDI && smf_read(file, 0, &smf) == SMF_NOT_MIDI, "not MIDI");
}

/* Files cut short or with wrong bytes: any answer, but no crash and no broken song. */
static void test_damaged(void)
{
    static uint8_t good[8192];
    project_settings_t set;
    test_format0();
    size_t n = at;
    memcpy(good, file, n);
    int built = 0;
    unsigned r = 1u;
    for (int i = 0; i < 6000; i++) {
        size_t len = i < 1500 ? n * (size_t)i / 1500u : n;
        memcpy(file, good, n);
        for (int k = 0; i >= 1500 && k < 4; k++) { r = r * 1103515245u + 12345u; file[(r >> 8) % n] = (uint8_t)(r >> 24); }
        uint8_t *exact = malloc(len + 1u);              /* so that a tool for memory errors sees reading past the end */
        memcpy(exact, file, len);
        if (smf_read(exact, len, &smf) == SMF_OK && smf.bars < 2000u) {
            smf_options_t o = { ~0u, SMF_AUTO, true, 0u };
            uint8_t where;
            if (smf_build(&smf, &o, &pool, &set) == SMF_OK) { built++; CHECK(seq_song_validate(&pool.song, &where) == SEQ_OK, "damaged file %d: a broken song", i); }
        }
        free(exact);
    }
    CHECK(built > 1000, "%d of the damaged files still gave a song", built);
}

int main(int argc, char **argv)
{
    test_format1();
    test_format0();
    test_limits();
    test_damaged();
    for (int i = 1; i < argc; i++) {
        project_settings_t set = { 0 };
        FILE *f = fopen(argv[i], "rb");
        size_t n = f ? fread(file, 1, sizeof file, f) : 0u;
        if (f) fclose(f);
        smf_err_t e = smf_read(file, n, &smf);
        if (e == SMF_OK) e = build(SMF_AUTO, ~0u, true, &set);
        if (e != SMF_OK) { printf("%s: %s\n", argv[i], smf_err_text(e)); continue; }
        const seq_song_t *g = &pool.song;
        printf("%s: format %u, %u tracks, %u/%u%s%s, %u bars, %u notes, %u events, %u markers\n", argv[i], smf.format, smf.tracks, smf.meter_num, smf.meter_den,
               smf.meter_changes ? " and others" : "", smf.cut ? ", cut" : "", (unsigned)smf.bars, (unsigned)smf.notes, (unsigned)smf.count, smf.marker_count);
        printf("  split %u: %u sections, %u steps, tempo %.2f + %u changes, %u sounds%s\n", smf.split, g->section_count, g->chain_count, set.tempo_x100 / 100.0, g->tempo_count, g->init_count, smf.left_out ? " (not all)" : "");
        for (int p = 0; p < g->part_count; p++) printf("  %2d %-24s ch %2u  %5u notes  program %u\n", p + 1, g->parts[p].name, g->parts[p].channel + 1u, (unsigned)smf.part[p].notes, g->parts[p].sound ? g->parts[p].program + 1u : 0u);
        double d = compare(argv[i], set.tempo_x100);
        printf("  largest difference in time: %.1f ms at %.1f s\n", d, worst_at / 1000.0);
    }
    printf(failures ? "%d FAILURE(S)\n" : "ALL SMF TESTS PASSED\n", failures);
    return failures ? 1 : 0;
}
