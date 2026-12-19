/* mock_song.c - see mock_song.h. Not part of the firmware. */
#include "mock_song.h"
#include <string.h>

#define BAR (4u * SEQ_PPQN)
#define PARTS 12

static const char *const part_name[PARTS] = {
    "Bass", "Lead", "Pad", "Guitar", "Piano", "Brass", "Strings", "Arp", "Perc 1", "Drums", "Choir", "Flute"
};
static const uint8_t part_bars[PARTS] = { 4, 3, 8, 4, 8, 4, 2, 1, 2, 4, 8, 4 };
static const uint8_t part_vel[PARTS]  = { 120, 80, 40, 90, 100, 35, 60, 50, 70, 115, 30, 70 };

static const struct { const char *name; uint8_t bars, fill; } sec[] = {
    { "Intro", 4, 0 }, { "Verse", 8, 1 }, { "Chorus", 8, 1 }, { "Bridge", 4, 0 }, { "Solo", 16, 2 }, { "Outro", 4, 0 },
    { "Zwrotka żółta", 12, 1 }, { "Łącznik", 2, 0 }, { "Coda", 64, 0 }, { "Przejście", 1, 2 },
};
#define NAMED (int)(sizeof sec / sizeof sec[0])

static seq_event_t   ev[PARTS][8 * 4];
static seq_clip_t    clip[PARTS], fill_clip;
static seq_section_t sections[22];
static seq_song_t    song;

const seq_song_t *mock_song(int n)
{
    if (n < 6) n = 6;
    if (n > 20) n = 20;
    memset(&song, 0, sizeof song);
    memset(sections, 0, sizeof sections);
    for (int p = 0; p < PARTS; p++) {
        for (unsigned i = 0; i < part_bars[p] * 4u; i++) {
            seq_event_t e = { i * SEQ_PPQN, SEQ_PPQN / 2u, 0x90u, (uint8_t)(p == 9 ? (i & 1 ? 38 : 36) : 40 + 2 * p), part_vel[p] };
            ev[p][i] = e;
        }
        clip[p].events = ev[p];
        clip[p].count = (uint16_t)(part_bars[p] * 4u);
        clip[p].length = part_bars[p] * BAR;
        song.parts[p].port = SEQ_PORT_OUT_A;
        song.parts[p].channel = (uint8_t)p;
        song.parts[p].name = part_name[p];
    }
    fill_clip.events = ev[9];
    fill_clip.count = 4;
    fill_clip.length = BAR;
    for (int s = 0; s < n; s++) {
        int k = s % NAMED;
        sections[s].name = sec[k].name;
        sections[s].bars = sec[k].bars;
        sections[s].fill = sec[k].fill ? (uint8_t)(n + sec[k].fill - 1) : SEQ_NONE;
        for (int p = 0; p < PARTS; p++) sections[s].pattern[p] = &clip[p];
    }
    for (int f = 0; f < 2; f++) {
        sections[n + f].name = f ? "FILL 2" : "FILL 1";
        sections[n + f].bars = 1;
        sections[n + f].fill = SEQ_NONE;
        sections[n + f].pattern[9] = &fill_clip;
    }
    song.part_count = PARTS;
    song.sections = sections;
    song.section_count = (uint8_t)(n + 2);
    song.meter_num = song.meter_den = 4;
    song.name = "Bossa 01";
    return &song;
}
