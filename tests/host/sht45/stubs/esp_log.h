/* Host-test stub of esp_log.h: log macros print to stderr. */
#ifndef HOST_STUB_ESP_LOG_H
#define HOST_STUB_ESP_LOG_H

#include <stdio.h>

#define ESP_LOGI(tag, fmt, ...) \
  fprintf(stderr, "I (%s): " fmt "\n", tag, ##__VA_ARGS__)
#define ESP_LOGW(tag, fmt, ...) \
  fprintf(stderr, "W (%s): " fmt "\n", tag, ##__VA_ARGS__)
#define ESP_LOGE(tag, fmt, ...) \
  fprintf(stderr, "E (%s): " fmt "\n", tag, ##__VA_ARGS__)
#define ESP_LOGD(tag, fmt, ...) \
  fprintf(stderr, "D (%s): " fmt "\n", tag, ##__VA_ARGS__)

#endif
