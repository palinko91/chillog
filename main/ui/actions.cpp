#include "actions.h"
#include "app_flow_glue.h"
#include "app_resources.h"
#include "app_format.h"
#include "app_storage.h"
#include "app_wifi.h"
#include "chart_manager.h"
#include "live_feed.h"
#include "storage_logic.h"
#include "esp_log.h"
#include "esp_lvgl_port.h"
#include "esp_spiffs.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "log_session.h"
#include "log_period.h"
#include "recorder.h"
#include "sht45.h"
#include "ui/eez-flow.h"
#include "ui/screens.h"
#include "vars.h"
#include <dirent.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>

static const char *TAG = "ACTIONS";

// The generated Flow sets logging_active immediately after invoking the
// native action. That synchronous contract is incompatible with queued
// recorder control. Replace only this button's generated event owner; the
// recorder completion is the sole authority for the actual recording flag.
static lv_obj_t *s_record_button;
static void recording_button_cb(lv_event_t *e) {
  if (recorder_has_pending()) return;
  if (get_var_logging_active()) action_stop_logging(e);
  else action_start_logging(e);
}

void action_recording_controls_init(void) {
  lv_obj_t *button = objects.button_start;
  if (!button || s_record_button == button) return;
  if (lv_obj_get_event_count(button) != 1) {
    ESP_LOGE(TAG, "Recorder attach refused: unexpected event owner count");
    return;
  }
  lv_obj_remove_event(button, 0);
  // Checked state is painted from the acknowledged recording flag, never
  // toggled optimistically by a pointer click before the file is open.
  lv_obj_set_checkable(button, false);
  lv_obj_add_event_cb(button, recording_button_cb, LV_EVENT_RELEASED, NULL);
  s_record_button = button;
}

// ---- SHT45 logging & update logic ----
static TaskHandle_t s_sensor_task_handle = NULL;
static bool s_sht45_initialized = false;
static FILE *s_log_file = NULL;
static char s_current_log_path[256] = "";
static char s_start_date_str[16] = "";
static char s_start_stem[24] = "";
// Compact start-based filename stem for NEW recordings: "YYYYMMDD-HHMMSS"
// when the clock is valid, "ID_UUUUUU" otherwise. The dotted start date
// above stays the TFT display label; full Start/End timestamps live in the
// CSV metadata and period displays. Legacy dotted filenames are untouched.
// Guards s_log_file and the logging-active transition between the sensor
// task and UI-thread start/stop actions. Lock order everywhere: log mutex
// first, LVGL port lock inside. Never held across vTaskDelay.
// WF15b: s_log_file/s_current_log_path/s_start_stem are sensor-owned now:
// the UI only enqueues Start/Stop commands; the sensor task executes the
// filesystem transitions (open/header/finalize/rename) under the log mutex
// without ever holding the LVGL lock, and the ui_tick poll applies the
// period/selection/display completion.
static SemaphoreHandle_t s_log_mutex = NULL;
// Stashed recorder command/completion when the mutex or mailbox is briefly
// unavailable: retried next loop, never silently dropped.
static bool s_exec_cmd_valid = false;
static rec_cmd_t s_exec_cmd;
static bool s_exec_done_valid = false;
static rec_done_t s_exec_done;
// Minimum free bytes required to start a session (enforced per-store by the
// shared destination pick; kept in sync with CHILLOG_STORE_MIN_FREE_BYTES).
#define LOG_MIN_FREE_BYTES 8192
static_assert(LOG_MIN_FREE_BYTES == CHILLOG_STORE_MIN_FREE_BYTES,
              "start floor must match the shared store pick");

static void sensor_update_task(void *arg) {
  ESP_LOGI(TAG, "Sensor update task started");
  uint32_t log_tick_counter = 0;
  // WF04-UI01 diagnostic: monotonic numeric proof that acquisition continues
  // even if LVGL stalls. INFO every 10th valid sample + validity transitions.
  static uint32_t s_ok_count = 0;
  static bool s_was_valid = false;

  while (true) {
    // WF15b: recording control first. Pending Start/Stop commands execute
    // their filesystem transitions here (log mutex, never LVGL-held); the
    // ui_tick poll applies the completion. Stashed work retries instead of
    // dropping: control commands are never lost to a busy mutex/mailbox.
    if (s_exec_done_valid) {
      if (recorder_complete(&s_exec_done))
        s_exec_done_valid = false;
    } else if (!s_exec_cmd_valid) {
      if (recorder_take(&s_exec_cmd))
        s_exec_cmd_valid = true;
    }
    if (s_exec_cmd_valid && !s_exec_done_valid) {
      if (xSemaphoreTake(s_log_mutex, pdMS_TO_TICKS(500)) == pdTRUE) {
        if (s_exec_cmd.type == REC_CMD_START) {
          // Re-verify gates at execution time (storage may have changed
          // since the tap): pick the Start-time destination fresh — SD
          // when healthy and roomy, else internal flash, else refuse.
          // The full path opened below is the session's binding; there is
          // no mid-session migration.
          //
          // Format exclusion spans destination selection AND the session
          // open: capacity queries, unique-name scan, mkdir and header
          // write are one admitted operation. A lost lease (BUSY won the
          // race) or a busy recheck (ARMED, or BUSY admitted after the
          // lease) refuses the Start instead of opening a file beneath
          // the formatter. The lease is released on every path below;
          // recording for hours never holds it (recording_active is the
          // separate guard the formatter checks).
          bool fmt_held = get_var_storage_available() &&
                            app_format_reader_enter();
          const char *pick_dir = NULL;
          chillog_store_t pick =
              fmt_held ? app_storage_pick_session(&pick_dir)
                       : CHILLOG_STORE_NONE;
          bool gate_ok = fmt_held && pick != CHILLOG_STORE_NONE &&
                         pick_dir != NULL;
          /* Format ownership arbitrates recording Start: never open (or
           * create) a session file while the formatter owns the volume. */
          if (gate_ok && app_format_is_busy()) {
            ESP_LOGE(TAG, "Start refused at execution: SD format in progress");
            gate_ok = false;
          }
          if (!gate_ok) {
            if (get_var_storage_available() && !fmt_held)
              ESP_LOGE(TAG,
                       "Start refused at execution: SD format in progress");
            else
              ESP_LOGE(TAG, "Start refused at execution: no writable store");
          }
          if (!gate_ok) {
            if (fmt_held)
              app_format_reader_exit();
            memset(&s_exec_done, 0, sizeof(s_exec_done));
            s_exec_done.type = REC_CMD_START;
            s_exec_done.ok = false;
            s_exec_done.req_us = s_exec_cmd.req_us;
            s_exec_done.exec_us = 0;
          } else {
            rec_cmd_t exec_cmd = s_exec_cmd;
            // Bounded copy of the picked session dir (constant store paths;
            // refuse rather than truncate into a wrong directory).
            size_t dir_len = strlen(pick_dir);
            if (dir_len + 1 > sizeof(exec_cmd.dir)) {
              ESP_LOGE(TAG, "Start refused: session dir too long");
              app_format_reader_exit();
              memset(&s_exec_done, 0, sizeof(s_exec_done));
              s_exec_done.type = REC_CMD_START;
              s_exec_done.ok = false;
              s_exec_done.req_us = s_exec_cmd.req_us;
              s_exec_done.exec_us = 0;
            } else {
              memcpy(exec_cmd.dir, pick_dir, dir_len + 1);
              ESP_LOGI(TAG, "Start destination: %s",
                       pick == CHILLOG_STORE_SD ? "SD card" : "internal flash");
              recorder_exec_start(&exec_cmd, &s_log_file, s_current_log_path,
                                  sizeof(s_current_log_path), &s_exec_done);
              app_format_reader_exit();
              if (s_exec_done.ok) {
                snprintf(s_start_stem, sizeof(s_start_stem), "%s",
                         s_exec_cmd.stem);
                // WF22-DIAG S0: post-filesystem Start completion (exec task).
                // Observational only: the completion is already decided, but a
                // failure here localizes the writer ahead of the UI sequence.
                if (!app_resources_diag("exec-start-done")) {
                  ESP_LOGE(TAG, "Start filesystem output suspect; treating as failed");
                  s_exec_done.ok = false;
                }
              }
            }
          }
        } else if (s_exec_cmd.type == REC_CMD_STOP) {
          // Finalize in the session's own directory (Start-time binding):
          // derive it from the open temp path, never assume a store.
          char stop_dir[64] = "";
          const char *slash = s_current_log_path[0]
                                  ? strrchr(s_current_log_path, '/')
                                  : NULL;
          if (slash && (size_t)(slash - s_current_log_path) < sizeof(stop_dir)) {
            memcpy(stop_dir, s_current_log_path, (size_t)(slash - s_current_log_path));
            stop_dir[slash - s_current_log_path] = '\0';
          }
          recorder_exec_stop(s_current_log_path, s_start_stem,
                             stop_dir[0] ? stop_dir : "/storage/logs",
                             &s_log_file, &s_exec_done);
        } else {
          ESP_LOGW(TAG, "Unknown recorder command %d; dropped",
                   (int)s_exec_cmd.type);
          memset(&s_exec_done, 0, sizeof(s_exec_done));
          s_exec_done.type = s_exec_cmd.type;
          s_exec_done.ok = false;
          s_exec_done.req_us = s_exec_cmd.req_us;
        }
        s_exec_done.req_us = s_exec_cmd.req_us;
        s_exec_cmd_valid = false;
        s_exec_done_valid = true;
        xSemaphoreGive(s_log_mutex);
      }
    }
    // Post immediately after the file transition. Waiting until the next
    // one-second sensor loop leaves a closed file falsely shown as active.
    if (s_exec_done_valid && recorder_complete(&s_exec_done))
      s_exec_done_valid = false;
    float temp = 0.0f, hum = 0.0f;
    int64_t t_tick0 = esp_timer_get_time();
    esp_err_t ret = sht45_read(&temp, &hum);
    int64_t t_read_done = esp_timer_get_time();
    // WF14 cadence diagnostics: per-phase timings accumulated below and
    // summarized every 60 ticks (1 line/min at INFO). No threshold or
    // watchdog change; a slow phase shows up in the summary max columns.
    int64_t read_us = t_read_done - t_tick0;
    int64_t lvgl_wait_us = 0, lock_pub_us = 0;
    int64_t mutex_wait_us = 0, storage_us = 0, held_us = 0, rebuild_us = 0;
    if (ret == ESP_OK) {
      // Valid sample: publish to the display and mark the stream valid.
      // Recovery from an earlier failure is automatic here.
      int64_t t_lock0 = esp_timer_get_time();
      lvgl_port_lock(0);
      lvgl_wait_us = esp_timer_get_time() - t_lock0;
      int64_t t_pub0 = esp_timer_get_time();
      set_var_current_temp(temp);
      set_var_current_humidity(hum);
      set_var_sensor_valid(true);
      lvgl_port_unlock();
      lock_pub_us = esp_timer_get_time() - t_pub0;
      s_ok_count++;
      if (!s_was_valid || (s_ok_count % 10) == 0) {
        ESP_LOGI(TAG, "sample ok #%lu: T=%.2f H=%.2f valid=1 logging=%d",
                 (unsigned long)s_ok_count, temp, hum,
                 (int)get_var_logging_active());
      }
      s_was_valid = true;

      if (get_var_logging_active()) {
        // Serialize file access against recorder execution, which owns
        // s_log_file open/close on this same task. The UI thread never
        // touches the file anymore; it only enqueues Start/Stop commands.
        int64_t t_m0 = esp_timer_get_time();
        BaseType_t took = xSemaphoreTake(s_log_mutex, pdMS_TO_TICKS(500));
        mutex_wait_us = esp_timer_get_time() - t_m0;
        if (took != pdTRUE) {
          ESP_LOGW(TAG,
                   "Log mutex timeout after %lld us; sample skipped",
                   (long long)mutex_wait_us);
        } else if (s_log_file) {
          int32_t interval = get_var_logging_interval_seconds();
          if (interval < 1)
            interval = 1;

          bool write_failed = false;
          if (log_tick_counter % interval == 0) {
            time_t now;
            struct tm timeinfo;
            time(&now);
            localtime_r(&now, &timeinfo);
            char time_str[32];
            strftime(time_str, sizeof(time_str), "%Y-%m-%d %H:%M:%S",
                     &timeinfo);

            const char *temp_alert = "";
            const char *humid_alert = "";

            if (get_var_temp_threshold_enabled()) {
              if (temp > get_var_temp_upper_threshold() ||
                  temp < get_var_temp_lower_threshold()) {
                temp_alert = "1";
              }
            }
            if (get_var_humidity_threshold_enabled()) {
              if (hum > get_var_humidity_upper_threshold() ||
                  hum < get_var_humidity_lower_threshold()) {
                humid_alert = "1";
              }
            }

            int64_t t_wr0 = esp_timer_get_time();
            int w = fprintf(s_log_file, "%s,%.2f,%.2f,%s,%s\n", time_str,
                            temp, hum, temp_alert, humid_alert);
            int f = (w < 0) ? EOF : fflush(s_log_file);
            storage_us = esp_timer_get_time() - t_wr0;
            if (w < 0 || f != 0) {
              // Storage write failed (full or corrupt medium): keep the
              // partial file — it holds real samples — but stop the session
              // and never claim recording continues.
              ESP_LOGE(TAG,
                       "Log write failed; session stopped, partial file kept");
              if (fclose(s_log_file) != 0) {
                ESP_LOGE(TAG, "Log close failed as well; file left as-is");
              }
              s_log_file = NULL;
              set_var_logging_active(false);
              // WF28: the session died here (partial file kept): release
              // the limit lock with the flag — a later Stop still
              // finalizes, and the next Start re-locks from tap.
              chillog_limits_set_locked(false);
              lvgl_port_lock(0);
              log_period_finish(NULL, false);
              lvgl_port_unlock();
              // WF28: end the feed session immediately with the kept temp
              // identity and the current stamp (complete=false). No LVGL
              // or FS work here — feed mutex only, safe on the sensor
              // task next to the LVGL section above.
              {
                char live_id[128];
                chillog_store_identity_or_basename(s_current_log_path,
                                                   live_id, sizeof(live_id));
                live_feed_end(live_id, time_str, false);
              }
              log_tick_counter = 0;
              write_failed = true;
            } else {
              // Update the live ring and refresh the UI only while the view
              // shows live. A historical snapshot stays frozen: new samples
              // advance the active recording (file + live ring + status
              // values) but never its displayed chart, period or limits.
              // (Before WF15 every sample was appended to the shared
              // displayed buffer, so history views kept receiving new
              // readings while recording.)
              chart_manager_add_point(temp, hum, time_str, temp_alert,
                                      humid_alert);
              bool show_live = chart_manager_is_showing_live();

              int64_t t_rb0 = esp_timer_get_time();
              lvgl_port_lock(0);
              int64_t t_held0 = esp_timer_get_time();
              lvgl_wait_us += t_held0 - t_rb0;
              log_period_sample(time_str);
              if (show_live && objects.chart_temp_humidity) {
                int64_t t_bd0 = esp_timer_get_time();
                chart_manager_update_chart(objects.chart_temp_humidity);
                rebuild_us = esp_timer_get_time() - t_bd0;
              }
              held_us = esp_timer_get_time() - t_held0;
              lvgl_port_unlock();
            }
          }
          if (!write_failed) {
            log_tick_counter++;
          }
          xSemaphoreGive(s_log_mutex);
        } else {
          xSemaphoreGive(s_log_mutex);
          log_tick_counter = 0;
        }
      } else {
        log_tick_counter = 0;
      }
    } else {
      // Invalid-sample policy: the failed read publishes nothing. Display
      // switches to an explicit invalid state (nan / -1), the validity flag
      // drops, and no CSV row, chart point, or threshold evaluation happens
      // for this tick — a gap in the log honestly marks missed samples.
      // Recovery is automatic on the next ESP_OK read.
      ESP_LOGW(TAG,
               "Sensor read failed (%s, cmd-to-read %lld us); sample skipped, stream invalid",
               esp_err_to_name(ret), (long long)(t_read_done - t_tick0));
      if (s_was_valid) {
        ESP_LOGI(TAG, "sample INVALID after #%lu ok: stream marked invalid",
                 (unsigned long)s_ok_count);
      }
      s_was_valid = false;
      int64_t t_lock0 = esp_timer_get_time();
      lvgl_port_lock(0);
      lvgl_wait_us = esp_timer_get_time() - t_lock0;
      set_var_current_temp(NAN);
      set_var_current_humidity(-1.0f);
      set_var_sensor_valid(false);
      lvgl_port_unlock();
      log_tick_counter = 0;
    }
    // WF14 cadence summary: one INFO line per 60 loop ticks (~1/min),
    // averages and maxima per phase, split by logging state implicitly
    // (storage/held/rebuild columns stay 0 while idle). Bounded and
    // rate-limited. WF15 adds the rebuild phase (chart object surgery while
    // showing live; 0 while a history view is displayed) so a long held
    // section attributes to rebuild vs. surrounding lock work.
    {
      static uint32_t n = 0;
      static int64_t sum_read = 0, sum_lvgl = 0, sum_mutex = 0, sum_stor = 0,
                     sum_held = 0, sum_rebuild = 0;
      static int64_t max_read = 0, max_lvgl = 0, max_mutex = 0, max_stor = 0,
                     max_held = 0, max_rebuild = 0;
      sum_read += read_us;
      sum_lvgl += lvgl_wait_us;
      sum_mutex += mutex_wait_us;
      sum_stor += storage_us;
      sum_held += lock_pub_us + held_us;
      sum_rebuild += rebuild_us;
      if (read_us > max_read)
        max_read = read_us;
      if (lvgl_wait_us > max_lvgl)
        max_lvgl = lvgl_wait_us;
      if (mutex_wait_us > max_mutex)
        max_mutex = mutex_wait_us;
      if (storage_us > max_stor)
        max_stor = storage_us;
      if (lock_pub_us + held_us > max_held)
        max_held = lock_pub_us + held_us;
      if (rebuild_us > max_rebuild)
        max_rebuild = rebuild_us;
      if (++n >= 60) {
        ESP_LOGI(TAG,
                 "cadence x%lu: avg read=%lld lvgl_wait=%lld mutex=%lld storage=%lld held=%lld rebuild=%lld us; "
                 "max read=%lld lvgl_wait=%lld mutex=%lld storage=%lld held=%lld rebuild=%lld us (logging=%d)",
                 (unsigned long)(s_ok_count + n), (long long)(sum_read / 60),
                 (long long)(sum_lvgl / 60), (long long)(sum_mutex / 60),
                 (long long)(sum_stor / 60), (long long)(sum_held / 60),
                 (long long)(sum_rebuild / 60), (long long)max_read,
                 (long long)max_lvgl, (long long)max_mutex,
                 (long long)max_stor, (long long)max_held,
                 (long long)max_rebuild, (int)get_var_logging_active());
        n = 0;
        sum_read = sum_lvgl = sum_mutex = sum_stor = sum_held = sum_rebuild = 0;
        max_read = max_lvgl = max_mutex = max_stor = max_held = max_rebuild = 0;
      }
    }
    vTaskDelay(pdMS_TO_TICKS(1000));
  }
}

void action_sensor_init(void) {
  if (s_sensor_task_handle != NULL)
    return;

  if (!s_sht45_initialized) {
    if (sht45_init() == ESP_OK) {
      s_sht45_initialized = true;
    }
  }

  s_log_mutex = xSemaphoreCreateMutex();
  if (s_log_mutex == NULL) {
    ESP_LOGE(TAG, "Log mutex creation failed; sensor task not started");
    return;
  }
  recorder_init();

  xTaskCreate(sensor_update_task, "sensor_update", 4096, NULL, 5,
              &s_sensor_task_handle);
}

// Helper function to get current log filename from EEZ
void get_current_log_filename(char *buffer, size_t buffer_size) {
  eez::Value log_files_list =
      eez::flow::getGlobalVariable(FLOW_GLOBAL_VARIABLE_LOG_FILES_LIST);

  if (log_files_list.isArray()) {
    eez::ArrayValue *array = log_files_list.getArray();
    if (array) {
      extern int32_t get_var_current_log_index();
      int32_t current_index = get_var_current_log_index();

      if (current_index >= 0 && current_index < (int32_t)array->arraySize) {
        const char *filename = array->values[current_index].getString();

        if (filename) {
          strncpy(buffer, filename, buffer_size - 1);
          buffer[buffer_size - 1] = '\0';
          return;
        }
      }
    }
  }

  buffer[0] = '\0';
}

const char *chillog_live_display_date(void) { return s_start_date_str; }

// Store owning the open session file (Start-time binding), or NONE when
// idle. Lets capacity/delete/selection code report the actual destination
// instead of assuming a store.
chillog_store_t chillog_active_store(void) {
  if (!get_var_logging_active() || !s_current_log_path[0] || !s_log_file)
    return CHILLOG_STORE_NONE;
  if (!strncmp(s_current_log_path, CHILLOG_STORE_SD_DIR,
               strlen(CHILLOG_STORE_SD_DIR)) &&
      s_current_log_path[strlen(CHILLOG_STORE_SD_DIR)] == '/')
    return CHILLOG_STORE_SD;
  if (!strncmp(s_current_log_path, CHILLOG_STORE_INTERNAL_DIR,
               strlen(CHILLOG_STORE_INTERNAL_DIR)) &&
      s_current_log_path[strlen(CHILLOG_STORE_INTERNAL_DIR)] == '/')
    return CHILLOG_STORE_INTERNAL;
  return CHILLOG_STORE_NONE;
}

// Helper function to delete a single file. The filename is a list identity
// (bare = internal, "sd:" = SD card); it is resolved through the shared
// abstraction, so identical basenames on both stores cannot collide and
// paths outside the Chillog directories are never touched. SD unlinks run
// under the format-reader lease: a BUSY transition racing the unlink loses
// the lease and the delete is refused instead of racing the formatter.
bool delete_log_file(const char *filename) {
  char filepath[512];
  if (chillog_store_resolve(filename, filepath, sizeof(filepath)) != 0) {
    ESP_LOGE(TAG, "Delete refused: invalid recording identity");
    return false;
  }

  bool sd_held = false;
  if (!strncmp(filepath, CHILLOG_STORE_SD_MOUNT,
               strlen(CHILLOG_STORE_SD_MOUNT))) {
    sd_held = app_format_reader_enter();
    if (!sd_held) {
      ESP_LOGW(TAG, "Delete refused: SD format in progress");
      return false;
    }
  }
  bool ok = (remove(filepath) == 0);
  if (sd_held)
    app_format_reader_exit();
  if (ok) {
    ESP_LOGI(TAG, "Deleted: %s", filepath);
    return true;
  } else {
    ESP_LOGE(TAG, "Failed to delete: %s", filepath);
    return false;
  }
}

// Delete every Chillog CSV session on one store directory. Returns the
// number deleted, or -1 when the directory itself is unreadable.
static int delete_all_in_dir(const char *dir) {
  DIR *dirp = opendir(dir);
  if (!dirp)
    return -1;
  int deleted_count = 0;
  struct dirent *entry;
  while ((entry = readdir(dirp)) != NULL) {
    if (strstr(entry->d_name, ".csv")) {
      // Bounded join (never truncate into a wrong path on either store).
      size_t dl = strlen(dir), nl = strlen(entry->d_name);
      char filepath[512];
      if (dl + 1 + nl + 1 > sizeof(filepath)) {
        ESP_LOGE(TAG, "Delete skipped: path too long in %s", dir);
        continue;
      }
      memcpy(filepath, dir, dl);
      filepath[dl] = '/';
      memcpy(filepath + dl + 1, entry->d_name, nl + 1);
      if (remove(filepath) == 0) {
        ESP_LOGI(TAG, "Deleted: %s", filepath);
        deleted_count++;
      } else {
        ESP_LOGE(TAG, "Failed to delete: %s", filepath);
      }
    }
  }
  closedir(dirp);
  ESP_LOGI(TAG, "Deleted %d CSV files in %s", deleted_count, dir);
  return deleted_count;
}

// Helper function to delete all CSV files on both stores' Chillog
// directories. Never touches files outside those directories (in
// particular, never the rest of the SD card). The SD directory lifetime
// runs under the format-reader lease; a lost lease refuses the whole
// operation instead of listing a volume mid-format (same ownership as the
// Clear-hold bulk path).
bool delete_all_csv_files(void) {
  bool sd_held = false;
  if (app_storage_sd_ready()) {
    if (app_format_is_busy() || !app_format_reader_enter()) {
      ESP_LOGW(TAG, "Delete-all refused: SD format in progress");
      return false;
    }
    sd_held = true;
  }
  int internal_deleted = delete_all_in_dir(CHILLOG_STORE_INTERNAL_DIR);
  int sd_deleted =
      sd_held ? delete_all_in_dir(CHILLOG_STORE_SD_DIR) : 0;
  if (sd_held)
    app_format_reader_exit();
  if (internal_deleted < 0 && sd_deleted < 0)
    return false;
  return (internal_deleted > 0) || (sd_deleted > 0);
}

// Delete current log file
void action_delete_current_log(lv_event_t *e) {
  char filename[256];
  get_current_log_filename(filename, sizeof(filename));

  if (strcmp(filename, "LIVE") == 0 || get_var_logging_active()) {
    // The active recording is never unlinked from under the sensor task:
    // stop it first. (Clear-hold refuses the same way.)
    ESP_LOGW(TAG, "Delete refused: recording active, stop it first");
    return;
  }
  if (strlen(filename) > 0 && strcmp(filename, "No logs") != 0) {
    ESP_LOGI(TAG, "Deleting current log: %s", filename);
    delete_log_file(filename);

    // Refresh the log files list after deletion
    update_log_files_list();
    // WF16: the TFT fullness percentage is otherwise stale until the
    // 10-minute timer: re-query actual SPIFFS usage now (fast metadata
    // read, same UI ownership as the list refresh above). Partial results
    // and query failures stay truthful inside update_storage_fullness.
    update_storage_fullness();
  } else {
    ESP_LOGW(TAG, "Current log filename is empty");
  }
}

// Delete all log files
void action_delete_all_logs(lv_event_t *e) {
  ESP_LOGI(TAG, "Deleting all log files");

  if (get_var_logging_active()) {
    // Never unlink the open session file (or its in-flight temp name).
    ESP_LOGW(TAG, "Delete-all refused: recording active, stop it first");
    update_log_files_list();
    return;
  }
  if (delete_all_csv_files()) {
    // Refresh the log files list after deletion
    update_log_files_list();
    // WF16: re-query actual SPIFFS usage now (see single-delete path).
    update_storage_fullness();
  } else {
    ESP_LOGE(TAG, "Failed to delete log files");
    update_log_files_list();
    // WF16: partial deletions still freed space: refresh the percentage
    // from actual usage rather than leaving it stale. A failed query keeps
    // the previous value and logs, never a forced 0%.
    update_storage_fullness();
  }
}

// WF06 Clear-hold dispatch helpers: same primitives as the Flow actions
// above, but with honest per-file results for the progress card. Called only
// from the native Clear gesture owner (main/clear_hold.c); the Flow release
// path is detached at runtime, so exactly one owner dispatches.

// True while a recording owns the open session file: Clear must refuse rather
// than unlink the actively written file (or stop the session silently).
bool chillog_clear_blocked_by_recording(void) {
  return get_var_logging_active() || recorder_has_pending();
}

// Delete the selected log. Returns true only if the file was removed and the
// list refreshed; deleted_name echoes the removed file for the result card.
bool chillog_delete_selected_log(char *deleted_name, size_t name_size) {
  if (app_format_is_busy()) {
    ESP_LOGW(TAG, "Clear refused: SD format in progress");
    return false;
  }
  if (deleted_name && name_size)
    deleted_name[0] = '\0';
  char filename[256];
  get_current_log_filename(filename, sizeof(filename));
  if (strlen(filename) == 0 || strcmp(filename, "No logs") == 0 ||
      strcmp(filename, "LIVE") == 0) {
    ESP_LOGW(TAG, "Clear refused: no recording selected");
    return false;
  }
  ESP_LOGI(TAG, "Clear-hold deleting selected log: %s", filename);
  // A worker may be scanning this file: invalidate first so its result can
  // never publish over the post-delete selection (or lack of one).
  chart_manager_invalidate_pending();
  if (!delete_log_file(filename))
    return false;
  if (deleted_name && name_size) {
    strncpy(deleted_name, filename, name_size - 1);
    deleted_name[name_size - 1] = '\0';
  }
  update_log_files_list();
  // WF16: re-query actual SPIFFS usage now (see Flow single-delete path).
  update_storage_fullness();
  return true;
}

// Delete every Chillog CSV session on both stores (never the active
// recording, never anything outside the Chillog directories). deleted/failed
// count honest per-file results (*failed is -1 when both directories are
// unreadable); returns true only if at least one file was removed (failure
// details stay in the log for the result card to report).
bool chillog_delete_all_logs(int *deleted, int *failed) {
  if (app_format_is_busy()) {
    ESP_LOGW(TAG, "Clear refused: SD format in progress");
    return false;
  }
  int ok_count = 0, fail_count = 0;
  // Same ownership as single delete: in-flight saved scans die here; the
  // follow-up list refresh issues a fresh request when a selection remains.
  chart_manager_invalidate_pending();
  const char *dirs[2] = {CHILLOG_STORE_INTERNAL_DIR, CHILLOG_STORE_SD_DIR};
  int unreadable = 0;
  for (int d = 0; d < 2; d++) {
    bool sd_held = false;
    if (d == 1) {
      if (!app_storage_sd_ready())
        continue;
      /* The SD directory lifetime (opendir through closedir) runs under
       * the format-reader lease: a BUSY transition racing the scan loses
       * the lease and the SD side is skipped instead of listing a volume
       * mid-format. The top busy pre-check refuses the common case; the
       * lease only closes the race. */
      if (!app_format_reader_enter()) {
        ESP_LOGW(TAG, "Clear refused: SD format in progress");
        unreadable++;
        continue;
      }
      sd_held = true;
    }
    DIR *dir = opendir(dirs[d]);
    if (!dir) {
      if (sd_held)
        app_format_reader_exit();
      unreadable++;
      continue;
    }
    struct dirent *entry;
    while ((entry = readdir(dir)) != NULL) {
      if (strstr(entry->d_name, ".csv")) {
        char identity[128];
        if (d == 1) {
          if (chillog_store_format(identity, sizeof(identity),
                                   CHILLOG_STORE_SD, entry->d_name) != 0) {
            fail_count++;
            continue;
          }
        } else {
          // Internal names respect the SPIFFS object budget; longer ones
          // cannot exist on the partition — skip defensively, never
          // truncate into a colliding identity.
          if (strlen(entry->d_name) + 1 > sizeof(identity)) {
            fail_count++;
            continue;
          }
          memcpy(identity, entry->d_name, strlen(entry->d_name) + 1);
        }
        if (delete_log_file(identity))
          ok_count++;
        else
          fail_count++;
      }
    }
    closedir(dir);
    if (sd_held)
      app_format_reader_exit();
    ESP_LOGI(TAG, "Clear-hold deleted %d CSV files in %s", ok_count, dirs[d]);
  }
  if (unreadable == 2)
    fail_count = -1;
  update_log_files_list();
  // WF16: partial success still changed usage: refresh the percentage from
  // actual SPIFFS state (failed query keeps the old value, never forced 0).
  update_storage_fullness();
  if (deleted)
    *deleted = ok_count;
  if (failed)
    *failed = fail_count;
  return ok_count > 0;
}

// Start logging
void action_start_logging(lv_event_t *e) {
  ESP_LOGI(TAG, "Start logging action triggered");

  // WF15b: this callback runs on taskLVGL with the LVGL port mutex held, so
  // it must never block on filesystem writes. It validates, snapshots
  // request-time intent and enqueues; the
  // sensor task (log-mutex owner, never LVGL-held during FS) opens the file
  // in the background and the ui_tick poll completes the start.
  if (get_var_logging_active()) {
    ESP_LOGW(TAG, "Logging already active");
    return;
  }
  if (recorder_has_pending()) {
    ESP_LOGW(TAG, "Start refused: recording command pending, try again");
    return;
  }
  if (!recorder_is_ready()) {
    ESP_LOGE(TAG, "Start refused: recorder unavailable");
    return;
  }

  if (!get_var_storage_available()) {
    // Storage never mounted (not provisioned or mount failed): refuse
    // instead of creating files that cannot persist. Nothing is formatted.
    ESP_LOGE(TAG, "Start logging refused: storage unavailable");
    return;
  }

  if (app_format_is_busy()) {
    // A format owns the volume (or a confirmation is armed): refuse the tap
    // fast here; the sensor-task executor revalidates before any open.
    ESP_LOGW(TAG, "Start refused: SD format in progress");
    return;
  }

  // The sensor-owned executor checks free space. No filesystem query runs
  // on this UI callback. Cancel automatic clock adjustment before reading
  // the session clock; the SNTP application-point gate protects the open.
  app_wifi_bootsync_cancel_for_recording();

  // Recording-clock guard: hold the SNTP application point across admission
  // + timestamp capture below. Nonblocking (bounded spin inside); a refusal
  // means a clock application is genuinely in flight, so the tap is refused
  // with a retry notice instead of capturing a timestamp the step would
  // straddle. recorder_poll() releases the hold on Start settlement.
  if (!app_wifi_rec_clock_begin()) {
    ESP_LOGW(TAG, "Start refused: clock sync applying, try again");
    return;
  }

  // Request-time session clock (tap time, not background-open time).
  time_t now;
  struct tm timeinfo;
  time(&now);
  localtime_r(&now, &timeinfo);

  rec_cmd_t cmd;
  memset(&cmd, 0, sizeof(cmd));
  cmd.type = REC_CMD_START;
  snprintf(cmd.dir, sizeof(cmd.dir), "%s", "/storage/logs");
  char start_stamp[20];
  log_period_wall_time(now, start_stamp);
  snprintf(cmd.start_stamp, sizeof(cmd.start_stamp), "%s", start_stamp);

  // If time is valid (year > 2000), use it. Otherwise fallback to ID.
  if (timeinfo.tm_year > 100) {
    strftime(cmd.date_str, sizeof(cmd.date_str), "%Y.%m.%d", &timeinfo);
    // Compact start-based stem for the filename: "YYYYMMDD-HHMMSS" (15
    // chars) keeps every candidate through the _100 collision suffix
    // inside the SPIFFS object-name budget (see log_session.h). The dotted
    // date above stays the TFT label; exact timestamps live in metadata.
    strftime(cmd.stem, sizeof(cmd.stem), "%Y%m%d-%H%M%S", &timeinfo);
  } else {
    // Unsynchronized clock (RTC absent, no SNTP yet — including a
    // boot-sync-cancelled start): the ID_ fallback names the session by
    // uptime instead of fabricating a date. Never a guessed timestamp.
    uint32_t uptime_sec = (uint32_t)(esp_timer_get_time() / 1000000);
    snprintf(cmd.date_str, sizeof(cmd.date_str), "ID_%06lu",
             (unsigned long)uptime_sec);
    snprintf(cmd.stem, sizeof(cmd.stem), "ID_%06lu",
             (unsigned long)uptime_sec);
  }
  cmd.temp_en = get_var_temp_threshold_enabled();
  cmd.humid_en = get_var_humidity_threshold_enabled();
  cmd.temp_upper = get_var_temp_upper_threshold();
  cmd.temp_lower = get_var_temp_lower_threshold();
  cmd.humid_upper = get_var_humidity_upper_threshold();
  cmd.humid_lower = get_var_humidity_lower_threshold();
  cmd.req_us = esp_timer_get_time();

  // Until open is acknowledged, keep the current chart/period and report
  // pending. A refused/failed Start must not clear a historical view or
  // advertise a LIVE session which owns no file.
  if (!recorder_submit(&cmd)) {
    app_wifi_rec_clock_hold_clear(); // no session will exist: release the hold
    ESP_LOGE(TAG, "Start refused: recorder busy, try again");
    return;
  }
  // WF28: the tap snapshot above is immutable in the queue; lock the six
  // limit settings now so no edit can land between tap and background
  // open (edits apply to the next session instead). Unlocked on failed
  // Start, completed Stop, or sensor write-failure.
  chillog_limits_set_locked(true);
  snprintf(s_start_date_str, sizeof(s_start_date_str), "%s", cmd.date_str);
  ESP_LOGI(TAG, "Start requested (stem %s); file opens in background",
           cmd.stem);
}

// Stop logging
void action_stop_logging(lv_event_t *e) {
  ESP_LOGI(TAG, "Stop logging action triggered");

  // WF15b: fast request like Start above. logging_active stays true until
  // the background finalize completes, so the indicator and Stop control
  // stay truthful throughout ("still recording" is accurate: the file is
  // still open). Works from any selected view, including history.
  if (recorder_has_pending()) {
    ESP_LOGW(TAG, "Stop refused: recording command pending, try again");
    return;
  }

  if (!get_var_logging_active()) {
    ESP_LOGW(TAG, "Logging not active");
    return;
  }

  rec_cmd_t cmd;
  memset(&cmd, 0, sizeof(cmd));
  cmd.type = REC_CMD_STOP;
  cmd.req_us = esp_timer_get_time();
  if (!recorder_submit(&cmd)) {
    ESP_LOGE(TAG, "Stop refused: recorder busy, try again");
    return;
  }
  ESP_LOGI(TAG, "Stop requested; session closes in background");
}
