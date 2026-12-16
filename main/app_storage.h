/* microSD mount, health and capacity (WF18, Stage 1).
 *
 * Mounts an existing FAT32 or exFAT card at boot via SDSPI (candidate
 * board pins
 * MOSI 11 / MISO 13 / SCLK 12 / CS 10 — free in firmware sources, physical
 * routing confirmed separately) at "/sdcard". NEVER formats: a failed
 * mount is reported and the device continues on internal flash.
 *
 * First release supports insertion before power-on only; there is no card
 * detect line in the candidate pin set, so no hot-swap support is claimed.
 * Mount and capacity queries run at boot / on the storage timer /
 * sensor-executor paths — never inside LVGL callbacks.
 */

#ifndef CHILLOG_APP_STORAGE_H
#define CHILLOG_APP_STORAGE_H

#ifdef CHILLOG_HOST_TEST
typedef int esp_err_t;
#define ESP_OK 0
#define ESP_FAIL -1
#define ESP_ERR_INVALID_STATE 0x103
#define ESP_ERR_INVALID_RESPONSE 0x108
#define ESP_ERR_NOT_FOUND 0x105
#else
#include "esp_err.h"
#endif
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "storage_logic.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Candidate SD SPI pins (manufacturer 04_sd reference; source-compatible:
 * none of 10/11/12/13 are used by LCD/I2C/touch/sensor firmware). */
#define CHILLOG_SD_SPI_MOSI_GPIO 11
#define CHILLOG_SD_SPI_MISO_GPIO 13
#define CHILLOG_SD_SPI_SCLK_GPIO 12
#define CHILLOG_SD_SPI_CS_GPIO 10

/* Mount the SD card if present. ESP_OK + ready when a FAT volume is
 * usable; any failure (no card, unmountable FS, wrong type) returns an
 * error and leaves the device on internal storage. Never formats. */
esp_err_t app_storage_mount_sd(void);

/* True when a FAT volume is mounted and passed the boot health check. */
bool app_storage_sd_ready(void);

/* Last mount attempt result (ESP_OK when mounted; probe error when absent;
 * other errors mean unavailable). Lets the status backend distinguish
 * absent from error without re-probing. */
esp_err_t app_storage_last_mount_err(void);

/* Card handle for the explicit format owner only (NULL when not ready).
 * Ownership stays with the mount; the caller must not free it. Opaque to
 * keep host fixtures free of SD/MMC headers. */
void *app_storage_sd_card_for_format(void);
/* Mark SD unavailable after a failed format/verify (clears ready state,
 * unmounts if still mounted, frees the SPI bus, preserves internal). */
void app_storage_mark_sd_unavailable(void);

/* Capacity in bytes for a store. Internal uses SPIFFS info; SD uses FAT
 * free-cluster info (capacity-safe 64-bit values). Returns ESP_OK with the
 * used and total outputs filled, else an error (caller keeps previous).
 * SD callers must hold the format-reader lease across the call (a BUSY
 * transition racing the query must lose the lease, never race the
 * formatter); the format worker uses app_storage_owner_sd_capacity(). */
esp_err_t app_storage_capacity(chillog_store_t store, uint64_t *used_bytes,
                               uint64_t *total_bytes);
/* Format-worker owner route: SD capacity without the reader lease. Only
 * the format worker may call it, only while it owns the volume (BUSY,
 * readers drained — new readers are refused until BUSY clears). */
esp_err_t app_storage_owner_sd_capacity(uint64_t *used_bytes,
                                        uint64_t *total_bytes);

/* Start-time destination pick (pure policy in storage_logic.h, fed with
 * measured readiness/capacity). Returns the store and its session dir.
 * Takes and releases the format-reader lease around the SD capacity query
 * (a lost lease degrades to internal, never to a mid-format SD pick);
 * callers opening a session must additionally hold the lease across the
 * open (see the Start executor). */
chillog_store_t app_storage_pick_session(const char **dir_out);

#ifdef __cplusplus
}
#endif

#endif /* CHILLOG_APP_STORAGE_H */
