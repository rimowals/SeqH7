/*
 * mapping.h - SYSTEM / MAPPING: functions of the sequencer on buttons and pads of
 * any USB-MIDI device or of what plays on MIDI IN (DIN), taught by pressing them (MIDI learn).
 *
 * What is learned goes before the built-in maps of ctl_map.h. It belongs to the
 * device (USB vendor and product, port), not to the project, and is a file on
 * the card.
 */
#ifndef MAPPING_H
#define MAPPING_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "ctl_map.h"

#define MAPPING_COLUMNS 8
#define MAPPING_COUNT   49          /* functions: rows of 8, the last ones beside the buttons */
#define MAPPING_GRID    48
#define MAPPING_ASIDE   6           /* column of the first one beside the buttons */

typedef struct { uint16_t vid, pid; uint8_t port; } mapping_source_t;      /* port: USB-MIDI cable, 0 = the first */
#define MAPPING_DIN_PID 1u          /* with vendor 0: MIDI IN (DIN), whatever is connected there */

typedef enum { MAPPING_PASS, MAPPING_TAKEN, MAPPING_COMMAND } mapping_result_t;

/* One channel message. PASS: it is not for us. COMMAND: *cmd is to be done. */
mapping_result_t mapping_midi(const mapping_source_t *from, const uint8_t m[3], uint32_t now, ctl_cmd_t *cmd);

/* Is this message for mapping_midi()? Changes nothing: also from an interrupt. */
bool mapping_wants(const mapping_source_t *from, uint8_t status, uint8_t d1);

const char *mapping_name(int i);            /* "SECTION 1" */
bool        mapping_text(int i, char *b, size_t n);     /* "note 40", "ch 10"...: false when nothing is learned */
void        mapping_info(int i, char port[24], char channel[8], char type[12], char number[8]);

int  mapping_selected(void);
void mapping_select(int i);
void mapping_move(int dx, int dy);
bool mapping_learning(void);
void mapping_learn(bool on);
void mapping_clear(void);                   /* the chosen one */
void mapping_clear_all(void);
int  mapping_used(void);                    /* how many are learned */
bool mapping_unsaved(void);

void mapping_card(void);                    /* a card is ready: read it, or write what was learned without one */
void mapping_task(uint32_t now, bool card, bool shown);     /* saves a moment after the last change */

#endif /* MAPPING_H */
