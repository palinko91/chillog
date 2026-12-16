"""Run the REAL pinned ff.c f_mkfs on a sparse virtual disk and count work.

Validates the WF25 allocation-unit mechanism with the exact FatFs sources
the firmware links: 512-byte vs 32-KiB clusters on the same virtual volume
(FAT32 + two FATs both ways), whole-volume TRIM scope, and the write-call
reduction ratio. Host work counts only — not target timings, not a speedup
promise. Sparse backing file lives in the test's own temp dir. Exit 0 pass.
"""
from pathlib import Path
import argparse, subprocess, tempfile
p = argparse.ArgumentParser(description=__doc__)
p.add_argument('--repo', type=Path, required=True)
a = p.parse_args()
repo = a.repo.resolve()
fat = repo / 'components' / 'fatfs'

headers = {
'sdkconfig.h': '#pragma once\n#define CONFIG_FATFS_CODEPAGE 437\n#define CONFIG_FATFS_VOLUME_COUNT 2\n#define CONFIG_WL_SECTOR_SIZE 4096\n#define CONFIG_FATFS_LFN_HEAP 1\n#define CONFIG_FATFS_USE_LABEL 1\n#define CONFIG_FATFS_MAX_LFN 255\n',
'freertos/FreeRTOS.h': '#pragma once\n#include <stdint.h>\ntypedef int portMUX_TYPE;\ntypedef void *SemaphoreHandle_t;\ntypedef void *TaskHandle_t;\n',
'freertos/semphr.h': '#pragma once\ntypedef void *SemaphoreHandle_t;\n',
}

probe = r'''
#include <assert.h>
#include <fcntl.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "ff.h"
#include "diskio.h"

static int fails = 0;
#define CHECK(c,msg) do { if(!(c)){ puts("FAIL: " msg); fails++; } } while(0)
PARTITION VolToPart[FF_VOLUMES]; /* zero-init: drive 0 -> physical drive 0 */

#define VSECTORS ((DWORD)8388608) /* 4 GiB virtual disk, sparse file */
static int img = -1;
static uint64_t write_calls, write_sectors, trim_calls, read_calls;
static DWORD trim_start, trim_count, last_op, last_sector;
static int last_count;

DWORD get_fattime(void) { return 0; }

DSTATUS disk_initialize(BYTE pdrv) { (void)pdrv; return 0; }
DSTATUS disk_status(BYTE pdrv) { (void)pdrv; return 0; }
DRESULT disk_read(BYTE pdrv, BYTE *buff, LBA_t sector, UINT count) {
  (void)pdrv; read_calls++; last_op = 1; last_sector = (DWORD)sector; last_count = (int)count;
  if (pread(img, buff, (size_t)count * 512, (off_t)sector * 512) != (ssize_t)((size_t)count * 512))
    return RES_ERROR;
  return RES_OK;
}
DRESULT disk_write(BYTE pdrv, const BYTE *buff, LBA_t sector, UINT count) {
  (void)pdrv; last_op = 2; last_sector = (DWORD)sector; last_count = (int)count;
  write_calls++; write_sectors += count;
  ssize_t w = pwrite(img, buff, (size_t)count * 512, (off_t)sector * 512);
  if (w != (ssize_t)((size_t)count * 512)) {
    printf("pwrite fail sec=%u n=%u rc=%zd errno=%d\n", (unsigned)sector, count, w, errno);
    return RES_ERROR;
  }
  return RES_OK;
}
DRESULT disk_ioctl(BYTE pdrv, BYTE cmd, void *buff) {
  (void)pdrv;
  if (cmd == CTRL_SYNC) return RES_OK;
  if (cmd == GET_SECTOR_COUNT) { *(DWORD *)buff = VSECTORS; return RES_OK; }
  if (cmd == GET_SECTOR_SIZE) { *(WORD *)buff = 512; return RES_OK; }
  if (cmd == GET_BLOCK_SIZE) { *(DWORD *)buff = 1; return RES_OK; }
  if (cmd == CTRL_TRIM) {
    trim_calls++;
    trim_start = ((DWORD *)buff)[0];
    trim_count = ((DWORD *)buff)[1] - ((DWORD *)buff)[0] + 1;
    return RES_OK;
  }
  return RES_PARERR;
}

static void run_case(const char *imgpath, unsigned au, int *calls, uint64_t *bytes,
                     int *fats, int *spc, int *trim_ok, uint32_t *planned, uint64_t *sectors) {
  char cmd[512];
  snprintf(cmd, sizeof(cmd), "rm -f %s", imgpath);
  (void)system(cmd);
  img = open(imgpath, O_RDWR | O_CREAT, 0600);
  assert(img >= 0);
  assert(ftruncate(img, (off_t)VSECTORS * 512) == 0);
  write_calls = 0; write_sectors = 0; trim_calls = 0; trim_start = 0; trim_count = 0;
  read_calls = 0; last_op = 0; last_sector = 0; last_count = 0;
  static BYTE work[FF_MAX_SS * 4];
  MKFS_PARM opt = {(BYTE)FM_ANY, 2, 0, 0, au};
  FRESULT fr = f_mkfs("0:", &opt, work, sizeof(work));
  if (fr != FR_OK) { printf("f_mkfs au=%u -> %d (r=%llu w=%llu last=%u@%u+%d)\n", au, (int)fr, (unsigned long long)read_calls, (unsigned long long)write_calls, last_op, last_sector, last_count); assert(fr == FR_OK); }
  BYTE mbr[512];
  assert(pread(img, mbr, 512, 0) == 512);
  /* f_mkfs partitions larger media (FDISK): follow partition 0 when the MBR
   * carries a filesystem type; else the volume starts at sector 0 (SFD).
   * Either way this is the formatter's own layout, not test scaffolding. */
  uint32_t vbr = 0;
  if (mbr[510] == 0x55 && mbr[511] == 0xAA && mbr[450] != 0)
    vbr = (uint32_t)mbr[454] | ((uint32_t)mbr[455] << 8) |
          ((uint32_t)mbr[456] << 16) | ((uint32_t)mbr[457] << 24);
  BYTE bpb[512];
  assert(pread(img, bpb, 512, (off_t)vbr * 512) == 512);
  *fats = bpb[16];
  *spc = bpb[13];
  *calls = (int)write_calls;
  *bytes = write_sectors * 512;
  *sectors = write_sectors;
  /* The construction plan the diskio hook reads from this same VBR: both
   * FATs of the BPB FAT size + root-directory sectors + the fixed handful
   * of layout sectors (MBR + VBR + backup VBR + 2x FSINFO = 5). */
  { uint32_t fatsz = (uint32_t)bpb[36] | ((uint32_t)bpb[37] << 8) |
                     ((uint32_t)bpb[38] << 16) | ((uint32_t)bpb[39] << 24);
    *planned = 5u + (uint32_t)bpb[16] * fatsz + (uint32_t)bpb[13];
    printf("plan: fatsz=%u root=%u planned=%u measured=%llu\n", fatsz,
           (unsigned)bpb[13], *planned, (unsigned long long)write_sectors);
  }
  *trim_ok = (trim_calls == 1 && trim_start <= 64 &&
              trim_count > (DWORD)(VSECTORS * 9 / 10));
  close(img); img = -1;
  printf("au=%u fats=%d spc=%d calls=%d bytes=%llu trim=%u+%u %s\n", au, *fats, *spc,
         *calls, (unsigned long long)*bytes, trim_start, trim_count,
         bpb[82]=='F'&&bpb[83]=='A'&&bpb[84]=='T'&&bpb[85]=='3'&&bpb[86]=='2' ? "FAT32" : "?");
  char fst[9]; memcpy(fst, bpb + 82, 8); fst[8] = 0;
  printf("fstype='%s' fats=%d spc=%d\n", fst, bpb[16], (int)bpb[13]);
  assert(!strcmp(fst, "FAT32   "));
}

int main(void) {
  setvbuf(stdout, NULL, _IONBF, 0);
  char path[256];
  snprintf(path, sizeof(path), "%s/mkfs-count.img", getenv("CHILLOG_MKFS_TMP"));
  int c512, f512, s512, t512, c32k, f32k, s32k, t32k;
  uint64_t b512, b32k, w512, w32k;
  uint32_t p512, p32k;
  run_case(path, 512, &c512, &b512, &f512, &s512, &t512, &p512, &w512);
  run_case(path, 32768, &c32k, &b32k, &f32k, &s32k, &t32k, &p32k, &w32k);
  CHECK(f512 == 2 && f32k == 2, "two FATs both ways");
  CHECK(s512 == 1 && s32k == 64, "sectors-per-cluster 1 vs 64");
  CHECK(t512 && t32k, "whole-volume TRIM requested both ways");
  /* The hook's planned total (5 + fats*fatsz + root, read from this same
   * VBR) must cover the measured construction writes within its bounded
   * slop and never undercount: the UI fraction completed/planned is then
   * genuine and reaches (visually) full exactly at the end. */
  CHECK(w512 <= p512 && p512 - w512 <= 8, "512B plan covers measured writes");
  CHECK(w32k <= p32k && p32k - w32k <= 8, "32K plan covers measured writes");
  printf("ratio calls=%d bytes=%llu\n", c512 / (c32k ? c32k : 1),
         (unsigned long long)(b512 / (b32k ? b32k : 1)));
  CHECK(c32k > 0 && c512 > c32k * 10, "32 KiB needs an order of magnitude fewer writes");
  CHECK(b32k > 0 && b512 > b32k * 10, "32 KiB writes an order of magnitude fewer bytes");
  if (!fails) puts("ALL WF25 MKFS-COUNT GATES PASS.");
  return fails ? 1 : 0;
}
'''
with tempfile.TemporaryDirectory(prefix='chillog-mkfs-counts-') as d:
    out = Path(d)
    for name, text in headers.items():
        q = out / name
        q.parent.mkdir(parents=True, exist_ok=True)
        q.write_text(text)
    (out / 'probe.c').write_text(probe)
    import os
    env = dict(os.environ, CHILLOG_MKFS_TMP=str(out))
    subprocess.run(['gcc', '-std=gnu11', '-Wall', '-Wextra',
                    '-include', 'stdbool.h',
                    '-I' + str(out),
                    '-I' + str(fat / 'src'),
                    str(fat / 'src' / 'ff.c'), str(fat / 'src' / 'ffunicode.c'),
                    str(fat / 'port' / 'linux' / 'ffsystem.c'),
                    str(out / 'probe.c'),
                    '-o', str(out / 'probe')], check=True, env=env)
    raise SystemExit(subprocess.run([str(out / 'probe')], check=True, env=env).returncode)
