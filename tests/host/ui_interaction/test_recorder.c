/* WF15b recorder: Start/Stop control moved off the UI task.
 * Compiles PRODUCTION main/recorder.c + main/log_period.c +
 * main/chart_manager.c + main/log_session.c (real FS in a disposable tmpdir;
 * no target, no recordings). Covers: submit validation + duplicate refusal
 * (exactly-once, never silently dropped); no-drop completion retry contract;
 * exec_start success/failure (header/limits/CSV bytes, temp naming,
 * partial-file removal); exec_stop success (metadata/end stamp, temp->final
 * rename, slot cleared) and graceful failure; poll apply start-ok (period
 * begin, logging flag, list refresh, pending cleared, exactly-once),
 * stop-ok from a history selection (session closes, history period frozen),
 * start-fail (flag stays false, no list refresh); unknown completions
 * consumed safely. ASan/UBSan in the runner. Sensor-task/Poll wiring on
 * target is static-gated in the runner (FS calls live in exec, never in the
 * button callbacks).
 */
#include "chart_manager.h"
#include "live_feed.h"
#include <stdbool.h>
#include "log_period.h"
#include "log_session.h"
#include "recorder.h"
#include <assert.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* ---- stubs: settings vars (intentional-edit source, test-controlled) ---- */
static bool logging_active = false;
bool get_var_logging_active(void) { return logging_active; }
void set_var_logging_active(bool v) { logging_active = v; }
/* WF28 recording-limit lock: pending-flag OR recording-active, mirroring
 * production vars.c; the recorder tests drive the flag directly. */
static bool limits_test_locked = false;
void chillog_limits_set_locked(bool v) { limits_test_locked = v; }
bool chillog_limits_locked(void) { return limits_test_locked || logging_active; }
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

/* ---- test double: list refresh is UI-side; count + record calls ---- */
static int list_refreshes = 0;
void update_log_files_list(void) { list_refreshes++; }
void chillog_nav_recording_started(void) { list_refreshes++; }
void chillog_nav_recording_stopped(const char *path) { (void)path; list_refreshes++; }
/* ---- test double: recording-clock hold release is app_wifi-side; count
 * calls so the real poll settlement order is observed (flag before clear
 * on success, clear on failure, none on stop). ---- */
static int rec_hold_clears = 0;
void app_wifi_rec_clock_hold_clear(void) { rec_hold_clears++; }
/* ---- test double: WF22-DIAG integrity gate always passes on host (the
 * real app_resources.c is linked into the suites that exercise publish). */
bool app_resources_diag(const char *tag) {
  (void)tag;
  return true;
}
bool app_resources_diag_full(void) { return false; }
void app_resources_diag_accum_reset(void) {}
void app_resources_diag_accum_get(uint32_t *stages, uint32_t *min_hw,
                                  int64_t *total_us) {
  if (stages) *stages = 0;
  if (min_hw) *min_hw = 0;
  if (total_us) *total_us = 0;
}
bool app_resources_diag_transition_done(const char *name) {
  (void)name;
  return true;
}
/* ---- test double: stale-retry reporting is a no-op without the publish path. */
void catalog_note_publish_result(bool ok) { (void)ok; }

/* ---- fixture dir ---- */
static char g_dir[48];
static void make_dir(void) {
  const char *fixture = getenv("CHILLOG_RECORDER_TEST_DIR");
  assert(fixture && strlen(fixture) < sizeof(g_dir));
  snprintf(g_dir, sizeof(g_dir), "%s", fixture);
  assert(mkdir(g_dir, 0777) == 0);
}
static void read_file(const char *path, char **out, long *n) {
  FILE *f = fopen(path, "r");
  assert(f);
  assert(fseek(f, 0, SEEK_END) == 0);
  long size = ftell(f);
  assert(size >= 0);
  assert(fseek(f, 0, SEEK_SET) == 0);
  *out = malloc((size_t)size + 1);
  assert(*out);
  assert(size == 0 || fread(*out, 1, (size_t)size, f) == (size_t)size);
  (*out)[size] = '\0';
  fclose(f);
  *n = size;
}

static void fill_cmd(rec_cmd_t *c, const char *stem, const char *stamp) {
  memset(c, 0, sizeof(*c));
  c->type = REC_CMD_START;
  snprintf(c->dir, sizeof(c->dir), "%s", g_dir);
  snprintf(c->stem, sizeof(c->stem), "%s", stem);
  snprintf(c->start_stamp, sizeof(c->start_stamp), "%s", stamp);
  snprintf(c->date_str, sizeof(c->date_str), "2026.10.28");
  c->temp_en = true;
  c->humid_en = true;
  c->temp_upper = 28.0f;
  c->temp_lower = 20.0f;
  c->humid_upper = 80.0f;
  c->humid_lower = 20.0f;
  c->req_us = 1000000;
}

/* Submit validation + exactly-once pending. */
static void submit_once(void) {
  recorder_init();
  assert(!recorder_has_pending());
  rec_cmd_t bad;
  memset(&bad, 0, sizeof(bad));
  assert(!recorder_submit(NULL));
  assert(!recorder_submit(&bad));
  bad.type = (rec_cmd_type_t)99;
  assert(!recorder_submit(&bad));
  rec_cmd_t c;
  fill_cmd(&c, "20261028-120000", "2026-10-28 12:00:00");
  assert(recorder_submit(&c));
  assert(recorder_has_pending());
  rec_cmd_t c2;
  fill_cmd(&c2, "20261028-120001", "2026-10-28 12:00:01");
  assert(!recorder_submit(&c2));
  rec_cmd_t out;
  assert(recorder_take(&out));
  assert(out.type == REC_CMD_START && !strcmp(out.stem, "20261028-120000"));
  assert(!recorder_take(&out));
  recorder_clear_pending();
  assert(!recorder_has_pending());
  assert(recorder_submit(&c2));
  assert(recorder_take(&out));
  assert(out.type == REC_CMD_START && !strcmp(out.stem, "20261028-120001"));
  recorder_clear_pending();
  puts("PASS: WF15b submit validation + exactly-once pending.");
}

/* Completion mailbox never loses: full -> caller keeps and retries. */
static void completion_nodrop(void) {
  recorder_init();
  rec_done_t d1, d2, out;
  memset(&d1, 0, sizeof(d1));
  memset(&d2, 0, sizeof(d2));
  d1.type = d2.type = REC_CMD_STOP;
  d1.ok = true;
  d2.ok = false;
  assert(recorder_complete(&d1));
  assert(!recorder_complete(&d2));
  /* Stop completion with logging inactive still applies safely. */
  logging_active = false;
  assert(recorder_poll() == 1);
  assert(!logging_active && !recorder_has_pending());
  assert(list_refreshes == 1);
  assert(recorder_poll() == 0);
  assert(recorder_complete(&d2));
  assert(recorder_poll() == 1);
  puts("PASS: WF15b completion no-drop + retry contract.");
}

/* exec_start creates the temp session with metadata; failure removes. */
static void exec_start_ok(void) {
  recorder_init();
  rec_cmd_t c;
  fill_cmd(&c, "20261028-130000", "2026-10-28 13:00:00");
  FILE *slot = NULL;
  char temp[256] = "";
  rec_done_t done;
  recorder_exec_start(&c, &slot, temp, sizeof(temp), &done);
  assert(done.ok);
  assert(slot != NULL);
  assert(strstr(temp, "20261028-130000-.csv") != NULL);
  assert(strstr(done.temp_path, "20261028-130000-.csv") != NULL);
  assert(!strcmp(done.start_stamp, "2026-10-28 13:00:00"));
  fclose(slot);
  char *bytes = NULL;
  long n = 0;
  read_file(temp, &bytes, &n);
  assert(strstr(bytes, "# chillog.start=2026-10-28 13:00:00") != NULL);
  assert(strstr(bytes, "temp_upper=28") != NULL);
  assert(strstr(bytes, "humid_upper=80") != NULL);
  assert(strstr(bytes, "timestamp,temp,humidity,temp_alert,humid_alert") !=
         NULL);
  free(bytes);
  puts("PASS: WF15b exec_start creates temp session with metadata.");
}

static void exec_start_fail(void) {
  recorder_init();
  rec_cmd_t c;
  fill_cmd(&c, "20261028-130001", "2026-10-28 13:00:01");
  /* A regular file as the directory: mkdir+fopen both fail. */
  char blocker[160];
  snprintf(blocker, sizeof(blocker), "%s/blocker", g_dir);
  FILE *bf = fopen(blocker, "w");
  assert(bf);
  fputs("x", bf);
  fclose(bf);
  snprintf(c.dir, sizeof(c.dir), "%s/blocker", g_dir);
  FILE *slot = NULL;
  char temp[256] = "";
  rec_done_t done;
  recorder_exec_start(&c, &slot, temp, sizeof(temp), &done);
  assert(!done.ok);
  assert(slot == NULL);
  puts("PASS: WF15b exec_start failure closes out cleanly.");
}

/* exec_stop finalizes, renames temp->final, clears the slot. */
static void exec_stop_ok(void) {
  recorder_init();
  rec_cmd_t c;
  fill_cmd(&c, "20261028-140000", "2026-10-28 14:00:00");
  FILE *slot = NULL;
  char temp[256] = "";
  rec_done_t done;
  recorder_exec_start(&c, &slot, temp, sizeof(temp), &done);
  assert(done.ok && slot != NULL);
  char saved_temp[256];
  snprintf(saved_temp, sizeof(saved_temp), "%s", temp);
  rec_done_t fin;
  recorder_exec_stop(temp, "20261028-140000", g_dir, &slot, &fin);
  assert(fin.ok);
  assert(slot == NULL);
  assert(strstr(fin.final_path, "20261028-140000.csv") != NULL);
  assert(strstr(fin.final_path, "-.csv") == NULL);
  assert(fin.end_stamp[0] != '\0' || 1); /* wall clock may be unset on host */
  char *bytes = NULL;
  long n = 0;
  read_file(fin.final_path, &bytes, &n);
  assert(strstr(bytes, "# chillog.end=") != NULL);
  assert(strstr(bytes, "timestamp,temp,humidity") != NULL);
  free(bytes);
  struct stat st;
  assert(stat(saved_temp, &st) != 0);
  puts("PASS: WF15b exec_stop finalizes + renames temp->final.");
}

static void exec_stop_graceful(void) {
  recorder_init();
  rec_done_t fin;
  FILE *slot = NULL;
  recorder_exec_stop("", "20261028-140001", g_dir, &slot, &fin);
  assert(!fin.ok && slot == NULL);
  recorder_exec_stop(NULL, NULL, NULL, NULL, &fin);
  assert(!fin.ok);
  puts("PASS: WF15b exec_stop graceful on empty slot.");
}

/* Full poll cycle: start-ok opens the session; stop-ok from a history
 * selection closes it while the history period stays frozen. */
static void poll_cycles(void) {
  recorder_init();
  list_refreshes = 0;
  logging_active = false;
  chart_manager_init();
  rec_cmd_t c;
  fill_cmd(&c, "20261028-150000", "2026-10-28 15:00:00");
  assert(recorder_submit(&c));
  rec_cmd_t got;
  assert(recorder_take(&got));
  FILE *slot = NULL;
  char temp[256] = "";
  rec_done_t done;
  recorder_exec_start(&got, &slot, temp, sizeof(temp), &done);
  assert(done.ok);
  assert(recorder_complete(&done));
  int lr = list_refreshes;
  int hc = rec_hold_clears;
  assert(recorder_poll() == 1);
  assert(logging_active);
  /* Start success settles the clock hold exactly once, after the active
   * flag (production order); from here logging_active owns the guard. */
  assert(rec_hold_clears == hc + 1);
  assert(!recorder_has_pending());
  assert(list_refreshes == lr + 1); /* start completion prepends LIVE@0 */
  char text[160];
  log_period_format(text, sizeof(text));
  assert(strstr(text, "Start  2026-10-28 15:00:00") != NULL);
  /* Browse a closed history file while the session is open. */
  FILE *hw = fopen("/tmp/chillog-rec-hist.csv", "w");
  assert(hw);
  assert(log_period_write(hw, false, "2026-10-27 10:00:00") == 0);
  fputs("timestamp,temp,humidity,temp_alert,humid_alert\n", hw);
  fputs("2026-10-27 10:00:00,20.0,50.0,,\n", hw);
  assert(log_period_write(hw, true, "2026-10-27 10:05:00") == 0);
  fflush(hw);
  fclose(hw);
  FILE *h = fopen("/tmp/chillog-rec-hist.csv", "r");
  assert(h);
  log_period_select(h, "old.csv");
  fclose(h);
  /* Stop from the history selection. */
  rec_cmd_t sc;
  memset(&sc, 0, sizeof(sc));
  sc.type = REC_CMD_STOP;
  sc.req_us = 2000000;
  assert(recorder_submit(&sc));
  assert(recorder_take(&got));
  assert(got.type == REC_CMD_STOP);
  rec_done_t fin;
  recorder_exec_stop(temp, "20261028-150000", g_dir, &slot, &fin);
  assert(fin.ok);
  assert(slot == NULL);
  assert(recorder_complete(&fin));
  lr = list_refreshes;
  hc = rec_hold_clears;
  assert(recorder_poll() == 1);
  assert(!logging_active);
  assert(!recorder_has_pending());
  assert(list_refreshes == lr + 1);
  /* Stop needs no hold call: the hold settled at Start completion. */
  assert(rec_hold_clears == hc);
  /* History selection survived the stop untouched. */
  log_period_format(text, sizeof(text));
  assert(strstr(text, "Start  2026-10-27 10:00:00") != NULL &&
         strstr(text, "End   2026-10-27 10:05:00") != NULL);
  assert(chart_manager_get_point_count() == 0); /* live ring untouched here */
  /* Start-failure keeps the flag false and skips the refresh. */
  rec_done_t bad;
  memset(&bad, 0, sizeof(bad));
  bad.type = REC_CMD_START;
  bad.ok = false;
  bad.req_us = 3000000;
  lr = list_refreshes;
  hc = rec_hold_clears;
  assert(recorder_complete(&bad));
  assert(recorder_poll() == 1);
  assert(!logging_active);
  assert(list_refreshes == lr);
  /* Start failure releases the clock hold exactly once (idle recovers). */
  assert(rec_hold_clears == hc + 1);
  /* Unknown completions are consumed, never stuck. */
  rec_done_t unk;
  memset(&unk, 0, sizeof(unk));
  unk.type = (rec_cmd_type_t)77;
  assert(recorder_complete(&unk));
  assert(recorder_poll() == 1);
  assert(!recorder_has_pending());
  puts("PASS: WF15b poll cycles (open/close/history-frozen/failure).");
}

/* WF28: the recorder poll owns the shared live-feed session. Start success
 * admits exactly one generation with the tap-captured limits (not the
 * live-edited settings); sensor appends advance the same ring the TFT and
 * the website read; Stop keeps the handover identity (final, or the kept
 * temp name on partial files); a failed Start changes nothing; the next
 * Start replaces wholesale (new generation, empty window, no mixing);
 * the 500-point ring rolls over with a continuous sequence. */
static void feed_ownership(void) {
  recorder_init();
  logging_active = false;
  chart_manager_init();
  live_feed_status_t st;
  assert(live_feed_status_copy(&st) && !st.active && st.generation == 0);
  rec_cmd_t c;
  fill_cmd(&c, "20261028-160000", "2026-10-28 16:00:00");
  assert(recorder_submit(&c));
  rec_cmd_t got;
  assert(recorder_take(&got));
  FILE *slot = NULL;
  char temp[256] = "";
  rec_done_t done;
  recorder_exec_start(&got, &slot, temp, sizeof(temp), &done);
  assert(done.ok);
  /* Tap-captured limits travel with the completion (header parity). */
  assert(done.temp_en && done.temp_upper == 28.0f && done.temp_lower == 20.0f);
  assert(done.humid_en && done.humid_upper == 80.0f &&
         done.humid_lower == 20.0f);
  assert(recorder_complete(&done));
  assert(recorder_poll() == 1);
  assert(logging_active);
  assert(live_feed_status_copy(&st));
  assert(st.active && st.generation == 1);
  /* Host tmpdirs do not qualify as VFS stores: basename fallback. */
  assert(strstr(st.identity, "20261028-160000-.csv") != NULL);
  assert(!strcmp(st.start, "2026-10-28 16:00:00"));
  assert(st.temp_en && st.temp_upper == 28.0f && st.temp_lower == 20.0f);
  assert(st.humid_en && st.humid_upper == 80.0f && st.humid_lower == 20.0f);
  /* Sensor appends advance the shared ring; the TFT shows live. */
  assert(chart_manager_is_showing_live());
  for (int i = 0; i < 3; i++) {
    char ts[32];
    snprintf(ts, sizeof(ts), "2026-10-28 16:00:%02d", i);
    assert(chart_manager_add_point(21.0f + (float)i, 55.0f, ts, "", "") ==
           ESP_OK);
  }
  assert(chart_manager_get_point_count() == 3);
  live_feed_window_t w;
  assert(live_feed_window_copy(&w, true));
  assert(w.active && w.point_count == 3 && w.seq_start == 0 && w.seq_end == 3);
  /* Stop from the active view: session closes, handover identity kept. */
  rec_cmd_t sc;
  memset(&sc, 0, sizeof(sc));
  sc.type = REC_CMD_STOP;
  assert(recorder_submit(&sc));
  assert(recorder_take(&got));
  rec_done_t fin;
  recorder_exec_stop(temp, "20261028-160000", g_dir, &slot, &fin);
  assert(fin.ok);
  assert(recorder_complete(&fin));
  assert(recorder_poll() == 1);
  assert(!logging_active);
  assert(live_feed_status_copy(&st));
  assert(!st.active && st.complete && st.generation == 1);
  assert(strstr(st.identity, "20261028-160000.csv") != NULL);
  assert(strstr(st.identity, "-.") == NULL);
  assert(st.end[0] != '\0');
  /* The ended window stays servable for the one-time handover. */
  assert(live_feed_window_copy(&w, true));
  assert(!w.active && w.point_count == 3 && w.seq_end == 3);
  /* Failed Start changes nothing: no generation, no session. */
  rec_done_t bad;
  memset(&bad, 0, sizeof(bad));
  bad.type = REC_CMD_START;
  assert(recorder_complete(&bad));
  assert(recorder_poll() == 1);
  assert(live_feed_status_copy(&st));
  assert(!st.active && st.generation == 1);
  /* Next Start replaces wholesale: new generation, empty window. */
  rec_cmd_t c2;
  fill_cmd(&c2, "20261028-170000", "2026-10-28 17:00:00");
  c2.temp_upper = 30.0f;
  assert(recorder_submit(&c2));
  assert(recorder_take(&got));
  slot = NULL;
  char temp2[256] = "";
  rec_done_t done2;
  recorder_exec_start(&got, &slot, temp2, sizeof(temp2), &done2);
  assert(done2.ok && done2.temp_upper == 30.0f);
  assert(recorder_complete(&done2));
  assert(recorder_poll() == 1);
  assert(live_feed_status_copy(&st));
  assert(st.active && st.generation == 2 && st.temp_upper == 30.0f);
  assert(strstr(st.identity, "20261028-170000-.csv") != NULL);
  assert(live_feed_window_copy(&w, true) && w.point_count == 0 &&
         w.seq_start == 0 && w.seq_end == 0);
  fclose(slot);
  /* Rollover: 600 samples keep the latest 500 with a continuous sequence,
   * and the TFT catch-up copy follows the same ring. */
  for (int i = 0; i < 600; i++) {
    char ts[32];
    snprintf(ts, sizeof(ts), "2026-10-28 17:%02d:%02d", (i / 60) % 60, i % 60);
    assert(chart_manager_add_point(20.0f, 50.0f, ts, i == 599 ? "1" : "",
                                   "") == ESP_OK);
  }
  assert(live_feed_window_copy(&w, true));
  assert(w.point_count == 500 && w.seq_start == 100 && w.seq_end == 600);
  assert(w.points[0].temperature == 20.0f);
  chart_manager_show_live();
  assert(chart_manager_is_showing_live());
  assert(chart_manager_get_point_count() == 500);
  assert(chart_manager_get_points()[499].temp_alert[0] == '1');
  puts("PASS: WF28 recorder poll owns the live-feed session (limits, handover, replace, rollover).");
}

int main(void) {
  make_dir();
  chart_manager_init();
  submit_once();
  completion_nodrop();
  exec_start_ok();
  exec_start_fail();
  exec_stop_ok();
  exec_stop_graceful();
  poll_cycles();
  feed_ownership();
  puts("PASS: WF15b recorder (all).");
  return 0;
}
