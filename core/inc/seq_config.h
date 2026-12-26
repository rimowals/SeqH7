/*
 * seq_config.h - compile-time configuration of the sequencer core.
 * Portable C99, no hardware dependencies.
 */
#ifndef SEQ_CONFIG_H
#define SEQ_CONFIG_H

/* Internal resolution, ticks per quarter note (FR-025: 480, as QY700).
 * Must be divisible by 24 (MIDI clock). */
#define SEQ_PPQN              480u

/* Physical MIDI outputs: 0 = OUT-A, 1 = OUT-B (FR-025), the rest = USB devices. */
#define SEQ_MIDI_PORTS        16u
#define SEQ_PORT_OUT_A        0u
#define SEQ_PORT_OUT_B        1u

/* Logical instruments the parts play on, see midi_route.h: 0 = OUT-A, 1 = OUT-B. */
#define SEQ_INSTRUMENTS       64u

/* Per-port TX ring buffer size in bytes, must be a power of two. */
#define SEQ_MIDI_TXBUF        512u

/* Maximum number of simultaneously held notes waiting for their note-off. */
#define SEQ_MAX_PENDING_OFFS  128u

/* Model limits. */
#define SEQ_MAX_PARTS         32u     /* FR-001 */
#define SEQ_MAX_SECTIONS      64u     /* sections incl. fill-ins (FR-023: fills <= sections) */
#define SEQ_MAX_BARS          64u     /* FR-021, FR-022 */

/* Tempo limits, in hundredths of BPM (FR-025: 25-300 BPM). */
#define SEQ_TEMPO_MIN_X100    2500u
#define SEQ_TEMPO_MAX_X100    30000u

#if (SEQ_PPQN % 24u) != 0
#error "SEQ_PPQN must be a multiple of 24"
#endif
#if (SEQ_MIDI_TXBUF & (SEQ_MIDI_TXBUF - 1u)) != 0
#error "SEQ_MIDI_TXBUF must be a power of two"
#endif

#endif /* SEQ_CONFIG_H */
