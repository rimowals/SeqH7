/*
 * ins.c - Cakewalk / SONAR .ins reader. See ins.h.
 */
#include "ins.h"
#include <string.h>

#define BUILTIN_0_127  (-2)
#define BUILTIN_1_128  (-3)
#define MAX_BASE_DEPTH 8

enum { SEC_NONE = 0, SEC_LIST_FIRST = 1, SEC_INSTR = 1 + INS_LIST_KINDS };
enum { REF_CTRL = 0, REF_RPN = 1, REF_NRPN = 2 };

/* ---- small helpers --------------------------------------------------------- */

static char lower(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c; }

static bool ieq_n(const char *a, size_t an, const char *b)
{
    size_t bn = strlen(b);
    if (an != bn) return false;
    for (size_t i = 0; i < an; i++) {
        if (lower(a[i]) != lower(b[i])) return false;
    }
    return true;
}

static void trim(const char **s, size_t *n)
{
    while (*n && (**s == ' ' || **s == '\t')) { (*s)++; (*n)--; }
    while (*n && ((*s)[*n - 1] == ' ' || (*s)[*n - 1] == '\t' ||
                  (*s)[*n - 1] == '\r' || (*s)[*n - 1] == '\n')) (*n)--;
}

static bool parse_int(const char *s, size_t n, int32_t *out)
{
    trim(&s, &n);
    if (n == 1 && s[0] == '*') { *out = INS_ANY; return true; }
    if (n == 0 || n > 6) return false;
    int32_t v = 0;
    for (size_t i = 0; i < n; i++) {
        if (s[i] < '0' || s[i] > '9') return false;
        v = v * 10 + (s[i] - '0');
    }
    *out = v;
    return true;
}

static void copy_out(char *out, size_t n, const char *s)
{
    if (n == 0) return;
    size_t l = strlen(s);
    if (l >= n) l = n - 1;
    memcpy(out, s, l);
    out[l] = 0;
}

static ins_str_t store(ins_db_t *db, const char *s, size_t n)
{
    if (n == 0) return 0;
    if (db->n_pool + n + 1 > db->max_pool) { db->errors++; return 0; }
    ins_str_t at = db->n_pool;
    memcpy(db->pool + at, s, n);
    db->pool[at + n] = 0;
    db->n_pool += (uint32_t)n + 1;
    return at;
}

static const char *str(const ins_db_t *db, ins_str_t s) { return db->pool + s; }

/* ---- init ------------------------------------------------------------------- */

static void *carve(uint8_t **p, size_t *left, size_t bytes)
{
    uintptr_t a = ((uintptr_t)*p + 7u) & ~(uintptr_t)7u;
    size_t pad = (size_t)(a - (uintptr_t)*p);
    if (pad + bytes > *left) return 0;
    *p = (uint8_t *)a + bytes;
    *left -= pad + bytes;
    return (void *)a;
}

bool ins_db_init(ins_db_t *db, void *mem, size_t size,
                 uint32_t max_lists, uint32_t max_pairs,
                 uint32_t max_instrs, uint32_t max_maps)
{
    uint8_t *p = (uint8_t *)mem;
    size_t left = size;
    memset(db, 0, sizeof *db);
    db->lists  = carve(&p, &left, sizeof(ins_list_t)  * max_lists);
    db->pairs  = carve(&p, &left, sizeof(ins_pair_t)  * max_pairs);
    db->instrs = carve(&p, &left, sizeof(ins_instr_t) * max_instrs);
    db->maps   = carve(&p, &left, sizeof(ins_map_t)   * max_maps);
    if (!db->lists || !db->pairs || !db->instrs || !db->maps || left < 1024u) {
        return false;
    }
    db->pool = (char *)p;
    db->max_pool = (uint32_t)(left > 0x7FFFFFFFu ? 0x7FFFFFFFu : left);
    db->max_lists = max_lists;
    db->max_pairs = max_pairs;
    db->max_instrs = max_instrs;
    db->max_maps = max_maps;
    db->pool[0] = 0;                       /* offset 0 is the empty string */
    db->n_pool = 1;
    return true;
}

bool ins_db_init_auto(ins_db_t *db, void *mem, size_t size)
{
    /* Per 1 MB: ~800 lists, ~40000 names, ~100 instruments, ~4000 bank/key
     * entries, and roughly 60% left for the text of the names. */
    uint32_t lists  = (uint32_t)(size / 1300u) + 8u;
    uint32_t pairs  = (uint32_t)(size / 26u) + 64u;
    uint32_t instrs = (uint32_t)(size / 10000u) + 4u;
    uint32_t maps   = (uint32_t)(size / 260u) + 16u;
    return ins_db_init(db, mem, size, lists, pairs, instrs, maps);
}

/* ---- parsing ---------------------------------------------------------------- */

void ins_parse_begin(ins_parser_t *p, ins_db_t *db)
{
    p->db = db;
    p->section = SEC_NONE;
    p->cur_list = -1;
    p->cur_instr = -1;
    p->file = db->n_files++;
    p->line_no = 0;
}

static int section_of(const char *s, size_t n)
{
    static const char *names[INS_LIST_KINDS] = {
        ".patch names", ".note names", ".controller names", ".rpn names", ".nrpn names"
    };
    for (int k = 0; k < INS_LIST_KINDS; k++) {
        if (ieq_n(s, n, names[k])) return SEC_LIST_FIRST + k;
    }
    if (ieq_n(s, n, ".instrument definitions")) return SEC_INSTR;
    return SEC_NONE;
}

static void start_subsection(ins_parser_t *p, const char *name, size_t n)
{
    ins_db_t *db = p->db;
    p->cur_list = -1;
    p->cur_instr = -1;
    if (p->section >= SEC_LIST_FIRST && p->section < SEC_INSTR) {
        if (db->n_lists >= db->max_lists) { db->errors++; return; }
        ins_list_t *l = &db->lists[db->n_lists];
        l->name = store(db, name, n);
        l->base_name = 0;
        l->base = INS_NONE;
        l->kind = (uint8_t)(p->section - SEC_LIST_FIRST);
        l->file = p->file;
        l->first = db->n_pairs;
        l->count = 0;
        p->cur_list = (int32_t)db->n_lists++;
    } else if (p->section == SEC_INSTR) {
        if (db->n_instrs >= db->max_instrs) { db->errors++; return; }
        ins_instr_t *in = &db->instrs[db->n_instrs];
        memset(in, 0, sizeof *in);
        in->name = store(db, name, n);
        in->file = p->file;
        in->ref[0] = in->ref[1] = in->ref[2] = INS_NONE;
        in->first = db->n_maps;
        p->cur_instr = (int32_t)db->n_instrs++;
    }
}

static void list_line(ins_parser_t *p, const char *k, size_t kn, const char *v, size_t vn)
{
    ins_db_t *db = p->db;
    ins_list_t *l = &db->lists[p->cur_list];
    if (ieq_n(k, kn, "basedon")) {
        l->base_name = store(db, v, vn);
        return;
    }
    int32_t num;
    if (!parse_int(k, kn, &num) || num < 0 || num > 16383) { db->errors++; return; }
    /* pairs of a list must stay contiguous */
    if (db->n_pairs >= db->max_pairs || l->first + l->count != db->n_pairs) { db->errors++; return; }
    db->pairs[db->n_pairs].num = (uint16_t)num;
    db->pairs[db->n_pairs].name = store(db, v, vn);
    db->n_pairs++;
    l->count++;
}

/* "Patch[2048]" -> args "2048"; "Key[0,48]" -> "0,48" */
static bool split_args(const char *k, size_t kn, const char *word, int32_t *a, int32_t *b)
{
    size_t wn = strlen(word);
    if (kn < wn + 2 || !ieq_n(k, wn, word) || k[wn] != '[' || k[kn - 1] != ']') return false;
    const char *s = k + wn + 1;
    size_t n = kn - wn - 2;
    const char *comma = memchr(s, ',', n);
    if (b == 0) {
        return comma == 0 && parse_int(s, n, a);
    }
    if (comma == 0) return false;
    return parse_int(s, (size_t)(comma - s), a) &&
           parse_int(comma + 1, n - (size_t)(comma - s) - 1, b);
}

static void add_map(ins_parser_t *p, uint8_t type, int32_t bank, int32_t prog,
                    const char *v, size_t vn)
{
    ins_db_t *db = p->db;
    ins_instr_t *in = &db->instrs[p->cur_instr];
    if (db->n_maps >= db->max_maps || in->first + in->count != db->n_maps) { db->errors++; return; }
    if (bank != INS_ANY && (bank < 0 || bank > 16383)) { db->errors++; return; }
    if (prog != INS_ANY && (prog < 0 || prog > 127)) { db->errors++; return; }
    ins_map_t *m = &db->maps[db->n_maps++];
    m->bank = bank;
    m->prog = (int16_t)prog;
    m->type = type;
    m->ref_name = (type == INS_MAP_DRUM) ? 0 : store(db, v, vn);
    m->list = INS_NONE;
    in->count++;
}

static void instr_line(ins_parser_t *p, const char *k, size_t kn, const char *v, size_t vn)
{
    ins_db_t *db = p->db;
    ins_instr_t *in = &db->instrs[p->cur_instr];
    int32_t a, b;
    if (ieq_n(k, kn, "control"))       { in->ref_name[REF_CTRL] = store(db, v, vn); return; }
    if (ieq_n(k, kn, "rpn"))           { in->ref_name[REF_RPN]  = store(db, v, vn); return; }
    if (ieq_n(k, kn, "nrpn"))          { in->ref_name[REF_NRPN] = store(db, v, vn); return; }
    if (ieq_n(k, kn, "bankselmethod")) {
        if (parse_int(v, vn, &a) && a >= 0 && a <= 3) in->bank_sel = (uint8_t)a;
        else db->errors++;
        return;
    }
    if (split_args(k, kn, "patch", &a, 0))  { add_map(p, INS_MAP_PATCH, a, INS_ANY, v, vn); return; }
    if (split_args(k, kn, "key", &a, &b))   { add_map(p, INS_MAP_KEY, a, b, v, vn); return; }
    if (split_args(k, kn, "drum", &a, &b)) {
        int32_t on;
        if (parse_int(v, vn, &on) && on != 0) add_map(p, INS_MAP_DRUM, a, b, 0, 0);
        return;
    }
    /* UseNotesAsControllers=, unknown keys: ignored on purpose */
}

void ins_parse_line(ins_parser_t *p, const char *line)
{
    const char *s = line;
    size_t n = strlen(line);
    p->line_no++;
    if (p->line_no == 1 && n >= 3 && (uint8_t)s[0] == 0xEF && (uint8_t)s[1] == 0xBB && (uint8_t)s[2] == 0xBF) {
        s += 3; n -= 3;                          /* UTF-8 BOM */
    }
    trim(&s, &n);
    if (n == 0 || s[0] == ';') return;

    if (s[0] == '.') {
        p->section = (uint8_t)section_of(s, n);
        p->cur_list = p->cur_instr = -1;
        return;
    }
    if (s[0] == '[') {
        const char *end = memchr(s, ']', n);
        if (end == 0) { p->db->errors++; return; }
        const char *name = s + 1;
        size_t nn = (size_t)(end - name);
        trim(&name, &nn);
        start_subsection(p, name, nn);
        return;
    }
    const char *eq = memchr(s, '=', n);
    if (eq == 0) { p->db->errors++; return; }
    const char *k = s, *v = eq + 1;
    size_t kn = (size_t)(eq - s), vn = n - kn - 1;
    trim(&k, &kn);
    trim(&v, &vn);
    if (p->cur_list >= 0)       list_line(p, k, kn, v, vn);
    else if (p->cur_instr >= 0) instr_line(p, k, kn, v, vn);
    /* key=value outside any subsection: ignored */
}

/* Find a list by name and kind; prefer the same file, then any file. */
#define HEADS 256u
static uint32_t hash(const char *s)
{
    uint32_t h = 5381u;
    while (*s) h = h * 33u ^ (uint8_t)*s++;
    return (h ^ h >> 13) % HEADS;
}

static int16_t resolve(ins_db_t *db, const int16_t *heads, ins_str_t name, uint8_t kind, uint8_t file)
{
    if (name == 0) return INS_NONE;
    const char *s = str(db, name);
    if (strcmp(s, "0..127") == 0) return BUILTIN_0_127;
    if (strcmp(s, "1..128") == 0) return BUILTIN_1_128;
    int16_t other = INS_NONE;
    for (int16_t i = heads[hash(s)]; i >= 0; i = db->lists[i].next) {     /* later definitions win */
        const ins_list_t *l = &db->lists[i];
        if (l->kind != kind || strcmp(str(db, l->name), s) != 0) continue;
        if (l->file == file) return i;
        if (other == INS_NONE) other = i;
    }
    if (other == INS_NONE) db->unresolved++;
    return other;
}

static void link_all(ins_db_t *db)
{
    int16_t heads[HEADS];
    db->unresolved = 0;
    for (uint32_t i = 0; i < HEADS; i++) heads[i] = INS_NONE;
    for (uint32_t i = 0; i < db->n_lists; i++) {
        uint32_t h = hash(str(db, db->lists[i].name));
        db->lists[i].next = heads[h];
        heads[h] = (int16_t)i;
    }
    for (uint32_t i = 0; i < db->n_lists; i++) {
        ins_list_t *l = &db->lists[i];
        l->base = resolve(db, heads, l->base_name, l->kind, l->file);
        if (l->base == (int16_t)i) l->base = INS_NONE;     /* self reference */
    }
    for (uint32_t i = 0; i < db->n_instrs; i++) {
        ins_instr_t *in = &db->instrs[i];
        in->ref[REF_CTRL] = resolve(db, heads, in->ref_name[REF_CTRL], INS_LIST_CTRL, in->file);
        in->ref[REF_RPN]  = resolve(db, heads, in->ref_name[REF_RPN],  INS_LIST_RPN,  in->file);
        in->ref[REF_NRPN] = resolve(db, heads, in->ref_name[REF_NRPN], INS_LIST_NRPN, in->file);
        for (uint32_t m = in->first; m < in->first + in->count; m++) {
            ins_map_t *mp = &db->maps[m];
            if (mp->type == INS_MAP_PATCH) mp->list = resolve(db, heads, mp->ref_name, INS_LIST_PATCH, in->file);
            if (mp->type == INS_MAP_KEY)   mp->list = resolve(db, heads, mp->ref_name, INS_LIST_NOTE, in->file);
        }
    }
}

void ins_parse_end(ins_parser_t *p)
{
    link_all(p->db);            /* relinks everything: later files may define missing lists */
    p->cur_list = p->cur_instr = -1;
}

void ins_parse_text(ins_db_t *db, const char *text, size_t len)
{
    ins_parser_t p;
    char line[512];
    size_t i = 0;
    ins_parse_begin(&p, db);
    while (i < len) {
        size_t n = 0;
        while (i < len && text[i] != '\n' && text[i] != '\r') {
            if (n < sizeof line - 1) line[n++] = text[i];
            i++;
        }
        while (i < len && (text[i] == '\n' || text[i] == '\r')) i++;
        line[n] = 0;
        ins_parse_line(&p, line);
    }
    ins_parse_end(&p);
}

/* ---- queries ----------------------------------------------------------------- */

static bool list_lookup(const ins_db_t *db, int16_t list, uint16_t num, char *out, size_t n)
{
    for (int depth = 0; depth < MAX_BASE_DEPTH; depth++) {
        if (list == BUILTIN_0_127 || list == BUILTIN_1_128) {
            unsigned v = num + (list == BUILTIN_1_128 ? 1u : 0u);
            char tmp[8];
            int k = 0;
            char rev[8];
            do { rev[k++] = (char)('0' + v % 10u); v /= 10u; } while (v && k < 7);
            for (int j = 0; j < k; j++) tmp[j] = rev[k - 1 - j];
            tmp[k] = 0;
            copy_out(out, n, tmp);
            return true;
        }
        if (list < 0 || (uint32_t)list >= db->n_lists) return false;
        const ins_list_t *l = &db->lists[list];
        for (uint32_t i = l->first + l->count; i-- > l->first;) {   /* last one wins */
            if (db->pairs[i].num == num) {
                copy_out(out, n, str(db, db->pairs[i].name));
                return true;
            }
        }
        list = l->base;                                   /* inherited */
    }
    return false;
}

static const ins_instr_t *instr_at(const ins_db_t *db, int32_t instr)
{
    return (instr >= 0 && (uint32_t)instr < db->n_instrs) ? &db->instrs[instr] : 0;
}

int32_t ins_bank_number(const ins_db_t *db, int32_t instr, uint8_t msb, uint8_t lsb)
{
    const ins_instr_t *in = instr_at(db, instr);
    switch (in ? in->bank_sel : 0) {
    case 1:  return (int32_t)msb << 7;
    case 2:  return lsb;
    case 3:  return 0;
    default: return ((int32_t)msb << 7) | lsb;
    }
}

/* Best map of `type` for bank/prog: exact, then wildcards. */
static const ins_map_t *find_map(const ins_db_t *db, const ins_instr_t *in, uint8_t type,
                                 int32_t bank, int32_t prog)
{
    const ins_map_t *best = 0;
    int best_score = -1;
    for (uint32_t m = in->first; m < in->first + in->count; m++) {
        const ins_map_t *mp = &db->maps[m];
        if (mp->type != type) continue;
        bool bank_ok = mp->bank == bank || mp->bank == INS_ANY;
        bool prog_ok = type == INS_MAP_PATCH || mp->prog == prog || mp->prog == INS_ANY;
        if (!bank_ok || !prog_ok) continue;
        int score = (mp->bank == bank ? 2 : 0) + (type != INS_MAP_PATCH && mp->prog == prog ? 1 : 0);
        if (score >= best_score) { best = mp; best_score = score; }   /* later wins on tie */
    }
    return best;
}

int32_t ins_find(const ins_db_t *db, const char *name)
{
    for (uint32_t i = db->n_instrs; i-- > 0;) {
        if (strcmp(str(db, db->instrs[i].name), name) == 0) return (int32_t)i;
    }
    return INS_NONE;
}

uint32_t ins_count(const ins_db_t *db) { return db->n_instrs; }

const char *ins_name(const ins_db_t *db, int32_t instr)
{
    const ins_instr_t *in = instr_at(db, instr);
    return in ? str(db, in->name) : "";
}

bool ins_patch_name(const ins_db_t *db, int32_t instr, uint8_t msb, uint8_t lsb,
                    uint8_t prog, char *out, size_t n)
{
    const ins_instr_t *in = instr_at(db, instr);
    if (!in) return false;
    int32_t bank = ins_bank_number(db, instr, msb, lsb);
    const ins_map_t *m = find_map(db, in, INS_MAP_PATCH, bank, prog);
    if (!m && in->bank_sel == 3) {
        /* program-change-only devices: take the first patch list */
        for (uint32_t i = in->first; i < in->first + in->count && !m; i++) {
            if (db->maps[i].type == INS_MAP_PATCH) m = &db->maps[i];
        }
    }
    return m && list_lookup(db, m->list, prog, out, n);
}

bool ins_note_name(const ins_db_t *db, int32_t instr, uint8_t msb, uint8_t lsb,
                   uint8_t prog, uint8_t note, char *out, size_t n)
{
    const ins_instr_t *in = instr_at(db, instr);
    if (!in) return false;
    const ins_map_t *m = find_map(db, in, INS_MAP_KEY, ins_bank_number(db, instr, msb, lsb), prog);
    return m && list_lookup(db, m->list, note, out, n);
}

bool ins_is_drum(const ins_db_t *db, int32_t instr, uint8_t msb, uint8_t lsb, uint8_t prog)
{
    const ins_instr_t *in = instr_at(db, instr);
    return in && find_map(db, in, INS_MAP_DRUM, ins_bank_number(db, instr, msb, lsb), prog) != 0;
}

static bool ref_lookup(const ins_db_t *db, int32_t instr, int which, uint16_t num, char *out, size_t n)
{
    const ins_instr_t *in = instr_at(db, instr);
    return in && list_lookup(db, in->ref[which], num, out, n);
}

bool ins_ctrl_name(const ins_db_t *db, int32_t instr, uint8_t cc, char *out, size_t n)
{
    return ref_lookup(db, instr, REF_CTRL, cc, out, n);
}

bool ins_rpn_name(const ins_db_t *db, int32_t instr, uint16_t num, char *out, size_t n)
{
    return ref_lookup(db, instr, REF_RPN, num, out, n);
}

bool ins_nrpn_name(const ins_db_t *db, int32_t instr, uint16_t num, char *out, size_t n)
{
    return ref_lookup(db, instr, REF_NRPN, num, out, n);
}

uint32_t ins_bank_count(const ins_db_t *db, int32_t instr)
{
    const ins_instr_t *in = instr_at(db, instr);
    uint32_t c = 0;
    if (!in) return 0;
    for (uint32_t m = in->first; m < in->first + in->count; m++) {
        if (db->maps[m].type == INS_MAP_PATCH) c++;
    }
    return c;
}

uint8_t ins_bank_method(const ins_db_t *db, int32_t instr)
{
    const ins_instr_t *in = instr_at(db, instr);
    return in ? in->bank_sel : 0u;
}

uint32_t ins_patches(const ins_db_t *db, int32_t instr, ins_patch_t *out, uint32_t max)
{
    const ins_instr_t *in = instr_at(db, instr);
    uint32_t n = 0;
    if (!in) return 0;
    for (uint32_t m = in->first; m < in->first + in->count; m++) {
        const ins_map_t *mp = &db->maps[m];
        if (mp->type != INS_MAP_PATCH) continue;
        uint32_t seen[4] = { 0, 0, 0, 0 };
        int16_t list = mp->list;
        for (uint32_t i = 0; i < 128u && (list == BUILTIN_0_127 || list == BUILTIN_1_128); i++) {
            if (n < max) {
                out[n].bank = mp->bank;
                out[n].prog = (uint8_t)i;
                out[n].name = out[n].list = "";
            }
            n++;
        }
        for (int depth = 0; depth < MAX_BASE_DEPTH && list >= 0 && (uint32_t)list < db->n_lists; depth++) {
            const ins_list_t *l = &db->lists[list];
            for (uint32_t i = l->first + l->count; i-- > l->first;) {   /* last one wins */
                uint16_t num = db->pairs[i].num;
                if (num > 127u || (seen[num >> 5] >> (num & 31u) & 1u) != 0u) continue;
                seen[num >> 5] |= 1u << (num & 31u);
                if (n < max) {
                    out[n].bank = mp->bank;
                    out[n].prog = (uint8_t)num;
                    out[n].name = str(db, db->pairs[i].name);
                    out[n].list = str(db, mp->ref_name);
                }
                n++;
            }
            if (mp->bank > 0 && l->count > 0u) break;
            list = l->base;
        }
    }
    return n;
}

bool ins_bank_at(const ins_db_t *db, int32_t instr, uint32_t index,
                 int32_t *bank, char *out, size_t n)
{
    const ins_instr_t *in = instr_at(db, instr);
    if (!in) return false;
    for (uint32_t m = in->first; m < in->first + in->count; m++) {
        const ins_map_t *mp = &db->maps[m];
        if (mp->type != INS_MAP_PATCH) continue;
        if (index-- == 0) {
            if (bank) *bank = mp->bank;
            copy_out(out, n, str(db, mp->ref_name));
            return true;
        }
    }
    return false;
}
