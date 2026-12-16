#pragma once
/* Host mutex model for the recording-clock guard: real pthread mutexes so
 * forced SNTP/admission interleavings serialize exactly like the target
 * FreeRTOS mutex (zero-timeout take maps to trylock). */
#include <pthread.h>
#include <stdlib.h>
typedef void *SemaphoreHandle_t;
#define pdTRUE 1
#define pdFALSE 0
typedef int BaseType_t;
typedef unsigned TickType_t;
static inline SemaphoreHandle_t xSemaphoreCreateMutex(void) {
  pthread_mutex_t *m = (pthread_mutex_t *)malloc(sizeof(*m));
  if (m) pthread_mutex_init(m, NULL);
  return (SemaphoreHandle_t)m;
}
static inline BaseType_t xSemaphoreTake(SemaphoreHandle_t h, TickType_t wait) {
  (void)wait;
  if (!h) return pdFALSE;
  return pthread_mutex_trylock((pthread_mutex_t *)h) == 0 ? pdTRUE : pdFALSE;
}
static inline BaseType_t xSemaphoreGive(SemaphoreHandle_t h) {
  if (!h) return pdFALSE;
  return pthread_mutex_unlock((pthread_mutex_t *)h) == 0 ? pdTRUE : pdFALSE;
}
