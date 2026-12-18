/*
 * ins_dump.c - show what SeqH7 understands from a Cakewalk .ins file.
 *
 *   ins_dump file.ins [file2.ins ...]           list instruments, banks, errors
 *   ins_dump file.ins -i "Instrument" [-b BANK]  list patches of one instrument
 *
 * BANK is MSB*128+LSB (as in the .ins file). Uses core/src/ins.c, the same
 * code that runs on the board.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ins.h"

static unsigned char mem[16u << 20];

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

int main(int argc, char **argv)
{
    const char *want = 0;
    long want_bank = -2;
    ins_db_t db;
    ins_db_init_auto(&db, mem, sizeof mem);

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-i") == 0 && i + 1 < argc) { want = argv[++i]; continue; }
        if (strcmp(argv[i], "-b") == 0 && i + 1 < argc) { want_bank = atol(argv[++i]); continue; }
        size_t len;
        char *text = read_file(argv[i], &len);
        if (!text) { fprintf(stderr, "cannot read %s\n", argv[i]); return 1; }
        ins_parse_text(&db, text, len);
        free(text);
    }
    if (argc < 2) {
        printf("usage: ins_dump file.ins [...] [-i \"Instrument\" [-b bank]]\n");
        return 1;
    }

    printf("instruments %u, lists %u, names %u, text %u bytes, errors %u, unresolved refs %u\n\n",
           (unsigned)db.n_instrs, (unsigned)db.n_lists, (unsigned)db.n_pairs,
           (unsigned)db.n_pool, (unsigned)db.errors, (unsigned)db.unresolved);

    char name[160];
    for (uint32_t k = 0; k < ins_count(&db); k++) {
        if (want && strcmp(ins_name(&db, (int32_t)k), want) != 0) continue;
        printf("[%s]  banks: %u\n", ins_name(&db, (int32_t)k), (unsigned)ins_bank_count(&db, (int32_t)k));
        for (uint32_t b = 0; b < ins_bank_count(&db, (int32_t)k); b++) {
            int32_t bank;
            ins_bank_at(&db, (int32_t)k, b, &bank, name, sizeof name);
            if (bank == INS_ANY) printf("    bank *          %s\n", name);
            else printf("    bank %5d (MSB %3d LSB %3d)  %s\n", (int)bank, (int)(bank >> 7), (int)(bank & 127), name);
            if (!want || (want_bank != -2 && want_bank != bank)) continue;
            uint8_t msb = bank == INS_ANY ? 0 : (uint8_t)(bank >> 7), lsb = bank == INS_ANY ? 0 : (uint8_t)(bank & 127);
            for (int p = 0; p < 128; p++) {
                if (ins_patch_name(&db, (int32_t)k, msb, lsb, (uint8_t)p, name, sizeof name)) {
                    printf("        %3d %s%s\n", p, name,
                           ins_is_drum(&db, (int32_t)k, msb, lsb, (uint8_t)p) ? "   [drum]" : "");
                }
            }
        }
    }
    return db.errors ? 2 : 0;
}
