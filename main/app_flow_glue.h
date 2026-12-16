#ifndef CHILLOG_APP_FLOW_GLUE_H
#define CHILLOG_APP_FLOW_GLUE_H

#include <stdbool.h>
#include <stddef.h>

#include "storage_logic.h"

#ifdef __cplusplus
extern "C" {
#endif

void update_log_files_list(void);
void update_display_date(void);
void init_storage_monitoring(void);
void update_chart_with_selected_file(void);
/* WF16: refresh the TFT storage-fullness percentage from actual SPIFFS
 * usage. Fast metadata query (esp_spiffs_info), same UI ownership as the
 * list refresh; call after deletions complete. Never forces a value: on
 * query failure the previous percentage stays and the failure is logged. */
void update_storage_fullness(void);
/* WF13: UI-owned poll (call only while holding the LVGL lock). Non-blocking,
 * no filesystem. Publishes one coherent worker result per call. */
void chart_handoff_poll(void);
/* WF15b: host-testable selection-list readers (same EEZ list the Flow
 * Prev/Next buttons walk). Returns the displayed entry count, or copies
 * entry `index` into `out` (false when out of range). */
int chillog_nav_list_size(void);
bool chillog_nav_entry_at(int index, char *out, size_t out_n);
/* UI-lock only; update the cached logical catalog after a known recorder
 * transition. Neither function scans/stat's the filesystem. */
void chillog_nav_recording_started(void);
void chillog_nav_recording_stopped(const char *path);
/* Period belongs to the applied chart; pending/error selections get an
 * explicit status instead of unrelated Start/End values. */
void chillog_format_view_period(char *out, size_t out_n);
/* WF18: store owning the open session file (Start-time binding), or NONE
 * when idle. Implemented in actions.cpp; lets capacity/delete/selection
 * code report the actual destination instead of assuming a store. */
chillog_store_t chillog_active_store(void);
/* WF19: drop stale SD identities after format (keeps internal + LIVE).
 * No scan; publishes the filtered cached catalog once. */
void chillog_nav_drop_sd_selection(void);
/* Format owner calls under LVGL lock, AFTER physical format/verification.
 * Cached catalog only: remove SD identities, preserve internal selection,
 * and apply the verified percentage. No filesystem work. */
bool chillog_nav_finish_format(int sd_pct);
/* WF22-DIAG: re-attempt a stale catalog publication from the cached list.
 * UI-owned poll helper: call under the LVGL lock (e.g. from the UI tick).
 * No filesystem scan; no-op unless a publish previously failed. */
void chillog_nav_retry_stale(void);

#ifdef __cplusplus
}
#endif

#endif /* CHILLOG_APP_FLOW_GLUE_H */
