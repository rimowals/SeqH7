/*
 * sounds.h - lists of sounds (GM, GS, XG, SD1000) to choose an instrument from.
 *
 * The lists are Cakewalk .ins definitions read by core/src/ins.c. For now the
 * ones built into the program; files from the card can be added to the same
 * database. An instrument called "X Drums" is the drum kits of "X".
 */
#ifndef SOUNDS_H
#define SOUNDS_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "seq_model.h"

#define SOUNDS_GROUPS 18                        /* at most, the last one is for drum kits */

typedef struct {
    const char *name;
    uint8_t     group;
    uint8_t     send;                           /* SEQ_SOUND_* */
    uint8_t     msb, lsb, program;
} sound_t;

extern const char *const ins_data[];            /* ins_data.c: lines of the built-in files, then 0 */

size_t sounds_memory_size(void);
void   sounds_init(void *mem);                  /* NULL: no lists */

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
