/*
 * app_priv.h - what the files of app/ that handle one screen share with app.c.
 */
#ifndef APP_PRIV_H
#define APP_PRIV_H

#include <stdint.h>
#include <stdbool.h>
#include "seq_model.h"
#include "seq_engine.h"

void app_say(const char *fmt, ...);             /* message at the bottom of the screen */

const seq_song_t *app_song(void);               /* the newest version */
void     app_edited(void);                      /* song_edit.h made a change: play it */

/* False, with a message, when a section that plays or waits would be gone. */
bool     app_sections_free(const uint8_t *map, const char *what);

void     app_set_click(bool on);                 /* the metronome, without a message */

void     app_send_levels(uint8_t part);         /* INIT: sound, volume, pan, reverb, chorus; what the part has */

int      app_screen(void);                      /* ui_screen_t */
const char *app_back_to(void);                  /* the name of the one BACK leads to */
uint8_t  app_part_bank(void);
uint8_t  app_edited_part(void);                 /* the one chosen on PATTERN and PARTS */
void     app_unsaved(void);                     /* something outside of the song has changed */
void     app_show_part_bank(uint8_t bank);      /* without a message */
void     app_start_section(uint8_t section);    /* request it; plays when stopped */

/* The own volume, pan... of a part goes out again, although it did not change: the song has set another one. */
void app_send_mix(uint8_t part, seq_mix_t what);

#endif /* APP_PRIV_H */
