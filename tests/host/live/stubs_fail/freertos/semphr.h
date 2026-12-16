#pragma once
/* WF28 allocation-failure fixture: mutex creation always fails, take/give
 * on NULL fail closed. Single-threaded fail-safe paths only. */
#include "freertos/FreeRTOS.h"
typedef void *SemaphoreHandle_t;
static inline SemaphoreHandle_t xSemaphoreCreateMutex(void) { return NULL; }
static inline BaseType_t xSemaphoreTake(SemaphoreHandle_t h, TickType_t t) {
  (void)h;
  (void)t;
  return pdFALSE;
}
static inline BaseType_t xSemaphoreGive(SemaphoreHandle_t h) {
  (void)h;
  return pdFALSE;
}
static inline void vSemaphoreDelete(SemaphoreHandle_t h) { (void)h; }
