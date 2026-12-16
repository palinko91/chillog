/* WF19 host tests for shared storage-status pure helpers (libc only).
 * Production main/app_storage_status.c compiled with -DCHILLOG_HOST_TEST
 * (target ESP/Timer/FF parts excluded); disposable /tmp only.
 * Covers: state strings, FS names, 64-bit byte formatting, unknown pct
 * semantics, destination pick via storage_logic (SD preferred else internal).
 */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "app_storage_status.h"
#include "storage_logic.h"

static int failures = 0;
#define CHECK(c) do { if(!(c)){printf("FAIL %s:%d: %s\n",__FILE__,__LINE__,#c); failures++;} } while(0)

int main(void) {
  CHECK(!strcmp(chillog_sd_state_str(CHILLOG_SD_AVAILABLE), "available"));
  CHECK(!strcmp(chillog_sd_state_str(CHILLOG_SD_ABSENT), "absent"));
  CHECK(!strcmp(chillog_sd_state_str(CHILLOG_SD_UNAVAILABLE), "unavailable"));
  CHECK(!strcmp(chillog_sd_state_str(CHILLOG_SD_BUSY), "busy"));
  CHECK(!strcmp(chillog_fs_name_from_type(3), "FAT32"));
  CHECK(!strcmp(chillog_fs_name_from_type(4), "exFAT"));
  CHECK(chillog_fs_name_from_type(0)[0] == '\0');
  CHECK(chillog_fs_name_from_type(99)[0] == '\0');

  char b[32];
  chillog_format_bytes(0, b, sizeof(b));
  CHECK(!strcmp(b, "0 B"));
  chillog_format_bytes(1023, b, sizeof(b));
  CHECK(!strcmp(b, "1023 B"));
  chillog_format_bytes(1024, b, sizeof(b));
  CHECK(!strcmp(b, "1.0 KiB"));
  chillog_format_bytes(1536, b, sizeof(b));
  CHECK(!strcmp(b, "1.5 KiB"));
  chillog_format_bytes(1048576, b, sizeof(b));
  CHECK(!strcmp(b, "1.0 MiB"));
  chillog_format_bytes(30525952ULL * 1024ULL, b, sizeof(b));
  CHECK(!strcmp(b, "29.1 GiB"));

  /* 64-bit capacity math + unknown handling (mirrors production). */
  CHECK(chillog_store_full_pct(0, 100) == 0);
  CHECK(chillog_store_full_pct(160ULL*1024, 30525952ULL*1024) == 0);
  CHECK(chillog_store_full_pct(50, 100) == 50);
  CHECK(chillog_store_full_pct(1, 0) == -1);
  CHECK(chillog_store_full_pct(101, 100) == -1);
  /* >4GB 64-bit safety: 5 GiB used of 29.1 GiB -> 17%. */
  CHECK(chillog_store_full_pct(5ULL*1024*1024*1024,
        30525952ULL*1024) == 17);

  /* Destination policy: SD preferred when usable, else internal, else NONE. */
  CHECK(chillog_store_pick(1, 8192, 1, 8192) == CHILLOG_STORE_SD);
  CHECK(chillog_store_pick(1, 8191, 1, 8192) == CHILLOG_STORE_INTERNAL);
  CHECK(chillog_store_pick(0, 0, 1, 8192) == CHILLOG_STORE_INTERNAL);
  CHECK(chillog_store_pick(0, 0, 0, 0) == CHILLOG_STORE_NONE);

  if (failures == 0) printf("ALL WF19 STORAGE-STATUS GATES PASS.\n");
  return failures ? 1 : 0;
}
