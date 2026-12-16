#include "recorder.h"
#include "app_flow_glue.h"
#include "app_resources.h"
#include "app_wifi.h"
#include "chart_manager.h"
#include "live_feed.h"
#include "storage_logic.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "log_period.h"
#include "log_session.h"
#include "ui/vars.h"
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>

static const char *TAG = "RECORDER";

static QueueHandle_t s_cmd_q = NULL;
static QueueHandle_t s_done_q = NULL;
static bool s_pending = false;
static char s_notice[80];
static int64_t s_notice_until_us;

static void set_notice(const char *msg, bool pending) {
  snprintf(s_notice, sizeof(s_notice), "%s", msg);
  s_notice_until_us = pending ? 0 : esp_timer_get_time() + 2500000;
}

bool recorder_is_ready(void) { return s_cmd_q && s_done_q; }

const char *recorder_notice(void) {
  if (!s_notice[0] || (!s_pending && esp_timer_get_time() >= s_notice_until_us))
    return NULL;
  return s_notice;
}

void recorder_init(void) {
  if (!s_cmd_q)
    s_cmd_q = xQueueCreate(1, sizeof(rec_cmd_t));
  if (!s_done_q)
    s_done_q = xQueueCreate(1, sizeof(rec_done_t));
  if (!s_cmd_q || !s_done_q)
    ESP_LOGE(TAG, "Recorder queues unavailable; Start/Stop refused");
}

bool recorder_submit(const rec_cmd_t *cmd) {
  if (!cmd || (cmd->type != REC_CMD_START && cmd->type != REC_CMD_STOP))
    return false;
  if (s_pending)
    return false;
  if (!recorder_is_ready())
    return false;
  if (xQueueSend(s_cmd_q, cmd, 0) != pdTRUE)
    return false;
  s_pending = true;
  set_notice(cmd->type == REC_CMD_START ? "Starting recording..." :
                                         "Stopping recording...", true);
  return true;
}

bool recorder_has_pending(void) { return s_pending; }

bool recorder_take(rec_cmd_t *out) {
  if (!out || !s_cmd_q)
    return false;
  return xQueueReceive(s_cmd_q, out, 0) == pdTRUE;
}

bool recorder_complete(const rec_done_t *done) {
  if (!done || !s_done_q)
    return false;
  return xQueueSend(s_done_q, done, 0) == pdTRUE;
}

void recorder_clear_pending(void) { s_pending = false; }

void recorder_exec_start(const rec_cmd_t *cmd, FILE **slot, char *temp_path,
                         size_t temp_path_n, rec_done_t *done) {
  memset(done, 0, sizeof(*done));
  done->type = REC_CMD_START;
  done->req_us = cmd->req_us;
  snprintf(done->start_stamp, sizeof(done->start_stamp), "%s",
           cmd->start_stamp);
  // WF28: tap-captured limits travel with the completion (header parity),
  // so the poll side admits the feed session with the recording's own
  // limits regardless of later settings edits.
  done->temp_en = cmd->temp_en;
  done->humid_en = cmd->humid_en;
  done->temp_upper = cmd->temp_upper;
  done->temp_lower = cmd->temp_lower;
  done->humid_upper = cmd->humid_upper;
  done->humid_lower = cmd->humid_lower;
  int64_t t0 = esp_timer_get_time();
  bool ok = false;
  if (slot && *slot == NULL && temp_path && temp_path_n > 0) {
    mkdir(cmd->dir, 0777);
    if (log_session_unique_stem_path(cmd->dir, cmd->stem, 1, temp_path,
                                     temp_path_n) == 0) {
      FILE *f = fopen(temp_path, "w");
      if (f) {
        ok = log_period_write(f, false, cmd->start_stamp) == 0;
        if (ok && (cmd->temp_en || cmd->humid_en)) {
          ok &= fprintf(f, "# ") >= 0;
          bool first = true;
          if (cmd->temp_en) {
            ok &= fprintf(f, "temp_upper=%.9g,temp_lower=%.9g", cmd->temp_upper,
                          cmd->temp_lower) >= 0;
            first = false;
          }
          if (cmd->humid_en) {
            if (!first)
              ok &= fprintf(f, ",") >= 0;
            ok &= fprintf(f, "humid_upper=%.9g,humid_lower=%.9g",
                          cmd->humid_upper, cmd->humid_lower) >= 0;
          }
          ok &= fprintf(f, "\n") >= 0;
        }
        ok &= fprintf(f, "timestamp,temp,humidity,temp_alert,humid_alert\n") >=
              0;
        ok &= fflush(f) == 0;
        if (!ok) {
          fclose(f);
          remove(temp_path);
          temp_path[0] = '\0';
        } else {
          *slot = f;
          snprintf(done->temp_path, sizeof(done->temp_path), "%s", temp_path);
        }
      }
    }
  }
  done->ok = ok;
  done->exec_us = esp_timer_get_time() - t0;
}

void recorder_exec_stop(const char *temp_path, const char *stem, const char *dir,
                        FILE **slot, rec_done_t *done) {
  memset(done, 0, sizeof(*done));
  done->type = REC_CMD_STOP;
  if (temp_path)
    snprintf(done->temp_path, sizeof(done->temp_path), "%s", temp_path);
  char end_stamp[20] = "";
  log_period_wall_time(time(NULL), end_stamp);
  snprintf(done->end_stamp, sizeof(done->end_stamp), "%s", end_stamp);
  int64_t t0 = esp_timer_get_time();
  bool ok = false;
  char final_path[256] = "";
  FILE *f = (slot != NULL) ? *slot : NULL;
  // A failed close means buffered data may be incomplete: keep the temp
  // file under its temp name (which sorts as in-progress) instead of
  // renaming it into a finished-looking session.
  if (f && temp_path && temp_path[0] && stem && stem[0] && dir && dir[0]) {
    ok = log_period_write(f, true, end_stamp) == 0;
    ok &= fflush(f) == 0;
    ok &= (fclose(f) == 0);
    if (slot)
      *slot = NULL;
    if (ok) {
      // Start-based finalized name from the session stem (no end date in the
      // filename; exact Start/End live in metadata). Never overwrite.
      if (log_session_unique_stem_path(dir, stem, 0, final_path,
                                       sizeof(final_path)) != 0) {
        ESP_LOGE(TAG, "No free final filename; temp file kept as-is: %s",
                 temp_path);
        ok = false;
      } else if (rename(temp_path, final_path) == 0) {
        ESP_LOGI(TAG, "Log file renamed to: %s", final_path);
        snprintf(done->final_path, sizeof(done->final_path), "%s", final_path);
      } else {
        ESP_LOGE(TAG, "Failed to rename log file from %s to %s", temp_path,
                 final_path);
        ok = false;
      }
    } else {
      ESP_LOGE(TAG, "Log finalization failed; temp file kept as-is: %s",
               temp_path);
    }
  }
  done->ok = ok;
  done->exec_us = esp_timer_get_time() - t0;
}

int recorder_poll(void) {
  int applied = 0;
  rec_done_t done;
  while (s_done_q && xQueueReceive(s_done_q, &done, 0) == pdTRUE) {
    int64_t t0 = esp_timer_get_time();
    if (done.type == REC_CMD_START) {
      app_resources_diag_accum_reset();  // WF22 lean: stage timings/margins
      if (!done.ok) {
        set_var_logging_active(false);
        chillog_limits_set_locked(false); // failed Start: no session exists
        app_wifi_rec_clock_hold_clear(); // failed Start: no session exists
        set_notice("Could not start recording", false);
        ESP_LOGE(TAG, "Start failed in background; session not started");
      } else if (!app_resources_diag("start-exec-done")) {
        // WF22-DIAG S1: heap already corrupt after the filesystem transition.
        // Do not continue into chart/period/nav on a known-corrupt heap;
        // keep the old catalog and arm the stale retry. The worker-side file
        // stays open (a later Stop still finalizes it); the flag stays off
        // so no live recording is misreported.
        ESP_LOGE(TAG, "Start aborted: heap failed integrity; old catalog kept");
        catalog_note_publish_result(false);
        set_var_logging_active(false);
        app_wifi_rec_clock_hold_clear(); // refused session: release the hold
        set_notice("Could not start recording", false);
        app_resources_diag_transition_done("start");  // accounting only here
      } else {
        // Success, not the button tap/legacy Flow, owns the transition.
        chart_manager_clear();
        log_period_begin(done.temp_path, done.start_stamp);
        // WF28: admit the shared live-feed session from the acknowledged
        // identity and the tap-captured limits (same snapshot the header
        // records). chart_manager_clear above discarded any pre-session
        // points; appends from here belong to this generation only.
        {
          char live_id[128];
          chillog_store_identity_or_basename(done.temp_path, live_id,
                                             sizeof(live_id));
          live_feed_begin(live_id, done.start_stamp, done.temp_en,
                          done.temp_upper, done.temp_lower, done.humid_en,
                          done.humid_upper, done.humid_lower);
        }
        set_var_logging_active(true);
        // Order matters: the active flag precedes the hold release, so an
        // SNTP observer between the two writes still sees an active
        // session and drops. From here logging_active owns the guard.
        app_wifi_rec_clock_hold_clear();
        if (!app_resources_diag("start-pre-publish")) {  // WF22-DIAG S2
          // Filesystem + flag are coherent (recording runs); only the
          // catalog publish is skipped. The armed retry heals the list.
          ESP_LOGE(TAG, "Start not published: heap failed integrity; recording runs, list stale");
          catalog_note_publish_result(false);
          set_notice(done.start_stamp[0] ? "Recording started" :
                     "Recording started - time not set", false);
          ESP_LOGI(TAG, "Logging started: %s (req->open %lld us, fs %lld us)",
                   done.temp_path, (long long)(t0 - done.req_us),
                   (long long)done.exec_us);
        } else {
          // Insert LIVE from the acknowledged identity and cached saved
          // entries. No UI-side directory scan and no legacy Flow flag race.
          chillog_nav_recording_started();
          if (!app_resources_diag("start-published")) {  // WF22-DIAG S6:
            // publish returned (global install + index selection done); a
            // failure here brackets the return path vs the later DRAW/LIVE
            // chart transition. Recording runs; list is installed.
            ESP_LOGE(TAG, "Start publish returned with heap suspect; recording runs");
          }
          set_notice(done.start_stamp[0] ? "Recording started" :
                     "Recording started - time not set", false);
          ESP_LOGI(TAG, "Logging started: %s (req->open %lld us, fs %lld us)",
                   done.temp_path, (long long)(t0 - done.req_us),
                   (long long)done.exec_us);
        }
        // Single end-of-transition report (lean: one guarded snapshot;
        // full: per-stage lines plus this total). A false verdict arms the
        // stale retry; the recording itself runs either way.
        if (!app_resources_diag_transition_done("start")) {
          ESP_LOGE(TAG, "Start transition suspect; recording runs, list stale");
          catalog_note_publish_result(false);
        }
      }
    } else if (done.type == REC_CMD_STOP) {
      app_resources_diag_accum_reset();  // WF22 lean: stage timings/margins
      set_var_logging_active(false);
      // WF28: the session is over (finalized or kept partial): limits
      // become editable again for the next recording. Never unlocked
      // during Stop — only this completion owns the transition.
      chillog_limits_set_locked(false);
      log_period_finish(done.end_stamp, done.ok);
      if (done.ok && done.final_path[0] != '\0')
        log_period_active_renamed(done.final_path);
      // WF28: close the feed session, keeping the handover identity: the
      // finalized name on success, the kept temp name on partial files.
      {
        char live_id[128];
        chillog_store_identity_or_basename(done.ok && done.final_path[0] ?
                                           done.final_path : done.temp_path,
                                           live_id, sizeof(live_id));
        live_feed_end(live_id, done.end_stamp, done.ok);
      }
      chillog_nav_recording_stopped(done.ok && done.final_path[0] ?
                                     done.final_path : done.temp_path);
      set_notice(done.ok ? "Recording stopped" :
                          "Recording stopped - unfinished file kept", false);
      ESP_LOGI(TAG, "Logging stopped (req->close %lld us, fs %lld us)%s",
               (long long)(t0 - done.req_us), (long long)done.exec_us,
               done.ok ? "" : "; finalization failed, temp kept");
      // The filesystem state is final either way; a false verdict only arms
      // the stale-retry so the UI tick heals the list.
      if (!app_resources_diag_transition_done("stop")) {
        ESP_LOGE(TAG, "Stop transition suspect; file finalized, list stale");
        catalog_note_publish_result(false);
      }
    } else {
      ESP_LOGW(TAG, "Unknown completion type %d; dropped", (int)done.type);
    }
    recorder_clear_pending();
    applied++;
  }
  return applied;
}
