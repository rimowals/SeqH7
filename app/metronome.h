/*
 * metronome.h - the screen SYSTEM / METRONOME: when the click plays, on which
 * synthesizer, with which notes. All of it is saved with the project.
 *
 * Every change of the sound is heard at once while the sequencer is stopped.
 */
#ifndef METRONOME_H
#define METRONOME_H

#include <stdbool.h>
#include <stddef.h>
#include "sections.h"                           /* value_source_t */
#include "ui.h"

typedef enum { METRO_P_CLICK = 0, METRO_P_COUNT, METRO_P_OUTPUT, METRO_P_SYNTH, METRO_P_CHANNEL, METRO_P_ACCENT, METRO_P_BEAT, METRO_P_LEVEL, METRO_PARAMS } metronome_param_t;
extern const char *const metronome_param_name[METRO_PARAMS];

int  metronome_param_now(void);
bool metronome_used(int param);                 /* says something with the outputs chosen */
bool metronome_there(void);                     /* its synthesizer is plugged in */
void metronome_value(int param, char *b, size_t n);
void metronome_param(int param);
void metronome_next_param(int dir);
void metronome_change(int param, int steps, value_source_t from);   /* param -1: the chosen one */
int  metronome_choices(int param);
void metronome_choice(int param, int i, ui_menu_item_t *item);
void metronome_choose(int param, int i);
void metronome_test(bool accent);

#define METRO_LINES 4
/* What it will do, in words: a line of the screen */
void metronome_line(int line, char *b, size_t n);

#endif /* METRONOME_H */
