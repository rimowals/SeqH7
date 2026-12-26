/*
 * harmony_test.c - chords and rules of core/src/harmony.c on a PC.
 */
#include <stdio.h>
#include <string.h>
#include <stdarg.h>
#include "harmony.h"

static int failures;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); failures++; } } while (0)

/* the name of the chord these keys make; "-" = none */
static const char *found(chord_method_t m, int n, ...)
{
    static char b[CHORD_NAME_BYTES];
    chord_keys_t k = { { 0u } };
    seq_chord_t c;
    va_list v;
    va_start(v, n);
    while (n--) { int key = va_arg(v, int); k.bit[key / 32] |= 1u << (key % 32); }
    va_end(v);
    return chord_find(m, &k, &c) ? chord_name(&c, b) : "-";
}
#define IS(want, ...) do { const char *g = found(__VA_ARGS__); CHECK(strcmp(g, want) == 0, "%s, not %s", g, want); } while (0)

static void recognition(void)
{
    IS("C", CHORD_FINGERED, 3, 48, 52, 55);
    IS("C", CHORD_FINGERED, 3, 52, 55, 60);
    IS("C", CHORD_FINGERED, 3, 55, 60, 64);
    IS("Am", CHORD_FINGERED, 3, 48, 52, 57);
    IS("Am7", CHORD_FINGERED, 4, 45, 48, 52, 55);
    IS("C6", CHORD_FINGERED, 4, 48, 52, 55, 57);
    IS("G7", CHORD_FINGERED, 3, 55, 59, 65);
    IS("G7", CHORD_FINGERED, 3, 53, 55, 59);
    IS("CMaj7", CHORD_FINGERED, 4, 48, 52, 55, 59);
    IS("Bm7b5", CHORD_FINGERED, 4, 47, 50, 53, 57);
    IS("Dm6", CHORD_FINGERED, 4, 50, 53, 57, 59);
    IS("Csus4", CHORD_FINGERED, 3, 48, 53, 55);
    IS("Csus2", CHORD_FINGERED, 3, 48, 50, 55);
    IS("C5", CHORD_FINGERED, 2, 48, 55);
    IS("C1+8", CHORD_FINGERED, 2, 48, 60);
    IS("-", CHORD_FINGERED, 1, 48);
    IS("-", CHORD_FINGERED, 3, 48, 49, 50);

    IS("F", CHORD_FINGER_SINGLE, 1, 53);
    IS("Fm", CHORD_FINGER_SINGLE, 2, 51, 53);
    IS("F7", CHORD_FINGER_SINGLE, 2, 52, 53);
    IS("Fm7", CHORD_FINGER_SINGLE, 3, 51, 52, 53);
    IS("Bb7", CHORD_FINGER_SINGLE, 2, 57, 58);
    IS("-", CHORD_FINGER_SINGLE, 3, 48, 52, 55);

    IS("F", CHORD_MULTI, 1, 53);
    IS("Fm7", CHORD_MULTI, 3, 51, 52, 53);
    IS("C", CHORD_MULTI, 3, 48, 52, 55);

    IS("C/E", CHORD_ON_BASS, 3, 52, 55, 60);
    IS("C", CHORD_ON_BASS, 3, 48, 52, 55);
    IS("GMaj7/F#", CHORD_ON_BASS, 4, 42, 55, 59, 62);
    IS("C7/Bb", CHORD_ON_BASS, 4, 34, 48, 52, 55);
    IS("C/C#", CHORD_ON_BASS, 4, 37, 48, 52, 55);          /* not a note of the chord */

    IS("C", CHORD_FULL, 5, 36, 48, 52, 55, 75);         /* Eb of the melody */
    IS("-", CHORD_FULL, 2, 60, 72);
    IS("-", CHORD_FULL, 1, 60);

    /* every type is found again in all keys, when its root is the lowest note */
    static const uint16_t set[CHORD_TYPES] = {
        [CHORD_MAJ] = 0x091, [CHORD_6] = 0x291, [CHORD_MAJ7] = 0x891, [CHORD_MAJ7_S11] = 0x8D1, [CHORD_ADD9] = 0x095, [CHORD_MAJ9] = 0x895,
        [CHORD_69] = 0x295, [CHORD_AUG] = 0x111, [CHORD_MIN] = 0x089, [CHORD_MIN6] = 0x289, [CHORD_MIN7] = 0x489, [CHORD_MIN7_B5] = 0x449,
        [CHORD_MIN_ADD9] = 0x08D, [CHORD_MIN9] = 0x48D, [CHORD_MIN11] = 0x4A9, [CHORD_MINMAJ7] = 0x889, [CHORD_MINMAJ9] = 0x88D, [CHORD_DIM] = 0x049,
        [CHORD_DIM7] = 0x249, [CHORD_7] = 0x491, [CHORD_7SUS4] = 0x4A1, [CHORD_7_B5] = 0x451, [CHORD_9] = 0x495, [CHORD_7_S11] = 0x4D1,
        [CHORD_13] = 0x691, [CHORD_7_B9] = 0x493, [CHORD_7_B13] = 0x591, [CHORD_7_S9] = 0x499, [CHORD_MAJ7_AUG] = 0x911, [CHORD_7_AUG] = 0x511,
        [CHORD_OCTAVE] = 0x001, [CHORD_FIFTH] = 0x081, [CHORD_SUS4] = 0x0A1, [CHORD_SUS2] = 0x085 };
    for (int t = 0; t < CHORD_TYPES; t++) for (int root = 0; root < 12; root++) {
        chord_keys_t k = { { 0u } };
        seq_chord_t c = { 99, 99, 99 };
        for (int i = 0; i < 12; i++) if (set[t] >> i & 1) { int key = 36 + root + i; k.bit[key / 32] |= 1u << (key % 32); }
        if (t == CHORD_OCTAVE) { int key = 48 + root; k.bit[key / 32] |= 1u << (key % 32); }
        CHECK(chord_find(CHORD_FINGERED, &k, &c) && c.root == root && c.type == t, "type %d on %d: %d on %d", t, root, c.type, c.root);
        CHECK(chord_find(CHORD_ON_BASS, &k, &c) && c.root == root && c.type == t && c.bass == CHORD_NO_BASS, "on bass: type %d on %d", t, root);
    }
}

static const seq_chord_t cmaj7 = { 0, CHORD_MAJ7, CHORD_NO_BASS };
static int plays(uint8_t rule, uint8_t root, uint8_t type, uint8_t bass, int note)
{
    seq_rule_t r = { 0 };
    seq_chord_t c = { root, type, bass };
    r.rule = rule;
    return harm_note(&r, &cmaj7, &c, note);
}
#define NOTE(want, ...) do { int g = plays(__VA_ARGS__); CHECK(g == (want), "%d, not %d", g, want); } while (0)
#define N CHORD_NO_BASS

static void rules(void)
{
    /* the source chord itself changes nothing, whatever the rule */
    for (int r = 0; r < HARM_RULES; r++) for (int n = 0; n < 128; n++) {
        if (r == HARM_CHORD) continue;
        NOTE(n, (uint8_t)r, 0, CHORD_MAJ7, N, n);
    }
    NOTE(60, HARM_CHORD, 0, CHORD_MAJ7, N, 60); NOTE(71, HARM_CHORD, 0, CHORD_MAJ7, N, 71);
    NOTE(40, HARM_OFF, 5, CHORD_MIN, N, 40);

    /* C major scale over Am7: the degrees of A */
    static const int am7[7] = { 57, 59, 60, 62, 64, 66, 67 }, white[7] = { 60, 62, 64, 65, 67, 69, 71 };
    for (int i = 0; i < 7; i++) NOTE(am7[i], HARM_MELODY, 9, CHORD_MIN7, N, white[i]);
    NOTE(66, HARM_MELODY, 5, CHORD_MAJ, N, 61);             /* a passing note stays one */
    NOTE(63, HARM_MELODY, 0, CHORD_MIN, N, 63);             /* not above the third */

    /* the root goes up to F#, down from G; also in the bass */
    NOTE(42, HARM_ROOT, 6, CHORD_MAJ, N, 36); NOTE(31, HARM_ROOT, 7, CHORD_MAJ, N, 36);
    NOTE(41, HARM_BASS, 5, CHORD_MAJ, N, 36); NOTE(40, HARM_BASS, 0, CHORD_MAJ, 4, 36);
    NOTE(43, HARM_BASS, 0, CHORD_MAJ, 4, 43); NOTE(39, HARM_BASS, 0, CHORD_MIN, N, 40);

    /* the voices of a chord stay near, in order and apart */
    for (int t = 0; t < CHORD_TYPES; t++) for (int root = 0; root < 12; root++) {
        const int src[4] = { 60, 64, 67, 71 };
        int was = 0, met = 0;
        for (int k = 0; k < 4; k++) {
            int n = plays(HARM_CHORD, (uint8_t)root, (uint8_t)t, N, src[k]);
            CHECK(n >= src[k] - 6 && n <= src[k] + 6, "type %d on %d: %d -> %d", t, root, src[k], n);
            CHECK(n >= was, "type %d on %d: voices cross", t, root);
            if (n == was) met++;
            was = n;
        }
        if (t != CHORD_OCTAVE && t != CHORD_FIFTH) CHECK(met <= 1, "type %d on %d: %d meet", t, root, met);
    }
    NOTE(60, HARM_CHORD, 5, CHORD_MAJ7, N, 60);             /* C E G B -> C E F A */
    NOTE(64, HARM_CHORD, 5, CHORD_MAJ7, N, 64);
    NOTE(65, HARM_CHORD, 5, CHORD_MAJ7, N, 67);
    NOTE(69, HARM_CHORD, 5, CHORD_MAJ7, N, 71);

    /* minor by hand */
    NOTE(63, HARM_MEL_MINOR, 0, CHORD_MIN, N, 64);  NOTE(69, HARM_MEL_MINOR, 0, CHORD_MIN, N, 69);
    NOTE(68, HARM_HARM_MINOR, 0, CHORD_MIN, N, 69); NOTE(71, HARM_HARM_MINOR, 0, CHORD_MIN, N, 71);
    NOTE(70, HARM_NAT_MINOR, 0, CHORD_MIN, N, 71);
    NOTE(69, HARM_DORIAN, 0, CHORD_MIN7, N, 69);    NOTE(70, HARM_DORIAN, 0, CHORD_MIN7, N, 71);
    NOTE(66, HARM_DORIAN, 2, CHORD_7, N, 64);

    /* limits */
    seq_rule_t r = { HARM_BASS, 12, 28, 47, 0 };
    seq_chord_t b = { 11, CHORD_MAJ, N }, d = { 2, CHORD_MIN, N };
    CHECK(harm_note(&r, &cmaj7, &b, 36) == 47, "B goes up");
    CHECK(harm_note(&r, &cmaj7, &b, 40) == 39, "back below the limit: %d", harm_note(&r, &cmaj7, &b, 40));
    CHECK(harm_note(&r, &cmaj7, &d, 24) == 38, "up to the limit: %d", harm_note(&r, &cmaj7, &d, 24));
    CHECK(harm_rule_ok(&r), "ok");
    r.high = 20; CHECK(!harm_rule_ok(&r), "limits crossed");

    /* another source chord */
    seq_rule_t m = { HARM_MELODY, 0, 0, 0, 0 };
    const seq_chord_t am = { 9, CHORD_MIN7, N };
    CHECK(harm_note(&m, &am, &am, 60) == 60 && harm_note(&m, &am, &cmaj7, 60) == 64, "from Am7: %d", harm_note(&m, &am, &cmaj7, 60));
}

int main(void)
{
    recognition();
    rules();
    printf(failures ? "%d FAILURE(S)\n" : "HARMONY: ALL TESTS PASSED\n", failures);
    return failures != 0;
}
