/* Host-test stub of esp_check.h: only ESP_RETURN_ON_ERROR is modelled. */
#ifndef HOST_STUB_ESP_CHECK_H
#define HOST_STUB_ESP_CHECK_H

#define ESP_RETURN_ON_ERROR(x, tag, fmt, ...)                                  \
  do {                                                                         \
    esp_err_t __rc = (x);                                                      \
    if (__rc != ESP_OK) {                                                      \
      return __rc;                                                             \
    }                                                                          \
  } while (0)

#endif
