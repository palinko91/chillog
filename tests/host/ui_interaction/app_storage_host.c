/* WF18 host stub for the ESP storage backend (main/app_storage.c is never
 * compiled on host: it needs the SD/MMC, SPI and FATFS drivers). Fixture
 * behavior is fully test-controlled; defaults mirror "internal flash only,
 * ample free space", i.e. every pre-SD-device expectation keeps passing.
 * Disposable /tmp fixtures only. No target, no recordings.
 *
 * Internal capacity goes through the shared esp_spiffs_info stub (fixed
 * 1875/275 KiB geometry, like every pre-SD test); the internal *directory*
 * is overridable so host session creation lands in the fixture dir, the
 * same mapping device_test_opendir applies to /storage/logs. */
#include "app_storage.h"

#include "esp_spiffs.h"
#include <stddef.h>

static const char *s_host_internal_dir = CHILLOG_STORE_INTERNAL_DIR;
static int s_host_sd_ready = 0;
static uint64_t s_host_sd_total = 0;
static uint64_t s_host_sd_free = 0;

/* Test control: which directory counts as the internal store for session
 * creation, whether the SD reads as mounted, and the stubbed SD geometry. */
void chillog_host_storage_config(const char *internal_dir, int sd_ready,
                                 uint64_t sd_total_bytes,
                                 uint64_t sd_free_bytes) {
  s_host_internal_dir =
      (internal_dir && internal_dir[0]) ? internal_dir : CHILLOG_STORE_INTERNAL_DIR;
  s_host_sd_ready = sd_ready ? 1 : 0;
  s_host_sd_total = sd_total_bytes;
  s_host_sd_free = sd_free_bytes;
}

esp_err_t app_storage_mount_sd(void) { return ESP_FAIL; }

bool app_storage_sd_ready(void) { return s_host_sd_ready != 0; }

esp_err_t app_storage_capacity(chillog_store_t store, uint64_t *used_bytes,
                               uint64_t *total_bytes) {
  if (!used_bytes || !total_bytes)
    return ESP_ERR_INVALID_ARG;
  if (store == CHILLOG_STORE_SD) {
    if (!s_host_sd_ready || s_host_sd_total < s_host_sd_free)
      return ESP_ERR_INVALID_STATE;
    *total_bytes = s_host_sd_total;
    *used_bytes = s_host_sd_total - s_host_sd_free;
    return ESP_OK;
  }
  if (store == CHILLOG_STORE_INTERNAL) {
    /* Mirror production: internal capacity is SPIFFS info (fixed stub
     * geometry on host, real partition on target), not a host statvfs. */
    size_t s_total = 0, s_used = 0;
    if (esp_spiffs_info("storage", &s_total, &s_used) != ESP_OK ||
        (uint64_t)s_used > (uint64_t)s_total)
      return ESP_FAIL;
    *total_bytes = (uint64_t)s_total;
    *used_bytes = (uint64_t)s_used;
    return ESP_OK;
  }
  return ESP_ERR_INVALID_ARG;
}

chillog_store_t app_storage_pick_session(const char **dir_out) {
  uint64_t sd_total = 0, sd_used = 0, int_total = 0, int_used = 0;
  int sd_ready = 0, int_ready = 0;
  uint64_t sd_free = 0, int_free = 0;
  chillog_store_t pick;

  if (app_storage_sd_ready() &&
      app_storage_capacity(CHILLOG_STORE_SD, &sd_used, &sd_total) == ESP_OK &&
      sd_total >= sd_used) {
    sd_ready = 1;
    sd_free = sd_total - sd_used;
  }
  if (app_storage_capacity(CHILLOG_STORE_INTERNAL, &int_used, &int_total) ==
          ESP_OK &&
      int_total >= int_used) {
    int_ready = 1;
    int_free = int_total - int_used;
  }
  pick = chillog_store_pick(sd_ready, sd_free, int_ready, int_free);
  if (dir_out)
    *dir_out = (pick == CHILLOG_STORE_SD)
                   ? CHILLOG_STORE_SD_DIR
                   : (pick == CHILLOG_STORE_INTERNAL ? s_host_internal_dir
                                                     : NULL);
  return pick;
}

/* WF21 host shims for the catalog-memory repair (main/catalog_names.h +
 * install_names measurement). The heap maps to host malloc; placement is
 * not modeled here (covered by test_catalog_names.py with its own
 * caps-recording heap). Resource readings report ample fixed headroom. */
#include <stdlib.h>

#include "app_resources.h"
#include "esp_heap_caps.h"

void *heap_caps_malloc(size_t size, uint32_t caps) {
  (void)caps;
  return malloc(size ? size : 1);
}

void heap_caps_free(void *ptr) { free(ptr); }

size_t heap_caps_get_free_size(uint32_t caps) {
  (void)caps;
  return (size_t)8 * 1024 * 1024;
}

size_t heap_caps_get_minimum_free_size(uint32_t caps) {
  (void)caps;
  return (size_t)7 * 1024 * 1024;
}

size_t heap_caps_get_largest_free_block(uint32_t caps) {
  (void)caps;
  return (size_t)4 * 1024 * 1024;
}

esp_err_t heap_caps_register_failed_alloc_callback(esp_alloc_failed_hook_t cb) {
  (void)cb;
  return ESP_OK;
}

/* app_resources_read lives in the real main/app_resources.c (linked in every
 * plan that uses this shim); only the integrity stub below is host-specific. */

/* WF22-DIAG host stub: the host heap is assumed whole. Integrity
 * failures on target are diagnosed by the real implementation. */
bool heap_caps_check_integrity_all(bool print_errors) {
  (void)print_errors;
  return true;
}
