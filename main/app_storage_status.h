/* Shared storage status + cached snapshots (WF19-1).
 *
 * One backend owns SD/internal capacity truth; TFT and website share it.
 * Heavy work (mount state, free-cluster queries, FS detection) runs only in
 * the storage-timer task via app_storage_status_refresh() — never in LVGL
 * callbacks or HTTP handlers, which only copy the cached snapshot with a
 * non-blocking lock (keeping the previous values when busy).
 *
 * SD state is evidence-based: AVAILABLE (ready + capacity OK), ABSENT (no
 * card at boot probe), UNAVAILABLE (mount/health/dir failure), BUSY (an SD
 * operation such as format owns the volume). Unknown capacities are never
 * reported as zero: valid=false with pct=-1; callers render an em dash.
 * Units use 64-bit arithmetic and explicit labels (B/KiB/MiB/GiB).
 *
 * No hot-swap is implied: insertion is power-on only; Refresh only
 * re-reads the cached snapshot source (no silent remount or format).
 */

#ifndef CHILLOG_APP_STORAGE_STATUS_H
#define CHILLOG_APP_STORAGE_STATUS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "storage_logic.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
  CHILLOG_SD_ABSENT = 0,
  CHILLOG_SD_AVAILABLE = 1,
  CHILLOG_SD_UNAVAILABLE = 2,
  CHILLOG_SD_BUSY = 3,
} chillog_sd_state_t;

typedef struct {
  chillog_sd_state_t sd_state;
  /* "FAT32", "exFAT" or "" when unknown/unmounted. Never guessed. */
  char fs_name[16];
  bool sd_valid;
  uint64_t sd_total;
  uint64_t sd_used;
  uint64_t sd_free;
  /* 0..100, or -1 when unknown (caller keeps previous, never forces 0). */
  int sd_pct;
  bool int_valid;
  uint64_t int_total;
  uint64_t int_used;
  uint64_t int_free;
  int int_pct;
  /* SD preferred when usable, else internal, else NONE (pure policy). */
  chillog_store_t dest_store;
  /* Bumped when mount readiness or filesystem identity changes. */
  uint32_t generation;
  int64_t updated_us;
} chillog_storage_snapshot_t;

/* Libc-only helpers (host-testable, no ESP calls). */
const char *chillog_sd_state_str(chillog_sd_state_t state);
const char *chillog_fs_name_from_type(int fs_type);
void chillog_format_bytes(uint64_t bytes, char *out, size_t out_n);

/* Target-side cache (call init once at startup). */
void app_storage_status_init(void);
/* Heavy refresh: mount-state + capacity + FS detection. Runs only in the
 * storage-timer/sensor-executor context, never under LVGL or HTTP. SD
 * queries run under the format-reader lease: a BUSY transition racing the
 * refresh loses the lease and the cached values are kept instead of
 * querying a volume mid-format. */
void app_storage_status_refresh(void);
/* Format-worker owner route for post-format verification/cache commit: the
 * same refresh with the reader lease bypassed. Only the format worker may
 * call it, only while it owns the volume (BUSY, readers drained — new
 * readers are refused until BUSY clears). Normal paths must use
 * app_storage_status_refresh(). */
void app_storage_status_refresh_for_format(void);
/* Non-blocking snapshot copy for LVGL/HTTP readers. Returns false when the
 * cache is momentarily locked (caller keeps previous values). */
bool app_storage_status_copy(chillog_storage_snapshot_t *out);
/* Ask the timer task to re-read at its next opportunity. LVGL-safe. */
void app_storage_status_request_refresh(void);
/* Atomically take a pending refresh request (timer-task side). */
bool app_storage_status_take_refresh_request(void);
/* Format owner marks the volume busy; readers report BUSY truthfully. */
void app_storage_status_set_busy(bool busy);
uint32_t app_storage_status_generation(void);

#ifdef __cplusplus
}
#endif

#endif /* CHILLOG_APP_STORAGE_STATUS_H */
