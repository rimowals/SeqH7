/*
 * seq_port.h - functions the platform (STM32, host test, ...) must provide.
 */
#ifndef SEQ_PORT_H
#define SEQ_PORT_H

#include <stdint.h>
#include <stdbool.h>

/*
 * Start an asynchronous transmission of `len` bytes on MIDI OUT `port`.
 * The buffer stays valid until the platform calls midi_out_tx_done(port).
 * Called only when the port is idle.
 */
void seq_port_midi_tx(uint8_t port, const uint8_t *data, uint16_t len);

/*
 * Metronome sound from the device itself (SEQ_CLICK_OUT_AUDIO). Called from
 * the tick interrupt at the moment of the beat: start a short pre-rendered
 * click and return at once. `level` is 0..127. A platform without audio yet
 * may do nothing.
 */
void seq_port_click(bool accent, uint8_t level);

#endif /* SEQ_PORT_H */
