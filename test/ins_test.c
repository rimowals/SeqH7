/*
 * ins_test.c - tests for the .ins reader (core/src/ins.c).
 * Build: gcc -std=c99 -Wall -Wextra -I../core/inc ../core/src/ins.c ins_test.c -o ins_test
 * Run from test/: ./ins_test   (reads data/sample.ins)
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ins.h"

static int failures;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); failures++; } } while (0)

static char name[128];
#define EXPECT_NAME(call, want) do { name[0] = 0; bool ok_ = (call); \
    CHECK(ok_ && strcmp(name, want) == 0, "%s -> '%s' (ok=%d), want '%s'", #call, name, ok_, want); } while (0)
#define EXPECT_NONE(call) do { name[0] = 0; CHECK(!(call), "%s -> '%s', want nothing", #call, name); } while (0)

static char *read_file(const char *path, size_t *len)
{
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char *buf = malloc((size_t)n + 1);
    *len = fread(buf, 1, (size_t)n, f);
    fclose(f);
    return buf;
}

static unsigned char mem[1u << 20];

int main(int argc, char **argv)
{
    const char *path = argc > 1 ? argv[1] : "data/sample.ins";
    size_t len;
    char *text = read_file(path, &len);
    if (!text) { printf("cannot read %s\n", path); return 1; }

    ins_db_t db;
    CHECK(ins_db_init_auto(&db, mem, sizeof mem), "init");
    ins_parse_text(&db, text, len);
    CHECK(db.errors == 0, "parse errors %u", (unsigned)db.errors);
    CHECK(db.unresolved == 1, "unresolved %u (want 1: 'Missing List')", (unsigned)db.unresolved);
    CHECK(ins_count(&db) == 3, "instruments %u", (unsigned)ins_count(&db));

    int32_t m = ins_find(&db, "Test Module");
    CHECK(m >= 0, "find Test Module");
    CHECK(ins_find(&db, "nope") == INS_NONE, "find missing");

    /* patches: exact bank, forward BasedOn, wildcard bank */
    EXPECT_NAME(ins_patch_name(&db, m, 0, 0, 0, name, sizeof name), "Acoustic Grand Piano");
    EXPECT_NAME(ins_patch_name(&db, m, 16, 0, 0, name, sizeof name), "Piano 1 Wide");      /* 16*128 = 2048 */
    EXPECT_NAME(ins_patch_name(&db, m, 16, 0, 1, name, sizeof name), "Bright Acoustic Piano"); /* inherited */
    EXPECT_NAME(ins_patch_name(&db, m, 5, 3, 33, name, sizeof name), "Electric Bass (finger)"); /* Patch[*] */
    EXPECT_NONE(ins_patch_name(&db, m, 0, 0, 2, name, sizeof name));

    /* drums and key names with wildcards */
    CHECK(ins_is_drum(&db, m, 0, 0, 25), "drum 25");
    CHECK(ins_is_drum(&db, m, 1, 2, 0), "drum 0 any bank");
    CHECK(!ins_is_drum(&db, m, 0, 0, 1), "prog 1 is not drum");
    EXPECT_NAME(ins_note_name(&db, m, 0, 0, 0, 38, name, sizeof name), "Acoustic Snare");
    EXPECT_NAME(ins_note_name(&db, m, 0, 0, 25, 38, name, sizeof name), "808 Snare");     /* exact prog wins */
    EXPECT_NAME(ins_note_name(&db, m, 0, 0, 25, 42, name, sizeof name), "Closed Hi-Hat"); /* inherited */

    /* controllers with built-in base */
    EXPECT_NAME(ins_ctrl_name(&db, m, 74, name, sizeof name), "Brightness");
    EXPECT_NAME(ins_ctrl_name(&db, m, 91, name, sizeof name), "91");
    EXPECT_NAME(ins_rpn_name(&db, m, 0, name, sizeof name), "Pitch Bend Sensitivity");
    EXPECT_NAME(ins_nrpn_name(&db, m, 13313, name, sizeof name), "EFX Input Gain");

    /* BankSelMethod 1: LSB ignored */
    int32_t msb = ins_find(&db, "Test MSB Only");
    EXPECT_NAME(ins_patch_name(&db, msb, 16, 99, 4, name, sizeof name), "E.Piano Vari");
    EXPECT_NONE(ins_ctrl_name(&db, msb, 7, name, sizeof name));                         /* missing list */
    CHECK(ins_bank_number(&db, msb, 16, 99) == 2048, "bank number msb-only");

    /* BankSelMethod 3: any bank goes to the (only) list */
    int32_t pc = ins_find(&db, "Test Program Only");
    EXPECT_NAME(ins_patch_name(&db, pc, 7, 7, 127, name, sizeof name), "Gunshot");

    /* bank enumeration */
    CHECK(ins_bank_count(&db, m) == 3, "bank count %u", (unsigned)ins_bank_count(&db, m));
    int32_t bank = 0;
    CHECK(ins_bank_at(&db, m, 1, &bank, name, sizeof name) && bank == 2048 && strcmp(name, "Test Variation") == 0,
          "bank_at 1 -> %d '%s'", (int)bank, name);
    CHECK(ins_bank_at(&db, m, 2, &bank, name, sizeof name) && bank == INS_ANY, "bank_at 2 wildcard");

    /* truncation is safe */
    char small[6];
    CHECK(ins_patch_name(&db, m, 0, 0, 0, small, sizeof small) && strcmp(small, "Acous") == 0, "truncate '%s'", small);

    /* tiny database: overflow is counted, never crashes */
    static unsigned char tiny[3000];
    ins_db_t t;
    CHECK(ins_db_init(&t, tiny, sizeof tiny, 4, 16, 1, 4), "tiny init");
    ins_parse_text(&t, text, len);
    CHECK(t.errors > 0, "tiny db reports overflow");

    /* streamed line by line (as from f_gets on the SD card) gives the same result */
    ins_db_t s;
    static unsigned char mem2[1u << 20];
    ins_db_init_auto(&s, mem2, sizeof mem2);
    ins_parser_t p;
    ins_parse_begin(&p, &s);
    for (char *line = text, *nl; line && *line; line = nl ? nl + 1 : 0) {
        nl = strchr(line, '\n');
        if (nl) *nl = 0;
        ins_parse_line(&p, line);                /* '\r' is trimmed by the parser */
    }
    ins_parse_end(&p);
    EXPECT_NAME(ins_patch_name(&s, ins_find(&s, "Test Module"), 16, 0, 4, name, sizeof name), "E.Piano Vari");

    printf("lists=%u pairs=%u instruments=%u maps=%u pool=%u bytes\n",
           (unsigned)db.n_lists, (unsigned)db.n_pairs, (unsigned)db.n_instrs,
           (unsigned)db.n_maps, (unsigned)db.n_pool);
    printf(failures ? "%d FAILURE(S)\n" : "ALL INS TESTS PASSED\n", failures);
    free(text);
    return failures ? 1 : 0;
}
