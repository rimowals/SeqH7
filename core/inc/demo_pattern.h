/*
 * demo_pattern.h - hardcoded demo song (Pattern Mode), until songs load
 * from files.
 *
 * Parts (all on OUT-A): 1 bass ch1, 2 lead ch2, 3 drums ch10 (GM).
 * Sections: 0 "A"  2 bars, fill-in = 2
 *           1 "B"  2 bars, fill-in = 3
 *           2 "FILL A" 1 bar (fill)
 *           3 "FILL B" 1 bar (fill)
 * The lead pattern is 3 beats long against 4/4 (polymeter, FR-016).
 */
#ifndef DEMO_PATTERN_H
#define DEMO_PATTERN_H

#include "seq_model.h"

#define DEMO_PART_COUNT     3u
#define DEMO_SECTION_COUNT  4u

const seq_song_t *demo_song(void);

#endif /* DEMO_PATTERN_H */
