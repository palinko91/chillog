/* See app_storage.h for the SD mount/health/capacity contract. */

#include "app_storage.h"

#include "app_format.h"
#include "driver/sdspi_host.h"
#include "driver/spi_common.h"
#include "driver/spi_master.h"
#include "esp_log.h"
#include "esp_spiffs.h"
#include "esp_vfs_fat.h"
#include "sdmmc_cmd.h"
#include "storage_logic.h"
#include <inttypes.h>
#include <string.h>
#include <sys/stat.h>

static const char *TAG = "APP_STORAGE";

static sdmmc_card_t *s_sd_card = NULL;
static bool s_sd_ready = false;
static esp_err_t s_last_mount_err = ESP_ERR_INVALID_STATE;

esp_err_t app_storage_last_mount_err(void) { return s_last_mount_err; }

void *app_storage_sd_card_for_format(void) {
#ifndef CHILLOG_HOST_TEST
  return (void *)(s_sd_ready && s_sd_card ? s_sd_card : NULL);
#else
  return NULL;
#endif
}

void app_storage_mark_sd_unavailable(void) {
  if (s_sd_card) {
    esp_vfs_fat_sdcard_unmount(CHILLOG_STORE_SD_MOUNT, s_sd_card);
    s_sd_card = NULL;
  }
  s_sd_ready = false;
  s_last_mount_err = ESP_FAIL;
  spi_bus_free(SPI2_HOST);
}

esp_err_t app_storage_mount_sd(void) {
  s_sd_card = NULL;
  s_sd_ready = false;
  s_last_mount_err = ESP_ERR_INVALID_STATE;

  /* SPI bus for the card slot. SPI3 is the octal flash/PSRAM bus — never
   * touch it; the RGB panel uses GDMA, so SPI2 is free. GPIO-matrix routing
   * allows the candidate pins on SPI2. */
  spi_bus_config_t bus_cfg = {
      .mosi_io_num = CHILLOG_SD_SPI_MOSI_GPIO,
      .miso_io_num = CHILLOG_SD_SPI_MISO_GPIO,
      .sclk_io_num = CHILLOG_SD_SPI_SCLK_GPIO,
      .quadwp_io_num = -1,
      .quadhd_io_num = -1,
  };
  esp_err_t ret =
      spi_bus_initialize(SPI2_HOST, &bus_cfg, SPI_DMA_CH_AUTO);
  if (ret != ESP_OK) {
    ESP_LOGW(TAG, "SD SPI bus init failed (%s); continuing without SD",
             esp_err_to_name(ret));
    s_last_mount_err = ret;
    return ret;
  }

  sdmmc_host_t host = SDSPI_HOST_DEFAULT();
  host.slot = SPI2_HOST;
  host.max_freq_khz = SDMMC_FREQ_DEFAULT;
  sdspi_device_config_t slot_cfg = SDSPI_DEVICE_CONFIG_DEFAULT();
  slot_cfg.gpio_cs = (gpio_num_t)CHILLOG_SD_SPI_CS_GPIO;
  slot_cfg.gpio_cd = SDSPI_SLOT_NO_CD;
  slot_cfg.gpio_wp = SDSPI_SLOT_NO_WP;
  slot_cfg.gpio_int = GPIO_NUM_NC;
  /* No card-detect line in the candidate pin set: insertion before power-on
   * only. A missing card fails fast here (no-card probe short-circuits). */
  slot_cfg.wait_for_miso = 0;

  esp_vfs_fat_mount_config_t mount_cfg = VFS_FAT_MOUNT_DEFAULT_CONFIG();
  mount_cfg.format_if_mount_failed = false;
  mount_cfg.max_files = 5;

  ret = esp_vfs_fat_sdspi_mount(CHILLOG_STORE_SD_MOUNT, &host, &slot_cfg,
                                &mount_cfg, &s_sd_card);
  if (ret != ESP_OK) {
    ESP_LOGW(TAG, "SD mount failed (%s); continuing on internal flash. "
                  "No format attempted.",
             esp_err_to_name(ret));
    s_sd_card = NULL;
    spi_bus_free(SPI2_HOST);
    s_last_mount_err = ret;
    return ret;
  }

  /* Health check: the volume must answer a free-cluster query. This reads
   * FAT metadata only — no probe files are created on the card. */
  uint64_t total = 0, free_bytes = 0;
  ret = esp_vfs_fat_info(CHILLOG_STORE_SD_MOUNT, &total, &free_bytes);
  if (ret != ESP_OK || total == 0) {
    ESP_LOGW(TAG, "SD health check failed (%s); continuing on internal flash",
             esp_err_to_name(ret));
    esp_vfs_fat_sdcard_unmount(CHILLOG_STORE_SD_MOUNT, s_sd_card);
    s_sd_card = NULL;
    spi_bus_free(SPI2_HOST);
    s_last_mount_err = (ret != ESP_OK ? ret : ESP_FAIL);
    return s_last_mount_err;
  }

  /* Chillog session directory: created when missing; unrelated card
   * contents are never listed, read, modified or deleted. */
  struct stat st;
  if (stat(CHILLOG_STORE_SD_DIR, &st) != 0) {
    if (mkdir(CHILLOG_STORE_SD_DIR, 0777) != 0) {
      ESP_LOGW(TAG, "SD Chillog dir unavailable; continuing on internal");
      esp_vfs_fat_sdcard_unmount(CHILLOG_STORE_SD_MOUNT, s_sd_card);
      s_sd_card = NULL;
      spi_bus_free(SPI2_HOST);
      s_last_mount_err = ESP_FAIL;
      return ESP_FAIL;
    }
  }

  s_sd_ready = true;
  s_last_mount_err = ESP_OK;
  ESP_LOGI(TAG, "SD ready at %s (%" PRIu64 " KB total)", CHILLOG_STORE_SD_MOUNT,
           total / 1024);
  return ESP_OK;
}

bool app_storage_sd_ready(void) { return s_sd_ready && s_sd_card != NULL; }

esp_err_t app_storage_capacity(chillog_store_t store, uint64_t *used_bytes,
                               uint64_t *total_bytes) {
  uint64_t total = 0, free_bytes = 0;
  esp_err_t ret;
  if (!used_bytes || !total_bytes)
    return ESP_ERR_INVALID_ARG;
  if (store == CHILLOG_STORE_SD) {
    if (!app_storage_sd_ready())
      return ESP_ERR_INVALID_STATE;
    ret = esp_vfs_fat_info(CHILLOG_STORE_SD_MOUNT, &total, &free_bytes);
    if (ret != ESP_OK || total < free_bytes)
      return ret != ESP_OK ? ret : ESP_FAIL;
    *total_bytes = total;
    *used_bytes = total - free_bytes;
    return ESP_OK;
  }
  if (store == CHILLOG_STORE_INTERNAL) {
    size_t s_total = 0, s_used = 0;
    ret = esp_spiffs_info("storage", &s_total, &s_used);
    if (ret != ESP_OK || (uint64_t)s_used > (uint64_t)s_total)
      return ret != ESP_OK ? ret : ESP_FAIL;
    *total_bytes = (uint64_t)s_total;
    *used_bytes = (uint64_t)s_used;
    return ESP_OK;
  }
  return ESP_ERR_INVALID_ARG;
}

/* Owner route for the format worker's post-format verification: the worker
 * holds the volume (BUSY, readers drained), so no lease is taken here.
 * Every other SD caller goes through app_storage_capacity() under a lease. */
esp_err_t app_storage_owner_sd_capacity(uint64_t *used_bytes,
                                        uint64_t *total_bytes) {
  if (!used_bytes || !total_bytes)
    return ESP_ERR_INVALID_ARG;
  return app_storage_capacity(CHILLOG_STORE_SD, used_bytes, total_bytes);
}

chillog_store_t app_storage_pick_session(const char **dir_out) {
  uint64_t sd_total = 0, sd_used = 0, int_total = 0, int_used = 0;
  int sd_ready = 0, int_ready = 0;
  uint64_t sd_free = 0, int_free = 0;
  chillog_store_t pick;

  /* The SD capacity query runs under the format-reader lease: a BUSY
   * transition racing the pick loses the lease and degrades to internal
   * (or NONE), never to a mid-format SD destination. */
  bool sd_held = app_format_reader_enter();
  if (app_storage_sd_ready() && sd_held &&
      app_storage_capacity(CHILLOG_STORE_SD, &sd_used, &sd_total) == ESP_OK &&
      sd_total >= sd_used) {
    sd_ready = 1;
    sd_free = sd_total - sd_used;
  }
  if (sd_held)
    app_format_reader_exit();
  if (app_storage_capacity(CHILLOG_STORE_INTERNAL, &int_used, &int_total) ==
          ESP_OK &&
      int_total >= int_used) {
    int_ready = 1;
    int_free = int_total - int_used;
  }
  pick = chillog_store_pick(sd_ready, sd_free, int_ready, int_free);
  if (dir_out)
    *dir_out = chillog_store_dir(pick);
  if (pick == CHILLOG_STORE_NONE)
    ESP_LOGW(TAG, "No writable store with %d bytes free; Start refused",
             CHILLOG_STORE_MIN_FREE_BYTES);
  return pick;
}
