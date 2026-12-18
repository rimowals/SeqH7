/*
 * seq_port.h - functions the platform (STM32, host test, ...) must provide.
 */
#ifndef SEQ_PORT_H
#define SEQ_PORT_H

#include <stdint.h>

/*
 * Start an asynchronous transmission of `len` bytes on MIDI OUT `port`.
 * The buffer stays valid until the platform calls midi_out_tx_done(port).
 * Called only when the port is idle.
 */
void seq_port_midi_tx(uint8_t port, const uint8_t *data, uint16_t len);

#endif /* SEQ_PORT_H */
