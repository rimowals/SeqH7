/* ffconf.h - FatFs settings for SeqH7 (what each means: ffconf.h template of FatFs). */
#define FFCONF_DEF          80286

#define FF_FS_READONLY      0
#define FF_FS_MINIMIZE      0
#define FF_USE_FIND         0
#define FF_USE_MKFS         0
#define FF_USE_FASTSEEK     0
#define FF_USE_EXPAND       0
#define FF_USE_CHMOD        0
#define FF_USE_LABEL        0
#define FF_USE_FORWARD      0
#define FF_USE_STRFUNC      0
#define FF_PRINT_LLI        0
#define FF_PRINT_FLOAT      0
#define FF_STRF_ENCODE      3

#define FF_CODE_PAGE        852         /* only for short 8.3 names */
#define FF_USE_LFN          1           /* long names, static buffer: used from the main loop only */
#define FF_MAX_LFN          255
#define FF_LFN_UNICODE      2           /* names in UTF-8 */
#define FF_LFN_BUF          765         /* 255 characters of up to 3 bytes */
#define FF_SFN_BUF          36
#define FF_FS_RPATH         0

#define FF_VOLUMES          1
#define FF_STR_VOLUME_ID    0
#define FF_VOLUME_STRS      "SD"
#define FF_MULTI_PARTITION  0
#define FF_MIN_SS           512
#define FF_MAX_SS           512
#define FF_LBA64            0
#define FF_MIN_GPT          0x10000000
#define FF_USE_TRIM         0

#define FF_FS_TINY          0
#define FF_FS_EXFAT         1           /* cards over 32 GB */
#define FF_FS_NORTC         1           /* no clock: every file gets the same date */
#define FF_NORTC_MON        1
#define FF_NORTC_MDAY       1
#define FF_NORTC_YEAR       2026
#define FF_FS_NOFSINFO      0
#define FF_FS_LOCK          0
#define FF_FS_REENTRANT     0
#define FF_FS_TIMEOUT       1000
