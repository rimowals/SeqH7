/*
 * seq_engine.h - playback engine: clock, sections, fill-ins, note-offs.
 *
 * Timing model: a hardware timer fires once per tick. Its interrupt calls
 * seq_engine_tick(), which returns the length of the NEXT tick in
 * microseconds; the platform loads it into the timer's auto-reload
 * register. Fractions of a microsecond are carried over, so tempo does not
 * drift over time.
 *
 * Pattern Mode playback (spec v0.2):
 *   - the active section plays; its patterns loop by section length (FR-016),
 *   - a section request while playing becomes the pending section (FR-018);
 *     a later request replaces it, the last one wins,
 *   - the switch happens on the next bar line or at the end of the section,
 *     depending on the switch mode (FR-024),
 *   - entering a section that has a fill-in plays the fill once, then the
 *     section (FR-023). A request during a fill changes the fill's target.
 *
 * All seq_engine_* setters are safe to call from the main loop while the
 * timer interrupt runs; they take effect on the next tick.
 */
#ifndef SEQ_ENGINE_H
#define SEQ_ENGINE_H

#include <stdint.h>
#include <stdbool.h>
#include "seq_model.h"

typedef enum {
    SEQ_SWITCH_BAR = 0,     /* next bar line */
    SEQ_SWITCH_END          /* end of the current section */
} seq_switch_t;

typedef struct {
    bool     running;
    uint8_t  section;       /* section being played (the fill itself during a fill) */
    uint8_t  pending;       /* requested section waiting for its moment, or SEQ_NONE */
    bool     in_fill;
    uint8_t  fill_target;   /* section that follows the fill, valid when in_fill */
    uint32_t section_pos;   /* ticks since the section started */
    uint32_t section_len;   /* ticks */
} seq_status_t;

void     seq_engine_init(void);

/* Install a song. Call while stopped. The song must stay valid and must not
 * change while playing. Returns false (and keeps the old song) if the song
 * fails seq_song_validate(). Selects section 0. */
bool     seq_engine_set_song(const seq_song_t *song);

void     seq_engine_request_start(void);
void     seq_engine_request_stop(void);
void     seq_engine_set_tempo(uint16_t bpm_x100);
void     seq_engine_set_clock_out(uint8_t port, bool enable);

/* While stopped: selects the start section. While playing: pending section. */
void     seq_engine_request_section(uint8_t section);
void     seq_engine_set_switch_mode(seq_switch_t mode);
seq_switch_t seq_engine_switch_mode(void);

void     seq_engine_set_mute(uint8_t part, bool mute);
bool     seq_engine_muted(uint8_t part);

/* Call once per tick from the timer interrupt. Returns next period in us. */
uint32_t seq_engine_tick(void);

/* First period, in us, to load into the timer before starting it. */
uint32_t seq_engine_period_us(void);

bool     seq_engine_running(void);
uint32_t seq_engine_position(void);   /* ticks since start */
void     seq_engine_status(seq_status_t *st);

#endif /* SEQ_ENGINE_H */
