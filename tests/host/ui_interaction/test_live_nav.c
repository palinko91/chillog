/* WF15b LIVE navigation through the COMPLETE production path.
 *
 * Linked production code: eez-flow.cpp (real Flow engine + EEZ store),
 * ui.c (assets/images/actions table shape), images.c + ui_image_*.c,
 * screens.c (widgets + tick + event handlers), vars.c (all state vars),
 * chart_manager.c + log_period.c (view/period/limits), app_flow_glue.cpp
 * (list/display/dispatch + chart worker), vendored LVGL. The only virtual
 * parts are the display (dummy flush) and fixed theme colors; threshold
 * and unit state use the real vars.
 *
 * The Start/Stop action-linker stubs abort if ever fired: this test never
 * presses those buttons (control ownership is covered by test_recorder.c on
 * device wiring by the final capture). Prev/Next buttons ARE pressed for
 * real (lv_obj_send_event RELEASED) through the real graph, real bounds and
 * real Disabled evaluation on the real tick path.
 *
 * Covers: LIVE@0 while logging (membership independent of fs order/temp
 * shape/clock names); 0->1->2->3->2->1->0 with real loads, periods and
 * Disabled states; 600-sample frozen history + return-to-LIVE catch-up
 * without mixing; stop from history and from LIVE with rename/selection
 * stability; closed-file bytes; settings untouched by browsing.
 * Disposable /tmp fixtures only. No target, no recordings.
 */
#include "app_flow_glue.h"
#include "chart_manager.h"
#include "log_period.h"
#include "lvgl.h"
#include "ui/screens.h"
#include "ui/ui.h"
#include "ui/vars.h"
#include <assert.h>
#include <math.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <dirent.h>

/* ---- linker-only action stubs (never fired; abort if they are) ---- */
void action_delete_current_log(lv_event_t *e) {
  (void)e;
  assert(!"nav test never fires delete actions");
}
void action_delete_all_logs(lv_event_t *e) {
  (void)e;
  assert(!"nav test never fires delete actions");
}
void action_start_logging(lv_event_t *e) {
  (void)e;
  assert(!"nav test never fires Start (recorder suite owns control)");
}
void action_stop_logging(lv_event_t *e) {
  (void)e;
  assert(!"nav test never fires Stop (recorder suite owns control)");
}

/* ---- backlight stub (vars setter calls it; no display power here) ---- */
void app_set_backlight_percent(int32_t percent) { (void)percent; }

/* ---- live label stub: test sets the TFT label manually (Start-tap
 * equivalent); empty here exercises the preserve path in update_display_date.
 * Production links actions.cpp where this returns s_start_date_str. ---- */
const char *chillog_live_display_date(void) { return ""; }

/* ---- fixed theme colors (appearance not under test) ---- */
lv_color_t theme_panel(void) { return lv_color_black(); }
lv_color_t theme_line(void) { return lv_color_black(); }
lv_color_t theme_temp(void) { return lv_color_black(); }
lv_color_t theme_humid(void) { return lv_color_black(); }

/* ---- dummy display ---- */
static lv_display_t *nav_display;
static uint8_t nav_buf[480u * 272u * 2u];
static void nav_flush(lv_display_t *d, const lv_area_t *a, uint8_t *px) {
  (void)d;
  (void)a;
  (void)px;
  lv_display_flush_ready(d);
}
static void nav_pump(unsigned ms) {
  for (unsigned i = 0; i < ms; i += 10) {
    eez_flow_tick();
    tick_screen(0);
    lv_tick_inc(10);
    lv_timer_handler();
  }
}

/* ---- fopen redirect: registry of closed fixtures, read-only per open ---- */
#define NAV_REG_MAX 16
static char nav_reg_name[NAV_REG_MAX][128];
static char nav_reg_path[NAV_REG_MAX][256];
static int nav_reg_n = 0;
static void nav_reg(const char *name, const char *path) {
  assert(nav_reg_n < NAV_REG_MAX);
  snprintf(nav_reg_name[nav_reg_n], sizeof(nav_reg_name[0]), "%s", name);
  snprintf(nav_reg_path[nav_reg_n], sizeof(nav_reg_path[0]), "%s", path);
  nav_reg_n++;
}
FILE *nav_test_fopen(const char *path, const char *mode) {
  assert(path && strstr(path, "/storage/logs/"));
  const char *s = strrchr(path, '/');
  const char *base = s ? s + 1 : path;
  for (int i = 0; i < nav_reg_n; i++) {
    if (!strcmp(nav_reg_name[i], base)) {
      FILE *r = fopen(nav_reg_path[i], "r");
      assert(r);
      return r;
    }
  }
  return fopen(path, mode);
}

/* ---- fixtures ---- */
#define NAV_DIR "/tmp/chillog-livenav-fs"
static void nav_write_csv(const char *name, int rows, float temp, float humid,
                          const char *limits) {
  char path[256];
  snprintf(path, sizeof(path), "%s/%s", NAV_DIR, name);
  FILE *f = fopen(path, "w");
  assert(f);
  fprintf(f, "# chillog.start=2026-10-27 10:00:00\n");
  if (limits)
    fputs(limits, f);
  fputs("timestamp,temp,humidity,temp_alert,humid_alert\n", f);
  for (int i = 0; i < rows; i++)
    fprintf(f, "2026-10-27 10:%02d:%02d,%.1f,%.1f,,\n", (i / 60) % 60, i % 60,
            temp, humid);
  fprintf(f, "# chillog.end=2026-10-27 10:%02d:%02d\n", (rows / 60) % 60,
          rows % 60);
  fclose(f);
  nav_reg(name, path);
}
/* Live-session temp file mirroring production recorder_exec_start: header
 * carries the session start stamp, rows use session timestamps, no end
 * marker until Stop appends it (production log_period_write end). */
static void nav_write_session(const char *name, int rows, float temp,
                              float humid, const char *start_stamp) {
  char path[256];
  snprintf(path, sizeof(path), "%s/%s", NAV_DIR, name);
  FILE *f = fopen(path, "w");
  assert(f);
  fprintf(f, "# chillog.start=%s\n", start_stamp);
  fputs("timestamp,temp,humidity,temp_alert,humid_alert\n", f);
  for (int i = 0; i < rows; i++)
    fprintf(f, "2026-10-28 15:00:%02d,%.1f,%.1f,,\n", i % 60, temp, humid);
  fclose(f);
  nav_reg(name, path);
}
/* Production Stop appends the end marker to the open file before rename. */
static void nav_append_end(const char *path, const char *end_stamp) {
  FILE *f = fopen(path, "a");
  assert(f);
  fprintf(f, "# chillog.end=%s\n", end_stamp);
  fclose(f);
}
static void nav_snap(const char *name, char **out, long *n) {
  char path[256];
  snprintf(path, sizeof(path), "%s/%s", NAV_DIR, name);
  FILE *f = fopen(path, "r");
  assert(f);
  assert(fseek(f, 0, SEEK_END) == 0);
  long size = ftell(f);
  assert(size >= 0);
  assert(fseek(f, 0, SEEK_SET) == 0);
  *out = malloc((size_t)size + 1);
  assert(*out);
  assert(size == 0 || fread(*out, 1, (size_t)size, f) == (size_t)size);
  fclose(f);
  *n = size;
}

/* ---- walk helpers ---- */
static int nav_len(void) { return chillog_nav_list_size(); }
static void nav_name(int i, char *b) {
  assert(chillog_nav_entry_at(i, b, 128));
}
static int nav_find(const char *name) {
  char b[128];
  for (int i = 0; i < nav_len(); i++) {
    nav_name(i, b);
    if (!strcmp(b, name))
      return i;
  }
  return -1;
}
static void press_next(void) {
  /* Device-faithful: a real touchscreen never delivers clicks to a DISABLED
   * button, and the graph assigns index+1 unclamped — so only press enabled.
   * Flow actions settle on the tick, so pump before the caller asserts. */
  assert(!lv_obj_has_state(objects.chart_date_next_button, LV_STATE_DISABLED));
  lv_obj_send_event(objects.chart_date_next_button, LV_EVENT_RELEASED, NULL);
  nav_pump(50);
}
static void press_prev(void) {
  assert(!lv_obj_has_state(objects.chart_date_previous_button,
                           LV_STATE_DISABLED));
  lv_obj_send_event(objects.chart_date_previous_button, LV_EVENT_RELEASED,
                    NULL);
  nav_pump(50);
}
static void nav_settle(int points, float t0) {
  /* points < 0: overview file — settle on overview flag + source rows +
   * first temp instead of an exact reduced count. */
  for (int i = 0; i < 120; i++) {
    nav_pump(50);
    chart_handoff_poll();
    if (points < 0) {
      if (chart_manager_is_overview() &&
          chart_manager_get_source_rows() == 600 &&
          chart_manager_get_point_count() > 0 &&
          chart_manager_get_point_count() <= 500 &&
          chart_manager_get_points()[0].temperature == t0)
        return;
    } else if (chart_manager_get_point_count() == points &&
               chart_manager_get_points()[0].temperature == t0) {
      return;
    }
  }
  assert(!"nav settle timeout");
}
static int nav_points_for(const char *name) {
  if (!strcmp(name, "nav_shortA.csv"))
    return 20;
  if (!strcmp(name, "nav_longB.csv"))
    return -1; /* overview: settled by flag/rows, not exact count */
  if (!strcmp(name, "nav_shortC.csv"))
    return 30;
  if (!strcmp(name, "20261028-150000.csv"))
    return 5;
  if (!strcmp(name, "20261028-150001.csv"))
    return 4;
  assert(!"unknown fixture");
  return -2;
}
static float nav_temp_for(const char *name) {
  if (!strcmp(name, "nav_shortA.csv"))
    return 20.0f;
  if (!strcmp(name, "nav_longB.csv"))
    return 25.0f;
  if (!strcmp(name, "nav_shortC.csv"))
    return 22.0f;
  if (!strcmp(name, "20261028-150000.csv"))
    return 21.0f;
  if (!strcmp(name, "20261028-150001.csv"))
    return 21.0f;
  assert(!"unknown fixture");
  return 0.0f;
}
static void nav_expect_loaded(const char *name) {
  nav_settle(nav_points_for(name), nav_temp_for(name));
  assert(!chart_manager_is_showing_live());
}

extern const uint8_t assets[];
extern const ext_img_desc_t images[];
static ActionExecFunc nav_actions[] = {
    action_delete_current_log,
    action_delete_all_logs,
    action_start_logging,
    action_stop_logging,
};

int main(void) {
  lv_init();
  nav_display = lv_display_create(480, 272);
  assert(nav_display);
  lv_display_set_color_format(nav_display, LV_COLOR_FORMAT_RGB565);
  lv_display_set_buffers(nav_display, nav_buf, NULL, sizeof(nav_buf),
                         LV_DISPLAY_RENDER_MODE_FULL);
  lv_display_set_flush_cb(nav_display, nav_flush);
  eez_flow_init(assets, 18820, (lv_obj_t **)&objects, sizeof(objects), images,
                6, nav_actions);
  create_screens();
  lv_screen_load(objects.main);
  nav_pump(200);

  /* Disposable fixture dir: clear stale files from prior runs so the list
   * size assertions see exactly this run's fixtures. Only this /tmp path. */
  mkdir(NAV_DIR, 0777);
  {
    DIR *cd = opendir(NAV_DIR);
    if (cd) {
      struct dirent *ce;
      while ((ce = readdir(cd)) != NULL) {
        if (ce->d_name[0] == '.')
          continue;
        char cp[300];
        snprintf(cp, sizeof(cp), "%s/%s", NAV_DIR, ce->d_name);
        remove(cp);
      }
      closedir(cd);
    }
  }
  nav_reg_n = 0;
  nav_write_csv("nav_shortA.csv", 20, 20.0f, 50.0f,
                "# temp_upper=30.0,temp_lower=10.0,humid_upper=80.0,humid_lower=20.0\n");
  nav_write_csv("nav_longB.csv", 600, 25.0f, 55.0f, NULL);
  nav_write_csv("nav_shortC.csv", 30, 22.0f, 52.0f, NULL);
  nav_write_session("20261028-150000-.csv", 5, 21.0f, 51.0f,
                    "2026-10-28 15:00:00");
  char *snapA = NULL, *snapB = NULL, *snapC = NULL;
  long nA = 0, nB = 0, nC = 0;
  nav_snap("nav_shortA.csv", &snapA, &nA);
  nav_snap("nav_longB.csv", &snapB, &nB);
  nav_snap("nav_shortC.csv", &snapC, &nC);

  /* Recording starts: LIVE owns position 0, temp excluded by identity.
   * Limits are configured while idle (as a real Start tap snapshots them);
   * the vars lock refuses writes once logging is active. */
  set_var_storage_available(true);
  set_var_temperature_unit_measurement_is_celsius(true);
  set_var_temp_upper_threshold(99.0f);
  set_var_temp_lower_threshold(-99.0f);
  set_var_humidity_upper_threshold(98.0f);
  set_var_humidity_lower_threshold(2.0f);
  set_var_temp_threshold_enabled(true);
  set_var_humidity_threshold_enabled(true);
  set_var_logging_active(true);
  log_period_begin(NAV_DIR "/20261028-150000-.csv", "2026-10-28 15:00:00");
  chart_manager_init();
  set_var_display_date_current_log("2026.10.28");
  update_log_files_list();
  assert(nav_len() == 4);
  char e0[128];
  nav_name(0, e0);
  assert(!strcmp(e0, "LIVE"));
  assert(nav_find("20261028-150000-.csv") < 0);
  assert(nav_find("nav_shortA.csv") > 0 && nav_find("nav_longB.csv") > 0 &&
         nav_find("nav_shortC.csv") > 0);
  /* Prev disabled at LIVE; Next enabled (real Disabled evaluation). */
  nav_pump(100);
  assert(lv_obj_has_state(objects.chart_date_previous_button,
                          LV_STATE_DISABLED));
  assert(!lv_obj_has_state(objects.chart_date_next_button,
                           LV_STATE_DISABLED));
  /* Selecting LIVE resolves to the live buffer, label untouched. */
  set_var_current_log_index(0);
  nav_pump(100);
  chart_handoff_poll();
  assert(chart_manager_is_showing_live());
  assert(!strcmp(get_var_display_date_current_log(), "2026.10.28"));
  /* Live samples arrive. */
  for (int i = 0; i < 5; i++) {
    char ts[32];
    snprintf(ts, sizeof(ts), "2026-10-28 15:00:%02d", i);
    assert(chart_manager_add_point(40.0f + (float)i * 0.1f, 60.0f, ts, "",
                                   "") == ESP_OK);
  }
  if (chart_manager_is_showing_live())
    assert(chart_manager_update_chart(objects.chart_temp_humidity) == ESP_OK);
  nav_pump(60);
  assert(chart_manager_get_point_count() == 5);

  /* Walk 0->1->2->3 with REAL Prev/Next presses and real loads. */
  press_next();
  assert(get_var_current_log_index() == 1);
  char n1[128];
  nav_name(1, n1);
  nav_settle(nav_points_for(n1), nav_temp_for(n1));
  press_next();
  assert(get_var_current_log_index() == 2);
  char n2[128];
  nav_name(2, n2);
  nav_settle(nav_points_for(n2), nav_temp_for(n2));
  press_next();
  assert(get_var_current_log_index() == 3);
  assert(get_var_current_log_index() >= nav_len() - 1);
  char n3[128];
  nav_name(3, n3);
  nav_settle(nav_points_for(n3), nav_temp_for(n3));
  /* Next disabled at the end (real evaluation): no press possible. */
  nav_pump(100);
  assert(lv_obj_has_state(objects.chart_date_next_button, LV_STATE_DISABLED));
  /* Walk back 3->2->1 with real presses. */
  press_prev();
  assert(get_var_current_log_index() == 2);
  nav_settle(nav_points_for(n2), nav_temp_for(n2));
  press_prev();
  assert(get_var_current_log_index() == 1);
  nav_settle(nav_points_for(n1), nav_temp_for(n1));
  /* Viewed file's recorded limits shown; settings vars untouched. */
  assert(get_var_temp_upper_threshold() == 99.0f);
  assert(get_var_temp_lower_threshold() == -99.0f);
  assert(get_var_humidity_upper_threshold() == 98.0f);
  assert(get_var_humidity_lower_threshold() == 2.0f);

  /* 600 more samples while viewing history: view stays frozen. */
  for (int i = 5; i < 605; i++) {
    char ts[32];
    snprintf(ts, sizeof(ts), "2026-10-28 15:%02d:%02d", (i / 60) % 60,
             i % 60);
    assert(chart_manager_add_point(40.0f + (float)i * 0.1f, 60.0f, ts, "",
                                   "") == ESP_OK);
  }
  {
    int n = chart_manager_get_point_count();
    assert(n == 20 || n == 30 || chart_manager_is_overview());
    float t0 = chart_manager_get_points()[0].temperature;
    assert(t0 == 20.0f || t0 == 22.0f || t0 == 25.0f);
  }
  /* Return to LIVE with REAL presses: latest 500, nothing historical. */
  press_prev();
  assert(get_var_current_log_index() == 0);
  nav_pump(100);
  chart_handoff_poll();
  assert(chart_manager_is_showing_live());
  assert(lv_obj_has_state(objects.chart_date_previous_button,
                          LV_STATE_DISABLED));
  assert(chart_manager_get_point_count() == 500);
  assert(chart_manager_get_points()[0].temperature == 40.0f + 105.0f * 0.1f);
  assert(chart_manager_get_points()[499].temperature == 40.0f + 604.0f * 0.1f);
  for (int i = 0; i < 500; i++) {
    float t = chart_manager_get_points()[i].temperature;
    assert(t > 49.0f && t < 101.0f);
  }
  /* Rapid burst converges on the latest selection. */
  {
    char nm[128];
    nav_name(1, nm);
    set_var_current_log_index(1);
    nav_name(2, nm);
    set_var_current_log_index(2);
    nav_name(3, nm);
    set_var_current_log_index(3);
  }
  for (int i = 0; i < 60; i++) {
    nav_pump(50);
    chart_handoff_poll();
  }
  {
    char nm[128];
    nav_name(3, nm);
    nav_expect_loaded(nm);
  }

  /* Stop from history: session closes, history selection preserved. */
  set_var_logging_active(false);
  log_period_finish("2026-10-28 15:05:00", true);
  {
    char src[256], dst[256];
    snprintf(src, sizeof(src), "%s/20261028-150000-.csv", NAV_DIR);
    snprintf(dst, sizeof(dst), "%s/20261028-150000.csv", NAV_DIR);
    nav_append_end(src, "2026-10-28 15:05:00");
    assert(rename(src, dst) == 0);
    nav_reg("20261028-150000.csv", dst);
  }
  log_period_active_renamed(NAV_DIR "/20261028-150000.csv");
  chillog_nav_recording_stopped(NAV_DIR "/20261028-150000.csv");
  assert(nav_len() == 4);
  assert(nav_find("LIVE") < 0);
  assert(nav_find("20261028-150000.csv") >= 0);
  {
    char nm[128];
    nav_name(get_var_current_log_index(), nm);
    assert(strcmp(nm, "20261028-150000.csv") != 0); /* history kept */
  }
  {
    int fi = nav_find("20261028-150000.csv");
    set_var_current_log_index(fi);
  }
  nav_expect_loaded("20261028-150000.csv");
  {
    char text[160];
    log_period_format(text, sizeof(text));
    assert(strstr(text, "Start  2026-10-28 15:00:00") != NULL &&
           strstr(text, "End   2026-10-28 15:05:00") != NULL);
  }

  /* Stop from LIVE: a LIVE-selected stop lands on the finalized file. */
  set_var_logging_active(true);
  log_period_begin(NAV_DIR "/20261028-150001-.csv", "2026-10-28 15:01:00");
  nav_write_session("20261028-150001-.csv", 4, 21.0f, 51.0f,
                    "2026-10-28 15:01:00");
  set_var_display_date_current_log("2026.10.28");
  chillog_nav_recording_started();
  assert(nav_len() == 5);
  {
    char l0[128];
    nav_name(0, l0);
    assert(!strcmp(l0, "LIVE"));
  }
  set_var_current_log_index(0);
  nav_pump(60);
  assert(chart_manager_is_showing_live());
  set_var_logging_active(false);
  log_period_finish("2026-10-28 15:02:00", true);
  {
    char src[256], dst[256];
    snprintf(src, sizeof(src), "%s/20261028-150001-.csv", NAV_DIR);
    snprintf(dst, sizeof(dst), "%s/20261028-150001.csv", NAV_DIR);
    nav_append_end(src, "2026-10-28 15:02:00");
    assert(rename(src, dst) == 0);
    nav_reg("20261028-150001.csv", dst);
  }
  log_period_active_renamed(NAV_DIR "/20261028-150001.csv");
  chillog_nav_recording_stopped(NAV_DIR "/20261028-150001.csv");
  {
    char nm[128];
    nav_name(get_var_current_log_index(), nm);
    assert(!strcmp(nm, "20261028-150001.csv"));
  }
  nav_expect_loaded("20261028-150001.csv");

  /* Closed-file bytes unchanged by all browsing/scanning. */
  {
    char *a = NULL, *b = NULL, *c = NULL;
    long x = 0, y = 0, z = 0;
    nav_snap("nav_shortA.csv", &a, &x);
    nav_snap("nav_longB.csv", &b, &y);
    nav_snap("nav_shortC.csv", &c, &z);
    assert(x == nA && !memcmp(a, snapA, (size_t)nA));
    assert(y == nB && !memcmp(b, snapB, (size_t)nB));
    assert(z == nC && !memcmp(c, snapC, (size_t)nC));
    free(a);
    free(b);
    free(c);
    free(snapA);
    free(snapB);
    free(snapC);
  }
  set_var_logging_active(false);
  printf("PASS: WF15b LIVE navigation (full path incl. Flow presses).\n");
  return 0;
}
