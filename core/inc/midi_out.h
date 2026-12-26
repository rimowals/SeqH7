/*
 * midi_out.h - buffered, interrupt-driven MIDI output.
 *
 * Concurrency contract: midi_out_put() and midi_out_tx_done() must not
 * preempt each other. On STM32 this is met by giving the sequencer timer
 * interrupt and the UART interrupt the same NVIC priority.
 */
#ifndef MIDI_OUT_H
#define MIDI_OUT_H

#include <stdint.h>
#include <stdbool.h>

void midi_out_init(void);

/* Is anything plugged in? OUT-A and OUT-B always are, the others when the main loop
 * says so. What is put into an output without a device is gone, without an error. */
void midi_out_connect(uint8_t port, bool on);
bool midi_out_connected(uint8_t port);

/* Queue a complete MIDI message (1..3 bytes, or longer SysEx). Returns false
 * when there is not enough room; nothing is queued then. */
bool midi_out_put(uint8_t port, const uint8_t *data, uint16_t len);

/* Convenience wrappers. */
bool midi_out_put1(uint8_t port, uint8_t b0);
bool midi_out_put3(uint8_t port, uint8_t b0, uint8_t b1, uint8_t b2);

/* Platform calls this from its "transmission complete" interrupt. */
void midi_out_tx_done(uint8_t port);

/* Bytes that wait or are being sent now. */
uint16_t midi_out_pending(uint8_t port);

/* Number of bytes dropped because a buffer was full (diagnostics). */
uint32_t midi_out_dropped(uint8_t port);

/* MIDI activity for displays. Every channel message queued on `port`
 * increments the channel's counter (wraps at 255); compare with the value
 * you saw last time. midi_out_last_velocity() is the velocity of the last
 * note-on on that channel. Written only by the code that queues messages,
 * so it is safe to read from the main loop. */
uint8_t  midi_out_activity(uint8_t port, uint8_t channel);
uint8_t  midi_out_last_velocity(uint8_t port, uint8_t channel);

#endif /* MIDI_OUT_H */
