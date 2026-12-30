/*
 * mixer.h - volume, pan, reverb and chorus of the 8 parts of the bank: the MIXER screen, and the
 * faders and knobs of the controller also on other screens.
 */
#ifndef MIXER_H
#define MIXER_H

#include "ui.h"
#include "sections.h"                           /* value_source_t */

void mixer_reset(void);                         /* another song */
void mixer_forget(void);                        /* the controller is gone: its faders may stand anywhere */
void mixer_model(ui_model_t *m);
void mixer_poll(uint32_t now);                  /* faders change the song here, not at every message */

int  mixer_param(void);                         /* UI_PP_VOLUME, or the one of the knobs */
void mixer_focus(bool volume);                  /* + and - change it, or the one of the knobs */
void mixer_next_param(int dir);                 /* [ ]: volume, pan, reverb, chorus */
void mixer_next_knobs(void);                    /* the knobs: pan, reverb, chorus */

/* cell: 0..7 in the bank; param: UI_PP_VOLUME, UI_PP_PAN, UI_PP_REVERB, UI_PP_CHORUS */
void mixer_change(int cell, int param, int steps);
void mixer_knob(int cell, int steps);           /* the parameter of the knobs */
void mixer_fader(int cell, uint8_t value);      /* of the controller: acts after it has passed the volume */

void mixer_drag_begin(int cell, int x, int y);  /* a finger on a column */
bool mixer_drag(int cell, int x, int y);        /* false: it has not moved up or down yet */

void mixer_lock(uint8_t part);                  /* LOCK on or off: only the fader sets the volume, not the song */
bool mixer_solos(void);                         /* the MUTE buttons of the screen are SOLO buttons now */
void mixer_next_buttons(void);                  /* MUTE or SOLO; back to MUTE ends every solo */
void mixer_solo(uint8_t part);                  /* on or off, the buttons become SOLO */
void mixer_defaults(uint8_t part);              /* RESET: usual values for what is sent */

#endif /* MIXER_H */
