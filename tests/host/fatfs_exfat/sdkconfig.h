/* Test-local sdkconfig stand-in for the WF18-exFAT host proof.
 * Mirrors the firmware's RESOLVED sdkconfig.h macro set (build config), so
 * the project ffconf.h compiles on host with the identical effective
 * configuration. Undefined-on-target macros stay undefined here too. */
#pragma once

#define CONFIG_FATFS_VOLUME_COUNT 2
#define CONFIG_FATFS_LFN_HEAP 1
#define CONFIG_FATFS_SECTOR_4096 1
#define CONFIG_FATFS_CODEPAGE_437 1
#define CONFIG_FATFS_CODEPAGE 437
#define CONFIG_FATFS_MAX_LFN 255
#define CONFIG_FATFS_API_ENCODING_ANSI_OEM 1
#define CONFIG_FATFS_FS_LOCK 0
#define CONFIG_FATFS_TIMEOUT_MS 10000
/* exFAT=1 compiles volume-label references in value context (ff.c); the
 * stock default (unset) only worked while exFAT was compiled out. */
#define CONFIG_FATFS_USE_LABEL 1
#define CONFIG_FATFS_PER_FILE_CACHE 1
#define CONFIG_FATFS_ALLOC_PREFER_EXTRAM 1
#define CONFIG_FATFS_ALLOC_PREFER_ALIGNED_WORK_BUFFERS 1
#define CONFIG_FATFS_USE_STRFUNC_NONE 1
#define CONFIG_FATFS_VFS_FSTAT_BLKSIZE 0
#define CONFIG_FATFS_LINK_LOCK 1
#define CONFIG_FATFS_DONT_TRUST_FREE_CLUSTER_CNT 0
#define CONFIG_FATFS_DONT_TRUST_LAST_ALLOC 0
#define CONFIG_WL_SECTOR_SIZE_4096 1
#define CONFIG_WL_SECTOR_SIZE 4096
