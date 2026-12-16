/* File-backed disk I/O for the WF18-exFAT host tests.
 *
 * Two disposable image files stand in for the two media under test:
 *   pdrv 0 -> FAT32 image, pdrv 1 -> exFAT image (formatted in-test with
 * f_mkfs, so no OS filesystem tools are needed). 512-byte sectors,
 * GET_SECTOR_SIZE implemented (the firmware build runs FatFs in variable
 * sector-size mode: FF_MIN_SS=512, FF_MAX_SS=4096).
 */
#include "diskio.h"
#include "ff.h"

#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define SECTOR_SIZE 512

static FILE *s_img[FF_VOLUMES];
static LBA_t s_sectors[FF_VOLUMES];
static const char *s_path[FF_VOLUMES];

/* Required by FF_MULTI_PARTITION=1: logical drive N -> physical drive N,
 * partition 0 (auto-detect the first suitable partition on the medium). */
PARTITION VolToPart[FF_VOLUMES] = {{0, 0}, {1, 0}};

void host_disk_bind(BYTE pdrv, const char *path, LBA_t sectors) {
  if (pdrv < FF_VOLUMES) {
    s_path[pdrv] = path;
    s_sectors[pdrv] = sectors;
    s_img[pdrv] = NULL;
  }
}

static int ensure_open(BYTE pdrv) {
  uint64_t need;
  if (pdrv >= FF_VOLUMES || !s_path[pdrv] || !s_sectors[pdrv]) return 0;
  if (s_img[pdrv]) return 1;
  s_img[pdrv] = fopen(s_path[pdrv], "r+b");
  if (!s_img[pdrv]) {
    s_img[pdrv] = fopen(s_path[pdrv], "w+b");
    if (!s_img[pdrv]) return 0;
  }
  /* Grow/truncate to the configured image size (disposable test file). */
  need = (uint64_t)s_sectors[pdrv] * SECTOR_SIZE;
  if (fseek(s_img[pdrv], (long)(need - 1), SEEK_SET) != 0) return 0;
  if (fputc(0, s_img[pdrv]) == EOF) return 0;
  fflush(s_img[pdrv]);
  return 1;
}

DSTATUS disk_initialize(BYTE pdrv) {
  if (!ensure_open(pdrv)) return STA_NOINIT;
  return 0;
}

DSTATUS disk_status(BYTE pdrv) {
  if (pdrv >= FF_VOLUMES || !s_img[pdrv]) return STA_NOINIT;
  return 0;
}

DRESULT disk_read(BYTE pdrv, BYTE *buff, LBA_t sector, UINT count) {
  if (pdrv >= FF_VOLUMES || !s_img[pdrv]) return RES_NOTRDY;
  if (sector + count > s_sectors[pdrv]) return RES_PARERR;
  if (fseek(s_img[pdrv], (long)((uint64_t)sector * SECTOR_SIZE), SEEK_SET) != 0)
    return RES_ERROR;
  if (fread(buff, SECTOR_SIZE, count, s_img[pdrv]) != count) return RES_ERROR;
  return RES_OK;
}

DRESULT disk_write(BYTE pdrv, const BYTE *buff, LBA_t sector, UINT count) {
  if (pdrv >= FF_VOLUMES || !s_img[pdrv]) return RES_NOTRDY;
  if (sector + count > s_sectors[pdrv]) return RES_PARERR;
  if (fseek(s_img[pdrv], (long)((uint64_t)sector * SECTOR_SIZE), SEEK_SET) != 0)
    return RES_ERROR;
  if (fwrite(buff, SECTOR_SIZE, count, s_img[pdrv]) != count) return RES_ERROR;
  fflush(s_img[pdrv]);
  return RES_OK;
}

DRESULT disk_ioctl(BYTE pdrv, BYTE cmd, void *buff) {
  if (pdrv >= FF_VOLUMES || !s_img[pdrv]) return RES_NOTRDY;
  switch (cmd) {
    case CTRL_SYNC:
      fflush(s_img[pdrv]);
      return RES_OK;
    case GET_SECTOR_COUNT:
      *(LBA_t *)buff = s_sectors[pdrv];
      return RES_OK;
    case GET_SECTOR_SIZE:
      *(WORD *)buff = SECTOR_SIZE;
      return RES_OK;
    case GET_BLOCK_SIZE:
      *(DWORD *)buff = 1;
      return RES_OK;
    default:
      return RES_PARERR;
  }
}
