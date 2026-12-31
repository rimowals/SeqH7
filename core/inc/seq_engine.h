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
 *     section (FR-023). A request during a fill changes the fill's target,
 *   - a waiting request can be cancelled; cancelling during a fill makes the
 *     fill lead back to the section that played before it,
 *   - a fill on demand plays the fill-in of the current section and returns.
 *
 * Mute acts at once: notes of the part that are sounding get their note-off
 * on the next tick and no new ones start. Controllers and Program Changes of
 * a muted part are still sent, so the sound is right after unmuting.
 * While at least one part is on solo only those on solo play, muted or not.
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

/* Metronome (FR-034): a click on every beat of the meter, accented on the
 * first beat of the bar. Not affected by part mute. Outputs, any mix:
 *   SEQ_CLICK_OUT_MIDI  - MIDI note (port, channel, notes, velocities below)
 *   SEQ_CLICK_OUT_AUDIO - sound from the device itself: the platform plays it
 *                         in seq_port_click() (board: codec + headset jack,
 *                         simulator: Windows sound card). */
#define SEQ_CLICK_OUT_MIDI   0x01u
#define SEQ_CLICK_OUT_AUDIO  0x02u

typedef struct {
    bool    enabled;
    uint8_t outputs;        /* SEQ_CLICK_OUT_* mask, default both */
    uint8_t audio_level;    /* 0..127, default 100 */
    uint8_t port;           /* an instrument, as in seq_part_t */
    uint8_t channel;        /* 0..15, default 9 (MIDI ch 10) */
    uint8_t note_accent;    /* default 76 = GM Hi Wood Block */
    uint8_t note_beat;      /* default 77 = GM Low Wood Block */
    uint8_t vel_accent;     /* default 127 */
    uint8_t vel_beat;       /* default 90 */
} seq_click_t;

typedef struct {
    const seq_song_t *song; /* the one the section numbers below belong to */
    bool     running;
    uint8_t  section;       /* section being played (the fill itself during a fill) */
    uint8_t  pending;       /* requested section waiting for its moment, or SEQ_NONE */
    bool     in_fill;
    uint8_t  fill_target;   /* section that follows the fill, valid when in_fill */
    uint32_t section_pos;   /* ticks since the section started */
    uint32_t section_len;   /* ticks */
    uint8_t  fill_from;     /* section that played before the fill, valid when in_fill */
    uint32_t position;      /* ticks since start = next tick to play */
    uint32_t bar_len;       /* ticks in a bar */
    uint32_t beat_len;      /* ticks in a beat of the meter */
    uint32_t count_in;      /* ticks of the count-in left, 0 = none; `running` is false then */
    bool     chain;         /* the chain plays (or starts with the next start) */
    uint8_t  chain_step;    /* its step, valid when chain; SEQ_NONE: it was deleted, the next one follows */
    uint8_t  chain_pass;    /* 1.. repeats of that step; 0 when deleted */
    uint16_t tempo_x100;    /* the tempo now */
    bool     tempo_own;     /* it is not the one of seq_engine_set_tempo(): a change in the chain, or what was left of it */
} seq_status_t;

/* What comes next and when. Positions are ticks since start. */
typedef struct {
    uint8_t  target;        /* section the change leads to */
    uint8_t  fill;          /* fill-in still to be played before it, or SEQ_NONE */
    uint32_t change_pos;    /* the sound changes here: the fill or the target starts */
    uint32_t target_pos;    /* the target section starts */
    uint32_t ticks_left;    /* until change_pos, counted from the tick sounding now (>= 1) */
    uint32_t beats_left;    /* the same in beats, rounded up */
} seq_change_t;

void     seq_engine_init(void);

/* Install a song. Call while stopped. The song must stay valid and must not
 * change while playing. Returns false (and keeps the old song) if the song
 * fails seq_song_validate(). Selects section 0. */
bool     seq_engine_set_song(const seq_song_t *song);

/* Replace the song by a changed version of it, also while playing; it takes
 * effect on the next tick and the old one must stay valid until then. The
 * meter stays the same, sections and parts may come, go and move:
 * map[old index] = new index, or SEQ_NONE for one that is gone
 * (SEQ_MAX_SECTIONS entries, copied), parts the same for SEQ_MAX_PARTS parts
 * (NULL: they did not move). The mutes move with the parts. The caller keeps the sections that play
 * or wait. Playback goes on from the same place, a section made shorter wraps
 * around. `song` must pass seq_song_validate(). */
void     seq_engine_change_song(const seq_song_t *song, const uint8_t *map, const uint8_t *parts);

/* Send a control or program change also while playing. They go out in order,
 * each when its port has nothing else to send, so they delay no note by more
 * than 1 ms. False when too many are waiting. Main loop only. */
bool     seq_engine_send_cc(uint8_t port, uint8_t channel, uint8_t cc, uint8_t value);
bool     seq_engine_send_program(uint8_t port, uint8_t channel, uint8_t program);

void     seq_engine_request_start(void);
/* The same after a count-in of `bars` bars (0..4): only the metronome plays,
 * on its outputs also when it is off. A stop ends it. */
void     seq_engine_request_start_after(uint8_t bars);
void     seq_engine_request_stop(void);
/* The tempo of the project. The chain plays with it until its first tempo change
 * (seq_tempo_t); a change rules until the next one, also when the chain begins at a later
 * step, during fills, and when a request ends the chain, until the stop. */
void     seq_engine_set_tempo(uint16_t bpm_x100);
/* The INIT changes of the chain (seq_init_t) live as long as its tempo changes: they go out
 * before the notes of their beat; at the stop, and when the loop begins again, the
 * instruments get the values of the parts back (only those the parts have). */
/* Another tempo only until the next change or the stop. */
void     seq_engine_bend_tempo(uint16_t bpm_x100);
/* MIDI clock, Start and Stop. While playing: Stop at once, Start at the next bar, also for a
 * device that is plugged in only now. */
void     seq_engine_set_clock_out(uint8_t port, bool enable);

/* While stopped: selects the start section. While playing: pending section. */
void     seq_engine_request_section(uint8_t section);

/* Plays the song's chain from `step`. While stopped: the next start begins there. While
 * playing: the section of the step comes like a requested one, then the chain goes on by
 * itself. A request of a section or a fill, or a stop, ends it; after the last step it
 * stops, or begins again when chain_loop. It stays with its step when steps come, go or
 * move: a step deleted while it plays ends its pass, and what came after it is next. A new
 * section of the step comes with the next pass. */
void     seq_engine_chain(uint8_t step);

/* Drop the waiting request (see above for a fill that already plays). */
void     seq_engine_cancel_request(void);

/* Play the fill-in of the current section, then return to it. Follows the
 * switch mode like any request. Ignored while stopped, during a fill and
 * when the section has no fill-in. */
void     seq_engine_request_fill(void);

/* All notes off now: pending note-offs plus CC 123 on every channel of every
 * port. Works while stopped too; playback goes on. */
void     seq_engine_request_panic(void);

void     seq_engine_set_switch_mode(seq_switch_t mode);
seq_switch_t seq_engine_switch_mode(void);

void     seq_engine_set_mute(uint8_t part, bool mute);
bool     seq_engine_muted(uint8_t part);                /* its own mute, whatever is on solo */
void     seq_engine_set_solo(uint8_t part, bool solo);  /* goes off with seq_engine_set_song() */
bool     seq_engine_solo(uint8_t part);
bool     seq_engine_any_solo(void);
bool     seq_engine_silent(uint8_t part);               /* the patterns of the part make no sound now */

/* What the channel of a part got last from somewhere else than its own settings: CC 7, 10, 91 and 93 of a
 * pattern, an INIT change, a keyboard, or a part on the same channel. As value + 1; 0 = its own value holds.
 * _own(): its own value is on the way. */
typedef enum { SEQ_MIX_VOLUME = 0, SEQ_MIX_PAN, SEQ_MIX_REVERB, SEQ_MIX_CHORUS, SEQ_MIX_COUNT } seq_mix_t;
uint8_t  seq_engine_mix(uint8_t part, seq_mix_t what);
void     seq_engine_mix_own(uint8_t part, seq_mix_t what);

/* Metronome settings; safe to change while playing. */
void     seq_engine_set_click(const seq_click_t *c);
void     seq_engine_get_click(seq_click_t *c);
void     seq_engine_test_click(bool accent);         /* one click, also when it is off; only while stopped */
void     seq_engine_click_defaults(seq_click_t *c);

/* Call once per tick from the timer interrupt. Returns next period in us. */
uint32_t seq_engine_tick(void);

/* First period, in us, to load into the timer before starting it. */
uint32_t seq_engine_period_us(void);

/* ---- playing live and recording ----
 *
 * Messages of a MIDI keyboard go to the instrument of the live part and, when
 * recording is on, to a queue for the main loop (seq_record.h) with the
 * position of the tick they came in. */

/* One complete channel message. Each source has its own queue: 0 = main loop
 * (screen), 1 = an interrupt or thread (DIN), 2 = the interrupt of USB. The channel is ignored. */
#define SEQ_INPUTS 3u
void     seq_engine_input(uint8_t source, uint8_t status, uint8_t d1, uint8_t d2);
/* The same from a device whose keys may give the chord. */
#define SEQ_DEVICE_NONE 0u                          /* the screen */
#define SEQ_DEVICE_DIN  1u
#define SEQ_DEVICE_USB  2u                          /* and up */
#define SEQ_DEVICES     10u
void     seq_engine_input_of(uint8_t source, uint8_t device, uint8_t status, uint8_t d1, uint8_t d2);
/* Its keys from `low` to `high` choose the chord (seq_engine_set_chord()), which stays when they are let go.
 * Fingers never land together: the chord is looked for when no key has moved for a few ms (a fifth or an
 * octave alone waits longer for its third). Keys let go count only soon after others were pressed, and only
 * those of the chord before (one bound to the next): the fingers of one chord do not leave together either. */
typedef struct {
    bool    chords;
    bool    plays;                                  /* these keys are also played and recorded */
    uint8_t method;                                 /* chord_method_t */
    uint8_t low, high;
} seq_chord_input_t;
void     seq_engine_chord_input(uint8_t device, const seq_chord_input_t *c);     /* NULL: none, e.g. it is gone */
/* While it is on, the chords found from the keys are also kept for the main loop, and after the first one
 * the chain leaves its own chords out until it stops. */
typedef struct {
    seq_chord_t chord;
    bool     chain;         /* the chain plays (or counts in): the place is */
    uint8_t  step, pass;
    uint32_t pos;           /* ticks from the beginning of the section; a little after a beat = on it */
} seq_chord_played_t;
void     seq_engine_record_chords(bool on);
bool     seq_engine_chord_played(seq_chord_played_t *c);        /* false = no more */
void     seq_engine_live_part(uint8_t part);        /* one part, all keys as they are; SEQ_NONE: nothing is heard */
/* The keys play on up to four parts at once. A key that is held ends where it began, whatever
 * is set meanwhile; a pedal, wheel or pressure is let go also on a part that has left. */
#define SEQ_HANDS 4u
#define SEQ_HAND_OCTAVES 3
typedef struct {
    uint8_t part;                                   /* its number + 1, 0 = none */
    bool    on;
    int8_t  octave;                                 /* -3..3, on top of the transposition of the part */
    uint8_t low, high;                              /* keys, both included */
} seq_hand_t;
void     seq_engine_hands(const seq_hand_t h[SEQ_HANDS]);       /* call it as often as you like */
/* A key is asked for, not played: while it is on, keys that are pressed make no sound and the
 * last one waits in seq_engine_picked(), once; -1 = none. Not while recording. */
void     seq_engine_pick(bool on);
int      seq_engine_picked(void);
/* The chord the patterns follow, until another one comes: at once, also in the middle of a note. NULL =
 * none, they play as recorded; so it is after seq_engine_set_song(). A section that is recorded
 * stays in its source chord. */
void     seq_engine_set_chord(const seq_chord_t *c);
bool     seq_engine_chord(seq_chord_t *c);          /* false = none */
bool     seq_engine_chord_waits(void);              /* that one is not used yet: while it plays it changes on a beat or up to 0.1 s after it */
void     seq_engine_release_input(void);            /* note-offs for all keys held, e.g. the keyboard is gone */
bool     seq_engine_key_held(uint8_t note);
uint32_t seq_engine_input_count(void);              /* messages so far, for the display */

/* Record what comes while `section` plays (also its count-in). `length` = the
 * length of the pattern of `part`, used when there is none yet. `replace`: what
 * is in the pattern is silent in the first pass; seq_engine_record_passed()
 * tells which places had it, until recording is set on or off again. Only the
 * places from `from` to `to` (ticks of the pattern) are replaced; to 0 = all. Takes
 * effect on the next tick. */
void     seq_engine_record(uint8_t section, uint8_t part, uint32_t length, bool replace, uint32_t from, uint32_t to);
void     seq_engine_record_step(uint8_t part);   /* every key, also when stopped, for step recording: at and section_pos say nothing */
void     seq_engine_record_off(void);
bool     seq_engine_record_passed(uint32_t tick);
void     seq_engine_set_record_click(bool on);      /* the metronome plays while recording also when it is off */

typedef struct {
    int32_t  at;            /* ticks since start, negative in the count-in */
    uint32_t section_pos;   /* ticks since the section started */
    uint8_t  status, d1, d2;
} seq_captured_t;
bool     seq_engine_captured(seq_captured_t *c);    /* the oldest one; false = none. Main loop only */

bool     seq_engine_running(void);    /* also true in a count-in */
uint32_t seq_engine_position(void);   /* ticks since start */
/* Consistent snapshot (all fields from the same tick). Main loop only. */
void     seq_engine_status(seq_status_t *st);

/* The coming change: a waiting request or the end of a fill. False when
 * nothing waits or the engine is stopped. */
bool     seq_engine_change(seq_change_t *c);

/* The change that requesting `section` now would give. False when stopped. */
bool     seq_engine_preview(uint8_t section, seq_change_t *c);

#endif /* SEQ_ENGINE_H */
