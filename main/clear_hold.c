// WF06 Clear-hold gesture: progress feedback + single-owner dispatch.
//
// Thresholds (unchanged release semantics):
//   < 3000 ms                    release cancels, nothing deleted
//   3000..9999 ms                release deletes the selected log once
//   >= 10000 ms                  release deletes all logs once
// Holding past 10 s never repeats: only RELEASED dispatches, exactly once.
// No deletion happens while held; reaching a marker only arms the action.
//
// Safety: press captures the selected log identity (index + filename); any
// change before release cancels. While a recording is active every press is
// refused ("Stop recording first") so the actively written file is never
// unlinked and recording is never stopped silently. Cancel also happens on
// press loss, drag-away, screen changes or an invalid target. A cancelled
// gesture needs a fresh press before it can arm again.
//
// No timers or per-frame allocation: progress is driven by the existing tick
// (~66 ms UI throttle) and the card widgets are created once by the theme
// layer. LVGL lock discipline matches theme_sync_dynamic (called from it).

#include "clear_hold.h"

#include "app_format.h"
#include "storage_logic.h"
#include "theme_manager.h"
#include "ui/actions.h"
#include "ui/screens.h"
#include "ui/vars.h"
#include "esp_log.h"
#include "esp_timer.h"

#include <stdio.h>
#include <string.h>

static const char *TAG = "CLEAR_HOLD";

#define CLEAR_HOLD_PRESS_MS 3000
#define CLEAR_HOLD_ALL_MS 10000
#define CLEAR_HOLD_UI_MIN_US 66000
#define CLEAR_HOLD_RESULT_US 3000000

static bool s_attached = false; // native owner installed, Flow detached
static bool s_holding = false;  // press captured, release not yet seen
static int64_t s_press_us = 0;
static int64_t s_last_ui_us = 0;
static int64_t s_hide_at_us = 0; // result linger deadline, 0 = none
static int32_t s_press_index = -1;
static char s_press_name[256];
// Format-reader lease held across the admitted gesture (press-capture probe
// through release dispatch or cancel): a confirmed format drains against this
// lease instead of unmounting beneath the admitted file. Released on every
// path — release, tick-cancel, screen-change, drag-away — never across
// gestures. Short spinlock critical sections only, same as the UI-commit
// path that already runs under the LVGL lock.
static bool s_probe_held = false;

static void release_probe(void) {
  if (s_probe_held) {
    app_format_reader_exit();
    s_probe_held = false;
  }
}

int64_t clear_hold_now_us(void) {
#ifdef CHILLOG_HOST_VIRTUAL_TIME
  extern int64_t harness_virtual_time_us(void);
  return harness_virtual_time_us();
#else
  return esp_timer_get_time();
#endif
}

static int32_t elapsed_ms(int64_t now_us) {
  int64_t ms = (now_us - s_press_us) / 1000;
  if (ms < 0)
    ms = 0;
  if (ms > INT32_MAX)
    ms = INT32_MAX;
  return (int32_t)ms;
}

static void cancel_hold(void) {
  if (!s_holding)
    return;
  release_probe();
  s_holding = false;
  theme_clear_card_hide();
}

static void show_result(const char *text, bool warn, int64_t now_us) {
  theme_clear_card_result(text, warn);
  s_hide_at_us = now_us + CLEAR_HOLD_RESULT_US;
}

// Press-time target capture. Returns false with an honest reason shown when
// there is nothing safe to arm. Qualified SD identities ("sd:name.csv")
// resolve through the shared store resolver — the same mapping the dispatch
// delete uses — so admission and dispatch can never disagree about which
// file is armed, including identical basenames on both stores. The probe
// open holds the format-reader lease so a format confirmed mid-gesture
// drains (then refuses) instead of unmounting beneath the admitted file.
static bool capture_target(void) {
  s_press_index = get_var_current_log_index();
  get_current_log_filename(s_press_name, sizeof(s_press_name));
  if (s_press_name[0] == '\0' || strcmp(s_press_name, "No logs") == 0) {
    show_result("Nothing to clear", false, clear_hold_now_us());
    return false;
  }
  char path[320];
  if (chillog_store_resolve(s_press_name, path, sizeof(path)) != 0) {
    ESP_LOGW(TAG, "Clear target invalid identity: %s", s_press_name);
    show_result("Log unavailable", true, clear_hold_now_us());
    return false;
  }
  if (!app_format_reader_enter()) {
    ESP_LOGW(TAG, "Clear target busy (format owns volume): %s", s_press_name);
    show_result("Log unavailable", true, clear_hold_now_us());
    return false;
  }
  s_probe_held = true;
  FILE *probe = fopen(path, "r");
  if (!probe) {
    ESP_LOGW(TAG, "Clear target unreadable: %s", path);
    release_probe();
    show_result("Log unavailable", true, clear_hold_now_us());
    return false;
  }
  fclose(probe);
  return true;
}

static void clear_hold_press(void) {
  if (!s_attached || s_holding)
    return;
  if (lv_screen_active() != objects.main)
    return;
  if (chillog_clear_blocked_by_recording()) {
    theme_clear_card_show();
    show_result("Stop recording to clear logs", true, clear_hold_now_us());
    return;
  }
  if (!capture_target())
    return;
  s_holding = true;
  s_press_us = clear_hold_now_us();
  s_last_ui_us = s_press_us;
  theme_clear_card_show();
  theme_clear_card_progress(0);
}

static void clear_hold_release(void) {
  if (!s_attached || !s_holding)
    return; // cancelled or already dispatched: a fresh press is required
  s_holding = false;
  release_probe(); // the admitted gesture ends here on every path below
  int64_t now_us = clear_hold_now_us();
  int32_t ms = elapsed_ms(now_us);
  // Re-validate at dispatch: recording started mid-hold, or the selection
  // changed under the finger, cancels instead of deleting the wrong file.
  if (chillog_clear_blocked_by_recording()) {
    show_result("Stop recording to clear logs", true, now_us);
    return;
  }
  int32_t live_index = get_var_current_log_index();
  char live_name[256];
  get_current_log_filename(live_name, sizeof(live_name));
  if (live_index != s_press_index || strcmp(live_name, s_press_name) != 0) {
    show_result("Selection changed", true, now_us);
    return;
  }
  switch (clear_hold_decide(ms)) {
  case CLEAR_HOLD_NONE:
    // Short release: nothing was ever armed. Keep the text to plain ASCII:
    // the mounted Montserrat set has no U+2014, which rendered as tofu.
    show_result("Nothing deleted", false, now_us);
    break;
  case CLEAR_HOLD_CURRENT: {
    char deleted[256];
    if (chillog_delete_selected_log(deleted, sizeof(deleted))) {
      char msg[300];
      snprintf(msg, sizeof(msg), "Deleted %s", deleted);
      show_result(msg, false, now_us);
    } else {
      show_result("Delete failed", true, now_us);
    }
    break;
  }
  case CLEAR_HOLD_ALL: {
    int deleted = 0, failed = 0;
    if (chillog_delete_all_logs(&deleted, &failed)) {
      char msg[96];
      if (failed > 0)
        snprintf(msg, sizeof(msg), "Deleted %d logs, %d failed", deleted,
                 failed);
      else
        snprintf(msg, sizeof(msg), "Deleted %d logs", deleted);
      show_result(msg, failed > 0, now_us);
    } else if (failed != 0) {
      show_result("Delete failed", true, now_us);
    } else {
      show_result("Nothing to delete", false, now_us);
    }
    break;
  }
  }
}

static void clear_hold_event_cb(lv_event_t *e) {
  lv_event_code_t code = lv_event_get_code(e);
  if (code == LV_EVENT_PRESSED) {
    clear_hold_press();
  } else if (code == LV_EVENT_RELEASED) {
    clear_hold_release();
  } else if (code == LV_EVENT_PRESS_LOST) {
    cancel_hold(); // drag-away: no dispatch, fresh press required
  }
}

void clear_hold_init(void) {
  if (s_attached || !objects.button_clear)
    return;
  // The generated tree adds exactly one ALL-callback on the Clear button
  // (PRESSED+RELEASED Flow inputs). Any other count means the tree changed:
  // refuse to share ownership rather than risk double dispatch.
  if (lv_obj_get_event_count(objects.button_clear) != 1) {
    ESP_LOGE(TAG, "Clear attach refused: unexpected event count %u",
             (unsigned)lv_obj_get_event_count(objects.button_clear));
    return;
  }
  lv_obj_remove_event(objects.button_clear, 0);
  lv_obj_add_event_cb(objects.button_clear, clear_hold_event_cb, LV_EVENT_ALL,
                       NULL);
  // Their Flow triggers are detached above, so these legacy hold hints would
  // otherwise linger over the progress card; the card replaces them.
  lv_obj_set_hidden(objects.message_clear_button_too_short_press, true);
  lv_obj_set_hidden(objects.message_clear_button_3sec_press, true);
  lv_obj_set_hidden(objects.message_clear_button_10s_press, true);
  s_attached = true;
  ESP_LOGI(TAG, "Clear-hold owner installed");
}

void clear_hold_tick(void) {
  if (!s_attached)
    return;
  int64_t now_us = clear_hold_now_us();
  if (!s_holding) {
    if (s_hide_at_us && now_us >= s_hide_at_us) {
      s_hide_at_us = 0;
      theme_clear_card_hide();
    }
    return;
  }
  // Any invalidation mid-hold cancels: screen left, target changed, or a
  // recording started. Press state itself is re-asserted every tick below.
  if (lv_screen_active() != objects.main) {
    cancel_hold();
    return;
  }
  if (chillog_clear_blocked_by_recording()) {
    cancel_hold();
    show_result("Stop recording to clear logs", true, now_us);
    return;
  }
  int32_t live_index = get_var_current_log_index();
  char live_name[256];
  get_current_log_filename(live_name, sizeof(live_name));
  if (live_index != s_press_index || strcmp(live_name, s_press_name) != 0) {
    cancel_hold();
    show_result("Selection changed", true, now_us);
    return;
  }
  if (now_us - s_last_ui_us < CLEAR_HOLD_UI_MIN_US)
    return;
  s_last_ui_us = now_us;
  theme_clear_card_progress(elapsed_ms(now_us));
}
