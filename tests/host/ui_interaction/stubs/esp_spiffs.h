#pragma once
/* Host stub of the ESP-IDF SPIFFSconstraint API subset used by production.
 * Only esp_spiffs_info is needed (storage-fullness gate); the byte counts
 * are controllable from tests. Mount/register APIs are out of scope. */
#include <stddef.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Per-TU controllable counts (static: no cross-TU definition needed). */
static size_t host_spiffs_total_bytes = 1875u * 1024u;
static size_t host_spiffs_used_bytes = 275u * 1024u;
static int host_spiffs_info_fail = 0;

static inline esp_err_t esp_spiffs_info(const char *partition_label,
                                        size_t *total_bytes,
                                        size_t *used_bytes) {
  (void)partition_label;
  if (host_spiffs_info_fail)
    return ESP_FAIL;
  if (total_bytes)
    *total_bytes = host_spiffs_total_bytes;
  if (used_bytes)
    *used_bytes = host_spiffs_used_bytes;
  return ESP_OK;
}

#ifdef __cplusplus
}
#endif
