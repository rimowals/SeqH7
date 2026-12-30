/*
 * projects.h - projects on the memory card: list, save, open, delete.
 *
 * Saving never touches the old file until the new one is complete:
 *   X.tmp is written and read back, X.sq7 -> X.bak, X.tmp -> X.sq7.
 * Taking the card out or losing power at any point leaves the old or the new
 * version; projects_list() puts the names in order afterwards.
 */
#ifndef PROJECTS_H
#define PROJECTS_H

#include "project.h"
#include "storage.h"

#define PROJECTS_MAX 128

typedef struct {
    char     name[STORAGE_NAME_BYTES];      /* of a project without .sq7, shorter than PROJECT_NAME_BYTES */
    uint32_t size;
    bool     folder;                        /* ".." = back to the one this folder is in */
} projects_entry_t;

/* The module needs this much memory (see board_memory()); NULL: no projects. */
size_t projects_memory_size(void);
void projects_init(void *memory);

/* The folder everything here works in: "projects" or one in it, "projects/Jazz". projects_list()
 * goes back to "projects" when it is not on the card (any more). */
const char *projects_folder(void);
void projects_go(const char *folder);
/* Goes into the folder i of the list, or out of the one that is open, and reads the list.
 * Returns the row to choose, -1 = it did not go: no folder, the path is too long, or nothing to go out of. */
int  projects_enter(int i);
int  projects_up(void);

/* The same for any folder in its text: false = as it was. `left`: the one that was open. */
bool folder_enter(char folder[STORAGE_FOLDER_BYTES], const char *name);
bool folder_up(char folder[STORAGE_FOLDER_BYTES], char left[STORAGE_NAME_BYTES]);

/* Finishes interrupted saves in the folder and reads the list: ".." first, then folders and projects, each sorted by name.
 * Returns how many rows it has, -1 on a card error. */
int  projects_list(void);
int  projects_count(void);
const projects_entry_t *projects_entry(int i);
int  projects_find(const char *name);       /* a project: index in the list, -1 = none */

/* NULL = saved, otherwise what went wrong (text for a message). */
const char *projects_save(const char *name, const seq_song_t *song, const project_settings_t *set);

/* Reads a project into memory that is not in use and returns its song, or
 * NULL and *error. The song played before stays valid until projects_use(). */
const seq_song_t *projects_load(const char *name, project_settings_t *set, const char **error);

/* For import.c: the memory projects_load() reads into, and a buffer for a whole file. Both only
 * until the next call of something else here. */
project_pool_t *projects_spare(void);
uint8_t *projects_buffer(size_t *size);

/* A project with nothing in it: 8 parts (Drums on channel 10), a section of 4 bars, 4/4,
 * no patterns. Not on the card yet; the settings but the metronome are the usual ones. */
const seq_song_t *projects_empty(project_settings_t *set);

/* The loaded song is played from now on: the memory of the old one is free. */
void projects_use(void);

bool projects_delete(const char *name);

/* The file under another name; `to` made by projects_clean_name() or projects_free_name().
 * NULL = done, otherwise what went wrong. A power loss leaves the old file, or both. */
const char *projects_copy(const char *from, const char *to);
const char *projects_rename(const char *from, const char *to);
bool projects_exists(const char *name);     /* on the card, which takes capital letters like small ones */
bool projects_same_name(const char *a, const char *b);

void projects_clean_name(const char *name, char out[PROJECT_NAME_BYTES]);   /* without what a file name cannot have */

/* A name for a new file: `name` made legal, with a number when it is taken
 * ("Bossa 01" -> "Bossa 02", "Demo" -> "Demo 01"). always = also when free. */
void projects_free_name(const char *name, bool always, char out[PROJECT_NAME_BYTES]);

/* The project to open after power-up and its folder; false when there is none. */
bool projects_last(char folder[STORAGE_FOLDER_BYTES], char name[PROJECT_NAME_BYTES]);
void projects_set_last(const char *folder, const char *name);

#endif /* PROJECTS_H */
