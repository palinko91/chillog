/* See app_format.h for the explicit-format contract. */

#include "app_format.h"

#include <stdio.h>
#include <string.h>

#ifndef CHILLOG_HOST_TEST
#include "sdmmc_cmd.h"
#include "app_storage.h"
#include "app_storage_status.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "esp_vfs_fat.h"
#include "diskio_sdmmc.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "storage_logic.h"
#include "ui/vars.h"
#include <sys/stat.h>

/* Erase-state numeric contract with the diskio hook (defined there as
 * FF_SDMMC_ERASE_*). A drift breaks job-bound erase reporting silently. */
_Static_assert(CHILLOG_FORMAT_ERASE_NONE == FF_SDMMC_ERASE_NONE, "erase none");
_Static_assert(CHILLOG_FORMAT_ERASE_ACTIVE == FF_SDMMC_ERASE_ACTIVE, "erase active");
_Static_assert(CHILLOG_FORMAT_ERASE_DONE_OK == FF_SDMMC_ERASE_DONE_OK, "erase ok");
_Static_assert(CHILLOG_FORMAT_ERASE_DONE_FAIL == FF_SDMMC_ERASE_DONE_FAIL, "erase fail");

static const char *TAG = "APP_FORMAT";

static TaskHandle_t s_task = NULL;
static volatile chillog_format_state_t s_state = CHILLOG_FORMAT_IDLE;
static volatile uint32_t s_token = 0;
static volatile uint32_t s_token_counter = 0;
static volatile uint32_t s_armed_generation = 0;
static volatile int64_t s_armed_us = 0;
/* Job reservation: confirm reserves exactly one job id; the worker consumes
 * it once. Replay/superseded wakeups find no matching reservation and
 * format nothing. */
static volatile uint32_t s_job_counter = 0;
static volatile uint32_t s_pending_job = 0;
static volatile int s_readers = 0;
static uint32_t s_started_job;
static chillog_format_phase_t s_phase;
static int64_t s_started_us, s_finished_us;
static bool s_ui_pending;
static uint32_t s_ui_job;
static int s_ui_pct;
/* WF25 measured-progress state (worker-owned, UI-read under s_mux):
 * volume size/AU chosen at format. Observations themselves live in the
 * job/drive-bound diskio hook; snapshots are matched to s_job_counter, so
 * stale-job data reads as zero. No phase-duration harvesting: the ETA basis
 * is the current job's construction throughput, never a previous run. */
static uint64_t s_card_sectors;
static size_t s_format_au;
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static char s_status[160] = "";

static void set_status(const char *msg) {
  portENTER_CRITICAL(&s_mux);
  snprintf(s_status, sizeof(s_status), "%s", msg ? msg : "");
  portEXIT_CRITICAL(&s_mux);
}

static bool recording_active(void) {
  extern bool get_var_logging_active(void);
  extern bool recorder_has_pending(void);
  return get_var_logging_active() || recorder_has_pending();
}

/* Terminal transition guarded by the reservation: only the worker run
 * holding the currently reserved job may publish a result, so a replayed or
 * superseded wakeup can never overwrite newer work. */
static void set_phase(uint32_t job, chillog_format_phase_t phase) {
  portENTER_CRITICAL(&s_mux);
  if (s_state == CHILLOG_FORMAT_BUSY && s_pending_job == job) {
    s_phase = phase;
  }
  portEXIT_CRITICAL(&s_mux);
}

static bool claim_finish(uint32_t job, chillog_format_state_t end, const char *status) {
  portENTER_CRITICAL(&s_mux);
  bool owned =
      (s_state == CHILLOG_FORMAT_BUSY && s_pending_job == job && job != 0);
  if (owned) {
    s_finished_us = esp_timer_get_time();
    size_t n = strlen(status);
    if (n >= sizeof(s_status)) n = sizeof(s_status) - 1;
    memcpy(s_status, status, n);
    s_status[n] = '\0';
    s_state = end;
  }
  portEXIT_CRITICAL(&s_mux);
  return owned;
}

static bool job_owned(uint32_t job) {
  portENTER_CRITICAL(&s_mux);
  bool owned = s_state == CHILLOG_FORMAT_BUSY && s_pending_job == job;
  portEXIT_CRITICAL(&s_mux);
  return owned;
}

static void format_worker(void *arg) {
  (void)arg;
  for (;;) {
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    /* Consume exactly the reserved job. A replayed notification (no
     * reservation) or one superseded by a newer arm is dropped here and
     * formats nothing. */
    uint32_t job;
    portENTER_CRITICAL(&s_mux);
    job = s_pending_job;
    bool admitted = (s_state == CHILLOG_FORMAT_BUSY && job != 0 &&
                     s_started_job != job);
    if (admitted) s_started_job = job; /* consume this job once */
    portEXIT_CRITICAL(&s_mux);
    if (!admitted)
      continue;
    /* Re-validate at execution (state may have changed since confirm). */
    if (recording_active()) {
      if (job_owned(job)) {
        app_storage_status_set_busy(false);
        app_storage_status_request_refresh();
        claim_finish(job, CHILLOG_FORMAT_ERROR, "Recording active; format refused");
      }
      continue;
    }
    uint32_t gen_now = app_storage_status_generation();
    uint32_t armed_gen;
    portENTER_CRITICAL(&s_mux);
    armed_gen = s_armed_generation;
    portEXIT_CRITICAL(&s_mux);
    if (gen_now != armed_gen) {
      if (job_owned(job)) {
        app_storage_status_set_busy(false);
        app_storage_status_request_refresh();
        claim_finish(job, CHILLOG_FORMAT_ERROR, "Card changed; confirmation stale");
      }
      continue;
    }
    sdmmc_card_t *card = (sdmmc_card_t *)app_storage_sd_card_for_format();
    if (!card || !app_storage_sd_ready()) {
      if (job_owned(job)) {
        app_storage_status_set_busy(false);
        app_storage_status_request_refresh();
        claim_finish(job, CHILLOG_FORMAT_ERROR, "SD unavailable; format refused");
      }
      continue;
    }
    /* Drain readers with bounded timeout; never format open files. */
    int64_t t0 = esp_timer_get_time();
    for (;;) {
      int r;
      portENTER_CRITICAL(&s_mux);
      r = s_readers;
      portEXIT_CRITICAL(&s_mux);
      if (r <= 0)
        break;
      if (esp_timer_get_time() - t0 > CHILLOG_FORMAT_DRAIN_US) {
        if (job_owned(job)) {
            app_storage_status_set_busy(false);
          app_storage_status_request_refresh();
          claim_finish(job, CHILLOG_FORMAT_ERROR, "SD busy; try again when idle");
        }
        goto next;
      }
      vTaskDelay(pdMS_TO_TICKS(50));
    }
    /* Re-verify ownership immediately before the destructive call: a
     * superseding arm or cancel between drain and format must not proceed. */
    {
      portENTER_CRITICAL(&s_mux);
      bool owned = (s_state == CHILLOG_FORMAT_BUSY && s_pending_job == job);
      portEXIT_CRITICAL(&s_mux);
      if (!owned)
        goto next;
    }
    /* Bind the observation to this job and its drive before the formatter
     * runs. An unregistered drive refuses without touching the volume. */
    unsigned fmt_pdrv = ff_diskio_get_pdrv_card(card);
    if (fmt_pdrv == 0xff) {
      if (job_owned(job)) {
        app_storage_status_set_busy(false);
        app_storage_status_request_refresh();
        claim_finish(job, CHILLOG_FORMAT_ERROR, "SD drive not registered");
      }
      goto next;
    }
    set_phase(job, CHILLOG_FORMAT_FORMATTING);
    ESP_LOGW(TAG, "Formatting SD volume (explicit user confirm)");
    /* Allocation-unit policy: size-derived, explicit-format path only.
     * Mirrors the mount defaults (no convert-on-mount anywhere) except the
     * cluster size; two FATs kept (use_one_fat=false), FM_ANY untouched. */
    uint64_t card_sectors = (card->csd.capacity ? (uint64_t)card->csd.capacity : 0);
    size_t au = chillog_format_alloc_unit_for_sectors(card_sectors);
    s_card_sectors = card_sectors;
    s_format_au = au;
    esp_vfs_fat_mount_config_t fmt_cfg = {
        .format_if_mount_failed = false,
        .max_files = 5,
        .allocation_unit_size = au,
        .disk_status_check_enable = false,
        .use_one_fat = false,
    };
    ESP_LOGI(TAG, "Format layout: %llu sectors, allocation unit %u bytes",
             (unsigned long long)card_sectors, (unsigned)au);
    ff_sdmmc_format_begin(job, (uint8_t)fmt_pdrv);
    esp_err_t fr = esp_vfs_fat_sdcard_format_cfg(CHILLOG_STORE_SD_MOUNT, card, &fmt_cfg);
    int64_t fmt_end_us = esp_timer_get_time();
    ff_sdmmc_format_end();
    if (fr != ESP_OK) {
      ESP_LOGE(TAG, "SD format failed: %s", esp_err_to_name(fr));
      if (job_owned(job)) {
        app_storage_mark_sd_unavailable();
        app_storage_status_set_busy(false);
        app_storage_status_request_refresh();
        claim_finish(job, CHILLOG_FORMAT_ERROR, "Format failed; SD unavailable");
      }
      goto next;
    }
    /* Bounded completion diagnostic: one line per completed format. Job id,
     * AU size, total time (confirm to format end), measured erase
     * duration/state, actual construction write time (format end minus the
     * formatter's own VBR write; unknown when the plan never established),
     * written/planned sectors, and the worker stack margin at its deepest
     * point (the timer-side margin is reported by the UI-commit line).
     * All values already collected; no per-sector logging, no heap walk. */
    {
      ff_sdmmc_format_stats_t fin;
      ff_sdmmc_format_stats(&fin);
      int64_t started_us = 0;
      portENTER_CRITICAL(&s_mux);
      started_us = s_started_us;
      portEXIT_CRITICAL(&s_mux);
      int64_t total_us =
          (started_us > 0 && fmt_end_us >= started_us) ? fmt_end_us - started_us : 0;
      int64_t write_us = (fin.plan_us > 0 && fmt_end_us >= fin.plan_us)
                             ? fmt_end_us - fin.plan_us
                             : 0;
      ESP_LOGI(TAG,
               "Format done: job=%lu au=%uB total=%llu.%lus erase=%lums(state %u) "
               "write=%llu.%lus written=%lu/%lu worker_hw=%uB",
               (unsigned long)job, (unsigned)au,
               (unsigned long long)(total_us / 1000000),
               (unsigned long)((total_us / 100000) % 10),
               (unsigned long)fin.trim_ms, (unsigned)fin.erase_state,
               (unsigned long long)(write_us / 1000000),
               (unsigned long)((write_us / 100000) % 10),
               (unsigned long)fin.write_sectors, (unsigned long)fin.planned_sectors,
               (unsigned)(s_task ? uxTaskGetStackHighWaterMark(s_task) : 0));
    }
    set_phase(job, CHILLOG_FORMAT_VERIFYING);
    /* Independent verification: capacity + Chillog dir + FS redetect. This
     * is the worker's explicit owner path: raw capacity/dir calls bypass the
     * busy-gated readers (downloads/catalogs/charts/Start stay blocked until
     * BUSY clears below), and only the identified SD volume is touched.
     * Readers were drained above, so no admitted operation can be in flight
     * on the volume during verification. */
    {
      uint64_t total = 0, used = 0;
      bool ok = (app_storage_owner_sd_capacity(&used, &total) == ESP_OK &&
                 total > 0 && total >= used);
      struct stat st;
      if (ok && stat(CHILLOG_STORE_SD_DIR, &st) != 0) {
        ok = (mkdir(CHILLOG_STORE_SD_DIR, 0777) == 0 || stat(CHILLOG_STORE_SD_DIR, &st) == 0);
      }
      if (!ok) {
        ESP_LOGE(TAG, "SD verify after format failed");
        if (job_owned(job)) {
          app_storage_mark_sd_unavailable();
            app_storage_status_set_busy(false);
          app_storage_status_request_refresh();
          claim_finish(job, CHILLOG_FORMAT_ERROR, "Verify failed; SD unavailable");
        }
        goto next;
      }
    }
    /* Formatting and raw verification have finished. Normal callers still
     * see BUSY while cached capacity + the UI catalog are finalized. No FS
     * work is performed with the LVGL lock held. The cache commit below is
     * the worker's owner route: readers stay refused (public lifecycle is
     * still BUSY) while the verified post-format values are published. */
    set_phase(job, CHILLOG_FORMAT_FINISHING);
    app_storage_status_set_busy(false);
    app_storage_status_refresh_for_format();
    uint64_t final_total = 0, final_used = 0;
    bool capacity_ok =
        app_storage_owner_sd_capacity(&final_used, &final_total) == ESP_OK;
    int pct = capacity_ok ? chillog_store_full_pct(final_used, final_total) : -1;
    /* Publish a small completion mailbox. The existing UI tick consumes it
     * under its LVGL lock; this worker never calls EEZ/LVGL or takes that
     * lock. Replay notifications cannot execute this job a second time. */
    portENTER_CRITICAL(&s_mux);
    if (s_state == CHILLOG_FORMAT_BUSY && s_pending_job == job) {
      s_ui_job = job;
      s_ui_pct = pct;
      s_ui_pending = true;
    }
    portEXIT_CRITICAL(&s_mux);

  next:;
  }
}

#endif /* CHILLOG_HOST_TEST */

bool chillog_format_token_fresh(int64_t armed_us, int64_t now_us) {
  if (armed_us <= 0 || now_us < armed_us)
    return false;
  return (now_us - armed_us) <= CHILLOG_FORMAT_TOKEN_TTL_US;
}

/* 16 GiB in 512-byte sectors. At/above: 32 KiB clusters (FAT32-valid far
 * beyond this size; two FATs kept by the caller). Below: 0, i.e. the
 * long-standing sector-size behavior with no path change whatsoever. */
#define CHILLOG_FORMAT_LARGE_CARD_SECTORS ((uint64_t)16 * 1024 * 1024 * 1024 / 512)

size_t chillog_format_alloc_unit_for_sectors(uint64_t sectors) {
  if (sectors >= CHILLOG_FORMAT_LARGE_CARD_SECTORS)
    return 32768;
  return 0;
}

#ifndef CHILLOG_HOST_TEST
void app_format_init(void) {
  if (s_task)
    return;
  set_status("");
  xTaskCreate(format_worker, "app_format", 4096, NULL, 2, &s_task);
}

bool app_format_request(uint32_t *out_token, uint32_t *out_generation) {
  if (recording_active())
    return false;
  if (!app_storage_sd_ready())
    return false;
  /* Generation is sampled before reserving; confirm and the worker recheck
   * it, so a card swap between here and commit can only refuse, never
   * misformat. */
  uint32_t gen = app_storage_status_generation();
  int64_t now = esp_timer_get_time();
  portENTER_CRITICAL(&s_mux);
  /* An expired ARMED latch is abandoned ownership, not a live reservation:
   * re-arming supersedes it (fresh token below invalidates the old one), so
   * a closed browser can never wedge the owner until Cancel/reboot. */
  bool armed_fresh = (s_state == CHILLOG_FORMAT_ARMED) &&
                     chillog_format_token_fresh(s_armed_us, now);
  bool admissible = (s_state == CHILLOG_FORMAT_IDLE ||
                     s_state == CHILLOG_FORMAT_DONE ||
                     s_state == CHILLOG_FORMAT_ERROR ||
                     (s_state == CHILLOG_FORMAT_ARMED && !armed_fresh));
  if (!admissible) {
    portEXIT_CRITICAL(&s_mux);
    return false;
  }
  s_token_counter++;
  if (s_token_counter == 0)
    s_token_counter = 1;
  /* Unpredictable confirmation token (hardware RNG, never zero): the token
   * is a replay/freshness guard, and must not be guessable as a sequence. */
  uint32_t rnd = (uint32_t)esp_random();
  s_token = (rnd != 0) ? rnd : s_token_counter;
  s_armed_generation = gen;
  s_armed_us = now;
  s_state = CHILLOG_FORMAT_ARMED;
  s_pending_job = 0;
  portEXIT_CRITICAL(&s_mux);
  set_status(CHILLOG_FORMAT_CONFIRM_TEXT);
  if (out_token)
    *out_token = s_token;
  if (out_generation)
    *out_generation = gen;
  return true;
}

void app_format_cancel(void) {
  portENTER_CRITICAL(&s_mux);
  if (s_state == CHILLOG_FORMAT_ARMED) {
    s_state = CHILLOG_FORMAT_IDLE;
    s_status[0] = '\0';
  }
  portEXIT_CRITICAL(&s_mux);
}

bool app_format_confirm(uint32_t token, uint32_t generation) {
  if (recording_active() || !s_task)
    return false;
  int64_t now = esp_timer_get_time();
  uint32_t cur_gen = app_storage_status_generation();
  bool ready = app_storage_sd_ready();
  portENTER_CRITICAL(&s_mux);
  /* Single atomic reservation: every condition is rechecked here while
   * holding the lock, so a concurrent confirm, cancel, or re-arm between
   * the reads above and this commit can only refuse, never double-book the
   * worker. Exactly one confirm per arm transitions to exactly one job. */
  bool ok = (s_state == CHILLOG_FORMAT_ARMED &&
             token == s_token &&
             generation == s_armed_generation &&
             generation == cur_gen &&
             chillog_format_token_fresh(s_armed_us, now) &&
             ready);
  if (ok) {
    s_state = CHILLOG_FORMAT_BUSY;
    s_job_counter++;
    if (s_job_counter == 0)
      s_job_counter = 1;
    s_pending_job = s_job_counter;
    s_started_us = now;
    s_finished_us = 0;
    s_phase = CHILLOG_FORMAT_PREPARING;
    /* Publish a clean job: reset worker-owned progress and the job-bound
     * disk observation BEFORE any snapshot can read them, so a new job
     * observed during reader drain shows zeros — never the previous job's
     * writes, plan or erase state. */
    s_card_sectors = 0;
    s_format_au = 0;
    portEXIT_CRITICAL(&s_mux);
    ff_sdmmc_format_reset();
  } else {
    portEXIT_CRITICAL(&s_mux);
  }
  if (!ok)
    return false;
  set_status("Formatting...");
  app_storage_status_set_busy(true);
  xTaskNotifyGive(s_task);
  return true;
}

void app_format_poll_ui(void) {
  /* UI-lock only; cached catalog and percentage, NEVER filesystem IO. */
  portENTER_CRITICAL(&s_mux);
  bool pending = s_ui_pending;
  uint32_t job = s_ui_job;
  int pct = s_ui_pct;
  s_ui_pending = false;
  portEXIT_CRITICAL(&s_mux);
  if (!pending || !job_owned(job)) return;
  extern bool chillog_nav_finish_format(int sd_pct);
  if (!chillog_nav_finish_format(pct)) {
    claim_finish(job, CHILLOG_FORMAT_ERROR, "Formatted; display refresh failed");
    return;
  }
  claim_finish(job, CHILLOG_FORMAT_DONE, "SD card formatted and ready.");
  /* One-time margin evidence (UI lock held, no heap walk, no FS): worker
   * and timer high-water marks in raw bytes. */
  ESP_LOGI(TAG, "Format UI commit: worker_hw=%uB timer_hw=%uB",
           (unsigned)(s_task ? uxTaskGetStackHighWaterMark(s_task) : 0),
           (unsigned)uxTaskGetStackHighWaterMark(NULL));
}

bool app_format_progress_copy(chillog_format_progress_t *out) {
  if (!out) return false;
  int64_t now = esp_timer_get_time();
  /* Coherent hook snapshot (seqlock; no locks taken). The worker is blocked
   * inside the formatter while these fields move, so worker-side mirroring
   * is impossible — coherence comes from the hook, job binding from below. */
  ff_sdmmc_format_stats_t disk;
  ff_sdmmc_format_stats(&disk);
  portENTER_CRITICAL(&s_mux);
  out->job_id = s_job_counter;
  out->state = s_state;
  out->phase = s_phase;
  int64_t end = s_finished_us ? s_finished_us : now;
  out->elapsed_us = (s_started_us && end >= s_started_us) ? end - s_started_us : 0;
  memcpy(out->status, s_status, sizeof(out->status));
  out->card_sectors = s_card_sectors;
  /* Job binding: observations tagged to another job (or none) are stale for
   * this snapshot and read as zero. Unrelated-drive writes never reach the
   * hook counters at all (gated at the source). */
  bool mine = (disk.job != 0 && disk.job == s_job_counter);
  out->written_sectors = mine ? disk.write_sectors : 0;
  out->planned_sectors = mine ? disk.planned_sectors : 0;
  out->erase_state = mine ? disk.erase_state : (uint8_t)CHILLOG_FORMAT_ERASE_NONE;
  out->trim_sectors = mine ? disk.trim_count : 0;
  out->trim_ms = mine ? disk.trim_ms : 0;
  out->eta_us = 0;
  out->eta_valid = false;
  if (s_state == CHILLOG_FORMAT_BUSY && s_phase == CHILLOG_FORMAT_FORMATTING &&
      mine && disk.erase_state != (uint8_t)CHILLOG_FORMAT_ERASE_ACTIVE &&
      disk.planned_sectors > 0 && disk.write_sectors > 0 &&
      disk.write_sectors < disk.planned_sectors && disk.plan_us > 0) {
    /* Current-job measured throughput over the construction writes: the
     * remaining planned writes at the rate observed since the formatter's
     * own VBR write (construction start, post-erase). The unknown-duration
     * erase contributes nothing — honestly unknown, no second format needed. */
    int64_t dt = now - disk.plan_us;
    if (dt > 0) {
      uint64_t remain = (uint64_t)(disk.planned_sectors - disk.write_sectors);
      int64_t eta = (int64_t)(remain * (uint64_t)dt / (uint64_t)disk.write_sectors);
      if (eta > 0) {
        out->eta_us = eta;
        out->eta_valid = true;
      }
    }
  }
  portEXIT_CRITICAL(&s_mux);
  /* Raw worker high-water mark (cheap syscall, no heap walk). Outside the
   * spinlock: FreeRTOS takes its own task lock internally. */
  out->worker_hw = s_task ? (uint32_t)uxTaskGetStackHighWaterMark(s_task) : 0;
  return true;
}

chillog_format_state_t app_format_state(void) {
  chillog_format_state_t s;
  portENTER_CRITICAL(&s_mux);
  s = s_state;
  portEXIT_CRITICAL(&s_mux);
  return s;
}

void app_format_status(char *out, size_t out_n, uint32_t *out_generation) {
  if (!out || out_n == 0)
    return;
  portENTER_CRITICAL(&s_mux);
  snprintf(out, out_n, "%s", s_status);
  if (out_generation)
    *out_generation = s_armed_generation;
  portEXIT_CRITICAL(&s_mux);
}

bool app_format_reader_enter(void) {
  portENTER_CRITICAL(&s_mux);
  bool busy = (s_state == CHILLOG_FORMAT_BUSY);
  if (!busy)
    s_readers++;
  portEXIT_CRITICAL(&s_mux);
  return !busy;
}

void app_format_reader_exit(void) {
  portENTER_CRITICAL(&s_mux);
  if (s_readers > 0)
    s_readers--;
  portEXIT_CRITICAL(&s_mux);
}

bool app_format_is_busy(void) {
  chillog_format_state_t s = app_format_state();
  return s == CHILLOG_FORMAT_BUSY || s == CHILLOG_FORMAT_ARMED;
}
#endif /* CHILLOG_HOST_TEST */
