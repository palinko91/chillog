/* Host-test stub of the ESP-IDF error layer.
 * Values copied verbatim from esp-idf/components/esp_common/include/esp_err.h
 * (verified identical in ESP-IDF 5.5.2 and 6.1.0): ESP_OK 0, ESP_FAIL -1,
 * ESP_ERR_INVALID_ARG 0x102, ESP_ERR_INVALID_STATE 0x103,
 * ESP_ERR_INVALID_RESPONSE 0x108, ESP_ERR_INVALID_CRC 0x109. */
#ifndef HOST_STUB_ESP_ERR_H
#define HOST_STUB_ESP_ERR_H

typedef int esp_err_t;

#define ESP_OK 0
#define ESP_FAIL -1
#define ESP_ERR_NO_MEM 0x101
#define ESP_ERR_INVALID_ARG 0x102
#define ESP_ERR_INVALID_STATE 0x103
#define ESP_ERR_INVALID_SIZE 0x104
#define ESP_ERR_NOT_FOUND 0x105
#define ESP_ERR_NOT_SUPPORTED 0x106
#define ESP_ERR_TIMEOUT 0x107
#define ESP_ERR_INVALID_RESPONSE 0x108
#define ESP_ERR_INVALID_CRC 0x109

static inline const char *esp_err_to_name(esp_err_t code) {
  switch (code) {
  case ESP_OK:
    return "ESP_OK";
  case ESP_FAIL:
    return "ESP_FAIL";
  case ESP_ERR_INVALID_ARG:
    return "ESP_ERR_INVALID_ARG";
  case ESP_ERR_INVALID_STATE:
    return "ESP_ERR_INVALID_STATE";
  case ESP_ERR_INVALID_CRC:
    return "ESP_ERR_INVALID_CRC";
  default:
    return "UNKNOWN";
  }
}

#endif
