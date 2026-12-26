/*
 * sty_test.c - Yamaha styles as projects (core/inc/sty.h). The style made here is read, built, saved, read again
 * and played over some chords.
 *
 * sty_test FILE.sty...  says what became of real ones and plays them over many chords: no note may hang.
 */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "sty.h"
#include "midi_out.h"
#include "seq_engine.h"

static int failures;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); failures++; } } while (0)

/* ---- the engine: the notes that sound ---- */

static int  busy[SEQ_MIDI_PORTS], on[16][128], sounding, played;
static char heard[400];
void seq_port_midi_tx(uint8_t port, const uint8_t *b, uint16_t n)
{
    static uint8_t st, d[2], have;
    for (uint16_t i = 0; i < n; i++) {
        if (b[i] >= 0xF8u) continue;
        if (b[i] >= 0x80u) { st = b[i]; have = 0u; continue; }
        d[have++] = b[i];
        if (have < ((st & 0xE0u) == 0xC0u ? 1u : 2u)) continue;
        have = 0u;
        if ((st & 0xE0u) != 0x80u) continue;
        bool start = (st & 0x10u) != 0u && d[1] != 0u;
        int *k = &on[st & 15u][d[0]];
        if (start) {
            played++;
            if (strlen(heard) < sizeof heard - 12u) sprintf(heard + strlen(heard), "%d:%d ", (st & 15) + 1, d[0]);
        }
        CHECK(*k == !start, "note %d on %d: %s twice", d[0], (st & 15) + 1, start ? "on" : "off");
        *k = start;
        sounding += start ? 1 : -1;
    }
    busy[port] = 1;
}
void seq_port_click(bool a, uint8_t l) { (void)a; (void)l; }

static void ticks(uint32_t n)
{
    while (n--) {
        (void)seq_engine_tick();
        for (int p = 0; p < (int)SEQ_MIDI_PORTS; p++) while (busy[p]) { busy[p] = 0; midi_out_tx_done((uint8_t)p); }
    }
}

static void begin(const seq_song_t *g)
{
    midi_out_init();
    route_init();
    seq_engine_init();
    CHECK(seq_engine_set_song(g), "the engine takes the song");
    heard[0] = 0;
}

static void end(void) { seq_engine_request_stop(); ticks(2); CHECK(sounding == 0, "%d notes hang", sounding); }

/* ---- a style ---- */

static uint8_t file[1 << 20];
static size_t  len;
static void b(int n, ...) { va_list a; va_start(a, n); while (n--) file[len++] = (uint8_t)va_arg(a, int); va_end(a); }
static void text(const char *t) { while (*t) file[len++] = (uint8_t)*t++; }
static size_t open_chunk(const char *tag) { text(tag); len += 4; return len; }
static void close_chunk(size_t from) { uint32_t n = (uint32_t)(len - from); for (int i = 0; i < 4; i++) file[from - 1 - (size_t)i] = (uint8_t)(n >> (8 * i)); }
static void marker(const char *t) { b(4, 0, 0xFF, 6, (int)strlen(t)); text(t); }
/* a voice of One Touch: 0, 1, 3 = Right 1, 2, 3, 2 = Left; a kit has bank 127 */
static void voice(int ch, int plays, int lsb, int program, int volume, int octave)
{
    b(11, 0, 0xF0, 9, 0x43, 0x73, 1, 0x50, 8, ch, 0, plays ? 0x7F : 0); b(1, 0xF7);
    b(4, 0, 0xB0 | ch, 0, lsb == 127 ? 127 : 0); b(4, 0, 0xB0 | ch, 32, lsb == 127 ? 0 : lsb); b(3, 0, 0xC0 | ch, program); b(4, 0, 0xB0 | ch, 7, volume); b(4, 0, 0xB0 | ch, 91, 30);
    b(11, 0, 0xF0, 9, 0x43, 0x73, 1, 0x50, 8, ch, 3, 64 + octave); b(1, 0xF7);
}
/* a bar of 96 * 4 ticks: these keys for a beat, all at once */
static void bar(int channel, int n, ...)
{
    int key[8];
    va_list a;
    va_start(a, n);
    for (int i = 0; i < n; i++) { key[i] = va_arg(a, int); b(4, 0, 0x90 | channel, key[i], 100); }
    va_end(a);
    for (int i = 0; i < n; i++) b(4, i ? 0 : 96, 0x80 | channel, key[i], 0);
    b(2, 0x82, 0x20);                       /* 288 */
    b(3, 0xB0 | channel, 1, 0);
}
static void ctab(int ch, const char *name, int dest, uint32_t types, int root, int type, int ntr, int ntt, int hk, int low, int high, int rtr)
{
    size_t c = open_chunk("Ctab");
    b(1, ch); text(name);
    b(4, dest, 1, 0x0F, 0xFF);
    b(5, 3, (int)(types >> 24), (int)(types >> 16) & 255, (int)(types >> 8) & 255, (int)types & 255);
    b(9, root, type, ntr, ntt, hk, low, high, rtr, 0);
    close_chunk(c);
}
static void ctb2(int ch, const char *name, int dest, uint32_t types, int type, int ntr, int ntt, int hk, int low, int high, int rtr)
{
    size_t c = open_chunk("Ctb2");
    b(1, ch); text(name);
    b(4, dest, 1, 0x0F, 0xFF);
    b(5, 3, (int)(types >> 24), (int)(types >> 16) & 255, (int)(types >> 8) & 255, (int)types & 255);
    b(4, 0, type, 0, 127);
    for (int i = 0; i < 3; i++) b(6, ntr, ntt, hk, low, high, rtr);
    b(7, 0, 0, 0, 0, 0, 0, 0);
    close_chunk(c);
}
#define ALL_TYPES 0xFFFFFFFFu
#define MINOR     0x0007FF00u

static void make_style(void)
{
    len = 0;
    memset(file, 0, 4096);
    size_t c = open_chunk("MThd"); b(6, 0, 0, 0, 1, 0, 96); close_chunk(c);
    c = open_chunk("MTrk");
    b(8, 0, 0xFF, 0x58, 4, 4, 2, 24, 8); b(7, 0, 0xFF, 0x51, 3, 0x07, 0xA1, 0x20);
    marker("SFF1"); marker("SInt");
    b(4, 0, 0xBA, 0, 0); b(4, 0, 0xBA, 32, 112); b(3, 0, 0xCA, 33); b(4, 0, 0xBA, 7, 90); b(4, 0, 0xBB, 7, 70);
    b(4, 0, 0xB9, 0, 127); b(3, 0, 0xC9, 8); b(4, 0, 0xB8, 0, 127);
    b(4, 0x83, 0x00, 0xBB, 1); b(1, 0);                         /* a bar */
    marker("Main A"); bar(8, 1, 60); bar(9, 1, 36); bar(10, 1, 36); bar(11, 4, 60, 64, 67, 71); bar(1, 1, 76); bar(2, 1, 75); /* a bar each */
    marker("Fill In AA"); bar(9, 1, 38);
    marker("Intro A"); b(4, 0, 0xBB, 11, 50); bar(11, 3, 60, 64, 67);
    marker("Main B"); bar(10, 1, 36); bar(11, 3, 60, 64, 67);
    b(4, 0, 0xFF, 0x2F, 0);
    close_chunk(c);
    c = open_chunk("CASM");
    size_t g = open_chunk("CSEG"), d = open_chunk("Sdec");
    text("Main A,Main B,Fill In AA"); close_chunk(d);
    ctab(8, "Room Kit", 8, ALL_TYPES, 0, 2, 1, 0, 6, 0, 127, 1);
    ctab(9, "Std Kit ", 9, ALL_TYPES, 0, 2, 1, 0, 6, 0, 127, 1);
    ctab(10, "Bass    ", 10, ALL_TYPES, 0, 2, 0, 3, 3, 28, 54, 2);
    ctab(11, "Piano   ", 11, ALL_TYPES, 0, 2, 1, 2, 6, 0, 127, 1);
    ctb2(1, "Lead Maj", 14, ALL_TYPES & ~MINOR, 2, 0, 1, 11, 0, 127, 0);
    ctb2(2, "Lead Min", 14, MINOR, 8, 0, 1, 11, 0, 127, 0);
    d = open_chunk("Cntt"); b(2, 10, 0x81); close_chunk(d);
    close_chunk(g);
    g = open_chunk("CSEG"); d = open_chunk("Sdec"); text("Intro A"); close_chunk(d);
    ctab(11, "Piano   ", 11, ALL_TYPES, 0, 2, 1, 0, 6, 0, 127, 1);
    close_chunk(g);
    close_chunk(c);
    c = open_chunk("OTSc");
    g = open_chunk("MTrk"); voice(0, 1, 112, 1, 100, 0); voice(1, 1, 113, 48, 70, 1); voice(2, 1, 112, 11, 90, 0); voice(3, 0, 114, 95, 50, -5); b(4, 0, 0xFF, 0x2F, 0); close_chunk(g);
    g = open_chunk("MTrk"); voice(0, 1, 112, 1, 100, 0); voice(1, 0, 113, 48, 50, 0); close_chunk(g);
    g = open_chunk("MTrk"); b(9, 0, 0xC0, 20, 0, 0xB0, 0, 0, 0, 32); b(4, 3, 0, 7, 60); close_chunk(g);        /* running status, nothing says it is on */
    g = open_chunk("MTrk"); voice(2, 1, 112, 11, 90, 0); voice(0, 1, 127, 0, 90, 0); close_chunk(g);          /* the left one, a drum kit */
    close_chunk(c);
}

static smf_t smf;
static sty_t sty;
static project_pool_t pool, again;
static sty_options_t opt = { 0xFFFFFFFFu, STY_GM, 0 };

static int part_named(const seq_song_t *g, const char *n) { for (int p = 0; p < g->part_count; p++) if (!strcmp(g->parts[p].name, n)) return p; return -1; }

static void over(const seq_song_t *g, uint8_t section, const seq_chord_t *c, const char *want, uint32_t n)
{
    begin(g);
    seq_engine_request_section(section);
    seq_engine_set_chord(c);
    seq_engine_request_start();
    ticks(n);
    CHECK(!strcmp(heard, want), "section %u: \"%s\", not \"%s\"", section, heard, want);
    end();
}

static void test_style(void)
{
    project_settings_t set = { 0 }, got;
    make_style();
    CHECK(sty_read(file, len, &smf, &sty) == SMF_OK, "read");
    CHECK(sty.format == 1 && sty.casm && sty.section_count == 4 && !strcmp(sty.section[1].name, "Main B") && !strcmp(sty.section[3].name, "Fill In AA"), "%u sections", sty.section_count);
    CHECK(sty_build(&smf, &sty, &opt, &pool, &set) == SMF_OK && set.tempo_x100 == 12000, "built");
    const seq_song_t *g = &pool.song;
    uint8_t where;
    CHECK(seq_song_validate(g, &where) == SEQ_OK, "valid: %s %u", seq_err_name(seq_song_validate(g, &where)), where);
    CHECK(g->part_count == 11 && g->section_count == 4 && g->sections[1].bars == 6 && g->sections[0].bars == 1, "%u parts, %u sections, %u bars", g->part_count, g->section_count, g->sections[1].bars);
    CHECK(g->sections[1].fill == 3 && g->sections[2].fill == SEQ_NONE && g->sections[3].is_fill && !g->sections[0].is_fill, "fills");
    CHECK(g->sections[0].kind == SEQ_TYPE_INTRO && g->sections[0].next == SEQ_NONE && seq_section_next(g, 0) == 1 && g->sections[1].kind == SEQ_TYPE_SECTION && g->sections[3].kind == SEQ_TYPE_SECTION, "the intro leads to Main A");

    int bass = part_named(g, "Bass"), chord = part_named(g, "Chord 1"), maj = part_named(g, "Lead Maj"), min = part_named(g, "Lead Min"), r1 = part_named(g, "Rhythm 1"), r2 = part_named(g, "Rhythm 2");
    CHECK(bass == 2 && chord == 3 && maj == 4 && min == 5 && r1 == 0 && r2 == 1, "%d %d %d %d %d %d", r1, r2, bass, chord, maj, min);
    if (failures) return;
    const seq_part_t *k = &g->parts[bass];
    CHECK(k->channel == 10 && k->volume == 91 && k->program == 33 && k->sound == (SEQ_SOUND_PROGRAM | SEQ_SOUND_MSB) && k->msb == 0, "bass: %u %u %u", k->channel, k->volume, k->program);
    CHECK(k->harm.rule == HARM_BASS && k->harm.high_root == 4 && k->harm.low == 28 && k->harm.high == 54, "its rule: %u %u", k->harm.rule, k->harm.high_root);
    CHECK(g->parts[r1].channel == 9 && g->parts[r2].channel == 9 && g->parts[r1].harm.rule == HARM_OFF, "drums");
    CHECK(g->parts[chord].harm.rule == HARM_CHORD && g->sections[0].rule[chord] == 1 && g->rules[0].rule == HARM_OFF, "the intro has a rule of its own");
    CHECK(g->parts[maj].harm.skip == MINOR && g->parts[min].harm.skip == (uint32_t)~MINOR && g->parts[min].harm.from_type == CHORD_MIN + 1 && g->parts[maj].harm.held == HARM_HELD_STOP, "variants");
    const seq_clip_t *c = g->sections[0].pattern[chord];
    CHECK(c->events[0].status == 0xB0 && c->events[0].d1 == 11 && c->events[0].d2 == 50, "expression of the intro");
    c = g->sections[2].pattern[chord];
    CHECK(c->events[0].d1 == 11 && c->events[0].d2 == 127, "and back in Main B");

    /* everything plays at another bar: 1 drums, 2 drums, 3 bass, 4 chord, 5 and 6 variants. No chord yet: over C major */
    const seq_chord_t am = { 9, CHORD_MIN7, CHORD_NO_BASS }, fc = { 5, CHORD_MAJ, 0 };
    over(g, 1, NULL, "10:60 10:36 11:36 12:60 12:64 12:67 12:71 15:76 ", 6 * 1920 - 1);
    over(g, 1, &am, "10:60 10:36 11:33 12:60 12:64 12:67 12:69 15:84 ", 6 * 1920 - 1);
    over(g, 1, &fc, "10:60 10:36 11:36 12:60 12:65 12:69 15:81 ", 6 * 1920 - 1);
    over(g, 0, &am, "12:60 12:64 12:67 ", 1900);

    /* One Touch: parts 7.. are the voices, the same one is there once */
#define SET(i, h, p, o, oct) CHECK(set.sets[i][h].part == (p) && set.sets[i][h].on == (o) && set.sets[i][h].octave == (oct), "OTS %d R%d: part %u %d octave %d", (i) + 1, (h) + 1, set.sets[i][h].part, set.sets[i][h].on, set.sets[i][h].octave)
    SET(0, 0, 7, true, 0); SET(0, 1, 8, true, 1); SET(0, 2, 10, false, -SEQ_HAND_OCTAVES); SET(0, 3, 0, false, 0);
    SET(1, 0, 7, true, 0); SET(1, 1, 11, false, 0); SET(1, 2, 0, false, 0); SET(2, 0, 9, true, 0); SET(2, 1, 0, false, 0); SET(3, 0, 0, false, 0); SET(3, 1, 0, false, 0);
    CHECK(memcmp(set.hands, set.sets[0], sizeof set.hands) == 0 && !set.set_link && set.sets[0][0].high == 127, "it begins with the first one");
    k = &g->parts[7]; CHECK(k->program == 48 && k->volume == 71 && k->reverb == 31 && k->pan == 0 && k->sound == (SEQ_SOUND_PROGRAM | SEQ_SOUND_MSB) && k->msb == 0 && !strcmp(k->name, "OTS 1 R2"), "%s", k->name);
    for (int p = 6; p < 11; p++) for (int q = 0; q < 11; q++) CHECK(p == q || g->parts[p].channel != g->parts[q].channel, "%d and %d on channel %u", p, q, g->parts[p].channel);
    for (int p = 6; p < 11; p++) for (int i = 0; i < g->section_count; i++) CHECK(g->sections[i].pattern[p] == NULL, "no pattern");

    static uint8_t buf[PROJECT_MAX_FILE];
    size_t n = project_write(g, &set, buf, sizeof buf);
    CHECK(n && project_read(buf, n, &again, &got) == PROJECT_OK, "saved");
    over(&again.song, 1, &am, "10:60 10:36 11:33 12:60 12:64 12:67 12:69 15:84 ", 6 * 1920 - 1);

    sty_options_t o = { 0xFFFFFFFFu, STY_YAMAHA, 0 };
    CHECK(sty_build(&smf, &sty, &o, &pool, &set) == SMF_OK && g->parts[bass].lsb == 112 && g->parts[r1].channel == 8 && g->parts[r2].msb == 127, "as in the file");
    CHECK(g->parts[set.sets[0][1].part - 1].lsb == 113 && set.sets[3][0].part != 0 && g->parts[set.sets[3][0].part - 1].msb == 127, "Yamaha: banks and the kit");
    o.sounds = STY_NO_SOUNDS; o.take = 1u << 2;
    CHECK(sty_build(&smf, &sty, &o, &pool, &set) == SMF_OK && g->part_count == 1 && g->parts[0].sound == 0, "one part, no sound");
    o.take = 0; CHECK(sty_build(&smf, &sty, &o, &pool, &set) == SMF_NO_PARTS, "none");

    /* without CASM: the usual rules */
    size_t whole = len, casm = 0;
    while (memcmp(file + casm, "CASM", 4)) casm++;
    CHECK(sty_read(file, casm, &smf, &sty) == SMF_OK && !sty.casm && sty.cell[0][10].rule.rule == HARM_BASS && sty.cell[0][9].rule.rule == HARM_OFF, "no CASM");
    CHECK(sty_build(&smf, &sty, &opt, &pool, &set) == SMF_OK && seq_song_validate(g, NULL) == SEQ_OK, "built");

    /* cut anywhere or with a wrong byte: never outside the file */
    for (size_t i = 0; i < whole; i++) if (sty_read(file, i, &smf, &sty) == SMF_OK && sty_build(&smf, &sty, &opt, &pool, &set) == SMF_OK) CHECK(seq_song_validate(g, NULL) == SEQ_OK, "cut at %u", (unsigned)i);
    for (size_t i = 14; i < whole; i++) for (int v = 0; v < 3; v++) {
        uint8_t was = file[i];
        file[i] = v == 0 ? 0xFF : v == 1 ? 0x7F : (uint8_t)(was + 1);
        if (sty_read(file, whole, &smf, &sty) == SMF_OK && sty_build(&smf, &sty, &opt, &pool, &set) == SMF_OK) CHECK(seq_song_validate(g, NULL) == SEQ_OK, "byte %u", (unsigned)i);
        file[i] = was;
    }
    memcpy(file + 14 + 8, "\0\377\1\0", 4);
}

static void real(const char *path)
{
    project_settings_t set = { 0 };
    uint8_t where;
    FILE *f = fopen(path, "rb");
    len = f ? fread(file, 1, sizeof file, f) : 0u;
    if (f) fclose(f);
    const char *name = strrchr(path, '/') ? strrchr(path, '/') + 1 : path;
    smf_err_t e = sty_read(file, len, &smf, &sty);
    if (e == SMF_OK) e = sty_build(&smf, &sty, &opt, &pool, &set);
    if (e != SMF_OK) { printf("%s: %s\n", name, smf_err_text(e)); failures++; return; }
    const seq_song_t *g = &pool.song;
    printf("%s: SFF%u%s, %u/%u, %.2f, %u parts, %u sections, %u rules%s\n", name, sty.format, sty.casm ? "" : " without CASM", g->meter_num, g->meter_den, set.tempo_x100 / 100.0, g->part_count, g->section_count, g->rule_count, smf.cut ? ", cut" : "");
    CHECK(seq_song_validate(g, &where) == SEQ_OK, "%s %u", seq_err_name(seq_song_validate(g, &where)), where);
    for (int i = 0, was = 0; i < g->section_count; i++) {
        const seq_section_t *x = &g->sections[i];
        int rank = x->is_fill ? 3 : x->kind == SEQ_TYPE_INTRO ? 0 : x->kind == SEQ_TYPE_ENDING ? 2 : 1;
        CHECK(rank >= was, "%s: Intro, Main, Ending, Fill In", x->name); was = rank;
        if (x->fill != SEQ_NONE) { const char *fn = g->sections[x->fill].name; CHECK(rank == 1 && !strncmp(fn, "Fill In ", 8) && fn[8] == x->name[5] && fn[9] == x->name[5], "%s has %s", x->name, fn); }
    }
    static const char *const rule[HARM_RULES] = { "off", "root", "melody", "chord", "bass", "mel", "harm", "nat", "dor", "arp" };
    for (int p = 0; p < g->part_count; p++) printf("   %-10s ch%-2u %-6s prog %3u snd %u msb %u", g->parts[p].name, g->parts[p].channel + 1u, rule[g->parts[p].harm.rule], g->parts[p].program + 1u, g->parts[p].sound, g->parts[p].msb), printf(p % 2 || p == g->part_count - 1 ? "\n" : " |");
    printf("   ");
    for (int i = 0; i < g->section_count; i++) printf("%s %u%s, ", g->sections[i].name, g->sections[i].bars, g->sections[i].fill == SEQ_NONE ? "" : "*");
    for (int i = 0; i < (int)PROJECT_SETS; i++) for (int h = 0; h < (int)SEQ_HANDS; h++) if (set.sets[i][h].part) {
        const seq_part_t *k = &g->parts[set.sets[i][h].part - 1u];
        const sty_voice_t *v = &sty.ots[i][h];
        CHECK(v->there && v->on == set.sets[i][h].on && k->program == v->program && k->channel != 9 && (!v->on || k->volume == v->volume + 1), "OTS %d R%d", i + 1, h + 1);
        printf("\n   OTS %d R%d %s ch%u prog %u vol %u oct %d", i + 1, h + 1, v->on ? "on " : "off", k->channel + 1u, k->program + 1u, k->volume - 1u, set.sets[i][h].octave);
    }
    printf("\n   ");
    for (int i = 0; i < (int)PROJECT_SETS; i++) for (int h = 0; h < (int)SEQ_HANDS; h++) for (int j = 0; j < h; j++) {
        uint8_t a = set.sets[i][h].part, b2 = set.sets[i][j].part;
        if (a && b2 && a != b2) CHECK(g->parts[a - 1u].channel != g->parts[b2 - 1u].channel, "OTS %d: R%d and R%d on one channel", i + 1, j + 1, h + 1);
    }
    for (int i = 0; i < (int)PROJECT_SETS; i++) for (int h = 0; h < (int)SEQ_HANDS; h++) if (sty.ots[i][h].there && sty.ots[i][h].on) CHECK(set.sets[i][h].part, "OTS %d R%d is left out", i + 1, h + 1);
    int total = 0;
    for (uint8_t s = 0; s < g->section_count; s++) {
        begin(g);
        seq_engine_request_section(s);
        seq_engine_request_start();
        played = 0;
        for (int i = 0; i < 60; i++) {
            const seq_chord_t c = { (uint8_t)(i * 5 % 12), (uint8_t)(i * 7 % CHORD_TYPES), CHORD_NO_BASS };
            ticks(seq_section_ticks(g, s) / 20u + 7u * (uint32_t)i % 90u);
            seq_engine_set_chord(&c);
        }
        end();
        total += played;
    }
    printf("%d notes\n", total);
}

int main(int argc, char **argv)
{
    test_style();
    for (int i = 1; i < argc; i++) real(argv[i]);
    printf(failures ? "%d FAILURE(S)\n" : "ALL STY TESTS PASSED\n", failures);
    return failures ? 1 : 0;
}
