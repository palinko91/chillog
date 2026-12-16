"""Compile the REAL target app_format.c with mocked ESP/media and run forced
interleavings plus failure injection. Exit 0 only if every guard holds.
No real media is touched (formatter, stat and mkdir are mocks).
"""
from pathlib import Path
import argparse, subprocess, tempfile
p = argparse.ArgumentParser(description=__doc__)
p.add_argument('--repo', type=Path, required=True)
a = p.parse_args()
root = a.repo.resolve()
production=(root/'main/app_format.c').read_text()
worker=production.split('static void format_worker',1)[1].split('#endif',1)[0]
for forbidden in ['update_log_files_list(', 'update_storage_fullness(', 'chillog_nav_drop_sd_selection(', 'lvgl_port_lock(']:
    assert forbidden not in worker, forbidden
request_fn = production.split('bool app_format_request(uint32_t',1)[1].split('\n}\n',1)[0]
assert 'esp_random()' in request_fn, 'request must draw the token from esp_random'
ui_poll=production.split('void app_format_poll_ui(void)',1)[1].split('bool app_format_progress_copy',1)[0]
for forbidden in ['fopen(', 'stat(', 'app_storage_capacity(', 'app_storage_status_refresh(']:
    assert forbidden not in ui_poll, forbidden

headers = {
'esp_lvgl_port.h': '#pragma once\n#include <stdbool.h>\n#include <stdint.h>\nbool lvgl_port_lock(uint32_t);\nvoid lvgl_port_unlock(void);\n',
'esp_err.h': '#pragma once\ntypedef int esp_err_t;\n#define ESP_OK 0\n#define ESP_FAIL -1\nconst char *esp_err_to_name(esp_err_t e);\n',
'sdmmc_cmd.h': '#pragma once\n#include <stdint.h>\ntypedef struct { struct { unsigned capacity; } csd; int fake; } sdmmc_card_t;\n',
'esp_log.h': '#pragma once\n#include <stdarg.h>\n#include <stdio.h>\n__attribute__((format(printf, 1, 2))) void chillog_log_sink(const char *f, ...);\nextern char chillog_logbuf[512];\nextern char chillog_donebuf[512];\n#define ESP_LOGI(tag, fmt, ...) chillog_log_sink(fmt, ##__VA_ARGS__)\n#define ESP_LOGW(tag, fmt, ...) chillog_log_sink(fmt, ##__VA_ARGS__)\n#define ESP_LOGE(tag, fmt, ...) chillog_log_sink(fmt, ##__VA_ARGS__)\n',
'esp_timer.h': '#pragma once\n#include <stdint.h>\nint64_t esp_timer_get_time(void);\n',
'esp_random.h': '#pragma once\n#include <stdint.h>\nuint32_t esp_random(void);\n',
'esp_vfs_fat.h': '#pragma once\n#include "esp_err.h"\n#include "sdmmc_cmd.h"\n#include <stddef.h>\ntypedef struct {int format_if_mount_failed;int max_files;unsigned long allocation_unit_size;int disk_status_check_enable;int use_one_fat;} esp_vfs_fat_mount_config_t;\nesp_err_t esp_vfs_fat_sdcard_format(const char *,sdmmc_card_t *);\nesp_err_t esp_vfs_fat_sdcard_format_cfg(const char *,sdmmc_card_t *,esp_vfs_fat_mount_config_t *);\n',
'diskio_sdmmc.h': '#pragma once\n#include <stdbool.h>\n#include <stdint.h>\n#define FF_SDMMC_ERASE_NONE 0\n#define FF_SDMMC_ERASE_ACTIVE 1\n#define FF_SDMMC_ERASE_DONE_OK 2\n#define FF_SDMMC_ERASE_DONE_FAIL 3\ntypedef struct {uint32_t job;uint8_t pdrv;uint8_t erase_state;uint32_t write_sectors;uint32_t write_calls;uint32_t planned_sectors;uint32_t trim_start;uint32_t trim_count;uint32_t trim_ms;int64_t plan_us;} ff_sdmmc_format_stats_t;\nvoid ff_sdmmc_format_begin(uint32_t,uint8_t);\nvoid ff_sdmmc_format_end(void);\nvoid ff_sdmmc_format_reset(void);\nvoid ff_sdmmc_format_stats(ff_sdmmc_format_stats_t *);\nunsigned char ff_diskio_get_pdrv_card(const sdmmc_card_t*);\n',
'freertos/FreeRTOS.h': '''#pragma once
#include <stdint.h>
typedef int portMUX_TYPE;
typedef void *TaskHandle_t;
#define portMUX_INITIALIZER_UNLOCKED 0
#define portENTER_CRITICAL(x) ((void)(x))
#define portEXIT_CRITICAL(x) ((void)(x))
#define pdTRUE 1
#define portMAX_DELAY 0xffffffffu
#define pdMS_TO_TICKS(x) (x)
''',
'freertos/task.h': '''#pragma once
#include "FreeRTOS.h"
int xTaskCreate(void (*)(void *),const char *,unsigned,void *,unsigned,TaskHandle_t *);
unsigned ulTaskNotifyTake(int,unsigned);
void xTaskNotifyGive(TaskHandle_t);
void vTaskDelay(unsigned);
unsigned uxTaskGetStackHighWaterMark(void *);
''',
'ui/vars.h': '#pragma once\n',
}

probe = r'''
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <setjmp.h>
#include <stdarg.h>
#include <sys/types.h>
#include <sys/stat.h>
#include "sdmmc_cmd.h"
#include "freertos/task.h"
#include "esp_vfs_fat.h"
#include "diskio_sdmmc.h"
#include "app_format.h"
#include "app_storage.h"
#include "app_storage_status.h"

/* ---- controllable mocks ---- */
static void (*worker)(void *);
static jmp_buf worker_end;
static int notifications = 0, formats = 0, take_count = 0;
static int unavailable_calls = 0, refresh_calls = 0, catalog_calls = 0;
static int busy_true_calls = 0;
static int ui_locked, ui_ok=1, auto_poll=1;
static int record_calls = 0, record_trip_at = -1;
static int gen_calls = 0, gen_trip_at = -1, gen_value = 7;
static int format_rc = 0, sd_ready=1;
static int cap_ok = 1, dir_exists = 1, mkdir_rc = 0;
static int delay_calls = 0, delay_release_at = -1;
static int drain_probe = 0, drain_probe_ok = 1;
static int64_t now_us = 1000000;
static sdmmc_card_t card;
static unsigned mock_hw = 1104;
static int fmt_enabled = 0;
static uint32_t begun_job = 0, mock_job = 0;
static uint8_t begun_pdrv = 0;
static int begun_calls = 0;
static unsigned mock_pdrv_ret = 0;
static int trim_supported = 1, trim_fail = 0;
static ff_sdmmc_format_stats_t mock_disk;
static size_t fmt_au_captured;
static int fmt_onefat_captured, fmt_cfg_calls;
static int eta_seen;
static int64_t eta_value;
static int erase_seen_active, mid_erase_state, mid_eta_seen;
static int64_t mid_eta_value;
static int hook_inner = 0, inner_ok = -1;
static int g_fails = 0;
#define MCHECK(c,msg) do { if(!(c)){ puts("FAIL: " msg); g_fails++; } } while(0)
static uint32_t token, generation;
static int drain_snapshot = 0;
static chillog_format_progress_t drain_snap;

int64_t esp_timer_get_time(void) { return now_us; }
static uint32_t mock_random = 0x9E3779B9u;
static int force_random_zero = 0;
uint32_t esp_random(void) {
  if (force_random_zero) { force_random_zero = 0; return 0; }
  mock_random = mock_random * 1664525u + 1013904223u;
  return mock_random;
}
char chillog_logbuf[512];
char chillog_donebuf[512];
void chillog_log_sink(const char *f, ...) {
  va_list ap; va_start(ap, f);
  vsnprintf(chillog_logbuf, sizeof(chillog_logbuf), f, ap);
  va_end(ap);
  if (!strncmp(f, "Format done:", 12)) {
    va_start(ap, f);
    vsnprintf(chillog_donebuf, sizeof(chillog_donebuf), f, ap);
    va_end(ap);
  }
}
unsigned uxTaskGetStackHighWaterMark(void *t) { (void)t; return mock_hw; }
const char *esp_err_to_name(esp_err_t e) { (void)e; return "mock-err"; }
unsigned char ff_diskio_get_pdrv_card(const sdmmc_card_t *c) {
  (void)c; return (unsigned char)mock_pdrv_ret;
}
void ff_sdmmc_format_begin(uint32_t job, uint8_t pdrv) {
  begun_job = job; begun_pdrv = pdrv; begun_calls++;
  fmt_enabled = 1;
  memset(&mock_disk, 0, sizeof(mock_disk));
  mock_disk.job = job; mock_disk.pdrv = pdrv; mock_job = job;
}
void ff_sdmmc_format_end(void) { fmt_enabled = 0; }
void ff_sdmmc_format_reset(void) {
  fmt_enabled = 0; mock_job = 0;
  memset(&mock_disk, 0, sizeof(mock_disk));
}
void ff_sdmmc_format_stats(ff_sdmmc_format_stats_t *o) {
  if (o) *o = mock_disk;
}
bool get_var_logging_active(void) {
  record_calls++;
  return record_calls >= record_trip_at && record_trip_at >= 0;
}
bool recorder_has_pending(void) { return false; }
int xTaskCreate(void (*fn)(void *),const char *n,unsigned s,void *a,unsigned q,TaskHandle_t *out) {
  (void)n;(void)s;(void)a;(void)q; worker=fn; *out=(void *)1; return 1;
}
unsigned ulTaskNotifyTake(int c,unsigned t) {
  (void)c;(void)t;
  if (take_count++ == 0) return 1;
  longjmp(worker_end, 1);
}
void xTaskNotifyGive(TaskHandle_t t) {
  assert(t); notifications++; take_count = 0;
  if (setjmp(worker_end) == 0) worker(NULL);
  if(auto_poll) { ui_locked=1;app_format_poll_ui();ui_locked=0; }
}
void vTaskDelay(unsigned ms) {
  now_us += (int64_t)ms * 1000;
  delay_calls++;
  if (drain_snapshot) {
    drain_snapshot = 0;
    assert(app_format_progress_copy(&drain_snap));
  }
  if (drain_probe) {
    drain_probe = 0;
    /* Forced interleave: try to start/confirm competing work mid-drain. */
    uint32_t t2, g2;
    if (app_format_request(&t2, &g2)) drain_probe_ok = 0;
    if (app_format_confirm(token, generation)) drain_probe_ok = 0;
  }
  if (delay_release_at >= 0 && delay_calls >= delay_release_at)
    app_format_reader_exit();
}
bool app_storage_sd_ready(void) {
  if (hook_inner) { hook_inner = 0; inner_ok = app_format_confirm(token, generation); }
  return sd_ready;
}
void *app_storage_sd_card_for_format(void) { return &card; }
void app_storage_mark_sd_unavailable(void) { unavailable_calls++; }
esp_err_t app_storage_capacity(chillog_store_t s,uint64_t *u,uint64_t *t) {
  assert(!ui_locked); assert(s == CHILLOG_STORE_SD); *u = 0; *t = cap_ok ? 1024*1024 : 0;
  return cap_ok ? ESP_OK : ESP_FAIL;
}
uint32_t app_storage_status_generation(void) {
  gen_calls++;
  return (gen_trip_at >= 0 && gen_calls >= gen_trip_at) ? (uint32_t)(gen_value + 100) : (uint32_t)gen_value;
}
void app_storage_status_set_busy(bool b) { if (b) busy_true_calls++; }
void app_storage_status_request_refresh(void) { refresh_calls++; }
bool app_storage_status_copy(chillog_storage_snapshot_t *s) {
  memset(s,0,sizeof(*s)); snprintf(s->fs_name,sizeof(s->fs_name),"FAT32"); return true;
}
/* Normal refresh must never run live SD queries while BUSY: the worker's
 * post-format verification/cache commit uses the owner route below. */
static int normal_refresh_calls = 0, owner_refresh_calls = 0, owner_cap_calls = 0;
void app_storage_status_refresh(void) {
  assert(!ui_locked); assert(app_format_state()!=CHILLOG_FORMAT_BUSY);
  normal_refresh_calls++;
}
/* Owner route: only the worker, only while BUSY with readers drained. */
void app_storage_status_refresh_for_format(void) {
  assert(!ui_locked); assert(app_format_state()==CHILLOG_FORMAT_BUSY);
  owner_refresh_calls++;
}
/* Owner capacity route for the worker's verification/finish commit. */
esp_err_t app_storage_owner_sd_capacity(uint64_t *u,uint64_t *t) {
  owner_cap_calls++; return app_storage_capacity(CHILLOG_STORE_SD,u,t);
}
bool chillog_nav_finish_format(int pct) {
  assert(ui_locked);assert(app_format_state()==CHILLOG_FORMAT_BUSY);
  chillog_format_progress_t p;assert(app_format_progress_copy(&p));
  assert(p.phase==CHILLOG_FORMAT_FINISHING);assert(pct==0);
  uint32_t t,g;assert(!app_format_request(&t,&g));
  assert(!app_format_reader_enter());
  catalog_calls++;return ui_ok;
}
void update_storage_fullness(void) {}
void chillog_nav_drop_sd_selection(void) {}
esp_err_t esp_vfs_fat_sdcard_format_cfg(const char *m,sdmmc_card_t *c,esp_vfs_fat_mount_config_t *cfg) {
  assert(!ui_locked);assert(!strcmp(m,"/sdcard") && c == &card && cfg);
  chillog_format_progress_t p;assert(app_format_progress_copy(&p));
  assert(p.phase==CHILLOG_FORMAT_FORMATTING);assert(p.state==CHILLOG_FORMAT_BUSY);
  /* WF25: the worker must pass the size-derived AU with two FATs kept. */
  fmt_au_captured = cfg->allocation_unit_size;
  fmt_onefat_captured = cfg->use_one_fat;
  fmt_cfg_calls++;
  /* WF25b: the worker must have bound the observation to this job + drive
   * before the formatter runs, with clean counters at entry. */
  MCHECK(fmt_enabled && begun_calls > 0, "observation begun around formatter");
  MCHECK(begun_job == p.job_id && begun_pdrv == 0, "bound to this job and drive 0");
  MCHECK(p.written_sectors == 0 && p.planned_sectors == 0, "clean at formatter entry");
  /* Emulate the real formatter sequence with realistic totals: explicit
   * erase entry/exit (or declined/failed TRIM), then construction writes
   * against the formatter's own planned total. */
  { unsigned planned = (cfg->allocation_unit_size == 32768) ? 15329 : 2119;
    if (trim_supported && !trim_fail) {
      mock_disk.erase_state = FF_SDMMC_ERASE_ACTIVE;
      { chillog_format_progress_t q; assert(app_format_progress_copy(&q));
        erase_seen_active = (q.erase_state == FF_SDMMC_ERASE_ACTIVE);
        MCHECK(!q.eta_valid, "no ETA during erase: duration unknown"); }
      now_us += 120000000; /* emulated 120 s whole-volume discard */
      mock_disk.erase_state = FF_SDMMC_ERASE_DONE_OK;
      mock_disk.trim_start = 0;
      mock_disk.trim_count = card.csd.capacity;
      mock_disk.trim_ms = 120000;
    } else if (trim_fail) {
      mock_disk.erase_state = FF_SDMMC_ERASE_ACTIVE;
      now_us += 1000000;
      mock_disk.erase_state = FF_SDMMC_ERASE_DONE_FAIL;
      mock_disk.trim_count = card.csd.capacity;
      mock_disk.trim_ms = 1000;
    } /* else unsupported: no discard observed at all (stays NONE) */
    mock_disk.planned_sectors = planned;
    mock_disk.plan_us = now_us;
    now_us += 30000000; /* 30 s of construction */
    mock_disk.write_sectors = planned / 2;
    mock_disk.write_calls = 30;
    { chillog_format_progress_t q; assert(app_format_progress_copy(&q));
      mid_erase_state = (int)q.erase_state;
      mid_eta_seen = q.eta_valid; mid_eta_value = q.eta_us;
      MCHECK(q.erase_state != FF_SDMMC_ERASE_ACTIVE, "erase not active mid-construction");
      MCHECK(q.planned_sectors == planned, "planned total published mid-job"); }
    mock_disk.write_sectors = planned;
    mock_disk.write_calls = 60;
    now_us += 30000000;
  }
  { chillog_format_progress_t q; assert(app_format_progress_copy(&q));
    eta_seen = q.eta_valid; eta_value = q.eta_us; }
  formats++; return format_rc;
}
int __wrap_stat(const char *p,struct stat *s) {
  assert(!strcmp(p,"/sdcard/chillog")); memset(s,0,sizeof(*s));
  if (!dir_exists) return -1;
  s->st_mode = 0040000; return 0;
}
int __wrap_mkdir(const char *p,mode_t m) { (void)p; (void)m; return mkdir_rc; }

static void reset_all(void) {
  notifications = formats = take_count = 0;ui_locked=0;ui_ok=auto_poll=1;
  unavailable_calls = refresh_calls = catalog_calls = busy_true_calls = 0;
  record_calls = 0; record_trip_at = -1;
  gen_calls = 0; gen_trip_at = -1; gen_value = 7;
  format_rc = 0; sd_ready=1; cap_ok = 1; dir_exists = 1; mkdir_rc = 0;
  delay_calls = 0; delay_release_at = -1;
  drain_probe = 0; drain_probe_ok = 1;
  record_calls = 0; gen_calls = 0;
  card.csd.capacity = 0; mock_hw = 1104;
  fmt_enabled = 0; begun_job = 0; mock_job = 0; begun_pdrv = 0; begun_calls = 0;
  mock_pdrv_ret = 0; trim_supported = 1; trim_fail = 0;
  memset(&mock_disk, 0, sizeof(mock_disk));
  fmt_au_captured = 0; fmt_onefat_captured = -1; fmt_cfg_calls = 0;
  eta_seen = 0; eta_value = 0;
  erase_seen_active = 0; mid_erase_state = -1; mid_eta_seen = 0; mid_eta_value = 0;
  drain_snapshot = 0; memset(&drain_snap, 0, sizeof(drain_snap));
  normal_refresh_calls = owner_refresh_calls = owner_cap_calls = 0;
  chillog_donebuf[0] = 0;
  now_us = 1000000; hook_inner = 0; inner_ok = -1;
  app_format_cancel(); /* drop any ARMED leftover so scenarios start IDLE/DONE/ERROR */
  /* Release test-side leases leaked by design (e.g. stuck-reader timeout):
   * exit is clamped at zero, so unconditional calls are safe. */
  for (int i = 0; i < 4; i++) app_format_reader_exit();
}

int main(void) {
  setvbuf(stdout, NULL, _IONBF, 0);
  int fails = 0;
#define CHECK(c,msg) do { if(!(c)){ puts("FAIL: " msg); fails++; } } while(0)

  /* 1. duplicate-confirm interleaving: exactly one format, one notification. */
  reset_all(); app_format_init();
  assert(app_format_request(&token, &generation));
  hook_inner = 1;
  { bool outer = app_format_confirm(token, generation);
    printf("interleave: inner=%d outer=%d notifications=%d formats=%d\n",
           inner_ok, outer, notifications, formats);
    CHECK(inner_ok == 1 && outer == 0, "second confirm refused");
    CHECK(notifications == 1, "single notification");
    CHECK(formats == 1, "exactly one format");
    CHECK(mid_eta_seen == 1, "first job estimates from its own throughput"); }

  /* 2. expired confirmation: confirm fails, re-arm succeeds, runs once. */
  reset_all(); app_format_init();
  assert(app_format_request(&token, &generation));
  now_us += CHILLOG_FORMAT_TOKEN_TTL_US + 1;
  { bool expired = app_format_confirm(token, generation);
    uint32_t t = 0, g = 0;
    bool rearm = app_format_request(&t, &g);
    printf("expired: confirm=%d rearm=%d busy=%d\n", expired, rearm, app_format_is_busy());
    CHECK(!expired && rearm, "expired rejected, re-arm allowed");
    CHECK(app_format_confirm(t, g), "fresh confirm runs");
    CHECK(formats == 1, "re-armed job formats once"); }

  /* 3. cancel / missing confirmation: never formats. */
  reset_all(); app_format_init();
  assert(app_format_request(&token, &generation));
  app_format_cancel();
  CHECK(!app_format_confirm(token, generation), "cancelled confirm refused");
  CHECK(formats == 0, "no format after cancel");
  CHECK(app_format_state() == CHILLOG_FORMAT_IDLE, "idle after cancel");

  /* 4. recording active at request, confirm, and execution. */
  reset_all(); app_format_init();
  record_trip_at = 0; /* always recording */
  CHECK(!app_format_request(&token, &generation), "request refused while recording");
  record_trip_at = -1;
  assert(app_format_request(&token, &generation));
  record_trip_at = 0;
  CHECK(!app_format_confirm(token, generation), "confirm refused while recording");
  CHECK(formats == 0, "no format on recording confirm");
  /* Trip on the worker's own check (call 1 was confirm-time): a recording
   * starting between confirm and execution is refused without formatting. */
  record_trip_at = -1;
  record_calls = 0;
  app_format_cancel(); /* drop the still-armed first attempt */
  assert(app_format_request(&token, &generation));
  record_trip_at = 3; /* request=1, confirm=2 pass, worker=3 trips */
  { bool ok = app_format_confirm(token, generation);
    CHECK(ok, "confirm accepted pre-recording");
    CHECK(formats == 0, "no format when recording starts before execution");
    CHECK(app_format_state() == CHILLOG_FORMAT_ERROR, "execution refusal errors"); }
  record_trip_at = -1;

  /* 5. stale generation: request at 7, card changes to 8. */
  reset_all(); app_format_init();
  assert(app_format_request(&token, &generation));
  gen_value = 8;
  CHECK(!app_format_confirm(token, generation), "stale confirm refused");
  CHECK(formats == 0, "no format on stale identity");

  /* 6/7. busy re-entry refused; held lease drains mid-format, then formats. */
  reset_all(); app_format_init();
  assert(app_format_request(&token, &generation));
  { uint32_t t2, g2;
    CHECK(!app_format_request(&t2, &g2), "second request refused while armed"); }
  assert(app_format_reader_enter()); /* chart holds a lease pre-confirm */
  drain_probe = 1;
  delay_release_at = 3; /* reader finishes mid-drain */
  assert(app_format_confirm(token, generation));
  CHECK(drain_probe_ok, "no competing request/confirm mid-drain");
  CHECK(formats == 1, "drained then formatted");
  CHECK(app_format_state() == CHILLOG_FORMAT_DONE, "done after drain");

  /* 8. stuck readers: timeout, no format, no unavailability marking. */
  reset_all(); app_format_init();
  assert(app_format_request(&token, &generation));
  assert(app_format_reader_enter());
  delay_release_at = -1;
  assert(app_format_confirm(token, generation));
  CHECK(formats == 0, "no format under stuck readers");
  CHECK(app_format_state() == CHILLOG_FORMAT_ERROR, "timeout errors");
  CHECK(unavailable_calls == 0, "timeout is not corruption");

  /* 9. formatter failure: error + unavailable fallback, catalog untouched. */
  reset_all(); app_format_init();
  assert(app_format_request(&token, &generation));
  assert(app_format_confirm(token, generation));
  /* need failing format: reset and redo with rc */
  reset_all(); app_format_init();
  format_rc = 1;
  assert(app_format_request(&token, &generation));
  assert(app_format_confirm(token, generation));
  CHECK(formats == 1, "formatter invoked");
  CHECK(app_format_state() == CHILLOG_FORMAT_ERROR, "failure errors");
  CHECK(unavailable_calls == 1, "fallback marked");
  CHECK(catalog_calls == 0, "no catalog refresh on failure");

  /* 10. verify failure (capacity + missing dir): error + fallback. */
  reset_all(); app_format_init();
  cap_ok = 0;
  assert(app_format_request(&token, &generation));
  assert(app_format_confirm(token, generation));
  CHECK(app_format_state() == CHILLOG_FORMAT_ERROR, "verify failure errors");
  CHECK(unavailable_calls == 1, "fallback marked");
  CHECK(catalog_calls == 0, "no catalog refresh on verify failure");
  reset_all(); app_format_init();
  dir_exists = 0; mkdir_rc = -1;
  assert(app_format_request(&token, &generation));
  assert(app_format_confirm(token, generation));
  CHECK(app_format_state() == CHILLOG_FORMAT_ERROR, "mkdir failure errors");
  CHECK(unavailable_calls == 1, "fallback marked");

  /* 11. success path refreshes catalog, reports FAT32. */
  reset_all(); app_format_init();
  assert(app_format_request(&token, &generation));
  assert(app_format_confirm(token, generation));
  CHECK(app_format_state() == CHILLOG_FORMAT_DONE, "done on success");
  CHECK(catalog_calls == 1, "catalog refreshed");
  CHECK(unavailable_calls == 0, "no fallback on success");

  /* Terminal progress is frozen, and finalization stays BUSY under the UI
   * lock. A failed UI commit/lock must never report format success. */
  { chillog_format_progress_t p,q;assert(app_format_progress_copy(&p));
    CHECK(p.job_id>0 && p.elapsed_us==180000000,"real job + elapsed duration");
    now_us+=20000000;assert(app_format_progress_copy(&q));
    CHECK(q.elapsed_us==p.elapsed_us,"terminal elapsed freezes"); }
  reset_all();auto_poll=0;
  assert(app_format_request(&token,&generation));assert(app_format_confirm(token,generation));
  CHECK(app_format_state()==CHILLOG_FORMAT_BUSY && catalog_calls==0,"worker completion stays BUSY until UI poll");
  CHECK(!app_format_reader_enter(),"new readers blocked while UI pending");
  xTaskNotifyGive((void *)1);CHECK(formats==1,"replayed notification cannot reformat UI-pending job");
  ui_locked=1;app_format_poll_ui();ui_locked=0;
  CHECK(app_format_state()==CHILLOG_FORMAT_DONE && catalog_calls==1,"UI poll completes exactly once");
  ui_locked=1;app_format_poll_ui();ui_locked=0;
  CHECK(catalog_calls==1,"duplicate UI poll harmless");
  reset_all();ui_ok=0;
  assert(app_format_request(&token,&generation));assert(app_format_confirm(token,generation));
  CHECK(app_format_state()==CHILLOG_FORMAT_ERROR && catalog_calls==1,"UI failure reported truthfully");
  CHECK(!ui_locked,"UI lock always released");
  reset_all();sd_ready=0;
  CHECK(!app_format_request(&token,&generation) && formats==0,"absent card never formats");

  /* 12. allocation-unit policy: pure size mapping, small cards unchanged. */
  CHECK(chillog_format_alloc_unit_for_sectors(0) == 0, "empty volume keeps default");
  CHECK(chillog_format_alloc_unit_for_sectors(1000000) == 0, "small card keeps default");
  CHECK(chillog_format_alloc_unit_for_sectors(33554431) == 0, "below 16 GiB keeps default");
  CHECK(chillog_format_alloc_unit_for_sectors(33554432) == 32768, "16 GiB boundary selects 32 KiB");
  CHECK(chillog_format_alloc_unit_for_sectors(60122064) == 32768, "32 GB card selects 32 KiB");

  /* 13. large-card job: sized AU, two FATs kept, observation fenced,
   * job-bound measured fields published, current-job throughput ETA. */
  reset_all(); app_format_init();
  card.csd.capacity = 60122064;
  assert(app_format_request(&token, &generation));
  assert(app_format_confirm(token, generation));
  CHECK(fmt_cfg_calls == 1, "explicit format_cfg path used");
  CHECK(fmt_au_captured == 32768, "32 KiB clusters for 32 GB card");
  CHECK(fmt_onefat_captured == 0, "two FATs kept");
  CHECK(begun_pdrv == 0, "observation bound to drive 0");
  CHECK(!fmt_enabled, "observation fenced after format");
  CHECK(app_format_state() == CHILLOG_FORMAT_DONE, "done on success");
  { chillog_format_progress_t p; assert(app_format_progress_copy(&p));
    CHECK(p.card_sectors == 60122064, "card size published");
    CHECK(p.planned_sectors == 15329, "planned total from formatter layout");
    CHECK(p.written_sectors == 15329, "measured writes published");
    CHECK(p.erase_state == FF_SDMMC_ERASE_DONE_OK, "erase done-ok observed");
    CHECK(p.trim_sectors == 60122064 && p.trim_ms == 120000, "discard scope/timing published");
    CHECK(p.worker_hw == 1104, "worker margin published");
    CHECK(!p.eta_valid, "terminal result carries no ETA"); }
  CHECK(erase_seen_active == 1, "erase entry observed mid-format");
  CHECK(mid_erase_state == FF_SDMMC_ERASE_DONE_OK, "erase exited before construction");
  CHECK(mid_eta_seen == 1 && mid_eta_value == 30003914, "ETA from current-job throughput");
  /* Known-value capture of the completion diagnostic: exact field order and
   * values for this deterministic timeline (confirm at 1.000000 s, 120 s
   * erase, plan at 121 s, 30 s + 30 s construction). */
  { chillog_format_progress_t p; assert(app_format_progress_copy(&p));
    char want[256];
    snprintf(want, sizeof want,
      "Format done: job=%u au=32768B total=180.0s erase=120000ms(state 2) "
      "write=60.0s written=15329/15329 worker_hw=1104B", p.job_id);
    CHECK(!strcmp(chillog_donebuf, want), "known-value completion message verifies field order"); }

  /* 14. small-card job: default units, identical path to before. */
  reset_all(); app_format_init();
  card.csd.capacity = 1000000;
  assert(app_format_request(&token, &generation));
  assert(app_format_confirm(token, generation));
  CHECK(fmt_cfg_calls == 1, "explicit format_cfg path used");
  CHECK(fmt_au_captured == 0, "small card keeps default units");
  CHECK(app_format_state() == CHILLOG_FORMAT_DONE, "done on success");

  /* 15. WF25b: a new job snapshotted while readers drain must publish
   * zero inherited writes (job A completes with its writes tagged; job B's
   * drain snapshot must not report them). */
  reset_all(); app_format_init();
  card.csd.capacity = 60122064;
  assert(app_format_request(&token, &generation));
  assert(app_format_confirm(token, generation)); /* job A DONE, writes tagged */
  CHECK(app_format_state() == CHILLOG_FORMAT_DONE, "job A done");
  assert(app_format_reader_enter()); /* reader held across job B confirm */
  assert(app_format_request(&token, &generation));
  memset(&drain_snap, 0, sizeof(drain_snap));
  drain_snapshot = 1; delay_release_at = 1;
  assert(app_format_confirm(token, generation)); /* drains, then formats */
  CHECK(drain_snap.state == CHILLOG_FORMAT_BUSY, "drain snapshot is the new BUSY job");
  CHECK(drain_snap.written_sectors == 0, "no inherited writes during drain");
  CHECK(drain_snap.planned_sectors == 0, "no inherited plan during drain");
  CHECK(drain_snap.erase_state == FF_SDMMC_ERASE_NONE, "no inherited erase during drain");
  CHECK(app_format_state() == CHILLOG_FORMAT_DONE, "job B done after drain");

  /* 16. WF25b: unsupported TRIM (declined discard, never observed) still
   * completes: no erase is ever claimed, construction fraction + ETA work. */
  reset_all(); app_format_init();
  trim_supported = 0;
  card.csd.capacity = 60122064;
  assert(app_format_request(&token, &generation));
  assert(app_format_confirm(token, generation));
  CHECK(app_format_state() == CHILLOG_FORMAT_DONE, "done without discard");
  CHECK(erase_seen_active == 0, "no erase entry without TRIM");
  CHECK(mid_erase_state == FF_SDMMC_ERASE_NONE, "construction without erase claim");
  CHECK(mid_eta_seen == 1, "construction ETA without erase");
  { chillog_format_progress_t p; assert(app_format_progress_copy(&p));
    CHECK(p.erase_state == FF_SDMMC_ERASE_NONE, "terminal erase stays none");
    CHECK(p.trim_sectors == 0 && p.trim_ms == 0, "no discard scope without TRIM");
    CHECK(p.planned_sectors == 15329 && p.written_sectors == 15329, "plan still published"); }

  /* 17. WF25b: failed discard is recorded truthfully and does not fail the
   * job (the formatter ignores TRIM errors and constructs anyway). */
  reset_all(); app_format_init();
  trim_fail = 1;
  card.csd.capacity = 60122064;
  assert(app_format_request(&token, &generation));
  assert(app_format_confirm(token, generation));
  CHECK(app_format_state() == CHILLOG_FORMAT_DONE, "done despite failed discard");
  CHECK(mid_erase_state == FF_SDMMC_ERASE_DONE_FAIL, "failed erase visible mid-job");
  { chillog_format_progress_t p; assert(app_format_progress_copy(&p));
    CHECK(p.erase_state == FF_SDMMC_ERASE_DONE_FAIL, "failed erase published");
    CHECK(p.trim_ms == 1000, "failed discard timing published"); }

  /* 18. WF25b: unregistered drive refuses before any format or observation. */
  reset_all(); app_format_init();
  mock_pdrv_ret = 0xff;
  card.csd.capacity = 60122064;
  assert(app_format_request(&token, &generation));
  assert(app_format_confirm(token, generation));
  CHECK(fmt_cfg_calls == 0, "no format without drive binding");
  CHECK(begun_calls == 0, "no observation without drive binding");
  CHECK(app_format_state() == CHILLOG_FORMAT_ERROR, "refusal errors");

  /* 19. WF26R1: confirmation tokens are unpredictable (hardware RNG on
   * target, never zero) — not a guessable incrementing sequence. */
  reset_all(); app_format_init();
  uint32_t tok_a = 0, tok_b = 0, gen_a = 0;
  assert(app_format_request(&tok_a, &gen_a));
  app_format_cancel();
  assert(app_format_request(&tok_b, &gen_a));
  CHECK(tok_a != 0 && tok_b != 0, "tokens nonzero");
  CHECK(tok_a != tok_b, "consecutive tokens differ");
  app_format_cancel();
  force_random_zero = 1;
  assert(app_format_request(&tok_a, &gen_a));
  CHECK(tok_a != 0, "zero RNG still yields a nonzero token");
  app_format_cancel();

  /* 20. WF27 F2: post-format verification/cache commit uses the narrow
   * owner route while the public lifecycle stays BUSY; normal refresh
   * never runs live SD queries under BUSY. */
  reset_all(); app_format_init();
  card.csd.capacity = 60122064;
  assert(app_format_request(&token, &generation));
  assert(app_format_confirm(token, generation));
  CHECK(app_format_state() == CHILLOG_FORMAT_DONE, "done on success");
  CHECK(owner_refresh_calls == 1, "owner cache commit ran once");
  CHECK(owner_cap_calls == 2, "owner verify + finish capacity");
  CHECK(normal_refresh_calls == 0, "no normal live refresh under BUSY");
  CHECK(catalog_calls == 1, "UI commit still completes the lifecycle");

  /* 21. WF27 F2: no format during an admitted operation; safe refusal after
   * the reservation, then recovery. A held reader (admitted op) forces the
   * drain timeout: no format, ERROR (never an early Done), lifecycle stays
   * reusable; after release the same job formats and completes. */
  reset_all(); app_format_init();
  card.csd.capacity = 60122064;
  assert(app_format_reader_enter()); /* admitted op holds the volume */
  assert(app_format_request(&token, &generation));
  assert(app_format_confirm(token, generation)); /* drains, then refuses */
  CHECK(formats == 0, "no format during admitted operation");
  CHECK(app_format_state() == CHILLOG_FORMAT_ERROR, "timeout errors, never Done");
  CHECK(catalog_calls == 0, "no UI commit on refused job");
  CHECK(owner_refresh_calls == 0, "no owner verification on refused job");
  CHECK(owner_cap_calls == 0, "no owner capacity on refused job");
  app_format_reader_exit(); /* admitted op completes */
  assert(app_format_request(&token, &generation));
  assert(app_format_confirm(token, generation));
  CHECK(formats == 1, "format proceeds after release");
  CHECK(app_format_state() == CHILLOG_FORMAT_DONE, "recovery completes");
  CHECK(owner_refresh_calls == 1, "owner commit on the admitted job");
  CHECK(normal_refresh_calls == 0, "still no normal live refresh under BUSY");

  fails += g_fails;
  if (!fails) puts("ALL WF24/WF25 FORMAT-TARGET GATES PASS.");
  return fails ? 1 : 0;
}
'''
with tempfile.TemporaryDirectory(prefix='chillog-format-target-') as d:
    out = Path(d)
    for name, text in headers.items():
        q = out / name
        q.parent.mkdir(parents=True, exist_ok=True)
        q.write_text(text)
    (out / 'probe.c').write_text(probe)
    subprocess.run(['gcc', '-std=c11', '-Wall', '-Wextra', '-Wno-unused-variable',
                    '-Werror=format',
                    '-I' + str(out), '-I' + str(root / 'main'),
                    str(root / 'main/app_format.c'), str(root / 'main/storage_logic.c'), str(out / 'probe.c'),
                    '-Wl,--wrap=stat', '-Wl,--wrap=mkdir',
                    '-o', str(out / 'probe')], check=True)
    raise SystemExit(subprocess.run([str(out / 'probe')]).returncode)
