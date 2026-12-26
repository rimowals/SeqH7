/*
 * projects.c - see projects.h.
 */
#include "devices.h"
#include "projects.h"
#include <stdio.h>
#include <string.h>

#define EXT      ".sq7"
#define EXT_BAK  ".bak"
#define EXT_TMP  ".tmp"
#define LAST     "last.txt"
#define MAX_FILES (3 * PROJECTS_MAX + 256)     /* other files too: lists of sounds */

typedef struct {
    project_pool_t pool[2];
    uint8_t        file[PROJECT_MAX_FILE];
    uint8_t        check[PROJECT_MAX_FILE];
    storage_file_t files[MAX_FILES];
} memory_t;

static memory_t        *mem;
static uint8_t          loaded;                 /* pool for the next project */
static projects_entry_t list[PROJECTS_MAX];
static int              count;

size_t projects_memory_size(void) { return (sizeof(memory_t) + 31u) & ~(size_t)31u; }

void projects_init(void *memory)
{
    mem = memory;
    loaded = 0u;
    count = 0;
}

/* "" while projects from before /seqh7/projects are looked at */
static const char *where = STORAGE_PROJECTS "/";

static const char *with_ext(char out[STORAGE_PATH_BYTES], const char *name, const char *ext)
{
    snprintf(out, STORAGE_PATH_BYTES, "%s%s%s", where, name, ext);
    return out;
}

/* Cuts the extension off; false when the file has another one. */
static bool base_name(const char *file, const char *ext, char out[PROJECT_NAME_BYTES])
{
    size_t n = strlen(file), e = strlen(ext);
    if (file[0] == '.') return false;           /* "._X.sq7": made by macOS */
    if (n <= e || n - e >= PROJECT_NAME_BYTES || strcmp(file + n - e, ext) != 0) return false;
    memcpy(out, file, n - e);
    out[n - e] = 0;
    return true;
}

/* ---- list --------------------------------------------------------------------- */

static bool good_file(const char *file)
{
    project_settings_t s;
    int32_t n = storage_read(file, mem->file, PROJECT_MAX_FILE);
    return n > 0 && project_read(mem->file, (size_t)n, &mem->pool[loaded], &s) == PROJECT_OK;
}

/* X.sq7 and X.tmp both exist. Power lost in the middle of a rename on a FAT
 * card can leave one file under both names, sharing its space: removing one
 * frees the space the other still uses. So look for names with the same
 * contents, and write X.sq7 again after removing them. */
static bool remove_leftover(const char *name)
{
    static const char *const ext[2] = { EXT_TMP, EXT_BAK };
    char sq7[STORAGE_PATH_BYTES], f[STORAGE_PATH_BYTES];
    int32_t n = storage_read(with_ext(sq7, name, EXT), mem->file, PROJECT_MAX_FILE);
    bool again = false;
    for (int e = 0; e < 2; e++) {
        bool same = n > 0 && storage_read(with_ext(f, name, ext[e]), mem->check, PROJECT_MAX_FILE) == n &&
                    memcmp(mem->file, mem->check, (size_t)n) == 0;
        if (same) again = true;
        if (same || e == 0) (void)storage_remove(with_ext(f, name, ext[e]));
    }
    if (again) (void)storage_write(sq7, mem->file, (uint32_t)n);
    return true;
}

/* A save was interrupted: X.sq7 is missing, or an old X.tmp is left.
 * Returns true when something was renamed or removed. */
static bool repair(const char *file)
{
    char name[PROJECT_NAME_BYTES], sq7[STORAGE_PATH_BYTES], tmp[STORAGE_PATH_BYTES];
    if (base_name(file, EXT_TMP, name)) {
        (void)with_ext(tmp, name, EXT_TMP);
        if (!storage_exists(with_ext(sq7, name, EXT)) && good_file(tmp)) return storage_rename(tmp, sq7);
        /* broken, or left over: the .sq7 or the .bak is the good version */
        if (storage_exists(with_ext(sq7, name, EXT))) return remove_leftover(name);
        return storage_remove(tmp);
    }
    if (base_name(file, EXT_BAK, name)) {
        if (storage_exists(with_ext(sq7, name, EXT)) || storage_exists(with_ext(tmp, name, EXT_TMP))) return false;
        return storage_rename(with_ext(tmp, name, EXT_BAK), sq7);
    }
    return false;
}

static int compare(const char *a, const char *b)        /* capital letters like small ones */
{
    for (;; a++, b++) {
        int x = (uint8_t)*a, y = (uint8_t)*b;
        if (x >= 'A' && x <= 'Z') x += 32;
        if (y >= 'A' && y <= 'Z') y += 32;
        if (x != y || x == 0) return x - y;
    }
}

/* The files of a folder in mem->files, after interrupted saves in it are put right. */
static int list_files(const char *folder)
{
    char name[PROJECT_NAME_BYTES];
    static const char *const ext[2] = { EXT_TMP, EXT_BAK };         /* .tmp first, then a .bak that still has no .sq7 */
    int n = storage_list(folder, mem->files, MAX_FILES);
    bool changed = false;
    for (int e = 0; e < 2; e++) {
        for (int i = 0; i < n; i++) {
            if (base_name(mem->files[i].name, ext[e], name) && repair(mem->files[i].name)) changed = true;
        }
    }
    return changed ? storage_list(folder, mem->files, MAX_FILES) : n;
}

static bool same_files(const char *a, const char *b)                /* the contents stay in mem->file */
{
    int32_t n = storage_read(a, mem->file, PROJECT_MAX_FILE);
    return n > 0 && storage_read(b, mem->check, PROJECT_MAX_FILE) == n && memcmp(mem->file, mem->check, (size_t)n) == 0;
}

/* /seqh7/<name><ext> goes to /seqh7/projects/<to><ext>. Another file that is there stays, and so
 * does this one. The same file under both names: see remove_leftover(). */
static bool move_file(const char *name, const char *to, const char *ext)
{
    char a[STORAGE_PATH_BYTES], b[STORAGE_PATH_BYTES];
    snprintf(a, sizeof a, "%s%s", name, ext);
    if (!storage_exists(a)) return true;
    if (!storage_exists(with_ext(b, to, ext))) return storage_rename(a, b);
    if (!same_files(a, b)) return true;
    int32_t n = storage_read(a, mem->file, PROJECT_MAX_FILE);
    return n > 0 && storage_remove(a) && storage_write(b, mem->file, (uint32_t)n);
}

/* Projects used to be in /seqh7 itself. Returns false when a card error stopped the move. */
static bool move_old(void)
{
    char name[PROJECT_NAME_BYTES], to[PROJECT_NAME_BYTES], a[STORAGE_PATH_BYTES], b[STORAGE_PATH_BYTES];
    const char *projects = where;
    where = "";
    int n = list_files("");
    where = projects;
    for (int i = 0; i < n; i++) {
        if (!base_name(mem->files[i].name, EXT, name)) continue;
        strcpy(to, name);
        snprintf(a, sizeof a, "%s", mem->files[i].name);
        if (storage_exists(with_ext(b, name, EXT)) && !same_files(a, b)) projects_free_name(name, false, to);
        /* .bak first: left alone it would be taken for the project */
        if (!move_file(name, to, EXT_BAK) || !move_file(name, to, EXT)) return false;
    }
    return n >= 0;
}

int projects_list(void)
{
    char name[PROJECT_NAME_BYTES];
    count = 0;
    if (mem == 0) return -1;
    /* after an error a .bak may be there before its .sq7: only look */
    int n = move_old() ? list_files(STORAGE_PROJECTS) : storage_list(STORAGE_PROJECTS, mem->files, MAX_FILES);
    if (n < 0) return -1;
    for (int i = 0; i < n && count < PROJECTS_MAX; i++) {
        if (!base_name(mem->files[i].name, EXT, name)) continue;
        int k = count++;
        while (k > 0 && compare(list[k - 1].name, name) > 0) { list[k] = list[k - 1]; k--; }
        memcpy(list[k].name, name, sizeof name);
        list[k].size = mem->files[i].size;
    }
    return count;
}

int projects_count(void) { return count; }
const projects_entry_t *projects_entry(int i) { return i >= 0 && i < count ? &list[i] : 0; }

int projects_find(const char *name)
{
    for (int i = 0; i < count; i++) if (compare(list[i].name, name) == 0) return i;
    return -1;
}

bool projects_same_name(const char *a, const char *b) { return compare(a, b) == 0; }

/* ---- save and open --------------------------------------------------------------- */

/* mem->file becomes the project `name`: written beside the old version and read back first. */
static const char *put_file(const char *name, size_t n)
{
    char sq7[STORAGE_PATH_BYTES], bak[STORAGE_PATH_BYTES], tmp[STORAGE_PATH_BYTES];
    with_ext(sq7, name, EXT);
    with_ext(bak, name, EXT_BAK);
    with_ext(tmp, name, EXT_TMP);
    if (!storage_write(tmp, mem->file, (uint32_t)n)) {
        (void)storage_remove(tmp);
        return "card error or card full";
    }
    if (storage_read(tmp, mem->check, PROJECT_MAX_FILE) != (int32_t)n || memcmp(mem->file, mem->check, n) != 0) {
        (void)storage_remove(tmp);
        return "card error: file reads back wrong";
    }
    if (storage_exists(sq7) && (!storage_remove(bak) || !storage_rename(sq7, bak))) return "card error";
    if (!storage_rename(tmp, sq7)) return "card error";
    return 0;
}

const char *projects_save(const char *name, const seq_song_t *song, const project_settings_t *set)
{
    if (mem == 0) return "no memory";
    size_t n = project_write(song, set, mem->file, PROJECT_MAX_FILE);
    return n == 0u ? "project too big" : put_file(name, n);
}

const char *projects_copy(const char *from, const char *to)
{
    char f[STORAGE_PATH_BYTES];
    if (mem == 0) return "no memory";
    if (projects_exists(to)) return "there is one of this name";
    int32_t n = storage_read(with_ext(f, from, EXT), mem->file, PROJECT_MAX_FILE);
    return n <= 0 ? "cannot read the file" : put_file(to, (size_t)n);
}

/* A copy, then the old one goes: a rename cut by a power loss could leave two names on one file. */
const char *projects_rename(const char *from, const char *to)
{
    char a[STORAGE_PATH_BYTES], b[STORAGE_PATH_BYTES];
    if (projects_same_name(from, to)) {         /* only capital letters: the same file for the card */
        if (strcmp(from, to) == 0) return 0;
        if (!storage_rename(with_ext(a, from, EXT), with_ext(b, to, EXT))) return "card error";
        if (storage_exists(with_ext(a, from, EXT_BAK))) (void)storage_rename(a, with_ext(b, to, EXT_BAK));
        return 0;
    }
    const char *error = projects_copy(from, to);
    if (error) return error;
    int32_t n = storage_read(with_ext(a, from, EXT_BAK), mem->file, PROJECT_MAX_FILE);
    if (n > 0 && !storage_write(with_ext(b, to, EXT_BAK), mem->file, (uint32_t)n)) {
        (void)storage_remove(b);
        return "card error or card full";      /* the old one stays with its backup */
    }
    return projects_delete(from) ? 0 : "card error";
}

const seq_song_t *projects_load(const char *name, project_settings_t *set, const char **error)
{
    char file[STORAGE_PATH_BYTES];
    if (mem == 0) { *error = "no memory"; return 0; }
    project_pool_t *p = &mem->pool[loaded];
    int32_t n = storage_read(with_ext(file, name, EXT), mem->file, PROJECT_MAX_FILE);
    if (n < 0) { *error = "cannot read the file"; return 0; }
    project_err_t e = project_read(mem->file, (size_t)n, p, set);
    if (e != PROJECT_OK) { *error = project_err_text(e); return 0; }
    devices_use(p);
    snprintf(p->name, sizeof p->name, "%s", name);       /* the file may have been renamed on a PC */
    return &p->song;
}

const seq_song_t *projects_empty(project_settings_t *set)
{
    static const char *const part[8] = { "Drums", "Part 2", "Part 3", "Part 4", "Part 5", "Part 6", "Part 7", "Part 8" };
    static seq_section_t section;
    static seq_song_t song;
    static char name[PROJECT_NAME_BYTES];
    memset(&section, 0, sizeof section);
    section.name = "Sec 1";
    section.bars = 4u;
    section.fill = SEQ_NONE;
    memset(&song, 0, sizeof song);
    for (uint8_t p = 0; p < 8u; p++) {
        song.parts[p].name = part[p];
        song.parts[p].port = SEQ_PORT_OUT_A;
        song.parts[p].channel = p == 0u ? 9u : p;
    }
    song.part_count = 8u;
    song.sections = &section;
    song.section_count = 1u;
    song.meter_num = song.meter_den = 4u;
    projects_free_name("New project", false, name);
    song.name = name;
    set->tempo_x100 = 12000u;
    set->switch_mode = SEQ_SWITCH_BAR;
    seq_engine_get_click(&set->click);
    memset(set->hands, 0, sizeof set->hands);
    memset(set->sets, 0, sizeof set->sets);
    set->set_link = false;
    return &song;
}

project_pool_t *projects_spare(void) { return &mem->pool[loaded]; }
uint8_t *projects_buffer(size_t *size) { *size = sizeof mem->file; return mem->file; }

void projects_use(void) { loaded ^= 1u; }

bool projects_delete(const char *name)
{
    char f[STORAGE_PATH_BYTES];
    /* .sq7 last: projects_list() would bring the project back from the others */
    return storage_remove(with_ext(f, name, EXT_TMP)) && storage_remove(with_ext(f, name, EXT_BAK)) &&
           storage_remove(with_ext(f, name, EXT));
}

/* ---- names ------------------------------------------------------------------------- */

bool projects_exists(const char *name)
{
    char f[STORAGE_PATH_BYTES];
    return storage_exists(with_ext(f, name, EXT));
}

void projects_clean_name(const char *name, char out[PROJECT_NAME_BYTES])
{
    size_t n = 0u;
    while (*name == ' ') name++;
    for (; *name && n < PROJECT_NAME_BYTES - 1u; name++) {
        bool bad = (uint8_t)*name < 0x20u || strchr("\\/:*?\"<>|", *name) || (n == 0u && *name == '.');      /* .X is hidden */
        out[n++] = bad ? '-' : *name;
    }
    if (*name) while (n > 0u && ((uint8_t)*name & 0xC0u) == 0x80u) { n--; name--; }      /* not a part of a character */
    while (n > 0u && (out[n - 1u] == ' ' || out[n - 1u] == '.')) n--;
    out[n] = 0;
    if (n == 0u) strcpy(out, "Project");
}

void projects_free_name(const char *name, bool always, char out[PROJECT_NAME_BYTES])
{
    char base[PROJECT_NAME_BYTES];
    projects_clean_name(name, base);
    strcpy(out, base);
    if (!always && !projects_exists(out)) return;

    /* a number of one or two digits after a space counts on */
    unsigned num = 0u;
    size_t n = strlen(base), d = n;
    while (d > 0u && n - d < 2u && base[d - 1u] >= '0' && base[d - 1u] <= '9') d--;
    if (d < n && d > 1u && base[d - 1u] == ' ') {
        for (size_t i = d; i < n; i++) num = num * 10u + (unsigned)(base[i] - '0');
        n = d - 1u;
    }
    if (n > PROJECT_NAME_BYTES - 5u) {                    /* room for " 999" */
        n = PROJECT_NAME_BYTES - 5u;
        while (n > 0u && ((uint8_t)base[n] & 0xC0u) == 0x80u) n--;
    }
    base[n] = 0;
    do {
        num++;
        snprintf(out, PROJECT_NAME_BYTES, "%.*s %02u", (int)PROJECT_NAME_BYTES - 5, base, num % 1000u);
    } while (projects_exists(out) && num < 999u);
}

bool projects_last(char name[PROJECT_NAME_BYTES])
{
    uint8_t b[PROJECT_NAME_BYTES];
    int32_t n = storage_read(LAST, b, sizeof b - 1u);
    if (n <= 0) return false;
    memcpy(name, b, (size_t)n);
    name[n] = 0;
    name[strcspn(name, "\r\n")] = 0;
    return name[0] != 0;
}

void projects_set_last(const char *name)
{
    char old[PROJECT_NAME_BYTES];
    if (projects_last(old) && strcmp(old, name) == 0) return;
    (void)storage_write(LAST, (const uint8_t *)name, (uint32_t)strlen(name));
}
