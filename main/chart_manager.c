#include "chart_manager.h"
#include "live_feed.h"
#include "esp_attr.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "theme_manager.h"
#include "log_period.h"
#include "storage_logic.h"
#include "app_format.h"
#include "ui/vars.h"
/* Host CSV fixtures link without the format TU: weak default (never busy).
 * Target links the real shared owner (strong), which overrides this. */
__attribute__((weak)) bool app_format_is_busy(void) { return false; }
/* Weak lease defaults for host fixtures linking chart_manager.c without the
 * format owner: never busy, acquire always succeeds. Target links the real
 * shared owner (strong symbols), which the drain actually observes. */
__attribute__((weak)) bool app_format_reader_enter(void) { return true; }
__attribute__((weak)) void app_format_reader_exit(void) {}
#include <ctype.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// WF04-UI01: production rendering (all series + thresholds). Enter/exit timing
// logs are kept: they are rare (file switch / logged sample) and proved the
// 24 ms rebuild vs. the redraw-path OOM hang.

static const char *TAG = "chart_manager";

// WF12 validity bounds: sensor range, applied per channel. A reading outside
// its channel range is invalid data, never a zero.
#define CHART_TEMP_MIN_C (-40.0f)
#define CHART_TEMP_MAX_C (125.0f)
#define CHART_HUMID_MIN (0.0f)
#define CHART_HUMID_MAX (100.0f)
#define CHART_CSV_LINE_MAX 512
#define CHART_REQUEST_NAME_MAX 128
// WF12 overview budget: 124 buckets x up to 4 extremum rows + forced first /
// last rows = at most 498 plotted points, inside MAX_CHART_POINTS.
#define CHART_OVERVIEW_BUCKETS 124

// Recorded limits travel through staging raw and are written to the UI
// variables only on the LVGL task (chart_manager_apply_staged / load_csv).
// The scan core itself never mutates UI state.
typedef struct {
  bool has_thresholds;
  bool temp_enable, humid_enable;
  bool has_temp_upper, has_temp_lower, has_humid_upper, has_humid_lower;
  float temp_upper, temp_lower, humid_upper, humid_lower;
} chart_threshold_stage_t;

static EXT_RAM_BSS_ATTR chart_data_t g_chart_data;
// WF12 staging lives in PSRAM next to the live chart data (same placement
// policy): at most one more 500-point block, never the whole recording.
// WF13: double staging — worker scans into s_scan_* (not shared), then
// publishes into s_stage_* under s_chart_mutex; the UI consumes s_stage_*
// under the same mutex. No file-size-proportional allocation, no per-selection
// allocation, both buffers PSRAM-resident.
static EXT_RAM_BSS_ATTR chart_data_t s_stage_data;
static EXT_RAM_BSS_ATTR chart_data_t s_scan_data;
// WF15 live/history ownership: the active recording's rolling ring lives in
// the shared live feed (main/live_feed.c) so the TFT chart and the website
// follow the same bounded PSRAM block. New samples always land there first
// (via live_feed_append below); the displayed view (g_chart_data) receives
// them only while it shows live. Same bounded policy: one more 500-point
// block, never the whole recording, no per-selection growth.
// WF28: the shared live feed owns the rolling points now; this scratch
// converts one wholesale catch-up copy into chart rows. Same bounded
// PSRAM budget as the removed s_live_data block (net zero growth).
static EXT_RAM_BSS_ATTR live_feed_point_t s_feed_scratch[LIVE_FEED_POINTS];
// WF15 viewed-file limits: published per selection into this snapshot and
// read by the overlay/axis for history views. The settings variables are
// never written by browsing; they stay the intentional-edit source used for
// new-sample alert evaluation and new-session headers.
static chart_threshold_stage_t s_view_thr;
static char s_view_filename[CHART_REQUEST_NAME_MAX];
static SemaphoreHandle_t s_chart_mutex = NULL;
static int g_current_scroll_position = 0;
// Generation protocol: every new saved-load request invalidates earlier
// ones. The worker snapshots its generation and drops its result on any
// mismatch; the LVGL apply step re-checks before touching the chart.
// A volatile generation alone is not synchronization: s_chart_mutex guards
// request/staging/valid flags. Long scans never hold the mutex.
static volatile uint32_t s_load_generation = 0;
static uint32_t s_staged_generation = 0;
static bool s_staged_valid = false;
static bool s_is_overview = false;
static int s_source_rows = 0;
static bool s_stage_overview = false;
static int s_stage_rows = 0;
static chart_threshold_stage_t s_stage_thr;
static log_period_snapshot_t s_stage_period;
static char s_stage_filename[CHART_REQUEST_NAME_MAX];
static int64_t s_stage_request_us = 0;
static chart_threshold_stage_t s_scan_thr;
static log_period_snapshot_t s_scan_period;
// Data-origin ownership (WF14): clear()/add_point() mean the chart shows the
// live rolling buffer; apply_staged()/load_csv mean it shows a saved file.
// The range follows the data origin, not the logging switch, so selecting a
// file mid-recording still gets saved min/max+padding (new live samples flip
// it back to live on the next add).
static bool s_showing_live = false;
// WF16 live-hold state for the unified temperature axis: while showing
// live, the previous range is held while a new candidate fits inside it
// within 1° (same unit). Saved publishes re-anchor (see publish sites).
static int32_t s_hold_lo_d = 0, s_hold_hi_d = 0;
static bool s_hold_have_range = false;
static bool s_hold_range_celsius = true;
static int s_scan_rows = 0;
static bool s_scan_overview = false;
static char s_request_file[CHART_REQUEST_NAME_MAX];
static int64_t s_request_us = 0;

static void chart_lock_blocking(void) {
  if (!s_chart_mutex)
    s_chart_mutex = xSemaphoreCreateMutex();
  if (s_chart_mutex)
    xSemaphoreTake(s_chart_mutex, portMAX_DELAY);
}

static bool chart_lock_try(void) {
  if (!s_chart_mutex)
    s_chart_mutex = xSemaphoreCreateMutex();
  if (!s_chart_mutex)
    return false;
  return xSemaphoreTake(s_chart_mutex, 0) == pdTRUE;
}

static void chart_unlock(void) {
  if (s_chart_mutex)
    xSemaphoreGive(s_chart_mutex);
}

esp_err_t chart_manager_init(void) {
  memset(&g_chart_data, 0, sizeof(g_chart_data));
  live_feed_reset();
  memset(&s_view_thr, 0, sizeof(s_view_thr));
  memset(s_view_filename, 0, sizeof(s_view_filename));
  memset(&s_stage_data, 0, sizeof(s_stage_data));
  memset(&s_scan_data, 0, sizeof(s_scan_data));
  memset(&s_stage_thr, 0, sizeof(s_stage_thr));
  memset(&s_scan_thr, 0, sizeof(s_scan_thr));
  memset(&s_stage_period, 0, sizeof(s_stage_period));
  memset(&s_scan_period, 0, sizeof(s_scan_period));
  memset(s_request_file, 0, sizeof(s_request_file));
  memset(s_stage_filename, 0, sizeof(s_stage_filename));
  g_current_scroll_position = 0;
  s_load_generation = 0;
  s_staged_generation = 0;
  s_staged_valid = false;
  s_is_overview = false;
  s_source_rows = 0;
  s_stage_overview = false;
  s_stage_rows = 0;
  s_scan_rows = 0;
  s_scan_overview = false;
  s_showing_live = false;
  s_request_us = 0;
  s_stage_request_us = 0;
  if (!s_chart_mutex)
    s_chart_mutex = xSemaphoreCreateMutex();
  ESP_LOGI(TAG, "Chart manager initialized");
  return ESP_OK;
}

static char *trim_whitespace(char *str) {
  char *end;

  // Trim leading space
  while (isspace((unsigned char)*str))
    str++;

  if (*str == 0) // All spaces?
    return str;

  // Trim trailing space
  end = str + strlen(str) - 1;
  while (end > str && isspace((unsigned char)*end))
    end--;

  // Write new null terminator character
  end[1] = '\0';

  return str;
}

static bool parse_channel_value(char *field, float min_v, float max_v,
                                float *out) {
  char *t = trim_whitespace(field);
  if (*t == '\0')
    return false; // missing field stays invalid, never zero
  char *end = NULL;
  float v = strtof(t, &end);
  if (end == t || *end != '\0')
    return false; // malformed
  if (!isfinite(v))
    return false; // strtof accepts nan/inf spellings; readings never are
  if (v < min_v || v > max_v)
    return false; // out of range stays invalid, never zero
  *out = v;
  return true;
}

static void parse_threshold_into_stage(char *line, chart_threshold_stage_t *st) {
  // `line` starts with '#' and is not a chillog. metadata comment.
  // strtok is safe for limits: empty segments carry no key=value pair, so
  // collapsing them cannot shift keys. An empty or malformed value leaves
  // the key missing instead of enabling a fabricated zero limit.
  char *body = line;
  while (*body == '#' || isspace((unsigned char)*body))
    ++body;
  char *token = strtok(body, ",");
  while (token) {
    token = trim_whitespace(token);
    char *equals = strchr(token, '=');
    if (equals) {
      *equals = '\0';
      char *key = trim_whitespace(token);
      float v = 0.0f;
      bool ok = parse_channel_value(equals + 1, -1e30f, 1e30f, &v);
      // No range check here: recorded limits outside the TFT axis are kept
      // and skipped at draw time (never clamped), as before.
      if (ok && strcmp(key, "temp_upper") == 0) {
        st->temp_upper = v;
        st->has_temp_upper = true;
        st->temp_enable = true;
      } else if (ok && strcmp(key, "temp_lower") == 0) {
        st->temp_lower = v;
        st->has_temp_lower = true;
        st->temp_enable = true;
      } else if (ok && strcmp(key, "humid_upper") == 0) {
        st->humid_upper = v;
        st->has_humid_upper = true;
        st->humid_enable = true;
      } else if (ok && strcmp(key, "humid_lower") == 0) {
        st->humid_lower = v;
        st->has_humid_lower = true;
        st->humid_enable = true;
      }
    }
    token = strtok(NULL, ",");
  }
  st->has_thresholds = true;
}

static void store_view_thresholds(const chart_threshold_stage_t *st) {
  // WF15: a published selection's recorded limits land in the view snapshot
  // only. The settings variables keep their intentional values: browsing a
  // file never rewrites them and never changes new-sample alert evaluation.
  // (Before WF15 this wrote the viewed file's limits into the settings vars.)
  if (st)
    s_view_thr = *st;
  else
    memset(&s_view_thr, 0, sizeof(s_view_thr));
}

// One authoritative read for what the overlay and axis draw: live settings
// while the view shows live, the viewed file's recorded limits otherwise.
// Historical views therefore show their recorded limits without touching
// active/future recording settings. Missing values read 0 with enable false.
void chart_manager_view_thresholds(bool *temp_en, float *temp_upper,
                                   float *temp_lower, bool *humid_en,
                                   float *humid_upper, float *humid_lower) {
  bool te = false, he = false;
  float tu = 0.0f, tl = 0.0f, hu = 0.0f, hl = 0.0f;
  if (s_showing_live) {
    te = get_var_temp_threshold_enabled();
    he = get_var_humidity_threshold_enabled();
    tu = get_var_temp_upper_threshold();
    tl = get_var_temp_lower_threshold();
    hu = get_var_humidity_upper_threshold();
    hl = get_var_humidity_lower_threshold();
  } else if (g_chart_data.has_thresholds) {
    te = s_view_thr.temp_enable && s_view_thr.has_temp_upper &&
         s_view_thr.has_temp_lower;
    he = s_view_thr.humid_enable && s_view_thr.has_humid_upper &&
         s_view_thr.has_humid_lower;
    tu = s_view_thr.temp_upper;
    tl = s_view_thr.temp_lower;
    hu = s_view_thr.humid_upper;
    hl = s_view_thr.humid_lower;
  }
  if (temp_en)
    *temp_en = te;
  if (temp_upper)
    *temp_upper = tu;
  if (temp_lower)
    *temp_lower = tl;
  if (humid_en)
    *humid_en = he;
  if (humid_upper)
    *humid_upper = hu;
  if (humid_lower)
    *humid_lower = hl;
}

typedef enum {
  LINE_EMPTY,
  LINE_META,
  LINE_LIMITS,
  LINE_HEADER,
  LINE_DATA,
} line_kind_t;

static line_kind_t classify_csv_line(char *line, bool *header_seen) {
  if (line[0] == '\0')
    return LINE_EMPTY;
  if (line[0] == '#') {
    if (!strncmp(line, "# chillog.", 10))
      return LINE_META;
    return LINE_LIMITS;
  }
  if (!*header_seen) {
    *header_seen = true;
    return LINE_HEADER;
  }
  return LINE_DATA;
}

// Position-preserving split into exactly 5 columns; further columns are
// ignored (alert-contract compatibility), missing trailing columns read as
// empty. Unlike strtok, an empty field keeps its column: `ts,,53,,` parses
// humidity 53 with temperature missing, not shifted.
static void split_csv_fields(char *line, char *cols[5]) {
  char *p = line;
  for (int i = 0; i < 5; i++) {
    cols[i] = p;
    char *c = strchr(p, ',');
    if (!c) {
      for (int j = i + 1; j < 5; j++)
        cols[j] = p + strlen(p);
      return;
    }
    *c = '\0';
    p = c + 1;
  }
}

static esp_err_t parse_data_line(char *line, chart_data_point_t *point) {
  if (!line || !point) {
    return ESP_ERR_INVALID_ARG;
  }
  if (line[0] == '\0') {
    return ESP_ERR_INVALID_ARG;
  }

  // Validity flags start false: every channel is invalid until strictly
  // parsed. memset also zeroes the stored floats, which are never read
  // while their flag is false (display maps them to POINT_NONE first).
  memset(point, 0, sizeof(chart_data_point_t));

  char *cols[5];
  split_csv_fields(line, cols);

  char *ts = trim_whitespace(cols[0]);
  if (*ts == '\0') {
    // A row without a timestamp cannot be placed; skipped, never zeroed.
    ESP_LOGW(TAG, "Data line without timestamp skipped");
    return ESP_ERR_INVALID_ARG;
  }
  strncpy(point->timestamp, ts, sizeof(point->timestamp) - 1);

  float v = 0.0f;
  if (parse_channel_value(cols[1], CHART_TEMP_MIN_C, CHART_TEMP_MAX_C, &v)) {
    point->temperature = v;
    point->temp_valid = true;
  }
  if (parse_channel_value(cols[2], CHART_HUMID_MIN, CHART_HUMID_MAX, &v)) {
    point->humidity = v;
    point->humid_valid = true;
  }
  // Alert columns ride along verbatim (may be empty); extra columns ignored.
  strncpy(point->temp_alert, trim_whitespace(cols[3]),
          sizeof(point->temp_alert) - 1);
  strncpy(point->humid_alert, trim_whitespace(cols[4]),
          sizeof(point->humid_alert) - 1);
  // A row whose timestamp survives but both channels are missing is KEPT as
  // a gap point: discarding it would join traces across the missing span.
  return ESP_OK;
}

// Single LVGL integer for one channel. Invalid (missing, malformed,
// non-finite, out-of-range) maps to LV_CHART_POINT_NONE, which the chart
// draws as a trace break. Valid values — including genuine zero — scale by
// 10 after the display-unit conversion. No NaN/Infinity is ever cast.
int32_t chart_manager_display_value(float value, bool valid, bool is_temp) {
  if (!valid || !isfinite(value))
    return LV_CHART_POINT_NONE;
  float d = is_temp ? convert_temperature_for_display(value) : value;
  if (!isfinite(d))
    return LV_CHART_POINT_NONE;
  double scaled = (double)d * 10.0;
  if (scaled > 2147483640.0 || scaled < -2147483640.0)
    return LV_CHART_POINT_NONE;
  return (int32_t)scaled;
}

typedef struct {
  FILE *f;
  uint32_t gen; // 0 disables cancellation checks (synchronous path)
} scan_ctx_t;

static bool scan_cancelled(const scan_ctx_t *ctx) {
  return ctx->gen != 0 && ctx->gen != s_load_generation;
}

// Pass 1: count data rows with the exact classifier pass 2 uses, so bucket
// boundaries agree with what pass 2 emits. Bounded memory: one line buffer.
static esp_err_t count_data_rows(FILE *f, long *out_n) {
  char line[CHART_CSV_LINE_MAX];
  bool header_seen = false;
  long n = 0;
  while (fgets(line, sizeof(line), f)) {
    line[strcspn(line, "\r\n")] = 0;
    if (classify_csv_line(line, &header_seen) == LINE_DATA)
      n++;
  }
  if (ferror(f))
    return ESP_FAIL;
  *out_n = n;
  return ESP_OK;
}

static bool stage_emit(chart_data_t *out, long row,
                       const chart_data_point_t *pt, long *last_row) {
  if (out->point_count >= MAX_CHART_POINTS)
    return false;
  if (out->point_count > 0 && *last_row == row)
    return true; // endpoint already covered by an extremum row
  out->points[out->point_count++] = *pt;
  *last_row = row;
  return true;
}

// Pass 2 for short recordings: every data row becomes a plotted point,
// including gap rows, so detail and gaps survive exactly.
static esp_err_t fill_full(scan_ctx_t *ctx, chart_data_t *out,
                           chart_threshold_stage_t *thr, long *rows_out) {
  char line[CHART_CSV_LINE_MAX];
  bool header_seen = false;
  long row = 0;
  while (fgets(line, sizeof(line), ctx->f)) {
    line[strcspn(line, "\r\n")] = 0;
    line_kind_t kind = classify_csv_line(line, &header_seen);
    if (kind == LINE_LIMITS) {
      parse_threshold_into_stage(line, thr);
      continue;
    }
    if (kind != LINE_DATA)
      continue;
    if (scan_cancelled(ctx))
      return ESP_ERR_INVALID_STATE;
    chart_data_point_t pt;
    if (parse_data_line(line, &pt) == ESP_OK) {
      if (out->point_count >= MAX_CHART_POINTS) {
        ESP_LOGW(TAG, "Full load hit the point cap; stopping");
        break;
      }
      out->points[out->point_count++] = pt;
    } else {
      ESP_LOGW(TAG, "Skipping unplaceable data row %ld", row);
    }
    row++;
  }
  if (ferror(ctx->f))
    return ESP_FAIL;
  *rows_out = row;
  return ESP_OK;
}

// One live bucket: the extremum rows seen so far, with the other channel's
// value at the same row (possibly invalid) so each emitted point is a real
// recorded row, never a mix assembled from different rows.
typedef struct {
  bool have_first;
  char first_ts[32];
  bool tmin_set, tmax_set, hmin_set, hmax_set;
  float tmin_v, tmax_v, hmin_v, hmax_v;
  float tmin_h, tmax_h, hmin_t, hmax_t;
  bool tmin_hv, tmax_hv, hmin_tv, hmax_tv;
  long tmin_row, tmax_row, hmin_row, hmax_row;
  char tmin_ts[32], tmax_ts[32], hmin_ts[32], hmax_ts[32];
} bucket_acc_t;

static void bucket_absorb(bucket_acc_t *b, long row,
                          const chart_data_point_t *pt) {
  if (!b->have_first) {
    b->have_first = true;
    snprintf(b->first_ts, sizeof(b->first_ts), "%s", pt->timestamp);
  }
  // Strict inequalities keep the FIRST occurrence of an extremum: stable and
  // chronological within the bucket.
  if (pt->temp_valid) {
    if (!b->tmin_set || pt->temperature < b->tmin_v) {
      b->tmin_set = true;
      b->tmin_v = pt->temperature;
      b->tmin_row = row;
      b->tmin_h = pt->humidity;
      b->tmin_hv = pt->humid_valid;
      snprintf(b->tmin_ts, sizeof(b->tmin_ts), "%s", pt->timestamp);
    }
    if (!b->tmax_set || pt->temperature > b->tmax_v) {
      b->tmax_set = true;
      b->tmax_v = pt->temperature;
      b->tmax_row = row;
      b->tmax_h = pt->humidity;
      b->tmax_hv = pt->humid_valid;
      snprintf(b->tmax_ts, sizeof(b->tmax_ts), "%s", pt->timestamp);
    }
  }
  if (pt->humid_valid) {
    if (!b->hmin_set || pt->humidity < b->hmin_v) {
      b->hmin_set = true;
      b->hmin_v = pt->humidity;
      b->hmin_row = row;
      b->hmin_t = pt->temperature;
      b->hmin_tv = pt->temp_valid;
      snprintf(b->hmin_ts, sizeof(b->hmin_ts), "%s", pt->timestamp);
    }
    if (!b->hmax_set || pt->humidity > b->hmax_v) {
      b->hmax_set = true;
      b->hmax_v = pt->humidity;
      b->hmax_row = row;
      b->hmax_t = pt->temperature;
      b->hmax_tv = pt->temp_valid;
      snprintf(b->hmax_ts, sizeof(b->hmax_ts), "%s", pt->timestamp);
    }
  }
}

typedef struct {
  long row;
  chart_data_point_t pt;
} bucket_cand_t;

static esp_err_t bucket_flush(bucket_acc_t *b, chart_data_t *out,
                              long *last_row) {
  bucket_cand_t cands[4];
  int n = 0;
  if (b->tmin_set) {
    chart_data_point_t pt;
    memset(&pt, 0, sizeof(pt));
    snprintf(pt.timestamp, sizeof(pt.timestamp), "%s", b->tmin_ts);
    pt.temperature = b->tmin_v;
    pt.temp_valid = true;
    pt.humidity = b->tmin_h;
    pt.humid_valid = b->tmin_hv;
    cands[n].row = b->tmin_row;
    cands[n].pt = pt;
    n++;
  }
  if (b->tmax_set) {
    chart_data_point_t pt;
    memset(&pt, 0, sizeof(pt));
    snprintf(pt.timestamp, sizeof(pt.timestamp), "%s", b->tmax_ts);
    pt.temperature = b->tmax_v;
    pt.temp_valid = true;
    pt.humidity = b->tmax_h;
    pt.humid_valid = b->tmax_hv;
    cands[n].row = b->tmax_row;
    cands[n].pt = pt;
    n++;
  }
  if (b->hmin_set) {
    chart_data_point_t pt;
    memset(&pt, 0, sizeof(pt));
    snprintf(pt.timestamp, sizeof(pt.timestamp), "%s", b->hmin_ts);
    pt.temperature = b->hmin_t;
    pt.temp_valid = b->hmin_tv;
    pt.humidity = b->hmin_v;
    pt.humid_valid = true;
    cands[n].row = b->hmin_row;
    cands[n].pt = pt;
    n++;
  }
  if (b->hmax_set) {
    chart_data_point_t pt;
    memset(&pt, 0, sizeof(pt));
    snprintf(pt.timestamp, sizeof(pt.timestamp), "%s", b->hmax_ts);
    pt.temperature = b->hmax_t;
    pt.temp_valid = b->hmax_tv;
    pt.humidity = b->hmax_v;
    pt.humid_valid = true;
    cands[n].row = b->hmax_row;
    cands[n].pt = pt;
    n++;
  }
  if (n == 0) {
    if (!b->have_first)
      return ESP_OK; // empty bucket: no rows at all (cannot happen per math)
    // Whole bucket is missing data: preserve the gap conservatively with one
    // invalid point instead of joining traces across it. Sub-bucket gaps
    // absorbed elsewhere are the documented lossy part of the overview.
    chart_data_point_t gap;
    memset(&gap, 0, sizeof(gap));
    snprintf(gap.timestamp, sizeof(gap.timestamp), "%s", b->first_ts);
    if (!stage_emit(out, -1, &gap, last_row))
      return ESP_FAIL;
    return ESP_OK;
  }
  // Chronological order within the bucket (insertion sort, n <= 4).
  for (int i = 1; i < n; i++) {
    bucket_cand_t key = cands[i];
    int j = i - 1;
    while (j >= 0 && cands[j].row > key.row) {
      cands[j + 1] = cands[j];
      j--;
    }
    cands[j + 1] = key;
  }
  for (int i = 0; i < n; i++) {
    if (!stage_emit(out, cands[i].row, &cands[i].pt, last_row))
      return ESP_FAIL;
  }
  return ESP_OK;
}

// Pass 2 for long recordings: time-bucket extrema overview. Buckets split
// the data rows into equal sample-count shares; the log interval is fixed
// per session, so shares are ~equal time and equal x-spacing stays honest.
// At most 4 real extremum rows per bucket plus the forced first/last rows.
static esp_err_t fill_overview(scan_ctx_t *ctx, long total, chart_data_t *out,
                               chart_threshold_stage_t *thr, long *rows_out) {
  char line[CHART_CSV_LINE_MAX];
  bool header_seen = false;
  long row = 0;
  long bucket_idx = -1;
  long last_emitted = -2;
  bucket_acc_t acc;
  memset(&acc, 0, sizeof(acc));
  chart_data_point_t endpoint_first;
  memset(&endpoint_first, 0, sizeof(endpoint_first));
  bool have_endpoint_last = false;
  chart_data_point_t endpoint_last;
  memset(&endpoint_last, 0, sizeof(endpoint_last));
  long endpoint_last_row = -1;

  while (fgets(line, sizeof(line), ctx->f)) {
    line[strcspn(line, "\r\n")] = 0;
    line_kind_t kind = classify_csv_line(line, &header_seen);
    if (kind == LINE_LIMITS) {
      parse_threshold_into_stage(line, thr);
      continue;
    }
    if (kind != LINE_DATA)
      continue;
    if (scan_cancelled(ctx))
      return ESP_ERR_INVALID_STATE;
    long b = row * CHART_OVERVIEW_BUCKETS / total;
    if (b != bucket_idx) {
      if (bucket_idx >= 0) {
        if (bucket_flush(&acc, out, &last_emitted) != ESP_OK)
          return ESP_FAIL;
        if (out->point_count >= MAX_CHART_POINTS)
          break;
      }
      memset(&acc, 0, sizeof(acc));
      bucket_idx = b;
    }
    chart_data_point_t pt;
    if (parse_data_line(line, &pt) == ESP_OK) {
      if (row == 0) {
        // Recording beginning: emitted immediately, before any bucket
        // representatives, so it survives even when row 0 is extremal in
        // nothing. Later bucket flushes dedupe it by row.
        endpoint_first = pt;
        stage_emit(out, 0, &endpoint_first, &last_emitted);
      }
      endpoint_last = pt;
      endpoint_last_row = row;
      have_endpoint_last = true;
      bucket_absorb(&acc, row, &pt);
    } else {
      ESP_LOGW(TAG, "Skipping unplaceable data row %ld", row);
    }
    row++;
  }
  if (ferror(ctx->f))
    return ESP_FAIL;
  if (scan_cancelled(ctx))
    return ESP_ERR_INVALID_STATE;
  if (bucket_idx >= 0) {
    if (bucket_flush(&acc, out, &last_emitted) != ESP_OK)
      return ESP_FAIL;
  }
  if (have_endpoint_last) {
    // Recording end last, in chronological order.
    if (out->point_count < MAX_CHART_POINTS)
      stage_emit(out, endpoint_last_row, &endpoint_last, &last_emitted);
  }
  *rows_out = row;
  return ESP_OK;
}

static esp_err_t scan_file(scan_ctx_t *ctx, chart_data_t *out,
                           chart_threshold_stage_t *thr, int *rows_out,
                           bool *overview_out) {
  long total = 0;
  if (count_data_rows(ctx->f, &total) != ESP_OK)
    return ESP_FAIL;
  if (scan_cancelled(ctx))
    return ESP_ERR_INVALID_STATE;
  rewind(ctx->f);
  memset(out, 0, sizeof(*out));
  memset(thr, 0, sizeof(*thr));
  long rows = 0;
  esp_err_t r;
  bool overview = total > MAX_CHART_POINTS;
  if (overview)
    r = fill_overview(ctx, total, out, thr, &rows);
  else
    r = fill_full(ctx, out, thr, &rows);
  if (r != ESP_OK)
    return r;
  *rows_out = rows > INT32_MAX ? INT32_MAX : (int)rows;
  *overview_out = overview;
  return ESP_OK;
}

static esp_err_t open_log_file(const char *filename, char *path, size_t n,
                               FILE **out_f) {
  if (!filename || *filename == '\0')
    return ESP_ERR_INVALID_ARG;
  // Filenames are list identities (bare = internal flash, "sd:" = SD card);
  // the shared resolver confines SD access to the Chillog directory, so
  // identical basenames on both stores cannot retarget a selection.
  if (chillog_store_resolve(filename, path, n) != 0)
    return ESP_ERR_INVALID_ARG;
  bool held = false;
  {
    size_t qlen = strlen(CHILLOG_STORE_SD_QUAL);
    bool is_sd = (filename && !strncmp(filename, CHILLOG_STORE_SD_QUAL, qlen));
    if (is_sd) {
      /* Refuse when busy, then hold a drain lease across the whole open
       * handle lifetime: a format confirmed mid-scan waits for the drain
       * or times out instead of unmounting beneath the read. */
      if (app_format_is_busy())
        return ESP_ERR_INVALID_STATE;
      if (!app_format_reader_enter())
        return ESP_ERR_INVALID_STATE;
      held = true;
    }
  }
  FILE *f = fopen(path, "r");
  if (!f) {
    ESP_LOGE(TAG, "Failed to open file: %s", path);
    if (held)
      app_format_reader_exit();
    return ESP_ERR_NOT_FOUND;
  }
  *out_f = f;
  return ESP_OK;
}

/* Release the lease held by open_log_file for SD files. Call exactly once
 * per successful open, after the final fclose. */
static void release_log_file(const char *filename) {
  size_t qlen = strlen(CHILLOG_STORE_SD_QUAL);
  if (filename && !strncmp(filename, CHILLOG_STORE_SD_QUAL, qlen))
    app_format_reader_exit();
}

esp_err_t chart_manager_load_csv(const char *filename) {
  char filepath[256];
  FILE *file = NULL;
  if (open_log_file(filename, filepath, sizeof(filepath), &file) != ESP_OK)
    return ESP_ERR_NOT_FOUND;

  // First/tail metadata is independent of the plotted points. No rescan
  // per frame, and the existing FILE position is restored before parsing.
  log_period_select(file, filename);

  // Scan into staging; the live chart is replaced only on success, so a
  // failed load never corrupts the current view.
  memset(&s_stage_data, 0, sizeof(s_stage_data));
  chart_threshold_stage_t thr;
  memset(&thr, 0, sizeof(thr));
  int rows = 0;
  bool overview = false;
  scan_ctx_t ctx = {file, 0};
  esp_err_t r = scan_file(&ctx, &s_stage_data, &thr, &rows, &overview);
  fclose(file);
  release_log_file(filename);
  if (r != ESP_OK) {
    ESP_LOGE(TAG, "Scan failed for %s", filename);
    return r;
  }
  store_view_thresholds(&thr);
  g_chart_data = s_stage_data;
  g_chart_data.has_thresholds = thr.has_thresholds;
  s_is_overview = overview;
  s_source_rows = rows;
  s_showing_live = false;
  s_hold_have_range = false; // saved selection re-anchors its own range
  snprintf(s_view_filename, sizeof(s_view_filename), "%s", filename);

  ESP_LOGI(TAG, "Loaded %d data points from %s (%s, %d source rows)",
           g_chart_data.point_count, filename,
           overview ? "overview" : "full", rows);
  if (thr.has_thresholds) {
    ESP_LOGI(TAG, "Recorded thresholds - Temp: %.1f-%.1f, Humid: %.1f-%.1f",
             thr.temp_lower, thr.temp_upper, thr.humid_lower,
             thr.humid_upper);
  }

  return ESP_OK;
}

// WF12 saved-load ownership: request on the LVGL task, scan on the worker,
// apply back on the LVGL task. Only the matching generation may publish.
// WF13: s_chart_mutex guards request/staging; scans use s_scan_* (worker-only)
// and publish under the mutex; period metadata travels in the same staged
// result so the UI never re-opens the file. No LVGL calls on the worker.
uint32_t chart_manager_request_saved_load(const char *filename) {
  if (!filename || *filename == '\0')
    return 0;
  size_t len = strlen(filename);
  if (len >= sizeof(s_request_file))
    return 0;
  chart_lock_blocking();
  if (!s_chart_mutex) {
    chart_unlock();
    return 0; // mutex unavailable: keep current chart, refuse request
  }
  memcpy(s_request_file, filename, len + 1);
  s_request_us = esp_timer_get_time();
  s_staged_valid = false; // any earlier staged result is now stale
  uint32_t g = s_load_generation + 1;
  if (g == 0)
    g = 1; // 0 stays the invalid-generation sentinel
  s_load_generation = g;
  chart_unlock();
  return g;
}

void chart_manager_invalidate_pending(void) {
  // Recording start (via chart_manager_clear), deletion, or any transition
  // that must own the chart from here on: obsolete worker results and staged
  // data can never publish over it.
  chart_lock_blocking();
  if (!s_chart_mutex) {
    chart_unlock();
    return;
  }
  s_staged_valid = false;
  uint32_t g = s_load_generation + 1;
  if (g == 0)
    g = 1;
  s_load_generation = g;
  chart_unlock();
}

esp_err_t chart_manager_run_pending_load(uint32_t gen) {
  // Worker-task only: file I/O plus the bounded scan into worker staging.
  // No LVGL calls, no UI-variable writes, no log_period globals here: period
  // is read via the pure snapshot reader on the same open FILE.
  int64_t t0 = esp_timer_get_time();
  if (gen == 0)
    return ESP_ERR_INVALID_STATE;
  char local_file[CHART_REQUEST_NAME_MAX];
  int64_t local_req_us = 0;
  chart_lock_blocking();
  if (!s_chart_mutex) {
    chart_unlock();
    return ESP_FAIL;
  }
  if (gen != s_load_generation) {
    chart_unlock();
    return ESP_ERR_INVALID_STATE;
  }
  memcpy(local_file, s_request_file, sizeof(local_file));
  local_req_us = s_request_us;
  chart_unlock();
  char filepath[256];
  FILE *file = NULL;
  if (open_log_file(local_file, filepath, sizeof(filepath), &file) != ESP_OK)
    return ESP_ERR_NOT_FOUND;
  // Period snapshot alongside the scan on the same open file (bounded head +
  // 2 KiB tail, position restored). No globals touched.
  log_period_snapshot_t period;
  memset(&period, 0, sizeof(period));
  if (!log_period_read_snapshot(file, &period)) {
    fclose(file);
    release_log_file(local_file);
    chart_lock_blocking();
    s_staged_valid = false;
    chart_unlock();
    ESP_LOGW(TAG, "Background period snapshot failed (gen=%lu)",
             (unsigned long)gen);
    return ESP_FAIL;
  }
  memset(&s_scan_data, 0, sizeof(s_scan_data));
  memset(&s_scan_thr, 0, sizeof(s_scan_thr));
  int rows = 0;
  bool overview = false;
  scan_ctx_t ctx = {file, gen};
  esp_err_t r = scan_file(&ctx, &s_scan_data, &s_scan_thr, &rows, &overview);
  fclose(file);
  release_log_file(local_file);
  if (r != ESP_OK) {
    // Cancelled, I/O failure, or corrupt stream: staging is left invalid so
    // nothing publishes; the current chart is untouched.
    chart_lock_blocking();
    s_staged_valid = false;
    chart_unlock();
    ESP_LOGW(TAG, "Background scan dropped (gen=%lu, err=%d)",
             (unsigned long)gen, r);
    return r;
  }
  chart_lock_blocking();
  if (!s_chart_mutex) {
    chart_unlock();
    return ESP_FAIL;
  }
  if (gen != s_load_generation) {
    // A newer request landed during the scan: drop this result.
    s_staged_valid = false;
    chart_unlock();
    return ESP_ERR_INVALID_STATE;
  }
  s_stage_data = s_scan_data;
  s_stage_thr = s_scan_thr;
  s_stage_period = period;
  memcpy(s_stage_filename, local_file, sizeof(s_stage_filename));
  s_stage_rows = rows;
  s_stage_overview = overview;
  s_stage_request_us = local_req_us;
  s_staged_generation = gen;
  s_staged_valid = true;
  chart_unlock();
  int64_t scan_us = esp_timer_get_time() - t0;
  UBaseType_t hw = 0;
#if defined(configUSE_TRACE_FACILITY) || defined(INCLUDE_uxTaskGetStackHighWaterMark)
  hw = uxTaskGetStackHighWaterMark(NULL);
#endif
  ESP_LOGI(TAG,
           "Background scan done: gen=%lu rows=%d points=%d %s scan_us=%lld stack_hw=%u B",
           (unsigned long)gen, rows, s_scan_data.point_count,
           overview ? "overview" : "full", (long long)scan_us,
           // Raw high-water mark in bytes (the SDK API already returns bytes;
           // do NOT multiply). See WF22 crash handoff.
           (unsigned)hw);
  return ESP_OK;
}

esp_err_t chart_manager_apply_staged(uint32_t gen) {
  // UI-lock only: publish a worker result after re-validating ownership.
  // Non-blocking mutex take: no filesystem, no blocking wait. Points,
  // limits, period, filename and generation publish as one coherent result.
  if (gen == 0)
    return ESP_ERR_INVALID_STATE;
  if (!chart_lock_try())
    return ESP_FAIL; // worker publishing: retry on the next UI poll
  if (gen != s_load_generation || !s_staged_valid ||
      gen != s_staged_generation) {
    chart_unlock();
    return ESP_ERR_INVALID_STATE;
  }
  int64_t t0 = esp_timer_get_time();
  int64_t req_us = s_stage_request_us;
  store_view_thresholds(&s_stage_thr);
  g_chart_data = s_stage_data;
  g_chart_data.has_thresholds = s_stage_thr.has_thresholds;
  s_is_overview = s_stage_overview;
  s_source_rows = s_stage_rows;
  s_showing_live = false; // published result is a saved selection
  s_hold_have_range = false; // saved selection re-anchors its own range
  log_period_snapshot_t period = s_stage_period;
  char fname[CHART_REQUEST_NAME_MAX];
  memcpy(fname, s_stage_filename, sizeof(fname));
  snprintf(s_view_filename, sizeof(s_view_filename), "%s", fname);
  s_staged_valid = false;
  chart_unlock();
  // Period apply writes globals: caller holds the LVGL lock (UI-owned path).
  log_period_apply_snapshot(&period, fname);
  int64_t apply_us = esp_timer_get_time() - t0;
  int64_t req_pub_us = (req_us != 0) ? (esp_timer_get_time() - req_us) : -1;
  ESP_LOGI(TAG,
           "Applied staged load: gen=%lu %d points (%s, %d source rows) file=%s req_pub_us=%lld apply_us=%lld",
           (unsigned long)gen, g_chart_data.point_count,
           s_is_overview ? "overview" : "full", s_source_rows, fname,
           (long long)req_pub_us, (long long)apply_us);
  return ESP_OK;
}

// WF16 consistent temperature axis (live and saved views share one policy).
// Range = valid plotted data min/max ∪ enabled recorded thresholds, then
// padding (max(1 °C / 2 °F, 10 % of span) per side), integer-snapped —
// the per-side minimum padding doubles as the minimum span (2 °C / 4 °F).
// While showing live, hold the previous range while the
// new candidate still fits inside it within 1° (same unit), so per-sample
// jitter cannot flap the axis every tick. Publishing a saved selection
// re-anchors (see the two publish sites), so browsing keeps per-file ranges
// — and Stop causes no scale jump, because the just-finished recording
// computes the same range from the same points under the same policy.
// No valid data and no thresholds: fixed fallback from before
// (-10..50 °C / 14..122 °F). Humidity stays 0-100% with static labels.
// (Dual-axis overlap of temperature with humidity near mid-scale is inherent
// to the shared plot; both coordinates stay accurate.)
static int32_t s_temp_axis_min_d10 = -100;
static int32_t s_temp_axis_max_d10 = 500;
bool chart_manager_temp_axis_d10(int32_t *out_min_d10, int32_t *out_max_d10) {
  if (!out_min_d10 || !out_max_d10)
    return false;
  *out_min_d10 = s_temp_axis_min_d10;
  *out_max_d10 = s_temp_axis_max_d10;
  return true;
}

void chart_manager_temp_axis_labels(char *top, size_t top_n, char *bot,
                                    size_t bot_n) {
  if (!top || !top_n || !bot || !bot_n)
    return;
  bool c = get_var_temperature_unit_measurement_is_celsius();
  int32_t lo_c = s_temp_axis_min_d10 / 10, hi_c = s_temp_axis_max_d10 / 10;
  if (c) {
    snprintf(top, top_n, "%d°C", (int)hi_c);
    snprintf(bot, bot_n, "%d°C", (int)lo_c);
  } else {
    snprintf(top, top_n, "%d°F", (int)hi_c);
    snprintf(bot, bot_n, "%d°F", (int)lo_c);
  }
}

static void temp_axis_from_data(bool live, int32_t *out_min_d10,
                                int32_t *out_max_d10) {
  bool c = get_var_temperature_unit_measurement_is_celsius();
  double lo = INFINITY, hi = -INFINITY;
  for (int i = 0; i < g_chart_data.point_count; i++) {
    if (!g_chart_data.points[i].temp_valid)
      continue;
    double d = (double)convert_temperature_for_display(
        g_chart_data.points[i].temperature);
    if (!isfinite(d))
      continue;
    if (d < lo)
      lo = d;
    if (d > hi)
      hi = d;
  }
  // Enabled recorded thresholds ride the same axis the overlay maps with,
  // so visible limits are never silently dropped by a data-only range.
  // (Overlay still skips anything outside as a safety rule.) The values
  // follow the current view: live settings (which is why enabled live
  // limits participate even though chart_manager_clear zeroes the saved
  // threshold store) or the viewed file's limits.
  {
    bool vt_en = false, vh_en = false;
    float vt_up = 0.0f, vt_lo = 0.0f, vh_up = 0.0f, vh_lo = 0.0f;
    chart_manager_view_thresholds(&vt_en, &vt_up, &vt_lo, &vh_en, &vh_up,
                                  &vh_lo);
    (void)vh_en;
    (void)vh_up;
    (void)vh_lo;
    if (vt_en) {
      double up = (double)convert_temperature_for_display(vt_up);
      double dn = (double)convert_temperature_for_display(vt_lo);
      if (isfinite(up)) {
        if (up < lo)
          lo = up;
        if (up > hi)
          hi = up;
      }
      if (isfinite(dn)) {
        if (dn < lo)
          lo = dn;
        if (dn > hi)
          hi = dn;
      }
    }
  }
  // One policy for live and saved views: data ∪ enabled thresholds, minimum
  // span, padding, integer snap, then hold the previous range while the new
  // candidate still fits inside it within 1° (same unit). No current-±10
  // forcing, so Stop recomputes the same range from the same points instead
  // of jumping 13–34 °C → 22–25 °C.
  if (!isfinite(lo) || !isfinite(hi)) {
    if (c) {
      *out_min_d10 = -100;
      *out_max_d10 = 500;
    } else {
      *out_min_d10 = 140;
      *out_max_d10 = 1220;
    }
    return;
  }
  double span = hi - lo;
  double min_pad = c ? 1.0 : 2.0;
  double pad = span * 0.1;
  if (pad < min_pad)
    pad = min_pad;
  // Minimum span (2 °C / 4 °F) falls out of the per-side minimum padding,
  // so hundredth-degree drift never collapses the axis.
  lo -= pad;
  hi += pad;
  // Stable adjustments: snap out to integer degrees; while showing live,
  // hold the previous range while the new one still fits inside it within
  // 1° (same unit). The held range always covers the new data+limits, so
  // coordinates stay accurate while per-sample jitter cannot flap the axis.
  int32_t nlo = (int32_t)floor(lo), nhi = (int32_t)ceil(hi);
  if (live && s_hold_have_range && c == s_hold_range_celsius &&
      nlo >= s_hold_lo_d - 1 && nhi <= s_hold_hi_d + 1) {
    *out_min_d10 = s_hold_lo_d * 10;
    *out_max_d10 = s_hold_hi_d * 10;
    return;
  }
  s_hold_lo_d = nlo;
  s_hold_hi_d = nhi;
  s_hold_have_range = true;
  s_hold_range_celsius = c;
  *out_min_d10 = nlo * 10;
  *out_max_d10 = nhi * 10;
}

bool chart_manager_is_overview(void) { return s_is_overview; }

int chart_manager_get_source_rows(void) { return s_source_rows; }

// WF04-UI01: threshold overlay drawn after the chart (registered once per
// chart rebuild in chart_manager_update_chart). Four full-length threshold
// series cost ~20 KB transient LVGL heap each per redraw and OOM the 64 KB
// pool (the silent assert spin that froze the UI); four 2-point lines render
// identically with ~zero heap. Values follow the current view (live settings
// or the viewed file's recorded limits), so unit changes apply without a
// rebuild and each new selection draws its own recorded limits.
static void chart_threshold_draw_cb(lv_event_t *e) {
  if (lv_event_get_code(e) != LV_EVENT_DRAW_POST_END)
    return;
  // WF16: participation follows the view's enabled limits (live settings or
  // the viewed file's recorded pair), not the saved-threshold store that
  // chart_manager_clear zeroes at every Start. Gating on has_thresholds
  // silently dropped all live overlays; the per-view check below draws
  // exactly when limits are enabled and skips otherwise.
  if (g_chart_data.point_count == 0)
    return;
  bool want_temp = false, want_humid = false;
  float temp_upper = 0.0f, temp_lower = 0.0f, humid_upper = 0.0f,
        humid_lower = 0.0f;
  chart_manager_view_thresholds(&want_temp, &temp_upper, &temp_lower,
                                &want_humid, &humid_upper, &humid_lower);
  if (!want_temp && !want_humid)
    return;
  lv_obj_t *chart_obj = lv_event_get_target(e);
  lv_layer_t *layer = lv_event_get_layer(e);
  if (!chart_obj || !layer)
    return;

  lv_area_t coords;
  lv_obj_get_coords(chart_obj, &coords);
  int32_t border = lv_obj_get_style_border_width(chart_obj, LV_PART_MAIN);
  int32_t pad_left = lv_obj_get_style_pad_left(chart_obj, LV_PART_MAIN) + border;
  int32_t pad_top = lv_obj_get_style_pad_top(chart_obj, LV_PART_MAIN) + border;
  int32_t w = lv_obj_get_content_width(chart_obj);
  int32_t h = lv_obj_get_content_height(chart_obj);
  int32_t x_ofs = coords.x1 + pad_left;
  int32_t y_ofs = coords.y1 + pad_top - lv_obj_get_scroll_top(chart_obj);

  lv_draw_line_dsc_t dsc;
  lv_draw_line_dsc_init(&dsc);
  dsc.base.layer = layer;
  lv_obj_init_draw_line_dsc(chart_obj, LV_PART_ITEMS, &dsc);
  dsc.points = NULL;
  dsc.width = 2;
  // Limits stay visually subordinate to the solid measurement traces:
  // 6 px dash / 4 px gap in the corresponding colour. Set after the style
  // init above, which would otherwise reset the pattern to solid.
  dsc.dash_width = 6;
  dsc.dash_gap = 4;

  if (want_temp) {
    // Same axis the plot uses (dynamic live/saved range, synchronized in
    // update_chart); out-of-range limits still skipped, never clamped.
    int32_t min_v = s_temp_axis_min_d10, max_v = s_temp_axis_max_d10;
    dsc.color = theme_temp();
    float upper = convert_temperature_for_display(temp_upper);
    float lower = convert_temperature_for_display(temp_lower);
    int32_t vs[2] = {(int32_t)(upper * 10), (int32_t)(lower * 10)};
    for (int k = 0; k < 2; k++) {
      // Out-of-range limits are skipped, never drawn across the header and
      // never clamped to a misleading visible value.
      if (vs[k] < min_v || vs[k] > max_v)
        continue;
      int32_t y = lv_map(vs[k], min_v, max_v, y_ofs + h, y_ofs);
      dsc.p1.x = x_ofs;
      dsc.p1.y = y;
      dsc.p2.x = x_ofs + w;
      dsc.p2.y = y;
      lv_draw_line(layer, &dsc);
    }
  }
  if (want_humid) {
    dsc.color = theme_humid();
    int32_t vs[2] = {(int32_t)(humid_upper * 10),
                     (int32_t)(humid_lower * 10)};
    for (int k = 0; k < 2; k++) {
      // Same out-of-range rule as temperature: skip, never clamp.
      if (vs[k] < 0 || vs[k] > 1000)
        continue;
      int32_t y = lv_map(vs[k], 0, 1000, y_ofs + h, y_ofs);
      dsc.p1.x = x_ofs;
      dsc.p1.y = y;
      dsc.p2.x = x_ofs + w;
      dsc.p2.y = y;
      lv_draw_line(layer, &dsc);
    }
  }
}

esp_err_t chart_manager_update_chart(lv_obj_t *chart_obj) {
  if (!chart_obj) {
    return ESP_ERR_INVALID_ARG;
  }

  int64_t t0 = esp_timer_get_time();
  int series_total = 0;
  ESP_LOGI(TAG, "chart_update enter: points=%d thresholds=%d",
           g_chart_data.point_count, (int)g_chart_data.has_thresholds);

  lv_chart_set_type(chart_obj, LV_CHART_TYPE_LINE);
  lv_chart_set_point_count(chart_obj, g_chart_data.point_count);

  // Clear existing series (safe iteration)
  lv_chart_series_t *ser = lv_chart_get_series_next(chart_obj, NULL);
  while (ser) {
    lv_chart_series_t *next = lv_chart_get_series_next(chart_obj, ser);
    lv_chart_remove_series(chart_obj, ser);
    ser = next;
  }

  // Style background and grid (Precision theme tokens; geometry comes from
  // the repositioned chart object, overlay math stays content-derived).
  lv_obj_set_style_bg_color(chart_obj, theme_panel(), LV_PART_MAIN);
  lv_obj_set_style_border_color(chart_obj, theme_line(), LV_PART_MAIN);
  lv_obj_set_style_border_width(chart_obj, 1, LV_PART_MAIN);
  lv_obj_set_style_pad_all(chart_obj, 8, LV_PART_MAIN);
  lv_obj_set_style_radius(chart_obj, 6, LV_PART_MAIN);
  lv_obj_set_style_line_color(chart_obj, theme_line(), LV_PART_MAIN);
  lv_obj_set_style_line_width(chart_obj, 1, LV_PART_MAIN);
  // Note: LVGL 9.6 lv_chart draws division lines only (no tick text in this
  // version), so grid color above is the only axis styling needed.

  // Axis divisions
  lv_chart_set_div_line_count(chart_obj, 6, 6);

  // Series style
  lv_obj_set_style_line_width(chart_obj, 2, LV_PART_ITEMS);
  lv_obj_set_style_line_opa(chart_obj, 255, LV_PART_ITEMS);
  // Precision presentation: keep dense data legible after EVERY reload,
  // not only the initial theme apply. Values, ranges and overlays unchanged.
  lv_obj_set_style_width(chart_obj, 0, LV_PART_INDICATOR);
  lv_obj_set_style_height(chart_obj, 0, LV_PART_INDICATOR);

  if (g_chart_data.point_count > 0) {
    // Create temperature series (secondary Y axis, right) and humidity
    // series (primary Y axis, left) in Precision trace colors.
    lv_chart_series_t *temp_series =
        lv_chart_add_series(chart_obj, theme_temp(), LV_CHART_AXIS_SECONDARY_Y);
    series_total++;
    lv_chart_series_t *humid_series =
        lv_chart_add_series(chart_obj, theme_humid(), LV_CHART_AXIS_PRIMARY_Y);
    series_total++;

    for (int i = 0; i < g_chart_data.point_count; i++) {
      // Invalid channels map to LV_CHART_POINT_NONE (trace break); genuine
      // zero stays a plotted zero. No non-finite value is ever cast.
      lv_chart_set_next_value(
          chart_obj, temp_series,
          chart_manager_display_value(g_chart_data.points[i].temperature,
                                      g_chart_data.points[i].temp_valid,
                                      true));
      lv_chart_set_next_value(
          chart_obj, humid_series,
          chart_manager_display_value(g_chart_data.points[i].humidity,
                                      g_chart_data.points[i].humid_valid,
                                      false));
    }
  }

  // Set axis ranges. Humidity stays 0-100% (left axis).
  lv_chart_set_range(chart_obj, LV_CHART_AXIS_PRIMARY_Y, 0,
                     1000); // 0% to 100% humidity
  // Temperature range follows the data (WF16): valid min/max ∪ enabled
  // recorded thresholds, minimum span, padding; the hold keeps per-sample
  // jitter from flapping the axis. Labels and the threshold overlay read
  // the same shared range.
  {
    bool live = s_showing_live;
    int32_t tmin_d10, tmax_d10;
    temp_axis_from_data(live, &tmin_d10, &tmax_d10);
    s_temp_axis_min_d10 = tmin_d10;
    s_temp_axis_max_d10 = tmax_d10;
    lv_chart_set_range(chart_obj, LV_CHART_AXIS_SECONDARY_Y, tmin_d10,
                       tmax_d10);
  }

  // Thresholds render as a post-draw overlay (chart_threshold_draw_cb,
  // registered below): the previous 4 full-length threshold series cost
  // ~20 KB transient LVGL heap each per redraw and OOM the pool (UI freeze).
  lv_obj_remove_event_cb(chart_obj, chart_threshold_draw_cb);
  lv_obj_add_event_cb(chart_obj, chart_threshold_draw_cb, LV_EVENT_DRAW_POST_END,
                      NULL);

  // Enable horizontal scrolling
  lv_obj_set_scrollable(chart_obj, true);
  lv_obj_set_scroll_dir(chart_obj, LV_DIR_HOR);

  ESP_LOGI(TAG, "chart_update exit: series=%d elapsed=%lld us",
           series_total, (long long)(esp_timer_get_time() - t0));
  return ESP_OK;
}

esp_err_t chart_manager_set_scroll_position(int position) {
  g_current_scroll_position = position;
  return ESP_OK;
}

int chart_manager_get_point_count(void) { return g_chart_data.point_count; }

chart_data_point_t *chart_manager_get_points(void) {
  return g_chart_data.points;
}

static void ring_append(chart_data_t *buf, float temp, float hum,
                        const char *timestamp, const char *temp_alert,
                        const char *humid_alert) {
  if (buf->point_count >= MAX_CHART_POINTS) {
    // Shift data left (circular buffer style)
    memmove(&buf->points[0], &buf->points[1],
            sizeof(chart_data_point_t) * (MAX_CHART_POINTS - 1));
    buf->point_count = MAX_CHART_POINTS - 1;
  }
  chart_data_point_t *p = &buf->points[buf->point_count++];
  strncpy(p->timestamp, timestamp ? timestamp : "", sizeof(p->timestamp) - 1);
  p->timestamp[sizeof(p->timestamp) - 1] = '\0';
  p->temperature = temp;
  p->humidity = hum;
  // Live sensor-task samples are valid readings by construction (failed reads
  // publish nothing and never reach here); the rolling view is unchanged.
  p->temp_valid = true;
  p->humid_valid = true;
  strncpy(p->temp_alert, temp_alert ? temp_alert : "",
          sizeof(p->temp_alert) - 1);
  p->temp_alert[sizeof(p->temp_alert) - 1] = '\0';
  strncpy(p->humid_alert, humid_alert ? humid_alert : "",
          sizeof(p->humid_alert) - 1);
  p->humid_alert[sizeof(p->humid_alert) - 1] = '\0';
}

esp_err_t chart_manager_add_point(float temp, float hum, const char *timestamp,
                                  const char *temp_alert,
                                  const char *humid_alert) {
  // WF15: the live ring always advances (exactly one active recording runs
  // until Stop, regardless of which file is viewed). WF28: the ring is the
  // shared live feed (single owner for the TFT and the website). The
  // displayed view receives the sample only while it shows live — a
  // historical snapshot stays frozen and read-only. Under the chart mutex
  // so a concurrent show_live catch-up copy cannot tear a point; the feed
  // takes its own mutex second (chart->feed everywhere, never inverted).
  chart_lock_blocking();
  if (!s_chart_mutex) {
    chart_unlock();
    return ESP_FAIL;
  }
  // Serialized creation (chart lock held): the harness and any chart-first
  // path work without a separate boot call; poll/HTTP stay on boot init.
  live_feed_ensure();
  live_feed_append(temp, hum, timestamp,
                   temp_alert && temp_alert[0] != '\0',
                   humid_alert && humid_alert[0] != '\0');
  if (s_showing_live)
    ring_append(&g_chart_data, temp, hum, timestamp, temp_alert, humid_alert);
  chart_unlock();
  return ESP_OK;
}

bool chart_manager_is_showing_live(void) { return s_showing_live; }

void chart_manager_show_live(void) {
  // WF15: returning to the active session catches the view up to the latest
  // rolling 500 live samples with one wholesale copy — historical points are
  // replaced, never merged in. UI-lock only; the sensor task keeps appending
  // to the live ring concurrently under the same chart mutex.
  // WF28: the ring lives in the shared feed; the copy lands in the PSRAM
  // scratch first (bounded, no per-point allocation) and is converted to
  // chart rows second. A saved scan may already have completed while the
  // user returned to LIVE. Invalidate it before copying; its queued result
  // must not replace these live points on the next poll.
  chart_manager_invalidate_pending();
  chart_lock_blocking();
  if (!s_chart_mutex) {
    chart_unlock();
    return;
  }
  live_feed_ensure();
  int n = live_feed_copy_points(s_feed_scratch, MAX_CHART_POINTS);
  if (n > MAX_CHART_POINTS)
    n = MAX_CHART_POINTS;
  for (int i = 0; i < n; i++) {
    const live_feed_point_t *s = &s_feed_scratch[i];
    chart_data_point_t *d = &g_chart_data.points[i];
    strncpy(d->timestamp, s->timestamp, sizeof(d->timestamp) - 1);
    d->timestamp[sizeof(d->timestamp) - 1] = '\0';
    d->temperature = s->temperature;
    d->humidity = s->humidity;
    // Live sensor-task samples are valid readings by construction (failed
    // reads publish nothing and never reach here); the rolling view and
    // the feed agree on this, so validity is restored here, not stored.
    d->temp_valid = true;
    d->humid_valid = true;
    d->temp_alert[0] = s->temp_alert ? '1' : '\0';
    d->temp_alert[1] = '\0';
    d->humid_alert[0] = s->humid_alert ? '1' : '\0';
    d->humid_alert[1] = '\0';
  }
  g_chart_data.point_count = n;
  g_chart_data.has_thresholds = false;
  // The live view carries the session's own limits state, not a viewed
  // file's: overlay/axis read the settings variables while showing live.
  s_showing_live = true;
  s_is_overview = false;
  s_source_rows = n;
  s_view_filename[0] = '\0';
  chart_unlock();
  log_period_select_active();
}

bool chart_manager_view_matches(const char *filename) {
  if (!filename || !filename[0] || s_showing_live)
    return false;
  return strcmp(s_view_filename, filename) == 0;
}

void chart_manager_clear(void) {
  log_period_clear_selection();
  chart_lock_blocking();
  memset(&g_chart_data, 0, sizeof(g_chart_data));
  live_feed_ensure();
  live_feed_discard_points();
  store_view_thresholds(NULL);
  s_view_filename[0] = '\0';
  g_chart_data.has_thresholds = false;
  chart_unlock();
  g_current_scroll_position = 0;
  s_is_overview = false;
  s_source_rows = 0;
  s_hold_have_range = false; // fresh live session re-anchors, no stale hold
  s_showing_live = true; // recording start owns the chart: live rolling view
  // Recording start and chart resets own the chart from here: any in-flight
  // saved load is obsolete and must never publish over live data.
  chart_manager_invalidate_pending();
  ESP_LOGI(TAG, "Chart data cleared");
}

bool chart_manager_has_thresholds(void) { return g_chart_data.has_thresholds; }
