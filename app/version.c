/*
 * version.c - see version.h. CubeIDE deletes the object file of this file before
 * every build (pre-build step), so the time is always the one of the last build.
 */
#include "version.h"
#include <string.h>

const char *version_built(void)
{
    static const char months[] = "JanFebMarAprMayJunJulAugSepOctNovDec";
    static const char date[] = __DATE__, time[] = __TIME__;     /* "Dec 26 2026", "14:05:09" */
    static char b[17];
    if (b[0]) return b;
    int m = 1;
    while (m < 12 && memcmp(months + 3 * (m - 1), date, 3) != 0) m++;
    memcpy(b, date + 7, 4);
    b[4] = '-';
    b[5] = (char)('0' + m / 10);
    b[6] = (char)('0' + m % 10);
    b[7] = '-';
    b[8] = date[4] == ' ' ? '0' : date[4];
    b[9] = date[5];
    b[10] = ' ';
    memcpy(b + 11, time, 5);
    return b;
}
