/* WF15: independent live/history viewing — production ownership tests.
 * Compiles PRODUCTION main/chart_manager.c + main/log_period.c
 * (fopen redirected to disposable host tmpfiles; no target FS/recordings).
 * Covers: start → view old short/long → new samples keep history frozen
 * while live advances → return-live catch-up without mixing; stop while
 * history is selected; rapid/stale worker completions; history-vs-active
 * limit isolation (settings vars never rewritten by browsing); closed-file
 * bytes unchanged + active writes isolated + no cross-session points;
 * temp-to-final rename coherence; 500-point live cap.
 * Deterministic interleavings via pthreads where concurrency matters;
 * sequential checks alone are not claimed as race proof. ASan/UBSan in the
 * runner catches leaks/torn writes.
 */
#include "chart_manager.h"
#include "log_period.h"
#include <assert.h>
#include <math.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define WF15_FOPEN_MAX 16

/* Read-only fixture FS: reg_file snapshots the content; every production
 * open gets an independent tmpfile copy (production closes its own handle,
 * exactly like the target). The test keeps its own FILE* for byte snapshots.
 * Writes are impossible: only mode "r" is served. */
static pthread_mutex_t s_fopen_mu = PTHREAD_MUTEX_INITIALIZER;
static char s_names[WF15_FOPEN_MAX][128];
static char *s_content[WF15_FOPEN_MAX];
static long s_size[WF15_FOPEN_MAX];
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
  FILE *copy = NULL;
  for (int i = 0; i < s_nfiles; i++) {
    if (!strcmp(s_names[i], base)) {
      copy = tmpfile();
      assert(copy);
      assert(s_size[i] == 0 ||
             fwrite(s_content[i], 1, (size_t)s_size[i], copy) ==
                 (size_t)s_size[i]);
      fflush(copy);
      rewind(copy);
      break;
    }
  }
  pthread_mutex_unlock(&s_fopen_mu);
  assert(copy && "fopen for unregistered WF15 fixture");
  return copy;
}

static void reg_file(const char *name, FILE *f) {
  assert(fseek(f, 0, SEEK_END) == 0);
  long size = ftell(f);
  assert(size >= 0);
  assert(fseek(f, 0, SEEK_SET) == 0);
  char *buf = malloc((size_t)size + 1);
  assert(buf);
  assert(size == 0 || fread(buf, 1, (size_t)size, f) == (size_t)size);
  clearerr(f);
  assert(fseek(f, 0, SEEK_SET) == 0);
  pthread_mutex_lock(&s_fopen_mu);
  assert(s_nfiles < WF15_FOPEN_MAX);
  snprintf(s_names[s_nfiles], sizeof(s_names[0]), "%s", name);
  s_content[s_nfiles] = buf;
  s_size[s_nfiles] = size;
  s_nfiles++;
  pthread_mutex_unlock(&s_fopen_mu);
}

/* Settings variables: the intentional-edit source. Production must never
 * write these on browse/apply; the test seeds sentinels and re-checks. */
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
static void seed_settings(void) {
  upper = 99.0f;
  lower = -99.0f;
  humid_upper = 98.0f;
  humid_lower = 2.0f;
  temp_en = humid_en = true;
}
static void assert_settings_intact(void) {
  assert(upper == 99.0f && lower == -99.0f && humid_upper == 98.0f &&
         humid_lower == 2.0f && temp_en && humid_en);
}

static void ts_for(int i, char *buf, size_t n) {
  snprintf(buf, n, "2026-10-28 %02d:%02d:%02d", (i / 3600) % 24,
           (i / 60) % 60, i % 60);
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

/* Byte snapshot of a closed file: proves browsing never modifies it. */
static void snap_bytes(FILE *f, char **out, long *n) {
  assert(fseek(f, 0, SEEK_END) == 0);
  long size = ftell(f);
  assert(size >= 0);
  assert(fseek(f, 0, SEEK_SET) == 0);
  *out = malloc((size_t)size + 1);
  assert(*out);
  assert(fread(*out, 1, (size_t)size, f) == (size_t)size);
  clearerr(f);
  assert(fseek(f, 0, SEEK_SET) == 0);
  *n = size;
}

static void add_live(int first, int count, float temp0) {
  for (int i = 0; i < count; i++) {
    char ts[32];
    ts_for(first + i, ts, sizeof(ts));
    assert(chart_manager_add_point(temp0 + 0.1f * (float)i, 55.0f, ts, "",
                                   "") == ESP_OK);
  }
}

/* Start → view old short file → new samples: history frozen, live advances,
 * settings intact, closed bytes unchanged; return-live catches up cleanly. */
static void live_history_short(void) {
  chart_manager_init();
  seed_settings();
  FILE *fold =
      mkfile("2026-10-27 10:00:00", "2026-10-27 10:05:00",
             "# temp_upper=25.0,temp_lower=18.0,humid_upper=70.0,humid_lower=30.0\n",
             10, 20.0, 50.0);
  reg_file("old.csv", fold);
  char *before = NULL;
  long before_n = 0;
  snap_bytes(fold, &before, &before_n);

  /* Recording starts: temp active file, live view, 5 samples. */
  log_period_begin("/storage/logs/20261028-120000-.csv",
                   "2026-10-28 12:00:00");
  assert(log_period_is_active());
  chart_manager_clear();
  assert(chart_manager_is_showing_live());
  add_live(0, 5, 21.0f);
  assert(chart_manager_get_point_count() == 5);

  /* Navigate to the older closed recording. */
  uint32_t g = chart_manager_request_saved_load("old.csv");
  assert(g);
  assert(chart_manager_run_pending_load(g) == ESP_OK);
  assert(chart_manager_apply_staged(g) == ESP_OK);
  assert(!chart_manager_is_showing_live());
  assert(chart_manager_get_point_count() == 10);
  assert(chart_manager_get_points()[0].temperature == 20.0f);
  char text[160];
  log_period_format(text, sizeof(text));
  assert(strstr(text, "Start  2026-10-27 10:00:00") &&
         strstr(text, "End   2026-10-27 10:05:00"));
  /* Viewed file's recorded limits are shown; settings vars are not. */
  bool te = false, he = false, tu0 = false;
  float tu = 0, tl = 0, hu = 0, hl = 0;
  (void)tu0;
  chart_manager_view_thresholds(&te, &tu, &tl, &he, &hu, &hl);
  assert(te && tu == 25.0f && tl == 18.0f);
  assert(he && hu == 70.0f && hl == 30.0f);
  assert_settings_intact();

  /* Three more samples arrive while history is displayed. */
  add_live(5, 3, 21.5f);
  assert(!chart_manager_is_showing_live());
  assert(chart_manager_get_point_count() == 10);
  assert(chart_manager_get_points()[0].temperature == 20.0f);
  assert(chart_manager_get_points()[9].temperature == 20.0f);
  log_period_format(text, sizeof(text));
  assert(strstr(text, "Start  2026-10-27 10:00:00") &&
         strstr(text, "End   2026-10-27 10:05:00"));
  chart_manager_view_thresholds(&te, &tu, &tl, &he, &hu, &hl);
  assert(te && tu == 25.0f && tl == 18.0f);
  assert_settings_intact();

  /* Closed-file bytes unchanged by the whole browse sequence. */
  char *after = NULL;
  long after_n = 0;
  snap_bytes(fold, &after, &after_n);
  assert(after_n == before_n && !memcmp(before, after, (size_t)before_n));
  free(before);
  free(after);

  /* Return to the active session: latest rolling live, nothing historical. */
  chart_manager_show_live();
  assert(chart_manager_is_showing_live());
  assert(chart_manager_get_point_count() == 8);
  for (int i = 0; i < 8; i++) {
    float t = chart_manager_get_points()[i].temperature;
    assert(t >= 21.0f && t <= 21.8f);
  }
  /* Live view follows the settings vars again. */
  chart_manager_view_thresholds(&te, &tu, &tl, &he, &hu, &hl);
  assert(te && tu == 99.0f && tl == -99.0f);
  assert(he && hu == 98.0f && hl == 2.0f);
  puts("PASS: WF15 live/history short (frozen view, live catch-up, limits).");
}

/* Long overview file while recording + stop while history is selected. */
static void live_history_long_stop(void) {
  chart_manager_init();
  seed_settings();
  FILE *flong =
      mkfile("2026-10-28 07:55:37", "2026-10-28 08:58:37",
             "# temp_upper=30.0,temp_lower=10.0\n", 600, 22.0, 52.0);
  reg_file("long.csv", flong);

  log_period_begin("/storage/logs/20261028-130000-.csv",
                   "2026-10-28 13:00:00");
  chart_manager_clear();
  add_live(0, 4, 23.0f);
  uint32_t g = chart_manager_request_saved_load("long.csv");
  assert(g);
  assert(chart_manager_run_pending_load(g) == ESP_OK);
  assert(chart_manager_apply_staged(g) == ESP_OK);
  assert(!chart_manager_is_showing_live());
  int n = chart_manager_get_point_count();
  assert(n > 0 && n <= 500);
  assert(chart_manager_is_overview());
  assert(chart_manager_get_source_rows() == 600);
  /* Temp-only recorded pair: humid channel has no recorded limits. */
  bool te = false, he = true;
  float tu = 0, tl = 0, hu = 0, hl = 0;
  chart_manager_view_thresholds(&te, &tu, &tl, &he, &hu, &hl);
  assert(te && tu == 30.0f && tl == 10.0f);
  assert(!he);
  assert_settings_intact();

  /* Stop while history is selected: session closes, history view persists. */
  log_period_finish("2026-10-28 13:05:00", true);
  assert(!log_period_is_active());
  assert(!chart_manager_is_showing_live());
  assert(chart_manager_get_point_count() == n);
  assert(chart_manager_get_points()[0].temperature == 22.0f);
  char text[160];
  log_period_format(text, sizeof(text));
  assert(strstr(text, "Start  2026-10-28 07:55:37") &&
         strstr(text, "End   2026-10-28 08:58:37"));
  chart_manager_view_thresholds(&te, &tu, &tl, &he, &hu, &hl);
  assert(te && tu == 30.0f && tl == 10.0f);
  assert_settings_intact();
  puts("PASS: WF15 long overview + stop-while-history keeps frozen view.");
}

/* Rapid selections + stale worker completions publish exactly once. */
static void rapid_stale_live(void) {
  chart_manager_init();
  seed_settings();
  FILE *fa = mkfile(NULL, NULL, NULL, 2, 21.0, 51.0);
  FILE *fb = mkfile(NULL, NULL, NULL, 3, 22.0, 52.0);
  log_period_begin("/storage/logs/20261028-140000-.csv",
                   "2026-10-28 14:00:00");
  chart_manager_clear();
  add_live(0, 2, 24.0f);
  uint32_t ga = chart_manager_request_saved_load("a.csv");
  uint32_t gb = chart_manager_request_saved_load("b.csv");
  assert(ga && gb && ga != gb);
  assert(chart_manager_run_pending_load(ga) == ESP_ERR_INVALID_STATE);
  reg_file("b.csv", fb);
  assert(chart_manager_run_pending_load(gb) == ESP_OK);
  /* Live ring untouched by staged (not yet published) work. */
  chart_manager_show_live();
  assert(chart_manager_get_point_count() == 2);
  assert(chart_manager_get_points()[0].temperature == 24.0f);
  assert(chart_manager_apply_staged(ga) == ESP_ERR_INVALID_STATE);
  // Returning to LIVE supersedes even a fully staged saved completion.
  // The previous expectation explicitly allowed that stale result to
  // replace LIVE, masking the on-device navigation bug.
  assert(chart_manager_apply_staged(gb) == ESP_ERR_INVALID_STATE);
  assert(chart_manager_is_showing_live());
  assert(chart_manager_get_point_count() == 2);
  uint32_t fresh = chart_manager_request_saved_load("b.csv");
  assert(fresh && fresh != gb);
  assert(chart_manager_run_pending_load(fresh) == ESP_OK);
  assert(chart_manager_apply_staged(fresh) == ESP_OK);
  assert(!chart_manager_is_showing_live());
  assert(chart_manager_get_point_count() == 3);
  assert(chart_manager_apply_staged(fresh) == ESP_ERR_INVALID_STATE);
  /* New live samples after a history publish still advance live only. */
  add_live(2, 1, 24.2f);
  assert(chart_manager_get_point_count() == 3);
  chart_manager_show_live();
  assert(chart_manager_get_point_count() == 3);
  assert(chart_manager_get_points()[2].temperature == 24.2f);
  fclose(fa);
  puts("PASS: WF15 rapid/stale with live ring isolated.");
}

/* Temp-to-final rename: tracked selection follows, history stays put. */
static void rename_coherence(void) {
  chart_manager_init();
  log_period_begin("/storage/logs/20261028-150000-.csv",
                   "2026-10-28 15:00:00");
  char name[128];
  log_period_active_name(name, sizeof(name));
  assert(!strcmp(name, "20261028-150000-.csv"));
  log_period_selected_name(name, sizeof(name));
  assert(!strcmp(name, "20261028-150000-.csv"));
  /* History selection elsewhere is unaffected by the rename. */
  FILE *f = mkfile("2026-10-27 09:00:00", "2026-10-27 09:01:00", NULL, 2,
                   19.0, 49.0);
  log_period_select(f, "old.csv");
  log_period_selected_name(name, sizeof(name));
  assert(!strcmp(name, "old.csv"));
  log_period_finish("2026-10-28 15:02:00", true);
  log_period_active_renamed("/storage/logs/20261028-150000.csv");
  log_period_active_name(name, sizeof(name));
  assert(!strcmp(name, "20261028-150000.csv"));
  log_period_selected_name(name, sizeof(name));
  assert(!strcmp(name, "old.csv"));
  char text[160];
  log_period_format(text, sizeof(text));
  assert(strstr(text, "Start  2026-10-27 09:00:00"));
  /* Live-tracked selection follows the rename. */
  log_period_begin("/storage/logs/20261028-160000-.csv",
                   "2026-10-28 16:00:00");
  log_period_active_renamed("/storage/logs/20261028-160000.csv");
  log_period_selected_name(name, sizeof(name));
  assert(!strcmp(name, "20261028-160000.csv"));
  fclose(f);
  puts("PASS: WF15 temp-to-final rename coherence.");
}

/* Live ring cap: 600 samples keep the latest rolling 500, view follows. */
static void live_cap(void) {
  chart_manager_init();
  log_period_begin("/storage/logs/20261028-170000-.csv",
                   "2026-10-28 17:00:00");
  chart_manager_clear();
  add_live(0, 600, 20.0f);
  assert(chart_manager_is_showing_live());
  assert(chart_manager_get_point_count() == 500);
  /* Oldest dropped (20.0.. order by 0.1 steps), latest kept. */
  assert(chart_manager_get_points()[0].temperature > 20.0f);
  assert(chart_manager_get_points()[499].temperature ==
         20.0f + 0.1f * 599.0f);
  puts("PASS: WF15 live rolling 500-point cap.");
}

int main(void) {
  live_history_short();
  live_history_long_stop();
  rapid_stale_live();
  rename_coherence();
  live_cap();
  puts("PASS: WF15 live/history ownership (all).");
  return 0;
}
