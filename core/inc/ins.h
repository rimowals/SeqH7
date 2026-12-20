/*
 * ins.h - Cakewalk / SONAR instrument definition files (.ins).
 *
 * Reads any number of .ins files into one database and answers questions
 * like "what is bank 0x0801, program 5 called on this device", "is it a
 * drum kit", "what is note 38 in this kit", "what is CC 74 called".
 *
 * Portable C99, no malloc: the database lives in one memory block given
 * by the caller (on the board: external PSRAM; on the PC: a static array).
 * Files are fed line by line, so they can be streamed from the SD card
 * with f_gets() without holding the whole file in RAM.
 *
 * Format (undocumented by Cakewalk; this follows the common interpretation):
 *   .Patch Names / .Note Names / .Controller Names / .RPN Names / .NRPN Names
 *       [List Name]
 *       BasedOn=Other List        (optional, may be defined later in file)
 *       0=Acoustic Grand Piano    (number=name; RPN/NRPN numbers up to 16383)
 *   .Instrument Definitions
 *       [Instrument Name]
 *       BankSelMethod=0           0 MSB+LSB, 1 MSB only, 2 LSB only, 3 PC only
 *       Control=List   RPN=List   NRPN=List
 *       Patch[bank]=List          bank = MSB*128+LSB, or * for any bank
 *       Key[bank,prog]=List       note names (drum kits); * allowed in both
 *       Drum[bank,prog]=1         drum kit; * allowed in both
 *   Built-in list names "0..127" and "1..128" print the number itself.
 *   Lines starting with ';' are comments.
 */
#ifndef INS_H
#define INS_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#define INS_ANY        (-1)       /* wildcard * in Patch[] / Key[] / Drum[] */
#define INS_NONE       (-1)       /* "no instrument" / "no list" */

typedef enum {
    INS_LIST_PATCH = 0,
    INS_LIST_NOTE,
    INS_LIST_CTRL,
    INS_LIST_RPN,
    INS_LIST_NRPN,
    INS_LIST_KINDS
} ins_list_kind_t;

typedef uint32_t ins_str_t;       /* offset into the string pool, 0 = "" */

typedef struct {
    uint16_t  num;
    ins_str_t name;
} ins_pair_t;

typedef struct {
    ins_str_t name;
    ins_str_t base_name;          /* BasedOn= as written, resolved by link */
    int16_t   base;               /* list index, INS_NONE, or a built-in */
    uint8_t   kind;               /* ins_list_kind_t */
    uint8_t   file;
    int16_t   next;               /* the earlier list with the same hash of the name */
    uint32_t  first, count;       /* range in pairs[] */
} ins_list_t;

enum { INS_MAP_PATCH, INS_MAP_KEY, INS_MAP_DRUM };

typedef struct {
    int32_t   bank;               /* MSB*128+LSB or INS_ANY */
    int16_t   prog;               /* 0..127 or INS_ANY (Key/Drum only) */
    uint8_t   type;               /* INS_MAP_* */
    ins_str_t ref_name;           /* list name for Patch/Key */
    int16_t   list;               /* resolved list index */
} ins_map_t;

typedef struct {
    ins_str_t name;
    uint8_t   file;
    uint8_t   bank_sel;           /* BankSelMethod */
    ins_str_t ref_name[3];        /* Control, RPN, NRPN as written */
    int16_t   ref[3];             /* resolved */
    uint32_t  first, count;       /* range in maps[] */
} ins_instr_t;

typedef struct {
    ins_list_t  *lists;  uint32_t n_lists,  max_lists;
    ins_pair_t  *pairs;  uint32_t n_pairs,  max_pairs;
    ins_instr_t *instrs; uint32_t n_instrs, max_instrs;
    ins_map_t   *maps;   uint32_t n_maps,   max_maps;
    char        *pool;   uint32_t n_pool,   max_pool;
    uint8_t      n_files;
    uint32_t     errors;          /* lines that could not be stored or understood */
    uint32_t     unresolved;      /* references to lists that do not exist */
} ins_db_t;

/* Parser state for one file. */
typedef struct {
    ins_db_t *db;
    uint8_t   section;            /* 0 none, 1..5 list kinds+1, 6 instruments */
    int32_t   cur_list;           /* list being filled, -1 none */
    int32_t   cur_instr;          /* instrument being filled, -1 none */
    uint8_t   file;
    uint32_t  line_no;
} ins_parser_t;

/* ---- building ------------------------------------------------------------ */

/* Carve the database out of `mem`. Capacities are rough guides for a big
 * GS/XG file: ~400 lists, ~20000 pairs, ~50 instruments, ~2000 maps,
 * ~400 KB of names. Returns false if `mem` is too small. */
bool ins_db_init(ins_db_t *db, void *mem, size_t size,
                 uint32_t max_lists, uint32_t max_pairs,
                 uint32_t max_instrs, uint32_t max_maps);

/* Same, with capacities derived from `size` (good default). */
bool ins_db_init_auto(ins_db_t *db, void *mem, size_t size);

void ins_parse_begin(ins_parser_t *p, ins_db_t *db);
void ins_parse_line(ins_parser_t *p, const char *line);   /* one line, any EOL */
void ins_parse_end(ins_parser_t *p);                      /* resolves references */

/* Convenience: whole file already in memory. */
void ins_parse_text(ins_db_t *db, const char *text, size_t len);

/* ---- queries ------------------------------------------------------------- */
/* Name getters copy into `out` (always NUL-terminated) and return true when
 * a name was found. Bank select is given as raw MSB/LSB; BankSelMethod is
 * applied by the library. */

int32_t     ins_find(const ins_db_t *db, const char *instrument_name);   /* or INS_NONE */
uint32_t    ins_count(const ins_db_t *db);
const char *ins_name(const ins_db_t *db, int32_t instr);

bool ins_patch_name(const ins_db_t *db, int32_t instr, uint8_t msb, uint8_t lsb,
                    uint8_t prog, char *out, size_t n);
bool ins_note_name(const ins_db_t *db, int32_t instr, uint8_t msb, uint8_t lsb,
                   uint8_t prog, uint8_t note, char *out, size_t n);
bool ins_is_drum(const ins_db_t *db, int32_t instr, uint8_t msb, uint8_t lsb, uint8_t prog);
bool ins_ctrl_name(const ins_db_t *db, int32_t instr, uint8_t cc, char *out, size_t n);
bool ins_nrpn_name(const ins_db_t *db, int32_t instr, uint16_t num, char *out, size_t n);
bool ins_rpn_name(const ins_db_t *db, int32_t instr, uint16_t num, char *out, size_t n);

/* Banks of an instrument, for a voice browser: index 0..ins_bank_count-1.
 * bank is MSB*128+LSB or INS_ANY; returns the bank's list name in `out`. */
uint32_t ins_bank_count(const ins_db_t *db, int32_t instr);
bool     ins_bank_at(const ins_db_t *db, int32_t instr, uint32_t index,
                     int32_t *bank, char *out, size_t n);

/* All sounds of an instrument, for a list to choose from: those written in the
 * lists of its banks, and the inherited ones (BasedOn) only for bank 0 or *,
 * because a variation bank inherits what the device plays instead of it.
 * The names of the built-in lists "0..127" and "1..128" are empty.
 * Returns how many; at most max are stored. */
typedef struct {
    int32_t     bank;                       /* MSB*128+LSB or INS_ANY */
    uint8_t     prog;
    const char *name;
    const char *list;                       /* name of the bank's list */
} ins_patch_t;
uint32_t ins_patches(const ins_db_t *db, int32_t instr, ins_patch_t *out, uint32_t max);
uint8_t  ins_bank_method(const ins_db_t *db, int32_t instr);     /* BankSelMethod */

/* Bank number as stored in .ins for given MSB/LSB under the instrument's method. */
int32_t  ins_bank_number(const ins_db_t *db, int32_t instr, uint8_t msb, uint8_t lsb);

#endif /* INS_H */
