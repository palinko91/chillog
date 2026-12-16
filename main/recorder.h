#ifndef CHILLOG_RECORDER_H
#define CHILLOG_RECORDER_H

/* Start/Stop recording control moved off the UI task.
 *
 * Problem (device-measured): the Start/Stop button callbacks run on taskLVGL
 * while it holds the LVGL port mutex (recursive, held across the whole
 * lv_timer_handler), and they performed synchronous SPIFFS writes there
 * (mkdir/fopen/header fflush; metadata fflush/fclose/rename) plus
 * up-to-1000 ms log-mutex takes. Phased ui_tick counters attribute the
 * ~1 s runs to FLOW on exactly those transitions, with matching sensor
 * lock waits. Theme/poll/rebuild are excluded.
 *
 * Design: the UI request stays fast (validation, boot-sync cancel,
 * request-time clock/stem snapshot and enqueue) and returns. The sensor task,
 * the existing log-mutex owner, never holds LVGL during filesystem work. It executes
 * the open/header/finalize/rename sequence and posts a completion. The
 * existing ui_tick poll applies it (period begin/finish, rename identity,
 * cached catalog update) under the same LVGL acquisition as the chart poll.
 * The generated button Flow is detached at startup; only completions own
 * logging_active. There is no filesystem rescan during UI completion.
 *
 * Two len-1 queues, non-blocking sends, no latest-wins drops: a full
 * command queue refuses the tap (exactly-once); a full completion queue
 * retries next sensor loop (never lost). No new task; bounded; ownership
 * explicit. Durability work is never skipped, only relocated.
 */
#include "esp_err.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
  REC_CMD_START = 1,
  REC_CMD_STOP = 2,
} rec_cmd_type_t;

/* UI -> sensor. Fixed-size, no pointers, no per-command allocation.
 * dir is "/storage/logs" on target (a tmpdir in host tests). Thresholds
 * are snapshotted at tap time: the header records request-time intent even
 * if the user edits settings before the background open runs. */
typedef struct {
  rec_cmd_type_t type;
  char dir[64];
  char stem[24];
  char start_stamp[20];
  char date_str[16];
  bool temp_en, humid_en;
  float temp_upper, temp_lower, humid_upper, humid_lower;
  int64_t req_us;
} rec_cmd_t;

/* Sensor -> UI. Execution-time stamps (stop closes at execution, not tap).
 * temp_path/final_path echo identity for the poll-side apply. req_us marks
 * the tap; exec_us spans the background filesystem sequence, proving the UI
 * never waited for it. WF28: Start completions also carry the request-time
 * captured limits (same tap snapshot the header records), so the poll side
 * can admit the live-feed session with the recording's own limits even if
 * the user edits settings before the background open runs. Stop
 * completions leave them false/zero (the session meta already holds them).
 * Queue sizing uses sizeof(rec_done_t): fields are appended, never
 * reordered, and no positional initializers exist. */
typedef struct {
  rec_cmd_type_t type;
  bool ok;
  char temp_path[256];
  char final_path[256];
  char start_stamp[20];
  char end_stamp[20];
  bool temp_en, humid_en;
  float temp_upper, temp_lower, humid_upper, humid_lower;
  int64_t req_us;
  int64_t exec_us;
} rec_done_t;

void recorder_init(void);
/* Non-blocking submit; false means a command is already pending (caller
 * refuses the tap truthfully — never silently dropped). */
bool recorder_submit(const rec_cmd_t *cmd);
bool recorder_has_pending(void);
bool recorder_is_ready(void);
/* UI-owned, fixed storage, no LVGL calls. NULL means no current notice. */
const char *recorder_notice(void);
/* Sensor-task side: non-blocking drain of at most one command. */
bool recorder_take(rec_cmd_t *out);
/* Sensor-task side: post a completion; on a full mailbox the caller keeps
 * `done` and retries next loop (never lost). */
bool recorder_complete(const rec_done_t *done);
/* UI-poll side (call under the LVGL lock, next to chart_handoff_poll):
 * drains completions in order; each is applied exactly once. Returns the
 * number applied. */
int recorder_poll(void);
/* Clear a stuck pending slot (used only when its completion was consumed).
 * Not a drop path: submitters refuse while pending is set. */
void recorder_clear_pending(void);

/* Filesystem execution, sensor-task context (log mutex held by the caller,
 * LVGL lock never held): verbatim relocation of the former in-callback
 * sequences with identical error semantics (checked writes, partial-file
 * keep, never-overwrite finalize names). */
/* On entry *slot must be NULL; on success *slot holds the open session and
 * temp_path names it. Failure closes/removes and reports ok=false. */
void recorder_exec_start(const rec_cmd_t *cmd, FILE **slot, char *temp_path,
                         size_t temp_path_n, rec_done_t *done);
/* Closes *slot (NULL-safe), finalizes metadata, renames temp->final.
 * Always clears *slot. Reports ok=false on any durability failure while
 * still closing (partial file kept, as before). */
void recorder_exec_stop(const char *temp_path, const char *stem,
                        const char *dir, FILE **slot, rec_done_t *done);

#ifdef __cplusplus
}
#endif

#endif /* CHILLOG_RECORDER_H */
