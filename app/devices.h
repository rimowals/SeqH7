/*
 * devices.h - SYSTEM / DEVICES: the MIDI outputs of this device and the logical
 * instruments the parts play on (midi_route.h).
 *
 * An output is recognised by what it is (USB vendor, product, serial number and
 * port), not by the order things were plugged in; two equal ones without a
 * serial number by their socket in the hub. Each output is an instrument by
 * itself, the user makes more from their zones. The table is a file on the card,
 * projects name the instruments and bring a copy of them.
 */
#ifndef DEVICES_H
#define DEVICES_H

#include <stdint.h>
#include <stdbool.h>
#include "midi_route.h"
#include "project.h"
#include "sections.h"                           /* value_source_t */

typedef struct {
    uint16_t vid, pid;
    uint8_t  place;                 /* where it is plugged in, any number */
    uint8_t  outputs;               /* MIDI ports it receives on */
    uint8_t  inputs;                /* and sends from: inputs.h */
    char     serial[17], name[ROUTE_NAME_BYTES];
} device_info_t;

void devices_init(void);                        /* power-up: OUT-A and OUT-B, then the card */
void devices_card(void);                        /* a card is ready */
void devices_task(uint32_t now, bool card);     /* gives changes to the engine, saves them */
void devices_apply(void);                       /* after seq_engine_init() */
void devices_attach(int device, const device_info_t *d);
void devices_detach(int device);

/* A project was read: sets the ports of its parts and that of *click. A song took over: places of deleted instruments are free. */
void devices_use(project_pool_t *p, seq_click_t *click);
void devices_new_song(void);

const char *devices_name(uint8_t instrument);   /* "?" when it is deleted */
bool devices_ready(uint8_t instrument);         /* all of its outputs are there */
bool devices_is_output(uint8_t instrument);      /* made for one, not by the user */
bool devices_part_channel(uint8_t instrument);  /* the channel of the part says something */
/* The instruments in the order they are shown. */
int  devices_count(void);
int  devices_at(int row);                       /* instrument, -1 = none */
int  devices_row(uint8_t instrument);

/* ---- the screen ---- */
#define DEVICES_ROWS 5              /* instruments on a page, under them + NEW */
typedef enum { DEV_P_INSTRUMENT = 0, DEV_P_OUTPUT, DEV_P_CHANNEL, DEV_P_LOW, DEV_P_HIGH, DEV_P_TRANSPOSE, DEV_P_SENDS, DEV_P_CLOCK, DEV_PARAMS } devices_param_t;
extern const char *const devices_param_name[DEV_PARAMS];

int  devices_selected(void);                    /* instrument */
int  devices_zone(void);
int  devices_first(void);                       /* row at the top of the page */
int  devices_param_now(void);
void devices_value(int param, char *b, size_t n);
bool devices_direct(void);                      /* the chosen one is an output itself: only CLOCK can be changed */
/* A zone of the chosen instrument as text: false = there is none. */
bool devices_zone_text(int zone, char *line1, char *line2, size_t n, bool *there);

void devices_tap(int cell);                     /* on the page: choose it; DEVICES_ROWS: make a new one */
void devices_tap_zone(int zone);                /* under an output: its clock on, off */
void devices_tap_param(int param);
bool devices_clock(uint8_t instrument);         /* an output that gets MIDI clock */
void devices_move(int dx, int dy);
void devices_page(int dir);
void devices_param(int param);
void devices_next_param(int dir);
void devices_change(int param, int steps, value_source_t from);    /* param -1: the chosen one */
int  devices_choices(int param);
void devices_choice(int param, int i, ui_menu_item_t *item);
void devices_choose(int param, int i);
const char *devices_choice_title(int param);

typedef enum { DEV_NEW = 0, DEV_COPY, DEV_DELETE, DEV_ADD_ZONE, DEV_DELETE_ZONE } devices_op_t;
bool devices_do(devices_op_t op);               /* false: not done, it said why */
bool devices_may_delete(void);                  /* the same: may the chosen one be deleted */
void devices_type_name(void);                   /* of the chosen one, typing.h */

#endif /* DEVICES_H */
