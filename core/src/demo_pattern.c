/*
 * demo_pattern.c - demo song so the sequencer makes sound before files load.
 */
#include "demo_pattern.h"
#include <stddef.h>

#define STEP   (SEQ_PPQN / 4u)          /* sixteenth note */
#define GATE   ((STEP * 3u) / 4u)
#define BAR    (16u * STEP)             /* 4/4 */

/* Channel nibble is ignored: the part's channel is used (see seq_model.h). */
#define N(step, note, vel)  { (uint32_t)(step) * STEP, GATE, 0x90u, (note), (vel) }
#define NL(step, note, vel, len) { (uint32_t)(step) * STEP, (uint32_t)(len) * STEP, 0x90u, (note), (vel) }
#define D(step, note, vel)  { (uint32_t)(step) * STEP, STEP / 4u, 0x90u, (note), (vel) }
#define CLIP(a, len) { a, (uint16_t)(sizeof a / sizeof a[0]), (len) }

/* ---- section A: E minor groove ---- E2=40 G2=43 A2=45 B2=47 D3=50 E3=52 */
static const seq_event_t bass_a[] = {
    N(0, 40, 110), N(1, 52, 80), N(2, 47, 90), N(3, 52, 80),
    N(4, 43, 100), N(5, 52, 80), N(6, 47, 90), N(7, 50, 80),
    N(8, 40, 110), N(9, 52, 80), N(10, 47, 90), N(11, 52, 80),
    N(12, 45, 100), N(13, 52, 80), N(14, 43, 90), N(15, 47, 80),
};
/* E4=64 G4=67 B4=71 D5=74, 12 steps = 3 beats */
static const seq_event_t lead_a[] = {
    N(0, 64, 90), N(1, 71, 70), N(2, 67, 75), N(3, 74, 70),
    N(4, 71, 80), N(5, 67, 70), N(6, 64, 85), N(7, 74, 70),
    N(8, 71, 75), N(9, 67, 70), N(10, 64, 80), N(11, 71, 70),
};
/* GM drums: kick 36, snare 38, closed hat 42, open hat 46, crash 49 */
static const seq_event_t drums_a[] = {
    D(0, 36, 120), D(0, 42, 90),  D(2, 42, 60),  D(4, 38, 110), D(4, 42, 90),
    D(6, 42, 60),  D(7, 36, 80),  D(8, 36, 115), D(8, 42, 90),  D(10, 36, 90),
    D(10, 42, 60), D(12, 38, 110), D(12, 42, 90), D(14, 46, 80),
};

/* ---- section B: C - D, busier drums ---- C2=36 D2=38 G2=43 A2=45 */
static const seq_event_t bass_b[] = {
    NL(0, 36, 115, 2), N(3, 48, 80), N(4, 43, 95), N(6, 36, 100), N(7, 48, 80),
    N(10, 43, 90), N(11, 48, 80), N(12, 45, 95), N(14, 43, 90),
    NL(16, 38, 115, 2), N(19, 50, 80), N(20, 45, 95), N(22, 38, 100), N(23, 50, 80),
    N(26, 45, 90), N(27, 50, 80), N(28, 47, 95), N(30, 45, 90),
};
/* long chord-ish lead: C5 E5 G5 / D5 F#5 A5 */
static const seq_event_t lead_b[] = {
    NL(0, 72, 80, 6), NL(6, 76, 75, 6), NL(12, 79, 80, 4),
    NL(16, 74, 80, 6), NL(22, 78, 75, 6), NL(28, 81, 85, 4),
};
static const seq_event_t drums_b[] = {
    D(0, 36, 120), D(0, 49, 100), D(1, 42, 50), D(2, 42, 80), D(3, 42, 50),
    D(4, 38, 115), D(4, 42, 90),  D(5, 42, 50), D(6, 36, 90),  D(6, 42, 80),
    D(7, 42, 50),  D(8, 36, 115), D(8, 42, 90), D(9, 42, 50),  D(10, 36, 90),
    D(10, 42, 80), D(11, 42, 50), D(12, 38, 115), D(12, 42, 90), D(13, 42, 50),
    D(14, 46, 85), D(15, 38, 60),
};

/* ---- fills (1 bar) ---- toms: low 41, mid 45, high 48 */
static const seq_event_t fill_a_drums[] = {
    D(0, 36, 120), D(0, 42, 90), D(4, 38, 110), D(8, 38, 90), D(10, 38, 95),
    D(12, 38, 100), D(13, 38, 105), D(14, 38, 112), D(15, 38, 120),
};
static const seq_event_t fill_a_bass[] = { NL(0, 40, 110, 8), NL(8, 47, 100, 8) };

static const seq_event_t fill_b_drums[] = {
    D(0, 36, 120), D(0, 42, 90), D(4, 38, 110), D(8, 48, 110), D(9, 48, 100),
    D(10, 45, 110), D(11, 45, 100), D(12, 41, 115), D(13, 41, 105), D(14, 36, 120), D(15, 38, 120),
};
static const seq_event_t fill_b_bass[] = { NL(0, 36, 110, 8), NL(8, 38, 105, 8) };

static const seq_clip_t c_bass_a = CLIP(bass_a, BAR);
static const seq_clip_t c_lead_a = CLIP(lead_a, 12u * STEP);
static const seq_clip_t c_drums_a = CLIP(drums_a, BAR);
static const seq_clip_t c_bass_b = CLIP(bass_b, 2u * BAR);
static const seq_clip_t c_lead_b = CLIP(lead_b, 2u * BAR);
static const seq_clip_t c_drums_b = CLIP(drums_b, BAR);
static const seq_clip_t c_fill_a_drums = CLIP(fill_a_drums, BAR);
static const seq_clip_t c_fill_a_bass = CLIP(fill_a_bass, BAR);
static const seq_clip_t c_fill_b_drums = CLIP(fill_b_drums, BAR);
static const seq_clip_t c_fill_b_bass = CLIP(fill_b_bass, BAR);

static seq_section_t sections[DEMO_SECTION_COUNT] = {
    { "A",      { &c_bass_a, &c_lead_a, &c_drums_a }, 2u, 2u },
    { "B",      { &c_bass_b, &c_lead_b, &c_drums_b }, 2u, 3u },
    { "FILL A", { &c_fill_a_bass, NULL, &c_fill_a_drums }, 1u, SEQ_NONE },
    { "FILL B", { &c_fill_b_bass, NULL, &c_fill_b_drums }, 1u, SEQ_NONE },
};

static const seq_song_t song = {
    .parts = {
        { SEQ_PORT_OUT_A, 0u, false, "Bass" },   /* bass  ch1  */
        { SEQ_PORT_OUT_A, 1u, false, "Lead" },   /* lead  ch2  */
        { SEQ_PORT_OUT_A, 9u, false, "Drums" },   /* drums ch10 */
    },
    .part_count = DEMO_PART_COUNT,
    .sections = sections,
    .section_count = DEMO_SECTION_COUNT,
    .meter_num = 4u,
    .meter_den = 4u,
    .name = "Demo",
};

const seq_song_t *demo_song(void)
{
    return &song;
}
