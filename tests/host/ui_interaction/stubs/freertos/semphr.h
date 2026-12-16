#pragma once
#include "freertos/FreeRTOS.h"
#include <stdlib.h>
#include <pthread.h>
typedef pthread_mutex_t *SemaphoreHandle_t;
static inline SemaphoreHandle_t xSemaphoreCreateMutex(void) {
  pthread_mutex_t *m = (pthread_mutex_t *)malloc(sizeof(pthread_mutex_t));
  if (!m) return NULL;
  pthread_mutexattr_t a;
  pthread_mutexattr_init(&a);
  pthread_mutexattr_settype(&a, PTHREAD_MUTEX_RECURSIVE);
  if (pthread_mutex_init(m, &a) != 0) { free(m); return NULL; }
  pthread_mutexattr_destroy(&a);
  return m;
}
static inline BaseType_t xSemaphoreTake(SemaphoreHandle_t h, TickType_t t) {
  if (!h) return pdFALSE;
  if (t == 0) return pthread_mutex_trylock(h) == 0 ? pdTRUE : pdFALSE;
  return pthread_mutex_lock(h) == 0 ? pdTRUE : pdFALSE;
}
static inline BaseType_t xSemaphoreGive(SemaphoreHandle_t h) {
  if (!h) return pdFALSE;
  return pthread_mutex_unlock(h) == 0 ? pdTRUE : pdFALSE;
}
static inline void vSemaphoreDelete(SemaphoreHandle_t h) {
  if (!h) return;
  pthread_mutex_destroy(h);
  free(h);
}
