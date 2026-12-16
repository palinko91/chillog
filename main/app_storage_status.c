/* See app_storage_status.h for the shared-status contract. */

#include "app_storage_status.h"

#include <stdio.h>
#include <string.h>

#ifndef CHILLOG_HOST_TEST
#include "app_storage.h"
#include "app_format.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "ff.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

static const char *TAG = "STORAGE_STATUS";

static SemaphoreHandle_t s_lock = NULL;
static chillog_storage_snapshot_t s_snap;
static bool s_have = false;
static bool s_busy = false;
static bool s_refresh_requested = false;
static uint32_t s_generation = 0;
static bool s_last_ready = false;
static char s_last_fs[16] = "";

static void refresh_inner(bool owner_bypass);

static int fs_type_to_name(char *out, size_t out_n, int fs_type) {
  const char *name = chillog_fs_name_from_type(fs_type);
  if (!name || !name[0] || !out || out_n == 0)
    return -1;
  size_t need = strlen(name) + 1;
  if (need > out_n)
    return -1;
  memcpy(out, name, need);
  return 0;
}

/* Identify the SD drive by matching its total to the VFS capacity.
 * Tries logical drives "0:".."9:" with pinned FatFs f_getfree; the entry
 * whose computed total equals the esp_vfs_fat_info total is the SD volume.
 * Returns FS type (3=FAT32, 4=exFAT) or -1 when unknown. Never mounts,
 * formats or writes. */
static int detect_sd_fs_type(uint64_t vfs_total) {
  for (int drive = 0; drive < 10; drive++) {
    char path[4];
    snprintf(path, sizeof(path), "%d:", drive);
    DWORD free_clusters = 0;
    FATFS *fs = NULL;
    if (f_getfree(path, &free_clusters, &fs) != FR_OK || !fs)
      continue;
    uint64_t total_sectors = ((uint64_t)(fs->n_fatent - 2)) * fs->csize;
    WORD sector_size = 512;
#if FF_MAX_SS != FF_MIN_SS
    sector_size = fs->ssize;
#endif
    uint64_t total = total_sectors * sector_size;
    if (total == vfs_total && total != 0) {
      if (fs->fs_type == 3 || fs->fs_type == 4)
        return (int)fs->fs_type;
      return -1;
    }
  }
  return -1;
}
#endif /* CHILLOG_HOST_TEST */

const char *chillog_sd_state_str(chillog_sd_state_t state) {
  switch (state) {
  case CHILLOG_SD_AVAILABLE:
    return "available";
  case CHILLOG_SD_ABSENT:
    return "absent";
  case CHILLOG_SD_BUSY:
    return "busy";
  case CHILLOG_SD_UNAVAILABLE:
  default:
    return "unavailable";
  }
}

const char *chillog_fs_name_from_type(int fs_type) {
  if (fs_type == 3)
    return "FAT32";
  if (fs_type == 4)
    return "exFAT";
  return "";
}

void chillog_format_bytes(uint64_t bytes, char *out, size_t out_n) {
  if (!out || out_n == 0)
    return;
  double v = (double)bytes;
  const char *unit = "B";
  if (bytes >= (uint64_t)1024 * 1024 * 1024) {
    v /= 1024.0 * 1024.0 * 1024.0;
    unit = "GiB";
  } else if (bytes >= (uint64_t)1024 * 1024) {
    v /= 1024.0 * 1024.0;
    unit = "MiB";
  } else if (bytes >= (uint64_t)1024) {
    v /= 1024.0;
    unit = "KiB";
  }
  if (unit[0] == 'B')
    snprintf(out, out_n, "%llu B", (unsigned long long)bytes);
  else
    snprintf(out, out_n, "%.1f %s", v, unit);
}

#ifndef CHILLOG_HOST_TEST
void app_storage_status_init(void) {
  if (!s_lock)
    s_lock = xSemaphoreCreateMutex();
  memset(&s_snap, 0, sizeof(s_snap));
  s_snap.sd_state = CHILLOG_SD_ABSENT;
  s_snap.sd_pct = -1;
  s_snap.int_pct = -1;
  s_snap.dest_store = CHILLOG_STORE_NONE;
  s_have = false;
  s_busy = false;
  s_generation = 0;
}

void app_storage_status_request_refresh(void) { s_refresh_requested = true; }

bool app_storage_status_take_refresh_request(void) {
  bool r = s_refresh_requested;
  s_refresh_requested = false;
  return r;
}

void app_storage_status_set_busy(bool busy) {
  s_busy = busy;
  s_refresh_requested = true;
}

uint32_t app_storage_status_generation(void) { return s_generation; }

bool app_storage_status_copy(chillog_storage_snapshot_t *out) {
  if (!out || !s_lock)
    return false;
  if (xSemaphoreTake(s_lock, 0) != pdTRUE)
    return false;
  bool ok = s_have;
  if (ok)
    *out = s_snap;
  xSemaphoreGive(s_lock);
  return ok;
}

void app_storage_status_refresh(void) {
  if (!s_lock)
    app_storage_status_init();
  refresh_inner(false);
}

void app_storage_status_refresh_for_format(void) {
  if (!s_lock)
    app_storage_status_init();
  refresh_inner(true);
}

static void refresh_inner(bool owner_bypass) {
  if (!s_lock)
    app_storage_status_init();
  s_refresh_requested = false;

  chillog_storage_snapshot_t next;
  memset(&next, 0, sizeof(next));
  next.sd_pct = -1;
  next.int_pct = -1;
  next.dest_store = CHILLOG_STORE_NONE;

  /* Internal capacity: SPIFFS info only, no scan. */
  uint64_t it = 0, iu = 0;
  if (app_storage_capacity(CHILLOG_STORE_INTERNAL, &iu, &it) == ESP_OK &&
      it >= iu && it != 0) {
    next.int_valid = true;
    next.int_total = it;
    next.int_used = iu;
    next.int_free = it - iu;
    next.int_pct = chillog_store_full_pct(iu, it);
  }

  /* Format ownership admits first: while BUSY, no SD query of any kind
   * (capacity, FS detect, health) may run — the volume may be mid-format.
   * Cached values below are the only SD truth in this state. The s_busy
   * pre-check below only avoids the common case; the reader lease is the
   * atomic gate against a BUSY transition racing refresh start. A lost
   * lease (BUSY won the race) falls through to the same cached path.
   * The owner bypass is reserved for the format worker's own
   * post-format verification (readers drained, BUSY blocks newcomers). */
  bool sd_held = false;
  if (!owner_bypass && !s_busy)
    sd_held = app_format_reader_enter();
  if (!owner_bypass && (s_busy || !sd_held)) {
    next.sd_state = CHILLOG_SD_BUSY;
    /* Keep last known capacities/FS while busy; never invent zeroes. */
    if (xSemaphoreTake(s_lock, 0) == pdTRUE) {
      if (s_have) {
        next.sd_valid = s_snap.sd_valid;
        next.sd_total = s_snap.sd_total;
        next.sd_used = s_snap.sd_used;
        next.sd_free = s_snap.sd_free;
        next.sd_pct = s_snap.sd_pct;
        memcpy(next.fs_name, s_snap.fs_name, sizeof(next.fs_name));
      }
      xSemaphoreGive(s_lock);
    }
  } else {
  bool sd_ready = app_storage_sd_ready();
  uint64_t st = 0, su = 0;
  bool sd_cap_ok = false;
  if (sd_ready &&
      app_storage_capacity(CHILLOG_STORE_SD, &su, &st) == ESP_OK &&
      st >= su && st != 0) {
    sd_cap_ok = true;
  }

  if (sd_ready && sd_cap_ok) {
    next.sd_state = CHILLOG_SD_AVAILABLE;
    next.sd_valid = true;
    next.sd_total = st;
    next.sd_used = su;
    next.sd_free = st - su;
    next.sd_pct = chillog_store_full_pct(su, st);
    int fst = detect_sd_fs_type(st);
    const char *nm = chillog_fs_name_from_type(fst);
    if (nm[0] && fs_type_to_name(next.fs_name, sizeof(next.fs_name), fst) != 0)
      next.fs_name[0] = '\0';
  } else if (!sd_ready) {
    /* No card probe succeeded at boot: absent vs error comes from the
     * recorded mount result (missing-card probe vs other failure). */
    esp_err_t last = app_storage_last_mount_err();
    if (last == ESP_OK) {
      /* Mount never attempted yet (early boot): report absent only when
       * the probe path already failed, else unavailable. */
      next.sd_state = CHILLOG_SD_ABSENT;
    } else if (last == ESP_ERR_INVALID_RESPONSE || last == ESP_ERR_NOT_FOUND ||
               last == ESP_ERR_INVALID_STATE) {
      next.sd_state = CHILLOG_SD_ABSENT;
    } else {
      next.sd_state = CHILLOG_SD_UNAVAILABLE;
    }
    next.sd_valid = false;
    next.fs_name[0] = '\0';
  } else {
    next.sd_state = CHILLOG_SD_UNAVAILABLE;
    next.sd_valid = false;
    next.fs_name[0] = '\0';
    ESP_LOGW(TAG, "SD present but capacity unreadable; internal fallback");
  }
  } /* end live-query branch: SD queries above never run while BUSY */
  if (sd_held)
    app_format_reader_exit();

  /* Destination policy: SD preferred when usable, else internal. */
  int sd_r = (next.sd_state == CHILLOG_SD_AVAILABLE && next.sd_valid) ? 1 : 0;
  uint64_t sd_f = (sd_r) ? next.sd_free : 0;
  int in_r = next.int_valid ? 1 : 0;
  uint64_t in_f = next.int_valid ? next.int_free : 0;
  next.dest_store = chillog_store_pick(sd_r, sd_f, in_r, in_f);
  next.updated_us = esp_timer_get_time();

  /* Generation bumps on readiness/FS transitions (stale-confirmation use). */
  bool fs_changed = strcmp(next.fs_name, s_last_fs) != 0;
  if (next.sd_state == CHILLOG_SD_AVAILABLE) {
    if (!s_last_ready || fs_changed)
      s_generation++;
  } else {
    if (s_last_ready)
      s_generation++;
  }
  s_last_ready = (next.sd_state == CHILLOG_SD_AVAILABLE);
  snprintf(s_last_fs, sizeof(s_last_fs), "%s", next.fs_name);
  next.generation = s_generation;

  if (xSemaphoreTake(s_lock, portMAX_DELAY) == pdTRUE) {
    s_snap = next;
    s_have = true;
    xSemaphoreGive(s_lock);
  }
  ESP_LOGI(TAG, "status sd=%s fs=%s sd_valid=%d int_valid=%d dest=%d gen=%lu",
           chillog_sd_state_str(next.sd_state),
           next.fs_name[0] ? next.fs_name : "-",
           (int)next.sd_valid, (int)next.int_valid, (int)next.dest_store,
           (unsigned long)s_generation);
}
#endif /* CHILLOG_HOST_TEST */
