#pragma once
#include "esp_err.h"
#include <stdint.h>
#include <stdlib.h>
typedef int nvs_handle_t;
#define NVS_READONLY 0
#define NVS_READWRITE 1
static inline int nvs_open(const char *a, int b, nvs_handle_t *c) { *c=1; return getenv("CHILLOG_TEST_BOOT_LIGHT")?0:-1; }
static inline int nvs_get_u8(nvs_handle_t a, const char *b, uint8_t *c) {if(!getenv("CHILLOG_TEST_BOOT_LIGHT"))return -1;*c=1;return 0;}
static inline int nvs_set_u8(nvs_handle_t a, const char *b, uint8_t c) {return 0;}
static inline int nvs_commit(nvs_handle_t a) {return 0;}
static inline void nvs_close(nvs_handle_t a) {}
