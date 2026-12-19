/* mock_song.h - a song shaped like the UX mockups, to look at the screen. */
#ifndef MOCK_SONG_H
#define MOCK_SONG_H
#include "seq_model.h"

/* 12 parts and `sections` sections (6..20) plus two fill-ins, "Bossa 01".
 * Starts with Intro; the music is only test notes. */
const seq_song_t *mock_song(int sections);

#endif
