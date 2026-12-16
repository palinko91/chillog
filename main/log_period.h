#ifndef CHILLOG_LOG_PERIOD_H
#define CHILLOG_LOG_PERIOD_H

/* Additive CSV comments; five data columns and session filenames stay intact.
 * Snapshot access is serialized by the existing LVGL lock. No widget code or
 * allocations here. read/select performs at most two bounded 2048-byte reads
 * on the already-open selected file and restores its position.
 * WF13: the background worker uses the pure snapshot reader (no globals);
 * the UI task applies the snapshot under the LVGL lock (no file I/O). */
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <time.h>
#ifdef __cplusplus
extern "C" {
#endif

/* Bounded period snapshot: exact Start/End + Data/to fallback fields.
 * Active-recording liveness stays in the applier (s_active override), never
 * in the snapshot, so the worker never touches recording state. */
typedef struct {
  char start[20], end[20], first[20], last[20];
  bool has_start, has_end;
} log_period_snapshot_t;

bool log_period_valid_stamp(const char *stamp);
void log_period_wall_time(time_t now, char out[20]);
int log_period_write(FILE *file, bool ending, const char *stamp);
void log_period_begin(const char *path, const char *stamp);
void log_period_sample(const char *stamp);
void log_period_finish(const char *stamp, bool complete);
void log_period_select(FILE *file, const char *filename);
void log_period_clear_selection(void);
void log_period_format(char *out, size_t size);
/* WF13 handoff: pure reader (worker-safe, no globals) + UI-lock applier. */
/* WF15 live/history ownership: the active recording owns its own identity
 * (name + liveness) apart from the selected view. The worker/UI never infer
 * recording state from the selection; selection of the active file resolves
 * to the live buffer, never to a scan of the open file. */
bool log_period_read_snapshot(FILE *f, log_period_snapshot_t *out);
void log_period_apply_snapshot(const log_period_snapshot_t *snap,
                               const char *filename);
bool log_period_is_active(void);
void log_period_active_name(char *out, size_t n);
void log_period_selected_name(char *out, size_t n);
void log_period_active_renamed(const char *new_path);
/* UI-lock only: select the recording's own period together with its live
 * points. No file I/O and no reset of active Start/End/sample metadata. */
bool log_period_select_active(void);

#ifdef __cplusplus
}
#endif
#endif
