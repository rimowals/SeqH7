/*
 * sounds.h - lists of sounds (GM, GS, XG, SD1000) to choose an instrument from.
 *
 * The lists are Cakewalk .ins definitions read by core/src/ins.c: the ones
 * built into the program and all *.ins files in the folder on the card. An
 * instrument called "X Drums" is the drum kits of "X"; one from the card
 * replaces a built-in one with the same name.
 */
#ifndef SOUNDS_H
#define SOUNDS_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "seq_model.h"

#define SOUNDS_GROUPS 128                       /* at most, the last one is for drum kits */

typedef struct {
    const char *name;
    uint8_t     group;
    uint8_t     send;                           /* SEQ_SOUND_* */
    uint8_t     msb, lsb, program;
} sound_t;

extern const char *const ins_data[];            /* ins_data.c: lines of the built-in files, then 0 */

size_t sounds_memory_size(void);
void   sounds_init(void *mem);                  /* NULL: no lists */

/* Reads the files on the card again; when there are none, the lists stay as
 * they were. Returns how many lists came from the card. trouble: what went
 * wrong, "" = nothing. No list is open afterwards. */
int    sounds_load_card(char *trouble, size_t size);

/* Copies whole UTF-8 characters, as many as fit; the rest of dst is zeros. */
void   sounds_copy_name(char *dst, size_t size, const char *src);

int         sounds_lists(void);
const char *sounds_list_name(int list);
int         sounds_find_list(const char *name); /* -1 = there is none */

/* The list that the calls below are about. */
void        sounds_open(int list);
int         sounds_opened(void);
int         sounds_count(void);
const sound_t *sounds_at(int i);                /* in the order of the groups */
int         sounds_groups(void);
const char *sounds_group_name(int group);
int         sounds_group_first(int group);      /* also for group = sounds_groups(): the end */
int         sounds_find(const seq_part_t *part);        /* what the part has, -1 = not in this list */
bool        sounds_is_kit(int i);

#endif /* SOUNDS_H */
