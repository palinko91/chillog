/* WF18-exFAT host proof: the PROJECT-LOCAL FatFs (components/fatfs with
 * FF_FS_EXFAT=1) formats, mounts and serves real FAT32 and exFAT volumes.
 *
 * Two disposable file-backed images (/tmp/opencode, pre-approved):
 *   drive 0: f_mkfs(FM_FAT32)  drive 1: f_mkfs(FM_EXFAT)
 * Each volume then proves: mkdir/create/write/f_sync/close/reopen,
 * recording-metadata + CSV bytes, session-style long names (LFN_HEAP),
 * duplicate names coexisting per volume, scoped deletion that leaves a
 * root canary untouched, f_getfree capacity with 64-bit percent math, and
 * failure paths (bad drive, missing file, write-to-read-only).
 * Exit 0 = all pass. No hardware, no network, no installs.
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "diskio.h"
#include "ff.h"

#if FF_FS_EXFAT != 1
#error "WF18-exFAT: project FatFs must compile with FF_FS_EXFAT=1"
#endif
#if FF_USE_LFN < 1
#error "WF18-exFAT: exFAT requires FF_USE_LFN >= 1"
#endif

void host_disk_bind(BYTE pdrv, const char *path, LBA_t sectors);

static int s_pass = 0;
static int s_fail = 0;

#define CHECK(cond, ...)                                            \
  do {                                                              \
    if (cond) {                                                     \
      s_pass++;                                                     \
    } else {                                                        \
      s_fail++;                                                     \
      printf("FAIL %s:%d: ", __FILE__, __LINE__);                   \
      printf(__VA_ARGS__);                                          \
      printf(" (fr=%d)\n", fr);                                     \
    }                                                               \
  } while (0)

#define IMG_FAT32 "/tmp/opencode/chillog-fatfs-fat32.img"
#define IMG_EXFAT "/tmp/opencode/chillog-fatfs-exfat.img"
/* 64 MiB images: large enough for FAT32 + exFAT mkfs defaults, small
 * enough for a fast host run. Validated limit of THIS proof (not a claim
 * about arbitrary card sizes); firmware sessions stay KB-scale. */
#define IMG_SECTORS ((unsigned long)(64 * 1024 * 1024 / 512))

static const char CSV_HEAD[] =
    "# chillog.session,version=1\n"
    "# store=test\n"
    "epoch_ms,temp_c,humidity_rh,temp_over,humid_over\n";
static const char CSV_ROWS[] =
    "1700000000000,23.45,51.20,0,0\n"
    "1700000001000,23.46,51.19,0,0\n"
    "1700000002000,23.44,51.22,1,0\n";

/* Session-style long filename: needs LFN (15-char stem + .csv = 19). */
#define SESSION_NAME "20261029-002802.csv"
#define DUP_NAME "20261029-002802_2.csv"

static void check_volume(const char *drive, const char *label, BYTE want_type) {
  FRESULT fr = FR_OK;
  FATFS fs;
  char path[64];
  FIL f;
  FILINFO fi;
  UINT bw, br;
  char buf[1024];
  char expect[1024];

  printf("== volume %s (%s) ==\n", drive, label);

  /* FATFS/FIL objects must start invalidated: f_mount trusts a nonzero
   * fs_type on an already-initialized drive (fast re-mount path), so a
   * stale stack slot would masquerade as the previous volume. */
  memset(&fs, 0, sizeof(fs));
  memset(&f, 0, sizeof(f));

  /* NOTE: f_mount needs the "N:" drive prefix; bare "N" parses as the
   * default drive (0), which once masqueraded the FAT32 volume as drive 1
   * here (stale-looking type=3 on a healthy exFAT image). */
  snprintf(path, sizeof(path), "%s:", drive);
  fr = f_mount(&fs, path, 1);
  CHECK(fr == FR_OK, "mount %s", drive);
  if (fr != FR_OK) return;
  CHECK(fs.fs_type == want_type, "auto-detected type %u, want %u", fs.fs_type,
        want_type);
  if (fs.fs_type != want_type) return;

  /* Recording directory + an unrelated root canary (must stay untouched). */
  snprintf(path, sizeof(path), "%s:/chillog", drive);
  fr = f_mkdir(path);
  CHECK(fr == FR_OK, "mkdir %s", path);
  snprintf(path, sizeof(path), "%s:/CANARY.TXT", drive);
  fr = f_open(&f, path, FA_CREATE_ALWAYS | FA_WRITE);
  CHECK(fr == FR_OK, "create canary");
  if (fr == FR_OK) {
    fr = f_write(&f, "unrelated", 9, &bw);
    CHECK(fr == FR_OK && bw == 9, "write canary");
    fr = f_close(&f);
    CHECK(fr == FR_OK, "close canary");
  }

  /* Create/write/flush/close/reopen the session CSV, both name shapes. */
  snprintf(expect, sizeof(expect), "%s%s", CSV_HEAD, CSV_ROWS);
  const char *names[2] = {SESSION_NAME, DUP_NAME};
  for (int i = 0; i < 2; i++) {
    snprintf(path, sizeof(path), "%s:/chillog/%s", drive, names[i]);
    fr = f_open(&f, path, FA_CREATE_ALWAYS | FA_WRITE);
    CHECK(fr == FR_OK, "create %s", path);
    if (fr != FR_OK) continue;
    fr = f_write(&f, expect, (UINT)strlen(expect), &bw);
    CHECK(fr == FR_OK && bw == strlen(expect), "write %s", path);
    fr = f_sync(&f);
    CHECK(fr == FR_OK, "flush %s", path);
    fr = f_close(&f);
    CHECK(fr == FR_OK, "close %s", path);
  }

  /* Duplicate create must fail, never truncate the existing session. */
  snprintf(path, sizeof(path), "%s:/chillog/%s", drive, SESSION_NAME);
  fr = f_open(&f, path, FA_CREATE_NEW | FA_WRITE);
  CHECK(fr == FR_EXIST, "duplicate create -> FR_EXIST, got %d", fr);

  /* Reopen + byte-exact readback of recording bytes + metadata. */
  for (int i = 0; i < 2; i++) {
    snprintf(path, sizeof(path), "%s:/chillog/%s", drive, names[i]);
    fr = f_open(&f, path, FA_READ);
    CHECK(fr == FR_OK, "reopen %s", path);
    if (fr != FR_OK) continue;
    memset(buf, 0, sizeof(buf));
    fr = f_read(&f, buf, sizeof(buf) - 1, &br);
    CHECK(fr == FR_OK && br == strlen(expect), "read %s", path);
    CHECK(memcmp(buf, expect, strlen(expect)) == 0, "bytes match %s", path);
    fr = f_stat(path, &fi);
    CHECK(fr == FR_OK && fi.fsize == strlen(expect), "stat size %s", path);
    fr = f_close(&f);
    CHECK(fr == FR_OK, "close-after-read %s", path);
  }

  /* Capacity: free-cluster query answers (health probe shape), 64-bit
   * percent math as in storage_logic/app_storage (no 32-bit wrap). */
  {
    DWORD free_clusters = 0;
    FATFS *pfs = NULL;
    snprintf(path, sizeof(path), "%s:", drive);
    fr = f_getfree(path, &free_clusters, &pfs);
    CHECK(fr == FR_OK && pfs != NULL, "f_getfree %s", drive);
    if (fr == FR_OK && pfs != NULL) {
      uint64_t total = (uint64_t)(pfs->n_fatent - 2) * pfs->csize * 512ULL;
      uint64_t free_b = (uint64_t)free_clusters * pfs->csize * 512ULL;
      CHECK(total > 0 && free_b <= total, "capacity sane total=%llu free=%llu",
            (unsigned long long)total, (unsigned long long)free_b);
      uint64_t used = total - free_b;
      uint64_t pct = total ? (used * 100ULL) / total : 0;
      CHECK(pct <= 100, "percent %llu in range", (unsigned long long)pct);
      printf("  capacity: total=%llu free=%llu used_pct=%llu\n",
             (unsigned long long)total, (unsigned long long)free_b,
             (unsigned long long)pct);
    }
  }

  /* Scoped deletion: unlink both sessions; canary must survive. */
  for (int i = 0; i < 2; i++) {
    snprintf(path, sizeof(path), "%s:/chillog/%s", drive, names[i]);
    fr = f_unlink(path);
    CHECK(fr == FR_OK, "unlink %s", path);
  }
  snprintf(path, sizeof(path), "%s:/CANARY.TXT", drive);
  fr = f_stat(path, &fi);
  CHECK(fr == FR_OK, "canary survives scoped delete");
  fr = f_unlink(path);
  CHECK(fr == FR_OK, "remove canary");
  snprintf(path, sizeof(path), "%s:/chillog", drive);
  fr = f_unlink(path);
  CHECK(fr == FR_OK, "remove empty chillog dir");

  snprintf(path, sizeof(path), "%s:", drive);
  fr = f_mount(NULL, path, 0);
  CHECK(fr == FR_OK, "unmount %s", drive);
}

int main(void) {
  FRESULT fr = FR_OK;
  printf("config: FF_FS_EXFAT=%d FF_USE_LFN=%d FF_MAX_SS=%d FF_MIN_SS=%d "
         "FF_LBA64=%d sizeof(FIL)=%u sizeof(FATFS)=%u\n",
         FF_FS_EXFAT, FF_USE_LFN, FF_MAX_SS, FF_MIN_SS, FF_LBA64,
         (unsigned)sizeof(FIL), (unsigned)sizeof(FATFS));
  CHECK(FF_FS_EXFAT == 1, "FF_FS_EXFAT effective");

  host_disk_bind(0, IMG_FAT32, IMG_SECTORS);
  host_disk_bind(1, IMG_EXFAT, IMG_SECTORS);
  remove(IMG_FAT32);
  remove(IMG_EXFAT);

  /* Format through the implementation itself (no OS mkfs tools). */
  {
    static uint8_t work[FF_MAX_SS * 4];
    MKFS_PARM opt;
    memset(&opt, 0, sizeof(opt));
    opt.fmt = FM_FAT32;
    fr = f_mkfs("0:", &opt, work, sizeof(work));
    CHECK(fr == FR_OK, "mkfs FAT32 drive 0");
    memset(&opt, 0, sizeof(opt));
    opt.fmt = FM_EXFAT;
    fr = f_mkfs("1:", &opt, work, sizeof(work));
    CHECK(fr == FR_OK, "mkfs exFAT drive 1");
  }

  check_volume("0", "FAT32", FS_FAT32);
  check_volume("1", "exFAT", FS_EXFAT);

  /* Failure paths: never format/repair, never touch the other volume. */
  fr = f_mount(NULL, "0:", 0);
  CHECK(fr == FR_OK, "unmount 0");
  fr = f_mount(NULL, "1:", 0);
  CHECK(fr == FR_OK, "unmount 1");
  {
    FIL f;
    fr = f_open(&f, "2:/nope.csv", FA_READ);
    CHECK(fr == FR_INVALID_DRIVE, "bad drive -> INVALID_DRIVE, got %d", fr);
    fr = f_open(&f, "0:/missing.csv", FA_READ);
    CHECK(fr == FR_NOT_ENABLED, "unmounted drive -> NOT_ENABLED, got %d",
          fr);
  }
  {
    /* Re-mount FAT32, open read-only, write must be denied. */
    FATFS fs;
    FIL f;
    UINT bw = 0;
    fr = f_mount(&fs, "0:", 1);
    CHECK(fr == FR_OK, "remount 0");
    /* Recreate the directory (scoped delete removed it); the deleted
     * session itself must stay gone. */
    fr = f_mkdir("0:/chillog");
    CHECK(fr == FR_OK, "recreate chillog dir");
    fr = f_open(&f, "0:/chillog/" SESSION_NAME, FA_READ);
    CHECK(fr == FR_NO_FILE, "deleted session stays gone, got %d", fr);
    fr = f_open(&f, "0:/CANARY2.TXT", FA_CREATE_ALWAYS | FA_WRITE);
    CHECK(fr == FR_OK, "create scratch");
    if (fr == FR_OK) {
      fr = f_close(&f);
      CHECK(fr == FR_OK, "close scratch");
    }
    fr = f_open(&f, "0:/CANARY2.TXT", FA_READ);
    CHECK(fr == FR_OK, "open scratch read-only");
    if (fr == FR_OK) {
      fr = f_write(&f, "x", 1, &bw);
      CHECK(fr == FR_DENIED, "write to read-only -> DENIED, got %d", fr);
      f_close(&f);
    }
    fr = f_unlink("0:/CANARY2.TXT");
    CHECK(fr == FR_OK, "cleanup scratch");
    fr = f_mount(NULL, "0:", 0);
    CHECK(fr == FR_OK, "final unmount 0");
  }

  printf("fatfs_exfat: %d PASS, %d FAIL\n", s_pass, s_fail);
  return s_fail ? 1 : 0;
}
