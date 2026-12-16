/* Explicit SD format owner (WF19-2).
 *
 * One shared asynchronous owner for TFT and website. Formatting targets
 * only the identified SD volume via the pinned `esp_vfs_fat_sdcard_format`
 * (card handle from the SDSPI mount); internal SPIFFS is never touched.
 * `format_if_mount_failed` stays false; there is no automatic formatting.
 *
 * Safety: rejects while recording, while busy, when absent, on stale
 * card/mount identity (generation) or expired confirmation. New SD readers
 * are refused while busy; existing readers/downloads/scans drain with a
 * bounded timeout (reject rather than format beneath open files). Work runs
 * in a dedicated task outside LVGL/HTTP; UI and sensors stay responsive.
 * Success is reported only after independent remount verification:
 * capacity query + Chillog-directory recreation + FS redetection. Failure
 * marks SD unavailable and preserves internal fallback.
 */

#ifndef CHILLOG_APP_FORMAT_H
#define CHILLOG_APP_FORMAT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Exact user-visible confirmation (TFT + website must use verbatim). */
#define CHILLOG_FORMAT_CONFIRM_TEXT \
  "Formatting erases all files on this SD volume, including files outside the Chillog folder."

/* Confirmation lifetime (µs). Stale tokens are rejected. */
#define CHILLOG_FORMAT_TOKEN_TTL_US (60LL * 1000 * 1000)
/* Reader drain budget (µs) before rejecting rather than formatting open files. */
#define CHILLOG_FORMAT_DRAIN_US (8LL * 1000 * 1000)

typedef enum {
  CHILLOG_FORMAT_IDLE = 0,
  CHILLOG_FORMAT_ARMED = 1,
  CHILLOG_FORMAT_BUSY = 2,
  CHILLOG_FORMAT_DONE = 3,
  CHILLOG_FORMAT_ERROR = 4,
} chillog_format_state_t;

/* Read-only progress. Fractional completion is reported ONLY as completed
 * vs planned construction writes for the actual formatting phase, where the
 * planned total comes from the real formatter's own VBR (0 = unknown: stay
 * indeterminate). The blocking erase phase exposes no fraction and stays
 * honestly indeterminate. job_id identifies even a fast job completed
 * between two UI ticks. elapsed_us freezes on a terminal result. */
typedef enum {
  CHILLOG_FORMAT_PREPARING = 0,
  CHILLOG_FORMAT_FORMATTING,
  CHILLOG_FORMAT_VERIFYING,
  CHILLOG_FORMAT_FINISHING,
} chillog_format_phase_t;
#define CHILLOG_FORMAT_PHASE_COUNT 4
/* Erase (discard) observation states. Numeric contract shared with the
 * diskio hook (FF_SDMMC_ERASE_*); equality is asserted at compile time. */
typedef enum {
  CHILLOG_FORMAT_ERASE_NONE = 0,      /* no discard observed this job */
  CHILLOG_FORMAT_ERASE_ACTIVE = 1,    /* discard entered, not yet exited */
  CHILLOG_FORMAT_ERASE_DONE_OK = 2,   /* discard exited successfully */
  CHILLOG_FORMAT_ERASE_DONE_FAIL = 3, /* discard attempted and failed */
} chillog_format_erase_t;
typedef struct {
  uint32_t job_id;
  chillog_format_state_t state;
  chillog_format_phase_t phase;
  int64_t elapsed_us;
  char status[160];
  /* Measured work (host-verifiable semantics, target-measured values),
   * always bound to job_id: data tagged to another job reads as zero, so a
   * new job snapshotted before its own formatter starts shows nothing stale.
   * card_sectors is the volume size at job start (0 if unknown);
   * written_sectors counts completed construction writes this job
   * (aggregate, never per-sector logging); planned_sectors is the
   * construction total from the formatter's own VBR (0 = unknown);
   * erase_state reports the explicitly observed discard entry/exit
   * (unsupported TRIM stays NONE — never inferred from zero writes);
   * trim_sectors/trim_ms describe the single whole-volume discard request
   * (0/0 when the card declines TRIM — erase semantics unchanged, still
   * requested, never disabled); worker_hw is the format worker high-water
   * mark in bytes (0 if unknown). */
  uint64_t card_sectors;
  uint32_t written_sectors;
  uint32_t planned_sectors;
  uint8_t erase_state;
  uint32_t trim_sectors;
  uint32_t trim_ms;
  uint32_t worker_hw;
  /* Remaining-time estimate, valid ONLY as a current-job measured
   * throughput over the construction writes (remaining planned writes at
   * the observed rate since the formatter's own VBR write). Approximate by
   * construction; the UI must label scope and approximation. Unknown-duration
   * erase contributes nothing — honestly unknown, never a percentage, and
   * never requiring a second destructive format as an estimate basis. */
  int64_t eta_us;
  bool eta_valid;
} chillog_format_progress_t;
bool app_format_progress_copy(chillog_format_progress_t *out);
/* Consume the worker completion under the existing LVGL lock. No filesystem
 * work. BUSY remains true until this cached catalog/UI commit succeeds. */
void app_format_poll_ui(void);

/* Libc-only decision helpers (host-testable). */
bool chillog_format_token_fresh(int64_t armed_us, int64_t now_us);
/* Allocation-unit policy for EXPLICIT formatting only (host-testable pure
 * function of volume size in 512-byte sectors; mounting never converts).
 * Cards of 16 GiB and above format with 32 KiB clusters (measured: ~64x
 * fewer FAT-construction writes on a 32 GB volume, two FATs kept); smaller
 * cards keep 0 (sector-size units — byte-identical behavior to before).
 * FAT32/exFAT selection (FM_ANY) and mount compatibility are unchanged. */
size_t chillog_format_alloc_unit_for_sectors(uint64_t sectors);

/* Target API. All are LVGL/HTTP-safe (never block on IO except the worker). */
void app_format_init(void);
/* Arm a confirmation when idle, not recording and SD present. Returns false
 * with no side effect when refused (recording/busy/absent). On success the
 * caller shows CHILLOG_FORMAT_CONFIRM_TEXT with the token/generation. */
bool app_format_request(uint32_t *out_token, uint32_t *out_generation);
/* Disarm without side effects (Cancel is nondestructive). */
void app_format_cancel(void);
/* Confirm with the armed token/generation. Validates freshness/identity,
 * then wakes the worker and returns true. False leaves state unchanged. */
bool app_format_confirm(uint32_t token, uint32_t generation);
/* Poll from LVGL/HTTP (cached copy, never IO). */
chillog_format_state_t app_format_state(void);
void app_format_status(char *out, size_t out_n, uint32_t *out_generation);
/* Reader gate for SD downloads/scans/chart loads. Enter fails while a
 * format owns the volume (caller reports busy, never blocks). */
bool app_format_reader_enter(void);
void app_format_reader_exit(void);
bool app_format_is_busy(void);

#ifdef __cplusplus
}
#endif

#endif /* CHILLOG_APP_FORMAT_H */
