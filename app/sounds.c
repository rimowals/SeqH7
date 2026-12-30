/*
 * sounds.c - see sounds.h.
 */
#include "sounds.h"
#include "ins.h"
#include "storage.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_SOUNDS  16384u                  /* of one list */
#define MAX_LISTS   256
#define DB_BYTES    (6u * 1024u * 1024u)
#define FILE_BYTES  (4u * 1024u * 1024u)
#define MAX_DIR     512
#define MAX_FILES   64

typedef struct {
    sound_t     sound[MAX_SOUNDS];
    ins_patch_t patch[MAX_SOUNDS];
    uint64_t    db[DB_BYTES / 8u];
    uint8_t     file[FILE_BYTES];
    storage_file_t dir[MAX_DIR];
    char        unnamed[128][12];           /* "Program 1" for lists without names */
    char        range[16][8];               /* "1–8" */
} memory_t;

static memory_t *mem;
static ins_db_t  db;
static int32_t   list_instr[MAX_LISTS];
static int       lists, opened = -1;
static int       count, groups;
static const char *group_name[SOUNDS_GROUPS];
static int       group_first[SOUNDS_GROUPS + 1];

/* The 16 families of General MIDI, 8 programs each; GS and XG keep to them. */
static const char *const family[16] = {
    "Piano", "Chromatic", "Organ", "Guitar", "Bass", "Strings", "Ensemble", "Brass",
    "Reed", "Pipe", "Lead", "Pad", "Synth FX", "Ethnic", "Percussive", "Sound FX"
};

size_t sounds_memory_size(void) { return (sizeof(memory_t) + 31u) & ~(size_t)31u; }

static const char tail[] = " Drums";

static int32_t drums_of(const char *name)
{
    size_t n = strlen(name);
    for (uint32_t i = ins_count(&db); i-- > 0u;) {
        const char *d = ins_name(&db, (int32_t)i);
        if (strncmp(d, name, n) == 0 && strcmp(d + n, tail) == 0) return (int32_t)i;
    }
    return INS_NONE;
}

/* "X Drums" when there is an X, the kits are shown there */
static bool belongs_to_other(const char *name)
{
    size_t n = strlen(name), t = sizeof tail - 1u;
    if (n <= t || strcmp(name + n - t, tail) != 0) return false;
    for (uint32_t i = 0; i < ins_count(&db); i++) {
        const char *s = ins_name(&db, (int32_t)i);
        if (strlen(s) == n - t && strncmp(s, name, n - t) == 0) return true;
    }
    return false;
}

/* ---- reading ------------------------------------------------------------------ */

static void parse_built_in(ins_parser_t *p)
{
    (void)ins_db_init_auto(&db, mem->db, sizeof mem->db);
    ins_parse_begin(p, &db);
    for (int i = 0; ins_data[i]; i++) ins_parse_line(p, ins_data[i]);
}

/* After the last file. Returns how many lists are from the card. */
static int make_lists(ins_parser_t *p)
{
    int from_card = 0;
    ins_parse_end(p);
    lists = count = groups = 0;
    opened = -1;
    for (uint32_t i = 0; i < ins_count(&db) && lists < MAX_LISTS; i++) {
        const char *name = ins_name(&db, (int32_t)i);
        if (name[0] == 0 || ins_find(&db, name) != (int32_t)i || belongs_to_other(name)) continue;
        if (ins_patches(&db, (int32_t)i, NULL, 0u) == 0u) continue;             /* only notes or controllers */
        list_instr[lists++] = (int32_t)i;
        if (db.instrs[i].file > 0u) from_card++;
    }
    return from_card;
}

void sounds_init(void *m)
{
    ins_parser_t p;
    mem = m;
    lists = count = groups = 0;
    opened = -1;
    if (mem == NULL) return;
    for (unsigned i = 0; i < 128u; i++) snprintf(mem->unnamed[i], sizeof mem->unnamed[i], "Program %u", i + 1u);
    for (unsigned i = 0; i < 16u; i++)  snprintf(mem->range[i], sizeof mem->range[i], "%u-%u", (i * 8u + 1u) & 127u, i * 8u + 8u);
    parse_built_in(&p);
    (void)make_lists(&p);
}

static bool is_utf8(const uint8_t *s, size_t n)
{
    for (size_t i = 0; i < n;) {
        uint8_t c = s[i++];
        int more = c < 0x80u ? 0 : c >= 0xC2u && c < 0xE0u ? 1 : (c & 0xF0u) == 0xE0u ? 2 : c >= 0xF0u && c < 0xF5u ? 3 : -1;
        if (more < 0) return false;
        while (more--) if (i >= n || (s[i++] & 0xC0u) != 0x80u) return false;
    }
    return true;
}

/* The files come from Windows programs: a line that is not UTF-8 is in code page 1252. */
static void parse_file(ins_parser_t *p, const uint8_t *s, size_t n)
{
    /* the fonts have no accented letters but the Polish ones: 0xC0..0xFF without accents */
    static const char plain[] = "AAAAAAACEEEEIIIIDNOOOOOxOUUUUYTsaaaaaaaceeeeiiiidnooooo-ouuuuyty";
    static char line[512];
    while (n > 0u) {
        size_t len = 0u, k = 0u;
        while (len < n && s[len] != '\n' && s[len] != '\r') len++;
        size_t use = len < sizeof line ? len : sizeof line - 1u;
        bool utf8 = is_utf8(s, use);
        for (size_t i = 0; i < use; i++) {
            uint8_t c = s[i];
            if (c == 0u) c = ' ';
            if (c < 0x80u || utf8) line[k++] = (char)c;
            else if (c < 0xA0u)    line[k++] = (char)(c == 0x91u || c == 0x92u ? '\x27' : c == 0x93u || c == 0x94u ? '"' : c == 0x96u || c == 0x97u ? '-' : '?');
            else if (c < 0xC0u)    line[k++] = ' ';
            else                   line[k++] = plain[c - 0xC0u];
        }
        line[k] = 0;
        ins_parse_line(p, line);
        if (len < n) len++;
        s += len;
        n -= len;
    }
}

static bool is_ins(const char *f)
{
    size_t n = strlen(f);
    return f[0] != '.' && n > 4u && f[n - 4u] == '.' && (f[n - 3u] | 32) == 'i' && (f[n - 2u] | 32) == 'n' && (f[n - 1u] | 32) == 's';
}

static int by_name(const void *a, const void *b)
{
    return strcmp(((const storage_file_t *)a)->name, ((const storage_file_t *)b)->name);
}

int sounds_load_card(char *trouble, size_t size)
{
    ins_parser_t p;
    trouble[0] = 0;
    if (mem == NULL) return 0;
    int n = storage_list("", mem->dir, MAX_DIR), files = 0;
    for (int i = 0; i < n; i++) if (!mem->dir[i].folder && is_ins(mem->dir[i].name)) mem->dir[files++] = mem->dir[i];
    if (files == 0) return 0;
    qsort(mem->dir, (size_t)files, sizeof mem->dir[0], by_name);
    if (files > MAX_FILES) {
        files = MAX_FILES;
        snprintf(trouble, size, "only the first %d .ins files are read", MAX_FILES);
    }
    parse_built_in(&p);
    for (int i = 0; i < files; i++) {
        const char *name = mem->dir[i].name, *why = NULL;
        int32_t got = mem->dir[i].size > FILE_BYTES ? -1 : storage_read(name, mem->file, FILE_BYTES);
        uint32_t before = ins_count(&db);
        if (mem->dir[i].size > FILE_BYTES) why = "too big, 4 MB at most";
        else if (got < 0)                  why = "cannot be read";
        else if (got >= 2 && ((mem->file[0] == 0xFFu && mem->file[1] == 0xFEu) || (mem->file[0] == 0xFEu && mem->file[1] == 0xFFu)))
            why = "is in UTF-16, save it as ANSI or UTF-8";
        else {
            ins_parse_begin(&p, &db);
            parse_file(&p, mem->file, (size_t)got);
            if (ins_count(&db) == before) why = "no instruments in it";
        }
        if (why && trouble[0] == 0) snprintf(trouble, size, "%.40s: %s", name, why);
    }
    if (db.n_pairs >= db.max_pairs || db.n_lists >= db.max_lists || db.n_instrs >= db.max_instrs || db.n_maps >= db.max_maps ||
        db.n_pool + 64u > db.max_pool) snprintf(trouble, size, "the .ins files are too big together, some names are missing");
    return make_lists(&p);
}

void sounds_copy_name(char *dst, size_t size, const char *src)
{
    size_t n = strlen(src);
    if (n > size - 1u) {
        n = size - 1u;
        while (n > 0u && ((uint8_t)src[n] & 0xC0u) == 0x80u) n--;
    }
    memset(dst, 0, size);
    memcpy(dst, src, n);
}

/* ---- lists --------------------------------------------------------------------- */

int         sounds_lists(void) { return lists; }
const char *sounds_list_name(int l) { return l >= 0 && l < lists ? ins_name(&db, list_instr[l]) : ""; }

int sounds_find_list(const char *name)
{
    char b[SEQ_LIST_BYTES];
    for (int i = 0; i < lists; i++) {
        sounds_copy_name(b, sizeof b, sounds_list_name(i));
        if (strcmp(b, name) == 0) return i;
    }
    return -1;
}

static int compare(const void *a, const void *b)
{
    const sound_t *x = a, *y = b;
    if (x->group != y->group)     return x->group - y->group;
    if (x->program != y->program) return x->program - y->program;
    if (x->msb != y->msb)         return x->msb - y->msb;
    return x->lsb - y->lsb;
}

static void add(int32_t instr, const ins_patch_t *p, uint8_t group, bool kit)
{
    static const uint8_t bank[4] = { SEQ_SOUND_MSB | SEQ_SOUND_LSB, SEQ_SOUND_MSB, SEQ_SOUND_LSB, 0u };
    if (count >= (int)MAX_SOUNDS) return;
    sound_t *s = &mem->sound[count++];
    uint8_t method = ins_bank_method(&db, instr);
    int32_t number = p->bank == INS_ANY ? 0 : p->bank;
    s->name = p->name[0] ? p->name : mem->unnamed[p->prog & 127u];
    s->group = group;
    s->program = p->prog;
    /* a kit in any bank: the channel makes it a kit, a bank could turn it into a sound */
    s->send = (uint8_t)(SEQ_SOUND_PROGRAM | (kit && p->bank == INS_ANY ? 0u : bank[method]));
    s->msb = s->send & SEQ_SOUND_MSB ? (uint8_t)(number >> 7 & 0x7F) : 0u;
    s->lsb = s->send & SEQ_SOUND_LSB ? (uint8_t)(number & 0x7F) : 0u;
}

/* does one of the programs first..first+7 have this in its name? */
static bool named(uint32_t n, unsigned first, const char *what)
{
    size_t w = strlen(what);
    for (uint32_t i = 0; i < n; i++) {
        const ins_patch_t *p = &mem->patch[i];
        if (p->prog < first || p->prog >= first + 8u) continue;
        for (const char *s = p->name; *s; s++) {
            size_t k = 0;
            while (k < w && (s[k] | 32) == what[k]) k++;
            if (k == w) return true;
        }
    }
    return false;
}

/* "JV-1080 Preset A", "JV-1080 Preset B": only the end fits on a button and differs */
static void cut_common_start(const char **name, int n)
{
    size_t same = 0, longest = 0;
    for (int i = 0; i < n; i++) if (strlen(name[i]) > longest) longest = strlen(name[i]);
    if (longest <= 10u) return;
    for (size_t k = 0; name[0][k]; k++) {
        for (int i = 1; i < n; i++) if (name[i][k] != name[0][k]) goto end;
        if (name[0][k] == ' ') same = k + 1u;
    }
end:
    for (int i = 0; i < n; i++) if (strlen(name[i]) <= same) return;
    for (int i = 0; i < n; i++) name[i] += same;
}

void sounds_open(int l)
{
    if (mem == NULL || l < 0 || l >= lists || l == opened) return;
    opened = l;
    count = 0;
    int32_t instr = list_instr[l], drums = drums_of(ins_name(&db, instr));
    uint32_t n = ins_patches(&db, instr, mem->patch, MAX_SOUNDS);
    if (n > MAX_SOUNDS) n = MAX_SOUNDS;

    /* A few full banks: choose by bank. Otherwise by family, the variations side by side. */
    static const char *bank[SOUNDS_GROUPS - 1];
    int banks = 0, k = 0;
    for (uint32_t i = 0; i < n && banks <= SOUNDS_GROUPS - 1; i++) {
        if (k < banks && k < SOUNDS_GROUPS - 1 && strcmp(bank[k], mem->patch[i].list) == 0) continue;   /* as the one before */
        k = 0;
        while (k < banks && strcmp(bank[k], mem->patch[i].list) != 0) k++;
        if (k < banks) continue;
        if (banks < SOUNDS_GROUPS - 1) bank[banks] = mem->patch[i].list;
        banks++;
    }
    bool by_bank = banks > 1 && banks <= SOUNDS_GROUPS - 1 && n / (uint32_t)banks >= 64u;
    /* families only when the list looks like General MIDI */
    bool gm = named(n, 0u, "pian") && (named(n, 32u, "bass") || named(n, 32u, "bs"));

    for (uint32_t i = 0; i < n; i++) {
        const ins_patch_t *p = &mem->patch[i];
        uint8_t msb = p->bank == INS_ANY ? 0u : (uint8_t)(p->bank >> 7), lsb = p->bank == INS_ANY ? 0u : (uint8_t)(p->bank & 0x7F);
        bool kit = ins_is_drum(&db, instr, msb, lsb, p->prog);
        uint8_t g = (uint8_t)(p->prog / 8u);
        if (gm && strstr(p->list, "SFX") != NULL) g = 15u;
        if (by_bank) {
            if (i == 0u || strcmp(bank[k], p->list) != 0) for (k = 0; strcmp(bank[k], p->list) != 0; k++) { }
            g = (uint8_t)k;
        }
        add(instr, p, kit ? SOUNDS_GROUPS - 1 : g, kit);
    }
    if (drums != INS_NONE) {
        n = ins_patches(&db, drums, mem->patch, MAX_SOUNDS);
        for (uint32_t i = 0; i < n && i < MAX_SOUNDS; i++) add(drums, &mem->patch[i], SOUNDS_GROUPS - 1, true);
    }
    qsort(mem->sound, (size_t)count, sizeof mem->sound[0], compare);

    if (by_bank) cut_common_start(bank, banks);
    /* number the groups that have something in them */
    groups = 0;
    int last = -1;
    for (int i = 0; i < count; i++) {
        int g = mem->sound[i].group;
        if (g != last) {
            last = g;
            group_name[groups] = g == SOUNDS_GROUPS - 1 ? "Drum kits" : by_bank ? bank[g] : gm ? family[g] : mem->range[g];
            group_first[groups++] = i;
        }
        mem->sound[i].group = (uint8_t)(groups - 1);
    }
    group_first[groups] = count;
}

int            sounds_opened(void) { return opened; }
int            sounds_count(void) { return count; }
const sound_t *sounds_at(int i) { return i >= 0 && i < count ? &mem->sound[i] : NULL; }
int            sounds_groups(void) { return groups; }
const char    *sounds_group_name(int g) { return g >= 0 && g < groups ? group_name[g] : ""; }
int            sounds_group_first(int g) { return g < 0 ? 0 : g > groups ? count : group_first[g]; }
bool           sounds_is_kit(int i) { return i >= 0 && i < count && strcmp(group_name[mem->sound[i].group], "Drum kits") == 0; }

int sounds_find(const seq_part_t *p)
{
    if (p->sound == 0u || opened < 0 || sounds_find_list(p->list) != opened) return -1;
    for (int i = 0; i < count; i++) {
        const sound_t *s = &mem->sound[i];
        if (s->send == p->sound && s->program == p->program && s->msb == p->msb && s->lsb == p->lsb) return i;
    }
    return -1;
}
