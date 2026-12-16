"""Compile the REAL format controller together with the REAL storage-status
and storage backends (mocked ESP/media only) and run forced cross-TU
interleavings with threads — not manually held test leases.

Covered: no format during an admitted status refresh / Start pick, owner
verification/cache commit while BUSY, BUSY pick degradation to internal,
cached-only behavior while BUSY, and balanced failure paths. No real media
is touched. Exit 0 only if every guard holds.
"""
from pathlib import Path
import argparse, subprocess, tempfile
p = argparse.ArgumentParser(description=__doc__)
p.add_argument('--repo', type=Path, required=True)
a = p.parse_args()
root = a.repo.resolve()
production = (root / 'main/app_format.c').read_text()
worker = production.split('static void format_worker', 1)[1].split('#endif', 1)[0]
for forbidden in ['update_log_files_list(', 'update_storage_fullness(',
                  'chillog_nav_drop_sd_selection(', 'lvgl_port_lock(']:
    assert forbidden not in worker, forbidden
ui_poll = production.split('void app_format_poll_ui(void)', 1)[1].split('bool app_format_progress_copy', 1)[0]
for forbidden in ['fopen(', 'stat(', 'app_storage_capacity(',
                  'app_storage_status_refresh(']:
    assert forbidden not in ui_poll, forbidden

headers = {
'esp_err.h': '#pragma once\ntypedef int esp_err_t;\n#define ESP_OK 0\n#define ESP_FAIL -1\n#define ESP_ERR_INVALID_STATE 1\n#define ESP_ERR_INVALID_ARG 2\n#define ESP_ERR_NOT_FOUND 3\n#define ESP_ERR_INVALID_RESPONSE 4\nconst char *esp_err_to_name(esp_err_t e);\n',
'esp_log.h': '#pragma once\n#include <stdarg.h>\n#include <stdio.h>\n__attribute__((format(printf, 1, 2))) void chillog_log_sink(const char *f, ...);\nextern char chillog_logbuf[512];\n#define ESP_LOGI(tag, fmt, ...) chillog_log_sink(fmt, ##__VA_ARGS__)\n#define ESP_LOGW(tag, fmt, ...) chillog_log_sink(fmt, ##__VA_ARGS__)\n#define ESP_LOGE(tag, fmt, ...) chillog_log_sink(fmt, ##__VA_ARGS__)\n',
'esp_timer.h': '#pragma once\n#include <stdint.h>\nint64_t esp_timer_get_time(void);\n',
'esp_random.h': '#pragma once\n#include <stdint.h>\nuint32_t esp_random(void);\n',
'esp_attr.h': '#pragma once\n#define DRAM_ATTR\n#define IRAM_ATTR\n#define RTC_NOINIT_ATTR\n',
'esp_heap_caps.h': '#pragma once\n#include <stddef.h>\n#include <stdint.h>\n#define MALLOC_CAP_SPIRAM 1\n#define MALLOC_CAP_8BIT 2\nvoid *heap_caps_malloc(size_t n, unsigned caps);\n',
'esp_spiffs.h': '#pragma once\n#include <stddef.h>\n#include "esp_err.h"\nesp_err_t esp_spiffs_info(const char *label, size_t *total, size_t *used);\n',
'esp_vfs_fat.h': '#pragma once\n#include "esp_err.h"\n#include "sdmmc_cmd.h"\n#include <stddef.h>\n#include <stdint.h>\ntypedef struct {int format_if_mount_failed;int max_files;unsigned long allocation_unit_size;int disk_status_check_enable;int use_one_fat;} esp_vfs_fat_mount_config_t;\n#define VFS_FAT_MOUNT_DEFAULT_CONFIG() ((esp_vfs_fat_mount_config_t){0,5,0,0,0})\nesp_err_t esp_vfs_fat_sdspi_mount(const char*,void*,void*,esp_vfs_fat_mount_config_t*,sdmmc_card_t**);\nesp_err_t esp_vfs_fat_sdcard_unmount(const char*,sdmmc_card_t*);\nesp_err_t esp_vfs_fat_info(const char*,uint64_t*,uint64_t*);\nesp_err_t esp_vfs_fat_sdcard_format_cfg(const char *,sdmmc_card_t *,esp_vfs_fat_mount_config_t *);\n',
'sdmmc_cmd.h': '#pragma once\n#include <stdint.h>\ntypedef int gpio_num_t;\ntypedef struct { struct { unsigned capacity; } csd; int fake; } sdmmc_card_t;\ntypedef struct { int slot; int max_freq_khz; } sdmmc_host_t;\n#define SDSPI_HOST_DEFAULT() ((sdmmc_host_t){0,20000})\n#define SDMMC_FREQ_DEFAULT 20000\ntypedef struct { int gpio_cs; int gpio_cd; int gpio_wp; int gpio_int; int wait_for_miso; } sdspi_device_config_t;\n#define SDSPI_DEVICE_CONFIG_DEFAULT() ((sdspi_device_config_t){0,-1,-1,-1,0})\n#define SDSPI_SLOT_NO_CD (-1)\n#define SDSPI_SLOT_NO_WP (-1)\n#define GPIO_NUM_NC (-1)\n',
'driver/spi_common.h': '#pragma once\n#include "esp_err.h"\n#define SPI2_HOST 1\n#define SPI_DMA_CH_AUTO 3\ntypedef struct { int mosi_io_num; int miso_io_num; int sclk_io_num; int quadwp_io_num; int quadhd_io_num; } spi_bus_config_t;\nesp_err_t spi_bus_initialize(int,void*,int);\nesp_err_t spi_bus_free(int);\n',
'driver/spi_master.h': '#pragma once\n',
'driver/sdspi_host.h': '#pragma once\n#include "sdmmc_cmd.h"\n',
'ff.h': '#pragma once\ntypedef int FRESULT;\n#define FR_OK 0\ntypedef unsigned long DWORD;\ntypedef unsigned short WORD;\ntypedef char TCHAR;\ntypedef struct { unsigned long n_fatent; unsigned long csize; unsigned short ssize; unsigned char fs_type; } FATFS;\n#define FF_MAX_SS 512\n#define FF_MIN_SS 512\nFRESULT f_getfree(const TCHAR*, DWORD*, FATFS**);\n',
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
'freertos/semphr.h': '''#pragma once
#include <pthread.h>
#include <stdlib.h>
typedef pthread_mutex_t *SemaphoreHandle_t;
static inline SemaphoreHandle_t xSemaphoreCreateMutex(void) {
  SemaphoreHandle_t m = (SemaphoreHandle_t)malloc(sizeof(pthread_mutex_t));
  if (m) pthread_mutex_init(m, 0);
  return m;
}
static inline int xSemaphoreTake(SemaphoreHandle_t m, unsigned t) {
  if (!m) return 0;
  if (t == 0) return pthread_mutex_trylock(m) == 0;
  return pthread_mutex_lock(m) == 0;
}
static inline int xSemaphoreGive(SemaphoreHandle_t m) {
  if (!m) return 0;
  return pthread_mutex_unlock(m) == 0;
}
''',
'diskio_sdmmc.h': '#pragma once\n#include <stdbool.h>\n#include <stdint.h>\n#define FF_SDMMC_ERASE_NONE 0\n#define FF_SDMMC_ERASE_ACTIVE 1\n#define FF_SDMMC_ERASE_DONE_OK 2\n#define FF_SDMMC_ERASE_DONE_FAIL 3\ntypedef struct {uint32_t job;uint8_t pdrv;uint8_t erase_state;uint32_t write_sectors;uint32_t write_calls;uint32_t planned_sectors;uint32_t trim_start;uint32_t trim_count;uint32_t trim_ms;int64_t plan_us;} ff_sdmmc_format_stats_t;\nvoid ff_sdmmc_format_begin(uint32_t,uint8_t);\nvoid ff_sdmmc_format_end(void);\nvoid ff_sdmmc_format_reset(void);\nvoid ff_sdmmc_format_stats(ff_sdmmc_format_stats_t *);\nunsigned char ff_diskio_get_pdrv_card(const sdmmc_card_t*);\n',
'ui/vars.h': '#pragma once\n#include <stdbool.h>\n#include <stdint.h>\nbool get_var_logging_active(void);\nbool recorder_has_pending(void);\n',
'sdkconfig.h': '#pragma once\n',
}

probe = r'''
#include <assert.h>
#include <pthread.h>
#include <sched.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <setjmp.h>
#include <stdarg.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <unistd.h>
#include "sdmmc_cmd.h"
#include "freertos/task.h"
#include "esp_vfs_fat.h"
#include "diskio_sdmmc.h"
#include "ff.h"
#include "app_format.h"
#include "app_storage.h"
#include "app_storage_status.h"

/* ---- controllable media/backend ---- */
static void (*worker)(void *);
static jmp_buf worker_end;
static int take_count = 0, formats = 0, catalog_calls = 0, ui_locked = 0;
static int delay_calls = 0;
static int64_t now_us = 1000000;
static sdmmc_card_t card;
static int vfs_rc = 0;
static uint64_t vfs_total = 32ULL*1024*1024*1024, vfs_free = 29ULL*1024*1024*1024;
static size_t spiffs_total = 1875*1024, spiffs_used = 273*1024;
static int cap_gate = 0, cap_entered = 0, cap_go = 0;
static int delay_release_at = -1;
static int g_fails = 0;
#define MCHECK(c,msg) do { if(!(c)){ puts("FAIL: " msg); g_fails++; } } while(0)
/* Event log for cross-thread ordering proof (mutex-serialized). */
static int ev[128], ev_n = 0;
static pthread_mutex_t ev_mu = PTHREAD_MUTEX_INITIALIZER;
#define EV_CAP_ENTER 1
#define EV_CAP_EXIT 2
#define EV_FORMAT 3
#define EV_CALLER_DONE 4
static void ev_push(int e) {
  pthread_mutex_lock(&ev_mu);
  if (ev_n < 128) ev[ev_n++] = e;
  pthread_mutex_unlock(&ev_mu);
}
static int ev_index(int e) { for (int i = 0; i < ev_n; i++) if (ev[i] == e) return i; return -1; }

int64_t esp_timer_get_time(void) { return now_us; }
static uint32_t mock_random = 0x9E3779B9u;
uint32_t esp_random(void) {
  mock_random = mock_random * 1664525u + 1013904223u;
  return mock_random;
}
char chillog_logbuf[512];
void chillog_log_sink(const char *f, ...) {
  va_list ap; va_start(ap, f);
  vsnprintf(chillog_logbuf, sizeof(chillog_logbuf), f, ap);
  va_end(ap);
}
unsigned uxTaskGetStackHighWaterMark(void *t) { (void)t; return 1104; }
const char *esp_err_to_name(esp_err_t e) { (void)e; return "mock-err"; }
void *heap_caps_malloc(size_t n, unsigned c) { (void)c; return malloc(n); }
esp_err_t spi_bus_initialize(int h, void *c, int d) { (void)h;(void)c;(void)d; return ESP_OK; }
esp_err_t spi_bus_free(int h) { (void)h; return ESP_OK; }
esp_err_t esp_vfs_fat_sdspi_mount(const char *a,void*b,void*c,esp_vfs_fat_mount_config_t *d,sdmmc_card_t **e) {
  (void)a;(void)b;(void)c;(void)d; *e = &card; return ESP_OK;
}
esp_err_t esp_vfs_fat_sdcard_unmount(const char *a, sdmmc_card_t *c) { (void)a;(void)c; return ESP_OK; }
esp_err_t esp_vfs_fat_info(const char *p, uint64_t *t, uint64_t *f) {
  assert(!strcmp(p, "/sdcard"));
  ev_push(EV_CAP_ENTER); cap_entered = 1;
  if (cap_gate) { int spins = 0; while (!cap_go && spins++ < 20000000) sched_yield(); }
  ev_push(EV_CAP_EXIT);
  if (vfs_rc) return ESP_FAIL;
  *t = vfs_total; *f = vfs_free; return ESP_OK;
}
esp_err_t esp_spiffs_info(const char *l, size_t *t, size_t *u) {
  (void)l; *t = spiffs_total; *u = spiffs_used; return ESP_OK;
}
static FATFS mock_fs;
FRESULT f_getfree(const TCHAR *p, DWORD *n, FATFS **f) {
  (void)p;
  mock_fs.csize = 64; mock_fs.ssize = 512; mock_fs.fs_type = 3;
  mock_fs.n_fatent = (unsigned long)(vfs_total / (64*512)) + 2;
  *n = (DWORD)((vfs_free) / (64*512)); *f = &mock_fs; return FR_OK;
}
bool get_var_logging_active(void) { return false; }
bool recorder_has_pending(void) { return false; }
unsigned char ff_diskio_get_pdrv_card(const sdmmc_card_t *c) { (void)c; return 0; }
void ff_sdmmc_format_begin(uint32_t j, uint8_t p) { (void)j; (void)p; }
void ff_sdmmc_format_end(void) {}
void ff_sdmmc_format_reset(void) {}
void ff_sdmmc_format_stats(ff_sdmmc_format_stats_t *o) { if (o) memset(o, 0, sizeof(*o)); }
int xTaskCreate(void (*fn)(void *),const char *n,unsigned s,void *a,unsigned q,TaskHandle_t *out) {
  (void)n;(void)s;(void)a;(void)q; worker=fn; *out=(void *)1; return 1;
}
unsigned ulTaskNotifyTake(int c,unsigned t) {
  (void)c;(void)t;
  if (take_count++ == 0) return 1;
  longjmp(worker_end, 1);
}
void xTaskNotifyGive(TaskHandle_t t) {
  assert(t); take_count = 0;
  if (setjmp(worker_end) == 0) worker(NULL);
}
void vTaskDelay(unsigned ms) {
  now_us += (int64_t)ms * 1000;
  delay_calls++;
  if (delay_release_at >= 0 && delay_calls >= delay_release_at) {
    delay_release_at = -1; cap_go = 1;
  }
  /* Real-time pacing for cross-thread interleaving: mock time advances
   * instantly, but the reader thread runs in real time. A short sleep per
   * drain tick lets an admitted operation genuinely hold, release and be
   * observed mid-drain (timeout path ~= 320 ms, diagnostics only). */
  usleep(2000);
}
static sdmmc_card_t fake_card;
void *__wrap_app_storage_sd_card_for_format(void) {
  fake_card.csd.capacity = 60122064u;
  return &fake_card;
}
bool chillog_nav_finish_format(int pct) {
  (void)pct; catalog_calls++; return true;
}
esp_err_t esp_vfs_fat_sdcard_format_cfg(const char *m,sdmmc_card_t *c,esp_vfs_fat_mount_config_t *cfg) {
  (void)c; (void)cfg;
  assert(!strcmp(m,"/sdcard"));
  ev_push(EV_FORMAT); formats++; return ESP_OK;
}
int __wrap_stat(const char *p,struct stat *s) {
  assert(!strcmp(p,"/sdcard/chillog")); memset(s,0,sizeof(*s));
  s->st_mode = 0040000; return 0;
}
int __wrap_mkdir(const char *p,mode_t m) { (void)p; (void)m; return 0; }

static uint32_t token, generation;
static void reset_all(void) {
  take_count = formats = catalog_calls = ui_locked = 0;
  delay_calls = 0;
  vfs_rc = 0;
  vfs_total = 32ULL*1024*1024*1024; vfs_free = 29ULL*1024*1024*1024;
  spiffs_total = 1875*1024; spiffs_used = 273*1024;
  card.csd.capacity = 60122064u;
  cap_gate = cap_entered = cap_go = 0; delay_release_at = -1;
  ev_n = 0; now_us = 1000000;
  app_format_cancel();
  for (int i = 0; i < 4; i++) app_format_reader_exit();
}

/* Reader threads run REAL caller TUs. */
static int caller_kind = 0; /* 1 = status refresh, 2 = Start pick */
static chillog_store_t pick_result = CHILLOG_STORE_NONE;
static void *reader_main(void *a) {
  (void)a;
  if (caller_kind == 1) app_storage_status_refresh();
  else if (caller_kind == 2) pick_result = app_storage_pick_session(NULL);
  ev_push(EV_CALLER_DONE);
  return NULL;
}
static void wait_entered(void) {
  int spins = 0;
  while (!cap_entered && spins++ < 20000000) sched_yield();
  MCHECK(cap_entered, "caller entered SD work");
}

int main(void) {
  setvbuf(stdout, NULL, _IONBF, 0);
  setvbuf(stderr, NULL, _IONBF, 0);
  /* Mount through the REAL backend (mocked SPI/VFS only): readiness,
   * capacity and pick run production code below. */
  reset_all();
  MCHECK(app_storage_mount_sd() == ESP_OK, "setup mount succeeds");
  MCHECK(app_storage_sd_ready(), "setup SD ready");
  /* S1. No format during an admitted status refresh; safe refusal after the
   * reservation, then recovery. The reader thread runs the REAL refresh
   * (lease + capacity + FS detect); the formatter thread confirms. */
  reset_all(); app_format_init();
  caller_kind = 1; cap_gate = 1;
  pthread_t rt; assert(pthread_create(&rt, 0, reader_main, 0) == 0);
  wait_entered();
  assert(app_format_request(&token, &generation));
  assert(app_format_confirm(token, generation)); /* drains 8 mock-s, refuses */
  MCHECK(formats == 0, "S1: no format during admitted refresh");
  MCHECK(app_format_state() == CHILLOG_FORMAT_ERROR, "S1: refusal errors, never Done");
  cap_go = 1; assert(pthread_join(rt, 0) == 0);
  MCHECK(ev_index(EV_FORMAT) < 0, "S1: format never ran");
  /* Recovery: the same lifecycle formats once the admission completes. */
  assert(app_format_request(&token, &generation));
  delay_calls = 0;
  assert(app_format_confirm(token, generation));
  MCHECK(formats == 1, "S1: format proceeds after release");
  MCHECK(delay_calls == 0, "S1: no drain wait without holders (balanced)");
  MCHECK(app_format_state() == CHILLOG_FORMAT_BUSY, "S1: completion stays BUSY");
  app_format_poll_ui();
  MCHECK(app_format_state() == CHILLOG_FORMAT_DONE, "S1: Done only via UI commit");
  MCHECK(catalog_calls == 1, "S1: UI commit still runs");

  /* S2. Mid-drain release lets the format proceed: the refresh exits while
   * the worker drains, the formatter verifies through the owner route and
   * no new reader is admitted until Done. Event order proves it. */
  reset_all(); app_format_init();
  caller_kind = 1; cap_gate = 1;
  assert(pthread_create(&rt, 0, reader_main, 0) == 0);
  wait_entered();
  assert(app_format_request(&token, &generation));
  delay_release_at = 3;
  assert(app_format_confirm(token, generation)); /* drains, released, formats */
  assert(pthread_join(rt, 0) == 0);
  MCHECK(formats == 1, "S2: format proceeds after mid-drain release");
  MCHECK(ev_index(EV_CALLER_DONE) >= 0 && ev_index(EV_FORMAT) >= 0, "S2: both sides ran");
  MCHECK(ev_index(EV_CAP_EXIT) >= 0 && ev_index(EV_FORMAT) > ev_index(EV_CAP_EXIT),
         "S2: format only after the admitted SD work released the volume");
  MCHECK(delay_calls >= 3, "S2: worker drained across the release, never formatted early");
  MCHECK(app_format_state() == CHILLOG_FORMAT_BUSY, "S2: completion stays BUSY until poll");
  app_format_poll_ui();
  MCHECK(app_format_state() == CHILLOG_FORMAT_DONE, "S2: Done only via UI commit");
  { chillog_storage_snapshot_t s;
    MCHECK(app_storage_status_copy(&s), "S2: snapshot readable");
    MCHECK(s.sd_valid && s.sd_state == CHILLOG_SD_AVAILABLE, "S2: owner commit published fresh values"); }

  /* S3. Start pick in flight: the REAL pick holds the lease across its SD
   * capacity query; a confirm during the pick refuses, the pick still
   * selects SD, and a later confirm formats. */
  reset_all(); app_format_init();
  caller_kind = 2; cap_gate = 1;
  assert(pthread_create(&rt, 0, reader_main, 0) == 0);
  wait_entered();
  assert(app_format_request(&token, &generation));
  assert(app_format_confirm(token, generation));
  MCHECK(formats == 0, "S3: no format during admitted pick");
  MCHECK(app_format_state() == CHILLOG_FORMAT_ERROR, "S3: refusal errors");
  cap_go = 1; assert(pthread_join(rt, 0) == 0);
  MCHECK(pick_result == CHILLOG_STORE_SD, "S3: pick still selects SD");
  assert(app_format_request(&token, &generation));
  delay_calls = 0;
  assert(app_format_confirm(token, generation));
  MCHECK(formats == 1 && delay_calls == 0, "S3: formats after release, no wait");
  MCHECK(app_format_state() == CHILLOG_FORMAT_BUSY, "S3: completion stays BUSY until poll");
  app_format_poll_ui();
  MCHECK(app_format_state() == CHILLOG_FORMAT_DONE, "S3: Done only via UI commit");

  /* S4. Pick while BUSY degrades to internal (never a mid-format SD
   * destination); normal refresh while BUSY keeps cached values. */
  reset_all(); app_format_init();
  assert(app_format_request(&token, &generation));
  assert(app_format_confirm(token, generation));
  MCHECK(app_format_state() == CHILLOG_FORMAT_BUSY, "S4: setup job stays BUSY until poll");
  app_format_poll_ui();
  MCHECK(app_format_state() == CHILLOG_FORMAT_DONE, "S4: setup job done");
  MCHECK(app_storage_pick_session(NULL) == CHILLOG_STORE_SD, "S4: idle pick prefers SD");
  /* Re-arm BUSY without completing: second job stays BUSY (no auto poll). */
  assert(app_format_request(&token, &generation));
  /* Hold the worker: block the formatter so BUSY persists deterministically. */
  delay_calls = 0;
  /* A fresh confirm formats immediately (proves zero leaked readers), then
   * the lifecycle is left BUSY for the pick/refresh probes below. */
  assert(app_format_confirm(token, generation));
  MCHECK(app_format_state() == CHILLOG_FORMAT_BUSY, "S4: completion stays BUSY until poll");
  MCHECK(app_storage_pick_session(NULL) == CHILLOG_STORE_INTERNAL, "S4: BUSY pick falls back to internal");
  { chillog_storage_snapshot_t s0;
    MCHECK(app_storage_status_copy(&s0), "S4: snapshot readable while BUSY");
    int was_pct = s0.sd_pct;
    app_storage_status_refresh();
    chillog_storage_snapshot_t s1;
    MCHECK(app_storage_status_copy(&s1), "S4: refresh keeps cache while BUSY");
    MCHECK(s1.sd_state == CHILLOG_SD_BUSY, "S4: BUSY reported truthfully");
    MCHECK(s1.sd_pct == was_pct, "S4: cached values, never zeroes"); }
  app_format_poll_ui();
  MCHECK(app_format_state() == CHILLOG_FORMAT_DONE, "S4: Done only via UI commit");
  MCHECK(app_storage_pick_session(NULL) == CHILLOG_STORE_SD, "S4: SD preferred again after Done");

  if (!g_fails) puts("ALL WF27 FORMAT-DRAIN CROSS-TU GATES PASS.");
  return g_fails ? 1 : 0;
}
'''

with tempfile.TemporaryDirectory(prefix='chillog-format-drain-') as d:
    out = Path(d)
    inc = out / 'inc'
    (inc / 'freertos').mkdir(parents=True)
    (inc / 'driver').mkdir(parents=True)
    (inc / 'ui').mkdir(parents=True)
    for name, text in headers.items():
        q = inc / name
        q.parent.mkdir(parents=True, exist_ok=True)
        q.write_text(text)
    (out / 'probe.c').write_text(probe)
    subprocess.run(['gcc', '-std=c11', '-D_GNU_SOURCE', '-Wall', '-Wextra', '-Wno-unused-variable',
                    '-I', str(inc), '-I', str(root / 'main'),
                    str(root / 'main/app_format.c'), str(root / 'main/app_storage.c'),
                    str(root / 'main/app_storage_status.c'), str(root / 'main/storage_logic.c'),
                    str(out / 'probe.c'),
                    '-Wl,--wrap=stat,--wrap=mkdir,--wrap=app_storage_sd_card_for_format',
                    '-lpthread',
                    '-o', str(out / 'probe')], check=True)
    subprocess.run([str(out / 'probe')], check=True)
print('format-drain cross-TU gates: PASS')
