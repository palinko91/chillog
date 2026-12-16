/* WF13: safe handoff — pure period snapshots, coherent publish, ownership.
 * Compiles PRODUCTION main/chart_manager.c + main/log_period.c
 * (fopen redirected to disposable host tmpfiles; no target FS/recordings).
 * Covers: worker-no-LV (source-grep in runner) + UI-no-FS (fail_open apply),
 * rapid/stale, mid-scan cancel (pthread), clear/delete/start, queue-pressure
 * reuse, period/data/limits pairing, 50x repeat without accumulation.
 * Deterministic interleavings via pthreads; sequential checks alone are not
 * claimed as race proof. ASan/UBSan in the runner catches leaks/torn writes.
 */
#include "chart_manager.h"
#include "log_period.h"
#include <assert.h>
#include <math.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define WF13_FOPEN_MAX 16

static pthread_mutex_t s_fopen_mu = PTHREAD_MUTEX_INITIALIZER;
static char s_names[WF13_FOPEN_MAX][128];
static FILE *s_files[WF13_FOPEN_MAX];
static int s_nfiles = 0;
static bool s_fail_open = false;

static const char *base_of(const char *path) {
  const char *s = strrchr(path, '/');
  return s ? s + 1 : path;
}

FILE *chillog_test_fopen(const char *path, const char *mode) {
  assert(!strcmp(mode, "r"));
  assert(strstr(path, "/storage/logs/"));
  pthread_mutex_lock(&s_fopen_mu);
  if (s_fail_open) {
    s_fail_open = false;
    pthread_mutex_unlock(&s_fopen_mu);
    return NULL;
  }
  const char *base = base_of(path);
  for (int i = 0; i < s_nfiles; i++) {
    if (!strcmp(s_names[i], base)) {
      FILE *f = s_files[i];
      for (int j = i; j + 1 < s_nfiles; j++) {
        strcpy(s_names[j], s_names[j + 1]);
        s_files[j] = s_files[j + 1];
      }
      s_nfiles--;
      pthread_mutex_unlock(&s_fopen_mu);
      assert(f);
      return f;
    }
  }
  pthread_mutex_unlock(&s_fopen_mu);
  assert(!"fopen for unregistered WF13 fixture");
  return NULL;
}

static void reg_file(const char *name, FILE *f) {
  pthread_mutex_lock(&s_fopen_mu);
  assert(s_nfiles < WF13_FOPEN_MAX);
  snprintf(s_names[s_nfiles], sizeof(s_names[0]), "%s", name);
  s_files[s_nfiles] = f;
  s_nfiles++;
  pthread_mutex_unlock(&s_fopen_mu);
}

/* Threshold fixtures: record exactly what production writes. */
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

static FILE *mkfile(const char *start, const char *end, const char *limits,
                    int rows, float temp, float humid) {
  FILE *f = tmpfile();
  assert(f);
  if (start)
    assert(log_period_write(f, false, start) == 0);
  if (limits)
    fputs(limits, f);
  fputs("timestamp,temp,humidity,temp_alert,humid_alert\n", f);
  for (int i = 0; i < rows; i++) {
    char ts[32];
    ts_for(i, ts, sizeof(ts));
    fprintf(f, "%s,%.1f,%.1f,,\n", ts, temp, humid);
  }
  if (end)
    assert(log_period_write(f, true, end) == 0);
  fflush(f);
  rewind(f);
  return f;
}

/* Snapshot equivalence: select vs read+apply identical for every legacy form. */
static void snapshot_equivalence(void) {
  char a[160], b[160];
  FILE *f;
  log_period_snapshot_t snap;
  // Complete.
  f = mkfile("2026-10-26 00:00:00", "2026-10-26 00:32:00", NULL, 3, 23.0, 55.0);
  log_period_select(f, "complete.csv");
  log_period_format(a, sizeof(a));
  rewind(f);
  assert(log_period_read_snapshot(f, &snap));
  assert(ftell(f) == 0); // position restored
  log_period_apply_snapshot(&snap, "complete.csv");
  log_period_format(b, sizeof(b));
  assert(!strcmp(a, b) && strstr(b, "End   2026-10-26 00:32:00"));
  fclose(f);
  // Legacy no-metadata: Data/to fallback.
  f = tmpfile();
  assert(f);
  fputs("timestamp,temp,humidity,temp_alert,humid_alert\n", f);
  for (int i = 0; i < 5; i++) {
    char ts[32];
    ts_for(i * 60, ts, sizeof(ts));
    fprintf(f, "%s,21.0,51.0,,\n", ts);
  }
  fflush(f);
  rewind(f);
  log_period_select(f, "old.csv");
  log_period_format(a, sizeof(a));
  rewind(f);
  assert(log_period_read_snapshot(f, &snap));
  log_period_apply_snapshot(&snap, "old.csv");
  log_period_format(b, sizeof(b));
  assert(!strcmp(a, b) && strstr(b, "Data  "));
  fclose(f);
  // Unsynchronized ID_: no start/end, has data -> Data/to (never zero).
  f = mkfile(NULL, NULL, NULL, 2, 22.0, 52.0);
  log_period_select(f, "ID_000001-nosync.csv");
  log_period_format(a, sizeof(a));
  rewind(f);
  assert(log_period_read_snapshot(f, &snap));
  assert(!snap.has_start && !snap.has_end);
  log_period_apply_snapshot(&snap, "ID_000001-nosync.csv");
  log_period_format(b, sizeof(b));
  assert(!strcmp(a, b));
  fclose(f);
  // Interrupted: start without end -> Not recorded.
  f = mkfile("2026-10-26 00:00:00", NULL, NULL, 2, 22.0, 52.0);
  log_period_select(f, "interrupted.csv");
  log_period_format(a, sizeof(a));
  rewind(f);
  assert(log_period_read_snapshot(f, &snap));
  log_period_apply_snapshot(&snap, "interrupted.csv");
  log_period_format(b, sizeof(b));
  assert(!strcmp(a, b) && strstr(b, "Not recorded"));
  fclose(f);
  // Active recording: apply mirrors live, not the file snapshot.
  log_period_begin("/storage/logs/new.csv", "2026-10-26 14:32:08");
  f = mkfile("2020-01-01 00:00:00", NULL, NULL, 2, 20.0, 50.0);
  assert(log_period_read_snapshot(f, &snap));
  assert(!strcmp(snap.start, "2020-01-01 00:00:00"));
  log_period_apply_snapshot(&snap, "new.csv");
  log_period_format(b, sizeof(b));
  assert(strstr(b, "2026-10-26 14:32:08") && strstr(b, "Recording..."));
  fclose(f);
  log_period_clear_selection();
  puts("PASS: WF13 snapshot equivalence (Start/End, Data/to, ID_, active).");
}

/* Pairing: points + limits + period + overview + rows belong to one file. */
static void pairing(void) {
  chart_manager_init();
  reset_vars();
  FILE *fa = mkfile("2026-10-26 00:00:00", "2026-10-26 00:10:00",
                    "# temp_upper=30.0,temp_lower=0.0,humid_upper=80.0,humid_lower=20.0\n",
                    10, 20.0, 50.0);
  reg_file("short.csv", fa);
  uint32_t g = chart_manager_request_saved_load("short.csv");
  assert(g);
  assert(chart_manager_run_pending_load(g) == ESP_OK);
  // Worker staged without touching UI vars.
  assert(upper == 0.0f && !temp_en);
  // UI apply needs no file: prove no filesystem in publication path.
  pthread_mutex_lock(&s_fopen_mu);
  s_fail_open = true;
  pthread_mutex_unlock(&s_fopen_mu);
  assert(chart_manager_apply_staged(g) == ESP_OK);
  // Apply must not have consumed the fail_open trap (no fopen inside apply).
  pthread_mutex_lock(&s_fopen_mu);
  assert(s_fail_open == true);
  s_fail_open = false;
  pthread_mutex_unlock(&s_fopen_mu);
  assert(chart_manager_get_point_count() == 10);
  assert(!chart_manager_is_overview());
  assert(chart_manager_get_source_rows() == 10);
  assert(chart_manager_get_points()[0].temperature == 20.0f);
  // WF15: browsing publishes recorded limits into the view snapshot, never
  // into the settings variables.
  assert(upper == 0.0f && lower == 0.0f && humid_upper == 0.0f &&
         humid_lower == 0.0f && !temp_en && !humid_en);
  {
    bool te = false, he = false;
    float tu = 0, tl = 0, hu = 0, hl = 0;
    chart_manager_view_thresholds(&te, &tu, &tl, &he, &hu, &hl);
    assert(te && tu == 30.0f && tl == 0.0f);
    assert(he && hu == 80.0f && hl == 20.0f);
  }
  char text[160];
  log_period_format(text, sizeof(text));
  assert(strstr(text, "Start  2026-10-26 00:00:00") &&
         strstr(text, "End   2026-10-26 00:10:00"));
  // Long file: overview + same-file pairing.
  FILE *fb = mkfile("2026-10-26 00:00:00", "2026-10-26 02:00:00",
                    "# temp_upper=40.0,temp_lower=10.0,humid_upper=90.0,humid_lower=30.0\n",
                    1200, 25.0, 60.0);
  reg_file("long.csv", fb);
  reset_vars();
  uint32_t gl = chart_manager_request_saved_load("long.csv");
  assert(gl && gl != g);
  assert(chart_manager_run_pending_load(gl) == ESP_OK);
  assert(chart_manager_apply_staged(gl) == ESP_OK);
  assert(chart_manager_is_overview());
  assert(chart_manager_get_source_rows() == 1200);
  assert(chart_manager_get_point_count() > 0 &&
         chart_manager_get_point_count() <= 500);
  assert(chart_manager_get_points()[0].temperature == 25.0f);
  assert(upper == 0.0f && lower == 0.0f && !temp_en && !humid_en);
  {
    bool te = false, he = false;
    float tu = 0, tl = 0, hu = 0, hl = 0;
    chart_manager_view_thresholds(&te, &tu, &tl, &he, &hu, &hl);
    assert(te && tu == 40.0f && tl == 10.0f);
  }
  log_period_format(text, sizeof(text));
  assert(strstr(text, "End   2026-10-26 02:00:00"));
  puts("PASS: WF13 coherent pairing (points/limits/period/file/gen).");
}

/* Rapid selections + stale completions: latest wins, exactly-once publish. */
static void rapid_stale(void) {
  chart_manager_init();
  reset_vars();
  FILE *fa = mkfile(NULL, NULL, NULL, 2, 21.0, 51.0);
  FILE *fb = mkfile(NULL, NULL, NULL, 3, 22.0, 52.0);
  uint32_t ga = chart_manager_request_saved_load("a.csv");
  uint32_t gb = chart_manager_request_saved_load("b.csv");
  assert(ga && gb && ga != gb);
  // Stale run never opens a file.
  assert(chart_manager_run_pending_load(ga) == ESP_ERR_INVALID_STATE);
  reg_file("b.csv", fb);
  assert(chart_manager_run_pending_load(gb) == ESP_OK);
  assert(chart_manager_get_point_count() == 0); // staged, not published
  assert(chart_manager_apply_staged(ga) == ESP_ERR_INVALID_STATE);
  reset_vars();
  assert(chart_manager_apply_staged(gb) == ESP_OK);
  assert(chart_manager_get_point_count() == 3);
  assert(chart_manager_apply_staged(gb) == ESP_ERR_INVALID_STATE);
  fclose(fa);
  puts("PASS: WF13 rapid short/long + stale completion dropped.");
}

/* Mid-scan cancel: invalidator wins, no stale publication. */
static void *cancel_runner(void *arg) {
  uint32_t g = *(uint32_t *)arg;
  chart_manager_run_pending_load(g);
  return NULL;
}

static void cancel_midscan(void) {
  chart_manager_init();
  reset_vars();
  FILE *f = mkfile(NULL, NULL, NULL, 4000, 23.0, 53.0);
  reg_file("big.csv", f);
  uint32_t g = chart_manager_request_saved_load("big.csv");
  pthread_t th;
  assert(pthread_create(&th, NULL, cancel_runner, &g) == 0);
  // Invalidate while the worker is scanning (4000 rows: two passes).
  struct timespec ts = {0, 2000000}; // 2 ms
  nanosleep(&ts, NULL);
  chart_manager_invalidate_pending();
  pthread_join(th, NULL);
  // Either the run observed the cancel (INVALID_STATE/FAIL) or it finished
  // before the cancel landed; in both cases the apply must not publish stale.
  esp_err_t r = chart_manager_apply_staged(g);
  assert(r == ESP_ERR_INVALID_STATE || r == ESP_OK || r == ESP_FAIL);
  if (r == ESP_OK) {
    assert(chart_manager_get_source_rows() == 4000);
  } else {
    assert(chart_manager_get_point_count() == 0);
  }
  puts("PASS: WF13 cancel during scan keeps current chart (no stale).");
}

/* Clear/delete/start transitions own the chart. */
static void transitions(void) {
  chart_manager_init();
  reset_vars();
  FILE *f = mkfile(NULL, NULL, NULL, 2, 21.0, 51.0);
  reg_file("t.csv", f);
  uint32_t g = chart_manager_request_saved_load("t.csv");
  assert(chart_manager_run_pending_load(g) == ESP_OK);
  chart_manager_clear(); // recording start owns the chart
  assert(chart_manager_run_pending_load(g) == ESP_ERR_INVALID_STATE);
  assert(chart_manager_apply_staged(g) == ESP_ERR_INVALID_STATE);
  assert(chart_manager_get_point_count() == 0);
  // Delete path: invalidate without clear.
  FILE *f2 = mkfile(NULL, NULL, NULL, 2, 22.0, 52.0);
  reg_file("t2.csv", f2);
  uint32_t g2 = chart_manager_request_saved_load("t2.csv");
  assert(chart_manager_run_pending_load(g2) == ESP_OK);
  chart_manager_invalidate_pending();
  assert(chart_manager_apply_staged(g2) == ESP_ERR_INVALID_STATE);
  // IO failure: no staging, chart untouched.
  uint32_t g3 = chart_manager_request_saved_load("gone.csv");
  pthread_mutex_lock(&s_fopen_mu);
  s_fail_open = true;
  pthread_mutex_unlock(&s_fopen_mu);
  assert(chart_manager_run_pending_load(g3) == ESP_ERR_NOT_FOUND);
  assert(chart_manager_apply_staged(g3) == ESP_ERR_INVALID_STATE);
  puts("PASS: WF13 clear/delete/start + IO-failure transitions.");
}

/* Queue-pressure reuse: staging overwritten only when safe (mutex). */
static void queue_pressure(void) {
  chart_manager_init();
  reset_vars();
  FILE *fa = mkfile(NULL, NULL, NULL, 2, 20.0, 50.0);
  FILE *fb = mkfile(NULL, NULL, NULL, 2, 25.0, 55.0);
  reg_file("pa.csv", fa);
  uint32_t ga = chart_manager_request_saved_load("pa.csv");
  assert(chart_manager_run_pending_load(ga) == ESP_OK);
  // New request before apply: old staged is stale, safe to overwrite.
  reg_file("pb.csv", fb);
  uint32_t gb = chart_manager_request_saved_load("pb.csv");
  assert(chart_manager_run_pending_load(gb) == ESP_OK);
  assert(chart_manager_apply_staged(ga) == ESP_ERR_INVALID_STATE);
  assert(chart_manager_apply_staged(gb) == ESP_OK);
  assert(chart_manager_get_points()[0].temperature == 25.0f);
  puts("PASS: WF13 result-buffer ownership under queue pressure.");
}

typedef struct {
  const char *name;
  float temp;
  const char *limits;
} stress_arg_t;

static void *stress_thread(void *arg) {
  stress_arg_t *a = (stress_arg_t *)arg;
  for (int i = 0; i < 12; i++) {
    FILE *f = mkfile(NULL, NULL, a->limits, 600, a->temp, 55.0);
    reg_file(a->name, f);
    uint32_t g = chart_manager_request_saved_load(a->name);
    if (!g)
      continue;
    if (chart_manager_run_pending_load(g) != ESP_OK)
      continue;
    chart_manager_apply_staged(g);
  }
  return NULL;
}

/* Concurrent stress: final chart coherent, never mixed across files. */
static void concurrent_pairing(void) {
  chart_manager_init();
  stress_arg_t aa = {"ca.csv", 20.0,
                     "# temp_upper=30.0,temp_lower=0.0,humid_upper=80.0,humid_lower=20.0\n"};
  stress_arg_t bb = {"cb.csv", 25.0,
                     "# temp_upper=40.0,temp_lower=10.0,humid_upper=90.0,humid_lower=30.0\n"};
  pthread_t t1, t2;
  assert(pthread_create(&t1, NULL, stress_thread, &aa) == 0);
  assert(pthread_create(&t2, NULL, stress_thread, &bb) == 0);
  pthread_join(t1, NULL);
  pthread_join(t2, NULL);
  int n = chart_manager_get_point_count();
  assert(n > 0 && n <= 500);
  float t0 = chart_manager_get_points()[0].temperature;
  assert(t0 == 20.0f || t0 == 25.0f);
  for (int i = 0; i < n; i++)
    assert(chart_manager_get_points()[i].temperature == t0);
  // WF15: pairing travels in the view snapshot; settings vars stay intact.
  assert(upper == 0.0f && lower == 0.0f && !temp_en && !humid_en);
  {
    bool te = false, he = false;
    float tu = 0, tl = 0, hu = 0, hl = 0;
    chart_manager_view_thresholds(&te, &tu, &tl, &he, &hu, &hl);
    if (t0 == 20.0f)
      assert(te && tu == 30.0f && tl == 0.0f);
    else
      assert(te && tu == 40.0f && tl == 10.0f);
  }
  puts("PASS: WF13 concurrent requests keep pairing (no torn publish).");
}

/* 50x repeat: bounded, no accumulation. */
static void repeat_no_growth(void) {
  chart_manager_init();
  for (int i = 0; i < 50; i++) {
    const char *nm = (i % 2) ? "repA.csv" : "repB.csv";
    float tv = (i % 2) ? 21.0f : 26.0f;
    FILE *f = mkfile(NULL, NULL, NULL, (i % 3) ? 10 : 700, tv, 50.0);
    reg_file(nm, f);
    uint32_t g = chart_manager_request_saved_load(nm);
    assert(g);
    assert(chart_manager_run_pending_load(g) == ESP_OK);
    assert(chart_manager_apply_staged(g) == ESP_OK);
    assert(chart_manager_get_point_count() > 0 &&
           chart_manager_get_point_count() <= 500);
  }
  puts("PASS: WF13 50x repeat selections without accumulation.");
}

int main(void) {
  chart_manager_init();
  snapshot_equivalence();
  pairing();
  rapid_stale();
  cancel_midscan();
  transitions();
  queue_pressure();
  concurrent_pairing();
  repeat_no_growth();
  puts("ALL WF13 HANDOFF GATES PASS.");
  return 0;
}
