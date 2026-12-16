/* WF12: production CSV parser + overview reduction + load ownership.
 * Compiles the PRODUCTION main/chart_manager.c (fopen redirected to
 * disposable host tmpfiles); no target filesystem or real recordings. */
#include "chart_manager.h"
#include "log_period.h"
#include <assert.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static FILE *next_file = NULL;
static bool fail_open = false;
FILE *chillog_test_fopen(const char *path, const char *mode) {
  assert(!strcmp(mode, "r"));
  assert(strstr(path, "/storage/logs/"));
  if (fail_open) {
    fail_open = false;
    return NULL;
  }
  FILE *f = next_file;
  next_file = NULL;
  assert(f);
  return f;
}

/* Threshold-variable fixtures: record exactly what production writes. */
static float upper, lower, humid_upper, humid_lower;
static bool temp_en, humid_en;
void set_var_temp_upper_threshold(float v) { upper = v; }
void set_var_temp_lower_threshold(float v) { lower = v; }
void set_var_humidity_upper_threshold(float v) { humid_upper = v; }
void set_var_humidity_lower_threshold(float v) { humid_lower = v; }
void set_var_temp_threshold_enabled(bool v) { temp_en = v; }
void set_var_humidity_threshold_enabled(bool v) { humid_en = v; }
float get_var_temp_upper_threshold(void) { return upper; }
float get_var_temp_lower_threshold(void) { return lower; }
float get_var_humidity_upper_threshold(void) { return humid_upper; }
float get_var_humidity_lower_threshold(void) { return humid_lower; }
bool get_var_temp_threshold_enabled(void) { return temp_en; }
bool get_var_humidity_threshold_enabled(void) { return humid_en; }
float convert_temperature_for_display(float t) { return t; }
static void reset_vars(void) {
  upper = lower = humid_upper = humid_lower = 0.0f;
  temp_en = humid_en = false;
}

static void ts_for(int i, char *buf, size_t n) {
  snprintf(buf, n, "2026-10-26 %02d:%02d:%02d", i / 3600, (i / 60) % 60,
           i % 60);
}

static FILE *open_fixture(void) {
  FILE *f = tmpfile();
  assert(f);
  return f;
}

static void write_header(FILE *f, const char *limits) {
  assert(log_period_write(f, false, "2026-10-26 00:00:00") == 0);
  if (limits)
    fputs(limits, f);
  fputs("timestamp,temp,humidity,temp_alert,humid_alert\n", f);
}

static void write_row(FILE *f, int i, const char *temp, const char *humid) {
  char ts[32];
  ts_for(i, ts, sizeof(ts));
  fprintf(f, "%s,%s,%s,,\n", ts, temp, humid);
}

static void finish_fixture(FILE *f) {
  assert(log_period_write(f, true, "2026-10-26 00:32:00") == 0);
  fflush(f);
  rewind(f);
}

static int load(const char *name) {
  int rc = chart_manager_load_csv(name);
  assert(rc == ESP_OK);
  return chart_manager_get_point_count();
}

/* Empty / one-row / boundary sizes keep full detail, including gaps. */
static void sizes(void) {
  FILE *f;
  // Empty file: no rows at all.
  f = open_fixture();
  next_file = f;
  assert(load("e.csv") == 0);
  assert(!chart_manager_is_overview());
  assert(chart_manager_get_source_rows() == 0);
  // Header only.
  f = open_fixture();
  write_header(f, NULL);
  finish_fixture(f);
  next_file = f;
  assert(load("h.csv") == 0);
  // One row.
  f = open_fixture();
  write_header(f, NULL);
  write_row(f, 0, "23.5", "55.5");
  finish_fixture(f);
  next_file = f;
  assert(load("one.csv") == 1);
  assert(!chart_manager_is_overview());
  chart_data_point_t *p = chart_manager_get_points();
  assert(p[0].temp_valid && p[0].humid_valid);
  assert(p[0].temperature == 23.5f && p[0].humidity == 55.5f);
  assert(!strcmp(p[0].timestamp, "2026-10-26 00:00:00"));
  // 499 and 500 rows: full detail, exact endpoints.
  for (int n = 499; n <= 500; n++) {
    f = open_fixture();
    write_header(f, NULL);
    for (int i = 0; i < n; i++)
      write_row(f, i, "20.0", "50.0");
    finish_fixture(f);
    next_file = f;
    assert(load("n.csv") == n);
    assert(!chart_manager_is_overview());
    assert(chart_manager_get_source_rows() == n);
    p = chart_manager_get_points();
    char ts[32];
    ts_for(0, ts, sizeof(ts));
    assert(!strcmp(p[0].timestamp, ts));
    ts_for(n - 1, ts, sizeof(ts));
    assert(!strcmp(p[n - 1].timestamp, ts));
  }
  puts("PASS: empty/1/499/500-row recordings keep full detail.");
}

/* Missing channels stay independent; genuine zero stays valid; invalid
 * spellings and out-of-range values stay invalid (never zero). */
static void channels(void) {
  FILE *f = open_fixture();
  write_header(f, NULL);
  fputs("2026-10-26 00:00:00,,50.0,,\n", f);      // temp missing
  fputs("2026-10-26 00:00:01,20.0,,,\n", f);      // humid missing
  fputs("2026-10-26 00:00:02,,,,\n", f);          // both missing: gap point
  fputs("2026-10-26 00:00:03,0,0,,\n", f);        // genuine zero
  fputs("2026-10-26 00:00:04,nan,inf,,\n", f);    // non-finite spellings
  fputs("2026-10-26 00:00:05,-inf,abc,,\n", f);   // malformed
  fputs("2026-10-26 00:00:06,200,101,,\n", f);    // out of range
  fputs("2026-10-26 00:00:07,-50,-1,,\n", f);     // out of range
  fputs("2026-10-26 00:00:08,  20.0  ,  50.0  ,,\n", f); // padding tolerated
  finish_fixture(f);
  next_file = f;
  assert(load("ch.csv") == 9);
  chart_data_point_t *p = chart_manager_get_points();
  assert(!p[0].temp_valid && p[0].humid_valid && p[0].humidity == 50.0f);
  assert(p[1].temp_valid && !p[1].humid_valid && p[1].temperature == 20.0f);
  assert(!p[2].temp_valid && !p[2].humid_valid);
  assert(!strcmp(p[2].timestamp, "2026-10-26 00:00:02"));
  assert(p[3].temp_valid && p[3].humid_valid);
  assert(p[3].temperature == 0.0f && p[3].humidity == 0.0f);
  for (int i = 4; i <= 7; i++)
    assert(!p[i].temp_valid && !p[i].humid_valid);
  assert(p[8].temp_valid && p[8].humid_valid);
  // Display mapping: invalid -> POINT_NONE, zero -> scaled zero.
  assert(chart_manager_display_value(p[0].temperature, p[0].temp_valid,
                                     true) == INT32_MAX);
  assert(chart_manager_display_value(p[0].humidity, p[0].humid_valid,
                                     false) == 500);
  assert(chart_manager_display_value(p[3].temperature, p[3].temp_valid,
                                     true) == 0);
  assert(chart_manager_display_value(1.0f / 0.0f, true, true) == INT32_MAX);
  assert(chart_manager_display_value(0.0f / 0.0f, true, false) == INT32_MAX);
  puts("PASS: independent channels, genuine zero, invalid stays invalid.");
}

/* Consecutive gaps never join traces: every gap row is a kept point. */
static void gaps(void) {
  FILE *f = open_fixture();
  write_header(f, NULL);
  write_row(f, 0, "20.0", "50.0");
  write_row(f, 1, "", "");
  write_row(f, 2, "", "");
  write_row(f, 3, "", "");
  write_row(f, 4, "20.0", "50.0");
  finish_fixture(f);
  next_file = f;
  assert(load("gaps.csv") == 5);
  chart_data_point_t *p = chart_manager_get_points();
  assert(p[0].temp_valid && p[4].temp_valid);
  for (int i = 1; i <= 3; i++) {
    assert(!p[i].temp_valid && !p[i].humid_valid);
    char ts[32];
    ts_for(i, ts, sizeof(ts));
    assert(!strcmp(p[i].timestamp, ts));
  }
  puts("PASS: consecutive gaps are kept points, traces cannot join.");
}

/* Empty/malformed recorded limits are ignored, never zero-enabled. WF15:
 * settings variables stay intact on every load; partial pairs never enable
 * a channel in the view snapshot either. */
static void limits(void) {
  FILE *f;
  bool te, he;
  float tu, tl, hu, hl;
  reset_vars();
  f = open_fixture();
  write_header(f, "# temp_upper=28.0,humid_upper=,humid_lower=\n");
  write_row(f, 0, "20.0", "50.0");
  finish_fixture(f);
  next_file = f;
  assert(load("lim.csv") == 1);
  assert(chart_manager_has_thresholds());
  assert(!temp_en && !humid_en && upper == 0.0f && lower == 0.0f &&
         humid_upper == 0.0f && humid_lower == 0.0f);
  chart_manager_view_thresholds(&te, &tu, &tl, &he, &hu, &hl);
  assert(!te && !he);
  reset_vars();
  f = open_fixture();
  write_header(f, "# temp_upper=abc,temp_lower=nan\n");
  write_row(f, 0, "20.0", "50.0");
  finish_fixture(f);
  next_file = f;
  assert(load("lim2.csv") == 1);
  assert(!temp_en && upper == 0.0f && lower == 0.0f);
  chart_manager_view_thresholds(&te, &tu, &tl, &he, &hu, &hl);
  assert(!te && !he);
  puts("PASS: empty/malformed limits ignored, never fabricated zero.");
}

/* Legacy compatibility: alert columns ride along, extras ignored, missing
 * trailing columns read as empty, metadata skipped. */
static void legacy(void) {
  FILE *f = open_fixture();
  assert(log_period_write(f, false, "2026-10-26 00:00:00") == 0);
  fputs("# chillog.Start: 2026-10-26 00:00:00\n", f);
  fputs("# temp_upper=26.0,temp_lower=0.0,humid_upper=80.0,humid_lower=20.0\n",
        f);
  fputs("timestamp,temp,humidity,temp_alert,humid_alert\n", f);
  fputs("2026-10-26 00:00:00,23.5,55.5,1,,extra,ignored\n", f);
  fputs("2026-10-26 00:00:01,24.5\n", f);
  finish_fixture(f);
  next_file = f;
  reset_vars();
  assert(load("leg.csv") == 2);
  chart_data_point_t *p = chart_manager_get_points();
  assert(p[0].temp_valid && p[0].humid_valid);
  assert(!strcmp(p[0].temp_alert, "1") && !strcmp(p[0].humid_alert, ""));
  assert(p[1].temp_valid && !p[1].humid_valid);
  assert(!temp_en && !humid_en && upper == 0.0f && lower == 0.0f &&
         humid_upper == 0.0f && humid_lower == 0.0f);
  {
    bool te = false, he = false;
    float tu = 0, tl = 0, hu = 0, hl = 0;
    chart_manager_view_thresholds(&te, &tu, &tl, &he, &hu, &hl);
    assert(te && he && tu == 26.0f && tl == 0.0f && hu == 80.0f && hl == 20.0f);
  }
  puts("PASS: legacy columns, metadata and alert columns preserved.");
}

/* Long recordings: overview spanning the whole period, both peaks kept. */
static void overview(void) {
  const int N = 2000;
  FILE *f = open_fixture();
  write_header(f, NULL);
  for (int i = 0; i < N; i++) {
    const char *t = "20.0", *h = "50.0";
    if (i == 100)
      t = "-5.0"; // cold dip early
    if (i == 1500)
      t = "45.0"; // heat spike far past row 500
    if (i == 1501)
      h = "95.0"; // humidity spike in the neighbouring row
    if (i == 1998)
      t = "44.0"; // spike near the end
    write_row(f, i, t, h);
  }
  finish_fixture(f);
  next_file = f;
  int n = load("long.csv");
  assert(chart_manager_is_overview());
  assert(chart_manager_get_source_rows() == N);
  assert(n <= 500);
  assert(n > 0);
  chart_data_point_t *p = chart_manager_get_points();
  // Endpoints preserved exactly.
  char ts[32];
  ts_for(0, ts, sizeof(ts));
  assert(!strcmp(p[0].timestamp, ts));
  ts_for(N - 1, ts, sizeof(ts));
  assert(!strcmp(p[n - 1].timestamp, ts));
  // Chronological order throughout.
  for (int i = 1; i < n; i++)
    assert(strcmp(p[i - 1].timestamp, p[i].timestamp) <= 0);
  // Both peaks retained: scan the plotted values, not the file.
  float tmax = -1000, tmin = 1000, hmax = -1000;
  for (int i = 0; i < n; i++) {
    if (p[i].temp_valid) {
      if (p[i].temperature > tmax)
        tmax = p[i].temperature;
      if (p[i].temperature < tmin)
        tmin = p[i].temperature;
    }
    if (p[i].humid_valid && p[i].humidity > hmax)
      hmax = p[i].humidity;
  }
  assert(tmax == 45.0f && tmin == -5.0f && hmax == 95.0f);
  // Near-end spike visible (within the last plotted points).
  bool near_end = false;
  for (int i = n - 5; i < n; i++)
    if (p[i].temp_valid && p[i].temperature == 44.0f)
      near_end = true;
  assert(near_end);
  puts("PASS: overview spans full period, endpoints, both peaks, cap.");
}

/* Same-bucket temp + humidity spikes on different rows both survive. */
static void same_bucket(void) {
  const int N = 600;
  FILE *f = open_fixture();
  write_header(f, NULL);
  for (int i = 0; i < N; i++) {
    const char *t = "20.0", *h = "50.0";
    if (i == 550)
      t = "45.0";
    if (i == 551)
      h = "95.0";
    write_row(f, i, t, h);
  }
  finish_fixture(f);
  next_file = f;
  int n = load("sb.csv");
  assert(chart_manager_is_overview());
  assert(n <= 500);
  chart_data_point_t *p = chart_manager_get_points();
  bool ft = false, fh = false;
  for (int i = 0; i < n; i++) {
    if (p[i].temp_valid && p[i].temperature == 45.0f)
      ft = true;
    if (p[i].humid_valid && p[i].humidity == 95.0f)
      fh = true;
  }
  assert(ft && fh);
  puts("PASS: same-bucket temp and humidity spikes both retained.");
}

/* 501 rows is the smallest overview: still capped, still end-to-end. */
static void boundary501(void) {
  FILE *f = open_fixture();
  write_header(f, NULL);
  for (int i = 0; i < 501; i++)
    write_row(f, i, "20.0", "50.0");
  finish_fixture(f);
  next_file = f;
  int n = load("b501.csv");
  assert(chart_manager_is_overview());
  assert(n <= 500);
  chart_data_point_t *p = chart_manager_get_points();
  char ts[32];
  ts_for(0, ts, sizeof(ts));
  assert(!strcmp(p[0].timestamp, ts));
  ts_for(500, ts, sizeof(ts));
  assert(!strcmp(p[n - 1].timestamp, ts));
  puts("PASS: 501-row boundary overview end-to-end within cap.");
}

/* Forced endpoints: row 0 survives even when it is extremal in nothing. */
static void endpoints_forced(void) {
  const int N = 600;
  FILE *f = open_fixture();
  write_header(f, NULL);
  for (int i = 0; i < N; i++) {
    const char *t = "20.0", *h = "50.0";
    if (i == 1) {
      t = "10.0";
      h = "40.0";
    }
    if (i == 2) {
      t = "30.0";
      h = "60.0";
    }
    write_row(f, i, t, h);
  }
  finish_fixture(f);
  next_file = f;
  int n = load("ends.csv");
  assert(chart_manager_is_overview());
  assert(n <= 500);
  chart_data_point_t *p = chart_manager_get_points();
  // Row 0 holds no extremum of bucket 0 (rows 0..4: min row 1, max row 2)
  // yet it is plotted first with its real values.
  char ts[32];
  ts_for(0, ts, sizeof(ts));
  assert(!strcmp(p[0].timestamp, ts));
  assert(p[0].temp_valid && p[0].temperature == 20.0f);
  assert(p[0].humid_valid && p[0].humidity == 50.0f);
  ts_for(N - 1, ts, sizeof(ts));
  assert(!strcmp(p[n - 1].timestamp, ts));
  puts("PASS: forced first/last rows survive overview reduction.");
}

/* Ownership protocol: rapid selections, cancellation, I/O failure and
 * recording transitions never let stale results publish. */
static void ownership(void) {
  chart_manager_clear();
  // Two distinct recordings.
  FILE *fa = open_fixture();
  write_header(fa, NULL);
  write_row(fa, 0, "21.0", "51.0");
  finish_fixture(fa);
  FILE *fb = open_fixture();
  write_header(fb, NULL);
  write_row(fb, 0, "22.0", "52.0");
  finish_fixture(fb);

  uint32_t ga = chart_manager_request_saved_load("a.csv");
  assert(ga != 0);
  uint32_t gb = chart_manager_request_saved_load("b.csv");
  assert(gb != 0 && gb != ga);
  // Stale run never starts: generation mismatch, no file even opened.
  assert(chart_manager_run_pending_load(ga) == ESP_ERR_INVALID_STATE);
  // Current run succeeds; staged data must not leak before apply.
  reset_vars();
  next_file = fb;
  assert(chart_manager_run_pending_load(gb) == ESP_OK);
  assert(chart_manager_get_point_count() == 0);
  assert(upper == 0.0f);
  // Stale apply rejected; current apply publishes exactly once.
  assert(chart_manager_apply_staged(ga) == ESP_ERR_INVALID_STATE);
  assert(chart_manager_apply_staged(gb) == ESP_OK);
  assert(chart_manager_get_point_count() == 1);
  assert(chart_manager_get_points()[0].temperature == 22.0f);
  assert(chart_manager_apply_staged(gb) == ESP_ERR_INVALID_STATE);

  // I/O failure: no staging, current chart untouched.
  uint32_t gc = chart_manager_request_saved_load("gone.csv");
  fail_open = true;
  assert(chart_manager_run_pending_load(gc) == ESP_ERR_NOT_FOUND);
  assert(chart_manager_apply_staged(gc) == ESP_ERR_INVALID_STATE);
  assert(chart_manager_get_point_count() == 1);

  // Recording transition (clear owns the chart): pending work dies.
  uint32_t gd = chart_manager_request_saved_load("a.csv");
  chart_manager_clear();
  assert(chart_manager_run_pending_load(gd) == ESP_ERR_INVALID_STATE);
  assert(chart_manager_apply_staged(gd) == ESP_ERR_INVALID_STATE);
  assert(chart_manager_get_point_count() == 0);
  assert(!chart_manager_is_overview());

  // Bad requests rejected without disturbing the generation.
  assert(chart_manager_request_saved_load(NULL) == 0);
  assert(chart_manager_request_saved_load("") == 0);
  puts("PASS: rapid/cancel/IO-failure/transition ownership protocol.");
}

/* Live rolling view beyond 500 samples is unchanged. */
static void live_rolling(void) {
  chart_manager_clear();
  char ts[32];
  for (int i = 0; i < 600; i++) {
    ts_for(i, ts, sizeof(ts));
    assert(chart_manager_add_point(20.0f, 50.0f, ts, "", "") == ESP_OK);
  }
  assert(chart_manager_get_point_count() == 500);
  chart_data_point_t *p = chart_manager_get_points();
  ts_for(100, ts, sizeof(ts));
  assert(!strcmp(p[0].timestamp, ts));
  ts_for(599, ts, sizeof(ts));
  assert(!strcmp(p[499].timestamp, ts));
  for (int i = 0; i < 500; i++)
    assert(p[i].temp_valid && p[i].humid_valid);
  assert(!chart_manager_is_overview());
  puts("PASS: live rolling 600 samples keeps latest 500 in order.");
}

int main(void) {
  chart_manager_init();
  sizes();
  channels();
  gaps();
  limits();
  legacy();
  overview();
  same_bucket();
  boundary501();
  endpoints_forced();
  ownership();
  live_rolling();
  puts("ALL WF12 COMMIT-1 GATES PASS.");
  return 0;
}
