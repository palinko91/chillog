#pragma once
#include <stdio.h>
#include <stdlib.h>
typedef int esp_err_t;
#define ESP_OK 0
#define ESP_FAIL 1
#define ESP_ERR_INVALID_STATE 2
#define ESP_ERR_INVALID_ARG 3
#define ESP_ERR_NOT_FOUND 4
#define ESP_ERR_NO_MEM 0x101
#define ESP_ERROR_CHECK(x) do { esp_err_t __e = (x); if (__e != ESP_OK) { fprintf(stderr, "ESP_ERROR_CHECK failed: %d\n", __e); abort(); } } while (0)
static inline const char *esp_err_to_name(esp_err_t e) { (void)e; return "stub"; }
