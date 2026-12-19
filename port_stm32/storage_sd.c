/*
 * storage_sd.c - app/storage.h on the microSD card, with FatFs (FAT32, exFAT).
 */
#include "storage.h"
#include "sd_h7s78.h"
#include "ff.h"
#include <stdio.h>
#include <string.h>

static FATFS           fs;
static FIL             file;                /* static: 600 bytes are a lot for the stack */
static DIR             dir;
static FILINFO         info;
static storage_state_t state = STORAGE_NO_CARD;
static bool            looked, was_present;

static const char *path(const char *name, char out[80])
{
    snprintf(out, 80, STORAGE_FOLDER "/%s", name);
    return out;
}

static bool mount(void)
{
    for (int i = 0; i < 2; i++) {           /* the contacts may need a second try */
        if (!sd_start()) continue;
        if (f_mount(&fs, "", 1) != FR_OK) continue;
        FRESULT r = f_mkdir(STORAGE_FOLDER);
        if (r == FR_OK || r == FR_EXIST) return true;
    }
    sd_stop();
    (void)f_unmount("");
    return false;
}

storage_state_t storage_state(void)
{
    bool present = sd_present();
    if (!present) {
        if (state != STORAGE_NO_CARD) {
            sd_stop();
            (void)f_unmount("");
        }
        state = STORAGE_NO_CARD;
    } else if (state == STORAGE_READY) {
        if (!sd_ok()) state = mount() ? STORAGE_READY : STORAGE_ERROR;      /* after an error */
    } else if (state == STORAGE_NO_CARD && (was_present || !looked)) {
        /* at power-up at once, later when it has been in since the last look */
        state = mount() ? STORAGE_READY : STORAGE_ERROR;
    }
    was_present = present;
    looked = true;
    return state;
}

int storage_list(storage_file_t *f, int max)
{
    int n = 0;
    FRESULT r = f_opendir(&dir, STORAGE_FOLDER);
    if (r != FR_OK) return -1;
    while ((r = f_readdir(&dir, &info)) == FR_OK && info.fname[0] != 0) {
        if (n >= max || (info.fattrib & AM_DIR) || strlen(info.fname) >= STORAGE_NAME_BYTES) continue;
        strcpy(f[n].name, info.fname);
        f[n++].size = (uint32_t)info.fsize;
    }
    (void)f_closedir(&dir);
    return r == FR_OK ? n : -1;
}

int32_t storage_read(const char *name, uint8_t *buf, uint32_t cap)
{
    char p[80];
    UINT got = 0;
    if (f_open(&file, path(name, p), FA_READ) != FR_OK) return -1;
    FSIZE_t size = f_size(&file);
    bool ok = size <= cap && f_read(&file, buf, (UINT)size, &got) == FR_OK && got == size;
    (void)f_close(&file);
    return ok ? (int32_t)size : -1;
}

bool storage_write(const char *name, const uint8_t *buf, uint32_t n)
{
    char p[80];
    UINT put = 0;
    if (f_open(&file, path(name, p), FA_WRITE | FA_CREATE_ALWAYS) != FR_OK) return false;
    bool ok = f_write(&file, buf, n, &put) == FR_OK && put == n;
    return f_close(&file) == FR_OK && ok;   /* f_close writes everything out */
}

bool storage_exists(const char *name)
{
    char p[80];
    return f_stat(path(name, p), &info) == FR_OK;
}

bool storage_rename(const char *from, const char *to)
{
    char a[80], b[80];
    return f_rename(path(from, a), path(to, b)) == FR_OK;
}

bool storage_remove(const char *name)
{
    char p[80];
    FRESULT r = f_unlink(path(name, p));
    return r == FR_OK || r == FR_NO_FILE;
}

uint32_t storage_free_mb(void)
{
    DWORD clusters;
    FATFS *f;
    if (f_getfree("", &clusters, &f) != FR_OK) return 0u;
    return (uint32_t)((uint64_t)clusters * f->csize / 2048u);
}
