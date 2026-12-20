/*
 * sounds.c - see sounds.h.
 */
#include "sounds.h"
#include "ins.h"
#include <stdlib.h>
#include <string.h>

#define MAX_SOUNDS  4096u
#define MAX_LISTS   16
#define DB_BYTES    (512u * 1024u)

typedef struct {
    sound_t     sound[MAX_SOUNDS];
    ins_patch_t patch[MAX_SOUNDS];
    uint64_t    db[DB_BYTES / 8u];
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

static bool is_drums(const char *name, size_t *stem)
{
    static const char tail[] = " Drums";
    size_t n = strlen(name), t = sizeof tail - 1u;
    if (n <= t || strcmp(name + n - t, tail) != 0) return false;
    *stem = n - t;
    return true;
}

static int32_t drums_of(const char *name)
{
    for (uint32_t i = 0; i < ins_count(&db); i++) {
        const char *d = ins_name(&db, (int32_t)i);
        size_t stem;
        if (is_drums(d, &stem) && strlen(name) == stem && strncmp(d, name, stem) == 0) return (int32_t)i;
    }
    return INS_NONE;
}

void sounds_init(void *m)
{
    mem = m;
    lists = count = groups = 0;
    opened = -1;
    if (mem == NULL || !ins_db_init_auto(&db, mem->db, sizeof mem->db)) { mem = NULL; return; }
    ins_parser_t p;
    ins_parse_begin(&p, &db);
    for (int i = 0; ins_data[i]; i++) ins_parse_line(&p, ins_data[i]);
    ins_parse_end(&p);
    for (uint32_t i = 0; i < ins_count(&db) && lists < MAX_LISTS; i++) {
        size_t stem;
        if (!is_drums(ins_name(&db, (int32_t)i), &stem)) list_instr[lists++] = (int32_t)i;
    }
}

int         sounds_lists(void) { return lists; }
const char *sounds_list_name(int l) { return l >= 0 && l < lists ? ins_name(&db, list_instr[l]) : ""; }

int sounds_find_list(const char *name)
{
    for (int i = 0; i < lists; i++) {
        if (strncmp(sounds_list_name(i), name, SEQ_LIST_BYTES - 1u) == 0) return i;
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
    s->name = p->name;
    s->group = group;
    s->program = p->prog;
    /* a kit in any bank: the channel makes it a kit, a bank could turn it into a sound */
    s->send = (uint8_t)(SEQ_SOUND_PROGRAM | (kit && p->bank == INS_ANY ? 0u : bank[method]));
    s->msb = s->send & SEQ_SOUND_MSB ? (uint8_t)(number >> 7 & 0x7F) : 0u;
    s->lsb = s->send & SEQ_SOUND_LSB ? (uint8_t)(number & 0x7F) : 0u;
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
    const char *bank[SOUNDS_GROUPS - 1];
    int banks = 0;
    for (uint32_t i = 0; i < n && banks <= SOUNDS_GROUPS - 1; i++) {
        int k = 0;
        while (k < banks && strcmp(bank[k], mem->patch[i].list) != 0) k++;
        if (k < banks) continue;
        if (banks < SOUNDS_GROUPS - 1) bank[banks] = mem->patch[i].list;
        banks++;
    }
    bool by_bank = banks > 1 && banks <= SOUNDS_GROUPS - 1 && n / (uint32_t)banks >= 64u;

    for (uint32_t i = 0; i < n; i++) {
        const ins_patch_t *p = &mem->patch[i];
        uint8_t msb = p->bank == INS_ANY ? 0u : (uint8_t)(p->bank >> 7), lsb = p->bank == INS_ANY ? 0u : (uint8_t)(p->bank & 0x7F);
        bool kit = ins_is_drum(&db, instr, msb, lsb, p->prog);
        uint8_t g = (uint8_t)(p->prog / 8u);
        if (strstr(p->list, "SFX") != NULL) g = 15u;
        if (by_bank) for (g = 0; strcmp(bank[g], p->list) != 0; g++) { }
        add(instr, p, kit ? SOUNDS_GROUPS - 1 : g, kit);
    }
    if (drums != INS_NONE) {
        n = ins_patches(&db, drums, mem->patch, MAX_SOUNDS);
        for (uint32_t i = 0; i < n && i < MAX_SOUNDS; i++) add(drums, &mem->patch[i], SOUNDS_GROUPS - 1, true);
    }
    qsort(mem->sound, (size_t)count, sizeof mem->sound[0], compare);

    /* number the groups that have something in them */
    groups = 0;
    int last = -1;
    for (int i = 0; i < count; i++) {
        int g = mem->sound[i].group;
        if (g != last) {
            last = g;
            group_name[groups] = g == SOUNDS_GROUPS - 1 ? "Drum kits" : by_bank ? bank[g] : family[g];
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
    if (p->sound == 0u || opened < 0 || strncmp(p->list, sounds_list_name(opened), SEQ_LIST_BYTES - 1u) != 0) return -1;
    for (int i = 0; i < count; i++) {
        const sound_t *s = &mem->sound[i];
        if (s->send == p->sound && s->program == p->program && s->msb == p->msb && s->lsb == p->lsb) return i;
    }
    return -1;
}
