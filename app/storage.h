/*
 * storage.h - files on the memory card, in one folder (/seqh7).
 *
 * Implemented twice: port_stm32/storage_sd.c (FatFs on the microSD card) and
 * sim/storage_win.c (a folder on the PC). Names are UTF-8 without a path.
 * All calls block until done, at most a few seconds; the MIDI engine runs in
 * interrupts and plays on.
 */
#ifndef STORAGE_H
#define STORAGE_H

#include <stdint.h>
#include <stdbool.h>

#define STORAGE_FOLDER      "/seqh7"
#define STORAGE_NAME_BYTES  64u         /* with the terminating zero */

typedef enum {
    STORAGE_NO_CARD = 0,
    STORAGE_ERROR,                      /* a card, but it cannot be used */
    STORAGE_READY
} storage_state_t;

typedef struct {
    char     name[STORAGE_NAME_BYTES];
    uint32_t size;
} storage_file_t;

/* Looks whether a card was put in or taken out and gets it ready. Call often. */
storage_state_t storage_state(void);

/* Files in the folder, in any order; returns how many, -1 on error. Files
 * with longer names are left out. */
int      storage_list(storage_file_t *f, int max);

/* The whole file into buf; returns its size, -1 on error or when it is
 * missing or larger than cap. */
int32_t  storage_read(const char *name, uint8_t *buf, uint32_t cap);

/* Makes or replaces a file. true = all of it is on the card, not in a cache. */
bool     storage_write(const char *name, const uint8_t *buf, uint32_t n);

bool     storage_exists(const char *name);
bool     storage_rename(const char *from, const char *to);      /* `to` must not exist */
bool     storage_remove(const char *name);                      /* true also when there was none */
uint32_t storage_free_mb(void);

#endif /* STORAGE_H */
