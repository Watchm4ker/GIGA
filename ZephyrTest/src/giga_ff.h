/* One thread, one partition, static LFN buffer. Never format. */
#undef FF_CODE_PAGE
#define FF_CODE_PAGE 437
#undef FF_USE_LFN
#define FF_USE_LFN 1
#undef FF_FS_EXFAT
#define FF_FS_EXFAT 1
#undef FF_MAX_SS
#define FF_MAX_SS 4096
#undef FF_FS_NORTC
#define FF_FS_NORTC 1
#define FS_FATFS_WINDOW_ALIGNMENT 32
