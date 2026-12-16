/* WF17 boot-loop regression: the UI tick polls BEFORE any saved-load request.
 *
 * Linked production code: eez-flow.cpp (real Flow engine + EEZ store),
 * ui.c + images.c + ui_image_*.c + screens.c + vars.c, chart_manager.c +
 * log_period.c, app_flow_glue.cpp (list/dispatch + chart worker), vendored
 * LVGL. Fixture FS only. No target, no recordings.
 *
 * Scenario (mirrors the device failure exactly):
 *  1. At process start the handoff queues are NULL (no Flow/list/selection
 *     has ever run — the static initial state, same as boot with empty
 *     storage). The FIRST call in main() is the production
 *     chart_handoff_poll(), i.e. the 20 ms UI tick firing before any
 *     saved-selection request. Under the strict host queue fixture (NULL
 *     aborts, like target FreeRTOS configASSERT) the pre-fix code aborts
 *     here — the test binary dies exactly like the device boot loop.
 *  2. Afterwards the normal path runs: one saved CSV in the fixture store,
 *     list refresh, direct saved-selection request (the same public
 *     update_chart_with_selected_file() the tick path calls), background
 *     worker scan, polled publication. Points must land intact and later
 *     polls on the drained queue must stay no-ops.
 */
#include "app_flow_glue.h"
#include "chart_manager.h"
#include "log_period.h"
#include "lvgl.h"
#include "ui/screens.h"
#include "ui/ui.h"
#include "ui/vars.h"
#include <assert.h>
#include <dirent.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* ---- linker-only action stubs (never fired; abort if they are) ---- */
void action_delete_current_log(lv_event_t *e) {
  (void)e;
  assert(!"boot-poll test never fires delete actions");
}
void action_delete_all_logs(lv_event_t *e) {
  (void)e;
  assert(!"boot-poll test never fires delete-all");
}
void action_start_logging(lv_event_t *e) {
  (void)e;
  assert(!"boot-poll test never fires Start");
}
void action_stop_logging(lv_event_t *e) {
  (void)e;
  assert(!"boot-poll test never fires Stop");
}

/* ---- backlight stub (vars setter calls it; no display power here) ---- */
void app_set_backlight_percent(int32_t percent) { (void)percent; }

/* ---- no live session in this test; empty label exercises the saved path - */
const char *chillog_live_display_date(void) { return ""; }

/* ---- fixed theme colors (appearance not under test) ---- */
lv_color_t theme_panel(void) { return lv_color_black(); }
lv_color_t theme_line(void) { return lv_color_black(); }
lv_color_t theme_temp(void) { return lv_color_black(); }
lv_color_t theme_humid(void) { return lv_color_black(); }

/* ---- dummy display ---- */
static lv_display_t *bp_display;
static uint8_t bp_buf[480u * 272u * 2u];
static void bp_flush(lv_display_t *d, const lv_area_t *a, uint8_t *px) {
  (void)d;
  (void)a;
  (void)px;
  lv_display_flush_ready(d);
}
static void bp_pump(unsigned ms) {
  for (unsigned i = 0; i < ms; i += 10) {
    eez_flow_tick();
    tick_screen(0);
    lv_tick_inc(10);
    lv_timer_handler();
  }
}

/* ---- fopen redirect: basename registry, read-only per open ---- */
#define BP_REG_MAX 4
static char bp_reg_name[BP_REG_MAX][128];
static char bp_reg_path[BP_REG_MAX][256];
static int bp_reg_n = 0;
static void bp_reg(const char *name, const char *path) {
  assert(bp_reg_n < BP_REG_MAX);
  snprintf(bp_reg_name[bp_reg_n], sizeof(bp_reg_name[0]), "%s", name);
  snprintf(bp_reg_path[bp_reg_n], sizeof(bp_reg_path[0]), "%s", path);
  bp_reg_n++;
}
FILE *bp_test_fopen(const char *path, const char *mode) {
  assert(path && strstr(path, "/storage/logs/"));
  const char *s = strrchr(path, '/');
  const char *base = s ? s + 1 : path;
  for (int i = 0; i < bp_reg_n; i++) {
    if (!strcmp(bp_reg_name[i], base)) {
      FILE *r = fopen(bp_reg_path[i], "r");
      assert(r);
      return r;
    }
  }
  return fopen(path, mode);
}

/* ---- fixture ---- */
#define BP_DIR "/tmp/chillog-bootpoll-fs"
static void bp_write_csv(const char *name, int rows, float temp, float humid) {
  char path[256];
  snprintf(path, sizeof(path), "%s/%s", BP_DIR, name);
  FILE *f = fopen(path, "w");
  assert(f);
  fprintf(f, "# chillog.start=2026-10-29 08:00:00\n");
  fputs("timestamp,temp,humidity,temp_alert,humid_alert\n", f);
  for (int i = 0; i < rows; i++)
    fprintf(f, "2026-10-29 08:%02d:%02d,%.1f,%.1f,,\n", (i / 60) % 60, i % 60,
            temp, humid);
  fprintf(f, "# chillog.end=2026-10-29 08:%02d:%02d\n", (rows / 60) % 60,
          rows % 60);
  fclose(f);
  bp_reg(name, path);
}

extern const uint8_t assets[];
extern const ext_img_desc_t images[];
static ActionExecFunc bp_actions[] = {
    action_delete_current_log,
    action_delete_all_logs,
    action_start_logging,
    action_stop_logging,
};

int main(void) {
  /* STEP 1 — device scenario: empty storage, no selection ever ran, queues
   * are still NULL (static initial state). The production UI tick calls
   * chart_handoff_poll() unconditionally, so this must return. Under the
   * strict host queue fixture the pre-WF17-fix code aborts the process
   * here, exactly like the target boot loop. */
  chart_handoff_poll();
  printf("PASS: WF17 pre-creation poll returns (no queues yet).\n");

  /* STEP 2 — normal path after queues exist. */
  lv_init();
  bp_display = lv_display_create(480, 272);
  assert(bp_display);
  lv_display_set_color_format(bp_display, LV_COLOR_FORMAT_RGB565);
  lv_display_set_buffers(bp_display, bp_buf, NULL, sizeof(bp_buf),
                         LV_DISPLAY_RENDER_MODE_FULL);
  lv_display_set_flush_cb(bp_display, bp_flush);
  eez_flow_init(assets, 18820, (lv_obj_t **)&objects, sizeof(objects), images,
                6, bp_actions);
  create_screens();
  lv_screen_load(objects.main);
  bp_pump(200);

  /* Disposable fixture dir: exactly one saved recording, never a live one. */
  mkdir(BP_DIR, 0777);
  {
    DIR *cd = opendir(BP_DIR);
    if (cd) {
      struct dirent *ce;
      while ((ce = readdir(cd)) != NULL) {
        if (ce->d_name[0] == '.')
          continue;
        char cp[300];
        snprintf(cp, sizeof(cp), "%s/%s", BP_DIR, ce->d_name);
        remove(cp);
      }
      closedir(cd);
    }
  }
  bp_reg_n = 0;
  bp_write_csv("boot_poll.csv", 20, 21.5f, 50.0f);

  set_var_storage_available(true);
  set_var_temperature_unit_measurement_is_celsius(true);
  set_var_logging_active(false);
  chart_manager_init();
  update_log_files_list();
  assert(chillog_nav_list_size() == 1);
  char entry[128];
  assert(chillog_nav_entry_at(0, entry, sizeof(entry)));
  assert(!strcmp(entry, "boot_poll.csv"));

  /* Same public entry the tick path calls on a saved selection. */
  set_var_current_log_index(0);
  update_chart_with_selected_file();

  /* Poll until the background worker's result publishes (then keep polling
   * the drained queue: must stay a quiet no-op, never an abort). */
  bool settled = false;
  for (int i = 0; i < 200; i++) {
    bp_pump(50);
    chart_handoff_poll();
    if (chart_manager_get_point_count() == 20 &&
        chart_manager_get_points()[0].temperature == 21.5f) {
      settled = true;
      break;
    }
  }
  assert(settled);
  assert(!chart_manager_is_showing_live());
  for (int i = 0; i < 5; i++) {
    chart_handoff_poll();
    assert(chart_manager_get_point_count() == 20);
  }
  printf("PASS: WF17 post-creation poll publishes 20 points, then idles.\n");
  printf("ALL WF17 BOOT-POLL GATES PASS.\n");
  return 0;
}
