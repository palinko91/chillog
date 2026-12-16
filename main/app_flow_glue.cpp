#include "app_flow_glue.h"
#include "app_storage.h"
#include "app_storage_status.h"
#include "app_format.h"
#include "chart_manager.h"
#include "esp_log.h"
#include "esp_spiffs.h"
#include "esp_timer.h"
#include "storage_logic.h"
#include "catalog_names.h"
#include "catalog_publish.h"
#include "app_resources.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "log_period.h"
#include "lvgl.h"
#include "ui/eez-flow.h"
#include "ui/screens.h"
#include "ui/vars.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <sys/stat.h>
#include <sys/types.h>

static const char *TAG = "FLOW_GLUE";
// WF15b live label (Start-tap start-date/ID); defined in actions.cpp,
// stubbed in host tests. C linkage on target.
#ifdef __cplusplus
extern "C" const char *chillog_live_display_date(void);
#else
extern const char *chillog_live_display_date(void);
#endif
// Overridable for host fixtures (production always uses /storage/logs).
#ifndef STORAGE_BASE_PATH
// Internal session directory; host tests override this -D flag with a
// disposable fixture dir, while device_test redirects opendir("/storage/logs").
#define STORAGE_BASE_PATH CHILLOG_STORE_INTERNAL_DIR
#endif
#define CHART_REQ_QUEUE_LEN 4
#define CHART_RESULT_QUEUE_LEN 2
#define CHART_REQUEST_NAME_MAX 128

// WF15b logical LIVE entry: while a recording owns the open session file,
// position 0 of the selection list names the active recording — independent
// of filesystem ordering, temp filename shape, or clock-derived names. Saved
// sessions (minus the open temp file, matched by active identity) occupy the
// remaining positions. The sentinel is never a filename: selection code
// resolves it to the live rolling buffer and delete paths refuse it.
#define LIVE_ENTRY_NAME "LIVE"
static bool live_entry_active(void) {
  return get_var_logging_active();
}

// WF13 safe handoff: LVGL task requests (filename copy + generation in the
// request queue); one low-priority worker scans into chart-manager staging
// (points/limits/period/filename/generation, PSRAM, mutex-guarded); the UI
// consumes completed results from chart_handoff_poll() under the existing
// LVGL lock. The worker makes no LVGL calls (not even lv_async_call: the
// vendored lv_async_call allocates + creates an LVGL timer, not a thread-safe
// mailbox). Only the matching generation may publish; rapid changes, clear,
// deletion or recording-start can never let stale data overwrite the view.
typedef struct {
  uint32_t gen;
  char filename[CHART_REQUEST_NAME_MAX];
  int64_t req_us;
} chart_request_t;

typedef struct {
  uint32_t gen;
  char filename[CHART_REQUEST_NAME_MAX];
  int64_t req_us;
  int64_t worker_done_us;
  esp_err_t status;
} chart_result_t;

static TaskHandle_t s_chart_worker = NULL;
static QueueHandle_t s_req_queue = NULL;
static QueueHandle_t s_result_queue = NULL;
// UI-owned requested identity is distinct from the period of the applied
// chart. A pending historical scan must not retarget a Start/Stop refresh.
static char s_selected_entry[CHART_REQUEST_NAME_MAX];
static uint32_t s_expected_view_gen;
static bool s_view_loading, s_view_error, s_update_scheduled;

static void ensure_chart_queues(void) {
  if (!s_req_queue)
    s_req_queue = xQueueCreate(CHART_REQ_QUEUE_LEN, sizeof(chart_request_t));
  if (!s_result_queue)
    s_result_queue =
        xQueueCreate(CHART_RESULT_QUEUE_LEN, sizeof(chart_result_t));
}

static void chart_load_worker(void *arg) {
  (void)arg;
  for (;;) {
    chart_request_t req;
    if (xQueueReceive(s_req_queue, &req, portMAX_DELAY) != pdTRUE)
      continue;
    // Drain to latest: latest selection wins; older queued requests are
    // dropped without scanning (their generations are already stale).
    chart_request_t latest = req;
    while (xQueueReceive(s_req_queue, &latest, 0) == pdTRUE) {
      req = latest;
    }
    if (req.gen == 0 || req.filename[0] == '\0')
      continue;
    esp_err_t status = chart_manager_run_pending_load(req.gen);
    chart_result_t res;
    res.status = status;
    res.gen = req.gen;
    memcpy(res.filename, req.filename, sizeof(res.filename));
    res.req_us = req.req_us;
    res.worker_done_us = esp_timer_get_time();
    // Bounded result mailbox, latest wins: on full, drop the oldest stale
    // entry and keep the newest. Non-blocking; allocation-free.
    if (xQueueSend(s_result_queue, &res, 0) != pdTRUE) {
      chart_result_t drop;
      if (xQueueReceive(s_result_queue, &drop, 0) == pdTRUE) {
        ESP_LOGW(TAG, "Result mailbox full: dropped gen=%lu for gen=%lu",
                 (unsigned long)drop.gen, (unsigned long)res.gen);
      }
      if (xQueueSend(s_result_queue, &res, 0) != pdTRUE) {
        ESP_LOGW(TAG, "Result mailbox unavailable: dropped gen=%lu",
                 (unsigned long)res.gen);
      }
    }
  }
}

static void ensure_chart_worker(void) {
  ensure_chart_queues();
  if (s_chart_worker)
    return;
  if (!s_req_queue || !s_result_queue) {
    ESP_LOGE(TAG, "Chart queues unavailable; selection keeps old chart");
    return;
  }
  // WF13: one owned worker, 8 KiB stack (4 KiB overflowed on the 3,786-row
  // overview: two-pass scan + period snapshot + queue items need ~1 KiB more
  // than WF12; still a single bounded task, no per-selection allocation).
  if (xTaskCreate(chart_load_worker, "chart_load", 8192, NULL, 3,
                  &s_chart_worker) != pdPASS) {
    s_chart_worker = NULL;
    ESP_LOGE(TAG, "Chart worker creation failed; selection keeps old chart");
  }
}

// UI-owned poll path: call only while holding the LVGL lock (currently from
// ui_tick_timer_cb under the same acquisition as ui_tick/theme sync).
// Non-blocking, no filesystem, no LVGL calls from the worker involved.
// Publishes at most one coherent result per call; stale results are dropped,
// busy staging is retried on the next tick, failures keep the current chart.
void chart_handoff_poll(void) {
  // WF17: the UI tick runs from boot (20 ms timer) but the queues are
  // created lazily on the first saved-selection request. With an empty file
  // list no request ever runs, so early polls must be no-ops — calling
  // xQueueReceive(NULL, ...) aborts the device into a boot loop.
  if (!s_result_queue)
    return;
  chart_result_t res;
  // Drain to latest queued completion to avoid briefly showing an older
  // file when rapid selections complete out of order; each attempt
  // re-validates the generation so only the current one can publish.
  bool have = false;
  chart_result_t latest;
  while (xQueueReceive(s_result_queue, &latest, 0) == pdTRUE) {
    res = latest;
    have = true;
    // Keep only the newest: older completions are stale by construction
    // (a newer request bumped the generation before they completed).
    // Attempt each in order below would also drop them via gen check, but
    // draining first avoids extra apply attempts under the lock.
    while (xQueueReceive(s_result_queue, &latest, 0) == pdTRUE) {
      res = latest;
    }
    break;
  }
  if (!have)
    return;
  if (res.gen != s_expected_view_gen)
    return; // LIVE/new selection owns the view, including queued completions.
  if (res.status != ESP_OK) {
    s_view_loading = false;
    s_view_error = true;
    return;
  }
  int64_t t0 = esp_timer_get_time();
  esp_err_t r = chart_manager_apply_staged(res.gen);
  if (r == ESP_FAIL) {
    // Staging mutex busy (worker publishing): requeue and retry next tick.
    // Bounded: single requeue, oldest-drop on full.
    if (xQueueSendToFront(s_result_queue, &res, 0) != pdTRUE) {
      ESP_LOGW(TAG, "Poll busy, requeue failed for gen=%lu",
               (unsigned long)res.gen);
    }
    return;
  }
  if (r != ESP_OK) {
    s_view_loading = false;
    s_view_error = true;
    return;
  }
  s_view_loading = s_view_error = false;
  extern objects_t objects;
  if (objects.chart_temp_humidity) {
    chart_manager_update_chart(objects.chart_temp_humidity);
    int64_t rebuild_us = esp_timer_get_time() - t0;
    int64_t req_pub_us = (res.req_us != 0) ? (t0 - res.req_us) : -1;
    int64_t worker_us = (res.req_us != 0 && res.worker_done_us >= res.req_us)
                            ? (res.worker_done_us - res.req_us)
                            : -1;
    ESP_LOGI(TAG,
             "Chart published: file=%s gen=%lu req_pub_us=%lld worker_us=%lld poll_apply_us=%lld",
             res.filename, (unsigned long)res.gen, (long long)req_pub_us,
             (long long)worker_us, (long long)rebuild_us);
  } else {
    ESP_LOGE(TAG, "Chart object not available");
  }
}

static void chart_update_async_cb(void *arg) {
  (void)arg;
  s_update_scheduled = false;
  update_chart_with_selected_file();
}

static void schedule_chart_update(void) {
  // The requested identity/generation is invalidated immediately below;
  // one callback resolves the latest selection, avoiding duplicate scans.
  if (s_update_scheduled) return;
  s_update_scheduled = true;
  if (lv_async_call(chart_update_async_cb, NULL) != LV_RESULT_OK) {
    s_update_scheduled = false;
    s_view_loading = false;
    s_view_error = true;
  }
}

// WF21 (review-hardened): every catalog-sized structure lives in explicitly
// owned, checked PSRAM. The scan uses a manually growing file list (checked
// realloc-style growth, recoverable); names/entries/cached lists are exact
// size (counts known upfront: readdir total, EEZ arraySize, +1 for LIVE).
// The final EEZ array, reference objects and string payloads are built by
// catalog_build_array in PSRAM (generated EEZ builders untouched). No
// std:: containers or strings anywhere in this path, so -fno-exceptions
// termination cannot trigger and no abort exists for exhaustion: every
// allocation failure keeps the previous catalog, arms a retry, and reports.
static bool files_grow(CatalogFileList *l) {
  const size_t ncap = (l->capacity != 0) ? l->capacity * 2 : 64;
  CatalogFileItem *items = (CatalogFileItem *)catalog_psram_alloc(
      ncap * sizeof(CatalogFileItem));
  if (items == nullptr) return false;
  if (l->items != nullptr) {
    memcpy(items, l->items, l->used * sizeof(CatalogFileItem));
    catalog_psram_free(l->items);
  }
  l->items = items;
  l->capacity = ncap;
  return true;
}

// Basename view of a list identity for comparisons with basename-based
// period state (log_period tracks basenames; the list is qualified).
static const char *strip_store_qual(const char *identity) {
  return catalog_strip_qual(identity, CHILLOG_STORE_SD_QUAL,
                            strlen(CHILLOG_STORE_SD_QUAL));
}

// Cached list, exact-sized from the installed array (upper bound; placeholders
// skipped). Reads only installed arrays: getArray is called after isArray()
// verification, so finding A's null-Value path cannot occur here. Returns
// false on allocation failure with *out empty (caller keeps old state).
static bool cached_saved_names(CatalogNameList *out) {
  out->items = nullptr;
  out->used = 0;
  out->capacity = 0;
  eez::Value list = eez::flow::getGlobalVariable(FLOW_GLOBAL_VARIABLE_LOG_FILES_LIST);
  if (!list.isArray()) return true;
  eez::ArrayValue *array = list.getArray();
  if (array == nullptr) return true;  // defensive; isArray() already held
  if (!catalog_name_list_init(out, array->arraySize)) return false;
  for (uint32_t i = 0; i < array->arraySize; ++i) {
    const char *name = array->values[i].getString();
    if (catalog_is_placeholder(name)) continue;
    if (!catalog_name_list_append(out, name)) {
      catalog_name_list_free(out);
      return false;
    }
  }
  return true;
}

// Build the replacement catalog fully before publication. The EEZ array is
// built by catalog_build_array (checked PSRAM, no generated builders, no
// getArray-on-untrusted). Any failure returns BEFORE setGlobalVariable: the
// previous list and selection stay installed and the failure is reported;
// a stale-retry is armed for the UI tick. Returns true only when installed.
// Consumes `entries` (frees it on all paths).
static bool install_names(CatalogNameList entries, const char *keep) {
  int64_t t0 = esp_timer_get_time();
  bool ok = false;
  if (!app_resources_diag("install-enter")) {  // WF22-DIAG S3: pre-build.
    catalog_name_list_free(&entries);
    ESP_LOGE(TAG, "Catalog publish refused: heap failed integrity on entry");
    catalog_note_publish_result(false);
    return false;
  }
  // "No logs" fallback (preserved): an empty filtered list still publishes
  // a selectable sentinel instead of leaving a stale list behind.
  if (entries.used == 0) {
    if (!catalog_name_list_append(&entries, "No logs")) {
      catalog_name_list_free(&entries);
      ESP_LOGE(TAG, "Navigation catalog unavailable; old selection retained");
      catalog_note_publish_result(false);
      return false;
    }
  }
  // Borrowed pointers stay valid for the call: entries outlives the build
  // (freed only below); no borrowed-into-temporary (finding: ownership).
  eez::Value list = catalog_build_array(
      (const char *const *)entries.items, entries.used);
  catalog_name_list_free(&entries);
  if (!list.isArray()) {
    ESP_LOGE(TAG, "Navigation catalog unavailable; old selection retained");
    catalog_note_publish_result(false);
    return false;
  }
  if (!app_resources_diag("install-built")) {  // WF22-DIAG S4: post-build,
    // pre-install. Do NOT free the built Value through a suspect heap:
    // abandon it with PSRAM-only teardown (no eez::free walks) and keep
    // the previous catalog.
    ESP_LOGE(TAG, "Catalog publish refused: heap failed integrity after build");
    catalog_abandon_array(&list);
    catalog_note_publish_result(false);
    return false;
  }
  // Read back from the just-built, verified array (direct, no getArray on
  // untrusted input): matches the previous selection by installed content.
  eez::ArrayValue *array = list.getArray();
  int32_t next = get_var_current_log_index();
  if (next < 0) next = 0;
  if (array == nullptr || next >= (int32_t)array->arraySize)
    next = (array == nullptr || array->arraySize == 0)
               ? 0
               : (int32_t)array->arraySize - 1;
  if (array != nullptr) {
    for (uint32_t i = 0; i < array->arraySize; ++i) {
      const char *name = array->values[i].getString();
      if (keep != nullptr && keep[0] != '\0' && name != nullptr &&
          !strcmp(name, keep)) {
        next = (int32_t)i;
        break;
      }
    }
  }
  eez::flow::setGlobalVariable(FLOW_GLOBAL_VARIABLE_LOG_FILES_LIST, list);
  // The setter resolves the identity exactly once. No post-set duplicate
  // update, no preservation via stale period metadata from another chart.
  // The previous array is released here by refcounting; external retainers
  // keep it alive (verified by host lifetime tests).
  set_var_current_log_index(next);
  if (!app_resources_diag("install-done")) {  // WF22-DIAG S5: post-install
    // (global replacement + old-array release + index selection) observed.
    // The catalog IS installed; only the measurement below is skipped so a
    // post-install corruption surfaces as a refusal, not a heap-walk panic.
    // Keep success semantics (stale retry disarmed) — the list is current.
    ESP_LOGE(TAG, "Catalog installed but heap failed integrity after install");
    catalog_note_publish_result(true);
    return true;
  }
  if (!app_resources_diag_full()) {
    // Lean comparison: per-stage walks are off, so there is no per-install
    // snapshot here; the transition report carries the single guarded
    // measurement. Install succeeded structurally; the list is current.
    catalog_note_publish_result(true);
    return true;
  }
  catalog_note_publish_result(true);
  ok = true;
  app_resource_snapshot_t s;
  app_resources_read(&s);
  ESP_LOGI(TAG,
           "Catalog published: entries=%u internal_free=%u internal_min=%u "
           "internal_largest=%u dma_free=%u dma_largest=%u psram_free=%u "
           "alloc_fail=%lu build_us=%lld",
           array != nullptr ? (unsigned)array->arraySize : 0u,
           (unsigned)s.internal_free, (unsigned)s.internal_min,
           (unsigned)s.internal_largest, (unsigned)s.dma_free,
           (unsigned)s.dma_largest, (unsigned)s.psram_free,
           (unsigned long)s.allocation_failures,
           (long long)(esp_timer_get_time() - t0));
  return ok;
}

static bool publish_log_names(CatalogNameList saved, const char *preferred) {
  char keep[CHART_REQUEST_NAME_MAX];
  snprintf(keep, sizeof(keep), "%s", preferred ? preferred : s_selected_entry);
  char active[CHART_REQUEST_NAME_MAX] = "";
  bool show_live = live_entry_active();
  if (show_live) log_period_active_name(active, sizeof(active));
  CatalogNameList entries;
  entries.items = nullptr;
  entries.used = 0;
  entries.capacity = 0;
  if (!catalog_name_list_init(&entries, saved.used + 1)) {
    catalog_name_list_free(&saved);
    ESP_LOGE(TAG, "Navigation catalog unavailable; old selection retained");
    catalog_note_publish_result(false);
    return false;
  }
  bool ok = true;
  if (show_live) {
    if (!catalog_name_list_append(&entries, LIVE_ENTRY_NAME)) ok = false;
  }
  for (size_t i = 0; ok && i < saved.used; ++i) {
    const char *name = saved.items[i];
    // The open temp file is excluded by basename: period state tracks
    // basenames while list entries are qualified ("sd:"). Comparing the
    // stripped form keeps internal and SD recordings excludable.
    // Residual edge (documented): an identical basename on the OTHER store
    // stays hidden until the recording stops.
    if (show_live && !strcmp(strip_store_qual(name), active)) continue;
    if (catalog_is_placeholder(name)) continue;
    if (!catalog_name_list_append(&entries, name)) ok = false;
  }
  catalog_name_list_free(&saved);
  if (!ok) {
    catalog_name_list_free(&entries);
    ESP_LOGE(TAG, "Navigation catalog unavailable; old selection retained");
    catalog_note_publish_result(false);
    return false;
  }
  return install_names(entries, keep);
}

// Stale-retry operation (finding C, retry coherence): a failed publish arms
// the stale flag; the UI-owned tick replays the SAME operation from the
// current cache instead of a stale snapshot. Kinds mirror the explicit
// triggers; STOP additionally retains the closed file identity so the retry
// inserts the right file, and the preferred selection preserves the view.
// Set at each explicit trigger BEFORE publishing (publish may free or
// replace the source data). Cleared when a publish succeeds.
typedef enum {
  RETRY_NONE = 0,
  RETRY_UPDATE,
  RETRY_START,
  RETRY_STOP,
  RETRY_DROP
} retry_op_t;
static retry_op_t s_retry_op = RETRY_NONE;
static char s_retry_closed[CHART_REQUEST_NAME_MAX];
// True while the UI tick is replaying a stale operation. Trigger sites skip
// their explicit-trigger bookkeeping in that case so a retry can never
// replenish its own budget (the confirmed retry defect).
static bool s_in_retry = false;

void chillog_nav_retry_stale(void) {
  if (!catalog_retry_armed()) {
    s_retry_op = RETRY_NONE;
    s_retry_closed[0] = '\0';
    return;
  }
  int64_t now = esp_timer_get_time();
  if (!catalog_retry_tick_due(now)) return;
  ESP_LOGI(TAG, "Retrying stale catalog publication (op=%d)", (int)s_retry_op);
  s_in_retry = true;
  switch (s_retry_op) {
    case RETRY_UPDATE:
      update_log_files_list();
      break;
    case RETRY_START:
      chillog_nav_recording_started();
      break;
    case RETRY_STOP:
      chillog_nav_recording_stopped(s_retry_closed[0] ? s_retry_closed : NULL);
      break;
    case RETRY_DROP:
      chillog_nav_drop_sd_selection();
      break;
    case RETRY_NONE:
    default:
      break;
  }
  s_in_retry = false;
}

void chillog_nav_drop_sd_selection(void) {
  catalog_note_explicit_trigger();
  s_retry_op = RETRY_DROP;
  CatalogNameList names;
  names.items = nullptr;
  names.used = 0;
  names.capacity = 0;
  if (!cached_saved_names(&names)) {
    catalog_name_list_free(&names);
    ESP_LOGE(TAG, "Navigation catalog unavailable; old selection retained");
    catalog_note_publish_result(false);
    return;
  }
  CatalogNameList keep;
  keep.items = nullptr;
  keep.used = 0;
  keep.capacity = 0;
  bool ok = catalog_name_list_init(&keep, names.used);
  for (size_t i = 0; ok && i < names.used; ++i) {
    if (strncmp(names.items[i], CHILLOG_STORE_SD_QUAL,
                strlen(CHILLOG_STORE_SD_QUAL)) != 0)
      ok = catalog_name_list_append(&keep, names.items[i]);
  }
  catalog_name_list_free(&names);
  if (!ok) {
    catalog_name_list_free(&keep);
    ESP_LOGE(TAG, "Navigation catalog unavailable; old selection retained");
    catalog_note_publish_result(false);
    return;
  }
  const char *pref = NULL;
  if (strncmp(s_selected_entry, CHILLOG_STORE_SD_QUAL,
              strlen(CHILLOG_STORE_SD_QUAL)) != 0 &&
      s_selected_entry[0] != '\0')
    pref = s_selected_entry;
  else if (keep.used > 0)
    pref = keep.items[0];
  // publish_log_names consumes `keep`; it copies `pref` into its own buffer
  // before touching the list, so the borrowed pointer stays valid.
  publish_log_names(keep, pref);
}

bool chillog_nav_finish_format(int sd_pct) {
  chillog_nav_drop_sd_selection();
  if (catalog_retry_armed() || sd_pct < 0 || sd_pct > 100) return false;
  set_var_sdcard_fullness_percentage(sd_pct);
  return true;
}

// Single-store scan pass into `files` (checked growth, no exceptions).
// Returns false on any allocation failure (partial content kept in `files`
// for the caller to release; the previous catalog is untouched). Sets
// *opened to whether the directory could be opened at all.
static bool scan_store_into(CatalogFileList *files, const char *dir,
                            bool qualify_sd, bool *opened) {
  *opened = false;
  DIR *d = opendir(dir);
  if (d == nullptr) return true;  // missing store dir: caller logs, empty ok
  *opened = true;
  struct dirent *entry;
  bool ok = true;
  while (ok && (entry = readdir(d)) != nullptr) {
    if (strstr(entry->d_name, ".csv") == nullptr) continue;
    char qualified[128];
    const char *name = entry->d_name;
    if (qualify_sd) {
      if (chillog_store_format(qualified, sizeof(qualified),
                               CHILLOG_STORE_SD, entry->d_name) != 0)
        continue;  // truthful skip, preserved: overlong names never list
      name = qualified;
    }
    char filepath[512];
    snprintf(filepath, sizeof(filepath), "%s/%s", dir, entry->d_name);
    struct stat st;
    if (stat(filepath, &st) != 0) continue;  // vanishing file: skip
    if (files->used >= files->capacity && !files_grow(files)) ok = false;
    else if (!catalog_file_list_append(files, name, st.st_mtime))
      ok = false;
  }
  closedir(d);
  return ok;
}

void update_log_files_list(void) {
  // Boot/explicit deletion path only. Recording completion uses the cached
  // transition helpers below and never performs a directory scan under LVGL.
  // Both stores are scanned; SD entries carry the qualified identity
  // ("sd:name.csv") so identical basenames cannot collide. Unrelated SD
  // card contents are never listed.
  catalog_note_explicit_trigger();
  s_retry_op = RETRY_UPDATE;
  app_resources_diag_accum_reset();  // WF22 lean: stage timings/margins
  //
  // The format-drain lease spans the whole two-store scan (opendir through
  // final closedir): a format confirmed mid-scan waits or times out instead
  // of unmounting beneath it. The is_busy pre-check keeps the common refusal
  // path; the lease is the atomic gate against a BUSY transition racing the
  // scan start.
  bool sd_scan_held = false;
  if (app_storage_sd_ready() && !app_format_is_busy())
    sd_scan_held = app_format_reader_enter();
  CatalogFileList files;
  files.items = nullptr;
  files.used = 0;
  files.capacity = 0;
  bool scan_ok = false;
  bool internal_opened = false;
  scan_ok = scan_store_into(&files, STORAGE_BASE_PATH, false,
                            &internal_opened);
  if (!internal_opened)
    ESP_LOGE(TAG, "Storage directory unavailable: %s", STORAGE_BASE_PATH);
  if (!scan_ok) {
    ESP_LOGE(TAG, "Catalog scan out of memory; old selection retained");
  } else if (sd_scan_held) {
    bool sd_opened = false;
    if (!scan_store_into(&files, CHILLOG_STORE_SD_DIR, true, &sd_opened)) {
      ESP_LOGE(TAG, "Catalog scan out of memory; old selection retained");
      scan_ok = false;
    } else if (!sd_opened) {
      ESP_LOGW(TAG, "SD Chillog directory unavailable: %s",
               CHILLOG_STORE_SD_DIR);
    }
  } else if (app_storage_sd_ready()) {
    ESP_LOGW(TAG, "SD Chillog directory unavailable: %s", CHILLOG_STORE_SD_DIR);
  }
  if (sd_scan_held) app_format_reader_exit();
  if (!scan_ok) {
    catalog_file_list_free(&files);
    catalog_note_publish_result(false);
    return;
  }
  if (files.used > 1)
    qsort(files.items, files.used, sizeof(CatalogFileItem),
          catalog_compare_mtime_desc_q);
  {
    // Stage boundary: scan (FATFS readdir/stat + sort) is done; the publish
    // below builds the EEZ replacement. Separates scan vs publish vs Wi-Fi
    // phases in the low-water trace.
    app_resource_snapshot_t rs;
    app_resources_read(&rs);
    ESP_LOGI(TAG,
             "Catalog scanned: files=%u internal_free=%u internal_min=%u "
             "internal_largest=%u dma_free=%u dma_largest=%u psram_free=%u "
             "alloc_fail=%lu",
             (unsigned)files.used, (unsigned)rs.internal_free,
             (unsigned)rs.internal_min, (unsigned)rs.internal_largest,
             (unsigned)rs.dma_free, (unsigned)rs.dma_largest,
             (unsigned)rs.psram_free,
             (unsigned long)rs.allocation_failures);
  }
  // Exact-sized publish list (files.used is the upper bound; placeholders
  // cannot occur from readdir but the filter stays as defense).
  CatalogNameList names;
  names.items = nullptr;
  names.used = 0;
  names.capacity = 0;
  bool names_ok = catalog_name_list_init(&names, files.used);
  for (size_t i = 0; names_ok && i < files.used; ++i) {
    if (catalog_is_placeholder(files.items[i].name)) continue;
    names_ok = catalog_name_list_append(&names, files.items[i].name);
  }
  catalog_file_list_free(&files);
  if (!names_ok) {
    catalog_name_list_free(&names);
    ESP_LOGE(TAG, "Navigation catalog unavailable; old selection retained");
    catalog_note_publish_result(false);
    return;
  }
  publish_log_names(names, NULL);
  // Single end-of-scan report (lean: one guarded snapshot). A false verdict
  // arms the stale retry; the previous catalog stays installed either way.
  if (!app_resources_diag_transition_done("scan")) {
    ESP_LOGE(TAG, "Scan transition suspect; old selection retained");
    catalog_note_publish_result(false);
  }
}

void chillog_nav_recording_started(void) {
  // log_period_begin already owns the new identity. LIVE is inserted from
  // known state, not from a scan of a file which may not have been flushed.
  // If the publish fails, the recording still runs (flag/file owned by the
  // recorder, untouched by publish) and the armed stale-retry heals the
  // catalog on the next UI tick; nothing here can un-start the recording.
  catalog_note_explicit_trigger();
  s_retry_op = RETRY_START;
  CatalogNameList cached;
  cached.items = nullptr;
  cached.used = 0;
  cached.capacity = 0;
  if (!cached_saved_names(&cached)) {
    catalog_name_list_free(&cached);
    ESP_LOGE(TAG, "Navigation catalog unavailable; old selection retained");
    catalog_note_publish_result(false);
    return;
  }
  publish_log_names(cached, LIVE_ENTRY_NAME);
}

void chillog_nav_recording_stopped(const char *path) {
  char keep[CHART_REQUEST_NAME_MAX];
  snprintf(keep, sizeof(keep), "%s", s_selected_entry);
  // The stopped file keeps its store binding: map the full path back to its
  // list identity ("sd:" for SD, bare for internal) instead of assuming
  // internal flash. Paths outside both store dirs (host fixtures) fall back
  // to the bare basename with a warning; on target the recorder only ever
  // finalizes inside a store dir. The closed identity is retained for a
  // stale retry so a failed publish still inserts the right file.
  char closed[CHART_REQUEST_NAME_MAX] = "";
  if (s_in_retry) {
    // Retry path: reuse the retained closed identity; the caller-supplied
    // path may be stale and re-mapping must not disturb the budget.
    snprintf(closed, sizeof(closed), "%s", s_retry_closed);
  } else {
  if (path && path[0]) {
    if (chillog_store_qualify(path, closed, sizeof(closed)) != 0) {
      const char *base = strrchr(path, '/');
      base = base ? base + 1 : path;
      size_t bl = strlen(base);
      if (bl + 1 > sizeof(closed))
        bl = 0; /* overlong: insert nothing rather than a truncated identity */
      else
        memcpy(closed, base, bl + 1);
      ESP_LOGW(TAG, "Stopped file outside known stores; listing by basename: %s",
               closed);
    }
  }
  }
  if (!s_in_retry) {
    catalog_note_explicit_trigger();
    s_retry_op = RETRY_STOP;
    snprintf(s_retry_closed, sizeof(s_retry_closed), "%s", closed);
  }
  CatalogNameList names;
  names.items = nullptr;
  names.used = 0;
  names.capacity = 0;
  // The recorder has already finalized the file (rename/keep) and cleared
  // the logging flag before this runs, so a publish failure below can never
  // un-close the recording: the filesystem state is safe regardless.
  if (!cached_saved_names(&names)) {
    ESP_LOGE(TAG, "Navigation catalog unavailable; old selection retained");
    catalog_note_publish_result(false);
    return;
  }
  if (closed[0]) {
    // Erase-then-insert keeps uniqueness (structural invariant): drop any
    // earlier entry for the closed file, then pin it at position 0.
    CatalogNameList updated;
    updated.items = nullptr;
    updated.used = 0;
    updated.capacity = 0;
    bool ok = catalog_name_list_init(&updated, names.used + 1);
    if (ok) ok = catalog_name_list_append(&updated, closed);
    for (size_t i = 0; ok && i < names.used; ++i) {
      if (!strcmp(names.items[i], closed)) continue;
      ok = catalog_name_list_append(&updated, names.items[i]);
    }
    catalog_name_list_free(&names);
    if (!ok) {
      catalog_name_list_free(&updated);
      ESP_LOGE(TAG, "Navigation catalog unavailable; old selection retained");
      catalog_note_publish_result(false);
      return;
    }
    names = updated;
    if (!strcmp(keep, LIVE_ENTRY_NAME))
      snprintf(keep, sizeof(keep), "%s", closed);
  }
  publish_log_names(names, keep);
}

void chillog_format_view_period(char *out, size_t out_n) {
  if (!out || !out_n) return;
  if (s_view_loading) snprintf(out, out_n, "Loading recording...\nPlease wait");
  else if (s_view_error) snprintf(out, out_n, "Could not load recording\nPrevious view kept");
  else log_period_format(out, out_n);
}

void update_display_date(void) {
  // Stale retries run from the UI-owned tick poll (chillog_nav_retry_stale),
  // not from this DRAW hook: same LVGL task, but on a steady 1 Hz budget
  // instead of per-frame.

  // Get current log index
  extern int32_t get_var_current_log_index();
  int32_t current_index = get_var_current_log_index();

  // Get the log files list from EEZ flow global variable
  eez::Value log_files_list =
      eez::flow::getGlobalVariable(FLOW_GLOBAL_VARIABLE_LOG_FILES_LIST);

  // Get display date variable
  extern void set_var_display_date_current_log(const char *value);

  ESP_LOGI(TAG, "update_display_date: current_index=%d, isArray=%d",
           (int)current_index, log_files_list.isArray() ? 1 : 0);

  if (log_files_list.isArray() && current_index >= 0) {
    eez::ArrayValue *array = log_files_list.getArray();
    ESP_LOGI(TAG, "update_display_date: array=%p, arraySize=%d", array,
             array ? (int)array->arraySize : -1);

    if (array && current_index < (int32_t)array->arraySize) {
      eez::Value filename_value = array->values[current_index];
      const char *filename = filename_value.getString();

      ESP_LOGI(TAG, "update_display_date: filename=%p, filename='%s'", filename,
               filename ? filename : "null");

      if (filename && strlen(filename) > 0 &&
          strcmp(filename, "No logs") != 0) {
        if (strcmp(s_selected_entry, filename)) {
          snprintf(s_selected_entry, sizeof(s_selected_entry), "%s", filename);
          chart_manager_invalidate_pending();
          s_expected_view_gen = 0;
          s_view_loading = strcmp(filename, LIVE_ENTRY_NAME) != 0;
          s_view_error = false;
        }

        // WF15b: position 0 while logging is the logical LIVE entry, never
        // a filename. Restore the live session label (start-date/ID from
        // the Start tap) so returning to LIVE shows it even after history
        // browsing; the Flow graph's DRAW_MAIN_BEGIN substring would
        // otherwise leave "" (vars.c refuses the blank, but restore here
        // so the label is correct, not merely preserved). Only the chart
        // load is scheduled besides the label.
        if (current_index == 0 && live_entry_active() &&
            strcmp(filename, LIVE_ENTRY_NAME) == 0) {
          ESP_LOGI(TAG, "Selected LIVE (active recording)");
          const char *live_label = chillog_live_display_date();
          if (live_label && live_label[0] != '\0')
            set_var_display_date_current_log(live_label);
          // Native LIVE publication is bounded and filesystem-free: restore
          // points AND active period in this same UI-owned turn.
          update_chart_with_selected_file();
          return;
        }
        // Copy the full filename without .csv extension
        const char *csv_ext = strstr(filename, ".csv");
        int len = csv_ext ? (csv_ext - filename) : strlen(filename);

        char display_date[32] = "";
        if (len < sizeof(display_date)) {
          strncpy(display_date, filename, len);
          display_date[len] = '\0';
        }

        set_var_display_date_current_log(display_date);
        ESP_LOGI(TAG, "Updated display date for index %d: %s",
                 (int)current_index, display_date);

        // Update chart with selected file on the LVGL task
        schedule_chart_update();
      } else {
        set_var_display_date_current_log("No logs");
        ESP_LOGI(TAG, "No logs - filename null or empty");
      }
    } else {
      set_var_display_date_current_log("No logs");
      ESP_LOGI(TAG, "No logs - array null or index out of bounds");
    }
  } else {
    set_var_display_date_current_log("No logs");
    ESP_LOGI(TAG, "No logs - not array or negative index");
  }
}

// Calculate and update storage fullness percentage. The reported store is
// the active recording's store while logging, else the preferred store
// (SD when healthy, else internal) — capacity always comes from the correct
// filesystem with 64-bit arithmetic. A failed query keeps the previous
// value and is logged; never a forced 0%.
void update_storage_fullness(void) {
  /* The same esp_timer task also drives UI progress. Never query a volume
   * while its formatter owns it; keep the last known percentage until the
   * UI completion applies the verified post-format value. The busy
   * pre-check only avoids the common case; the reader lease below is the
   * atomic gate against a BUSY transition racing the capacity query. */
  if (app_format_is_busy()) return;
  chillog_store_t store = chillog_active_store();
  if (store == CHILLOG_STORE_NONE)
    store = app_storage_sd_ready() ? CHILLOG_STORE_SD : CHILLOG_STORE_INTERNAL;
  bool sd_held = false;
  if (store == CHILLOG_STORE_SD) {
    sd_held = app_format_reader_enter();
    if (!sd_held)
      return; // BUSY won the race: keep the previous value, never force 0%
  }
  uint64_t used = 0, total = 0;
  esp_err_t cap_rc = app_storage_capacity(store, &used, &total);
  if (sd_held)
    app_format_reader_exit();
  if (cap_rc != ESP_OK) {
    ESP_LOGE(TAG, "Failed to get storage stats for %s",
             store == CHILLOG_STORE_SD ? "SD card" : "internal flash");
    return;
  }
  int percentage = chillog_store_full_pct(used, total);
  if (percentage < 0) {
    ESP_LOGE(TAG, "Failed to get storage stats for %s",
             store == CHILLOG_STORE_SD ? "SD card" : "internal flash");
    return;
  }

  // Update the variable
  extern void set_var_sdcard_fullness_percentage(int32_t value);
  set_var_sdcard_fullness_percentage(percentage);

  // Convert to KB for readability
  int used_kb = (int)(used / 1024);
  int total_kb = (int)(total / 1024);
  int avail_kb = (int)((total - used) / 1024);

  ESP_LOGI(TAG,
           "Storage (%s): %d%% full - %d KB used of %d KB total (%d KB available)",
           store == CHILLOG_STORE_SD ? "SD card" : "internal flash",
           percentage, used_kb, total_kb, avail_kb);
  ESP_LOGI(TAG, "sdcard_fullness_percentage variable = %d", percentage);
}

// Timer callback for periodic storage check (ESP_TIMER_TASK only).
static void storage_check_timer_cb(void *arg) {
  update_storage_fullness();
  app_storage_status_refresh();
}

// On-demand refresh poll: no scan unless the TFT/website asked for one.
// Runs in the timer task, never under LVGL or HTTP.
static void storage_refresh_poll_cb(void *arg) {
  (void)arg;
  if (app_storage_status_take_refresh_request()) {
    update_storage_fullness();
    app_storage_status_refresh();
  }
}

// Initialize storage monitoring (call once at startup)
void init_storage_monitoring(void) {
  esp_timer_handle_t storage_timer;
  const esp_timer_create_args_t timer_args = {.callback =
                                                  &storage_check_timer_cb,
                                              .arg = NULL,
                                              .dispatch_method = ESP_TIMER_TASK,
                                              .name = "storage_check",
                                              .skip_unhandled_events = true};

  ESP_ERROR_CHECK(esp_timer_create(&timer_args, &storage_timer));
  // Check every 10 minutes (600 seconds = 600000000 microseconds)
  ESP_ERROR_CHECK(esp_timer_start_periodic(storage_timer, 600000000));
  {
    esp_timer_handle_t poll_timer;
    const esp_timer_create_args_t poll_args = {.callback =
                                                   &storage_refresh_poll_cb,
                                               .arg = NULL,
                                               .dispatch_method = ESP_TIMER_TASK,
                                               .name = "storage_refresh_poll",
                                               .skip_unhandled_events = true};
    ESP_ERROR_CHECK(esp_timer_create(&poll_args, &poll_timer));
    ESP_ERROR_CHECK(esp_timer_start_periodic(poll_timer, 2000000));
  }

  // Do initial check
  app_storage_status_init();
  app_format_init();
  update_storage_fullness();
  app_storage_status_refresh();

  ESP_LOGI(TAG, "Storage monitoring initialized (checking every 10 minutes)");
}

void update_chart_with_selected_file(void) {
  // Get current log index
  extern int32_t get_var_current_log_index();
  int32_t current_index = get_var_current_log_index();

  // Get log files list from EEZ flow global variable
  eez::Value log_files_list =
      eez::flow::getGlobalVariable(FLOW_GLOBAL_VARIABLE_LOG_FILES_LIST);

  ESP_LOGI(TAG, "update_chart_with_selected_file: current_index=%d",
           (int)current_index);

  if (log_files_list.isArray() && current_index >= 0) {
    eez::ArrayValue *array = log_files_list.getArray();

    if (array && current_index < (int32_t)array->arraySize) {
      eez::Value filename_value = array->values[current_index];
      const char *filename = filename_value.getString();
      if (filename && strlen(filename) > 0 &&
          strcmp(filename, "No logs") != 0) {
        // WF15b live/history ownership: the LIVE entry (position 0 while
        // logging) resolves to the live rolling buffer — wholesale catch-up
        // copy, no scan of the open file, no history mixed in. The active
        // temp filename is a transitional fallback only (never the
        // membership basis). An unchanged saved selection skips its rescan.
        // Anything else requests a background full-file scan as before.
        if (current_index == 0 && live_entry_active() &&
            strcmp(filename, LIVE_ENTRY_NAME) == 0) {
          s_expected_view_gen = 0;
          s_view_loading = s_view_error = false;
          chart_manager_show_live();
          extern objects_t objects;
          if (objects.chart_temp_humidity) {
            chart_manager_update_chart(objects.chart_temp_humidity);
            ESP_LOGI(TAG, "Chart showing live (%d points)",
                     chart_manager_get_point_count());
          } else {
            ESP_LOGE(TAG, "Chart object not available");
          }
          return;
        }
        char active_name[CHART_REQUEST_NAME_MAX];
        log_period_active_name(active_name, sizeof(active_name));
        if (log_period_is_active() && active_name[0] != '\0' &&
            strcmp(filename, active_name) == 0) {
          s_expected_view_gen = 0;
          s_view_loading = s_view_error = false;
          chart_manager_show_live();
          extern objects_t objects;
          if (objects.chart_temp_humidity) {
            chart_manager_update_chart(objects.chart_temp_humidity);
            ESP_LOGI(TAG, "Chart showing live: %s (%d points)", filename,
                     chart_manager_get_point_count());
          } else {
            ESP_LOGE(TAG, "Chart object not available");
          }
          return;
        }
        if (chart_manager_view_matches(filename)) {
          s_view_loading = s_view_error = false;
          ESP_LOGI(TAG, "Selection unchanged, keeping displayed %s", filename);
          return;
        }
        // Saved selection: request a background full-file scan. The worker
        // stages the result (points/limits/period/filename/generation) and
        // the UI poll publishes it under the LVGL lock; live recording
        // data is never touched by this path. The request owns its filename
        // copy in the bounded queue; no shared-buffer reuse.
        uint32_t gen = chart_manager_request_saved_load(filename);
        if (gen == 0) {
          s_view_loading = false;
          s_view_error = true;
          ESP_LOGE(TAG, "Saved-load request refused for: %s", filename);
        } else {
          s_expected_view_gen = gen;
          s_view_loading = true;
          s_view_error = false;
          ensure_chart_worker();
          if (s_chart_worker && s_req_queue) {
            chart_request_t req;
            req.gen = gen;
            snprintf(req.filename, sizeof(req.filename), "%s", filename);
            req.req_us = esp_timer_get_time();
            // Latest wins, non-blocking: on full, drop the oldest queued
            // (already stale) request and keep the newest.
            if (xQueueSend(s_req_queue, &req, 0) != pdTRUE) {
              chart_request_t drop;
              if (xQueueReceive(s_req_queue, &drop, 0) == pdTRUE) {
                ESP_LOGW(TAG, "Request queue full: dropped gen=%lu for gen=%lu",
                         (unsigned long)drop.gen, (unsigned long)req.gen);
              }
              if (xQueueSend(s_req_queue, &req, 0) != pdTRUE) {
                ESP_LOGE(TAG, "Request queue unavailable for gen=%lu",
                         (unsigned long)req.gen);
                chart_manager_invalidate_pending();
                s_view_loading = false;
                s_view_error = true;
              }
            }
          } else {
            ESP_LOGE(TAG, "No chart worker; selection keeps old chart");
            chart_manager_invalidate_pending();
            s_view_loading = false;
            s_view_error = true;
          }
        }
      } else {
        ESP_LOGW(TAG, "No valid filename selected");
      }
    } else {
      ESP_LOGW(TAG, "Invalid index or array");
    }
  } else {
    ESP_LOGW(TAG, "No files available or invalid index");
  }
}

int chillog_nav_list_size(void) {
  eez::Value log_files_list =
      eez::flow::getGlobalVariable(FLOW_GLOBAL_VARIABLE_LOG_FILES_LIST);
  if (!log_files_list.isArray())
    return 0;
  eez::ArrayValue *array = log_files_list.getArray();
  if (!array)
    return 0;
  return (int)array->arraySize;
}

bool chillog_nav_entry_at(int index, char *out, size_t out_n) {
  if (!out || out_n == 0)
    return false;
  out[0] = '\0';
  eez::Value log_files_list =
      eez::flow::getGlobalVariable(FLOW_GLOBAL_VARIABLE_LOG_FILES_LIST);
  if (!log_files_list.isArray() || index < 0)
    return false;
  eez::ArrayValue *array = log_files_list.getArray();
  if (!array || index >= (int)array->arraySize)
    return false;
  const char *name = array->values[index].getString();
  if (!name || name[0] == '\0')
    return false;
  snprintf(out, out_n, "%s", name);
  return true;
}
