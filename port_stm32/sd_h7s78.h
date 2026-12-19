/*
 * sd_h7s78.h - microSD slot of the STM32H7S78-DK (SDMMC1, 4 bits).
 * The disk functions of FatFs (diskio.h) are in the same file.
 */
#ifndef SD_H7S78_H
#define SD_H7S78_H

#include <stdbool.h>

bool sd_present(void);      /* a card is in the slot */
bool sd_start(void);        /* sets up the pins and the card; up to ~2 s with a bad card */
bool sd_ok(void);           /* started and no error since then */
void sd_stop(void);

#endif /* SD_H7S78_H */
