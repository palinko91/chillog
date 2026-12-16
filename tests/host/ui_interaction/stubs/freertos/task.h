#pragma once
#include "freertos/FreeRTOS.h"
// Host: no stack watermark; production logs 0 (logic-tested, not perf).
#include <pthread.h>
#include <stdlib.h>

typedef void (*TaskFunction_t)(void *);
typedef pthread_t TaskHandle_t;

struct chillog_host_task_arg {
  TaskFunction_t fn;
  void *param;
};

static inline void *chillog_host_task_tramp(void *a) {
  struct chillog_host_task_arg *arg = (struct chillog_host_task_arg *)a;
  TaskFunction_t fn = arg->fn;
  void *param = arg->param;
  free(arg);
  fn(param);
  return NULL;
}

/* Host xTaskCreate: runs the task body on a detached pthread (priority and
 * stack depth accepted, not enforced). Enough for producer/consumer
 * ownership tests; scheduling/timing stays device-verified. */
static inline BaseType_t xTaskCreate(TaskFunction_t fn, const char *name,
                                     unsigned stack, void *param,
                                     UBaseType_t prio, TaskHandle_t *handle) {
  (void)name;
  (void)stack;
  (void)prio;
  struct chillog_host_task_arg *arg =
      (struct chillog_host_task_arg *)malloc(sizeof(*arg));
  if (!arg)
    return pdFALSE;
  arg->fn = fn;
  arg->param = param;
  pthread_t th;
  pthread_attr_t at;
  pthread_attr_init(&at);
  pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
  int r = pthread_create(&th, &at, chillog_host_task_tramp, arg);
  pthread_attr_destroy(&at);
  if (r != 0) {
    free(arg);
    return pdFALSE;
  }
  if (handle)
    *handle = th;
  return pdTRUE;
}

static inline void vTaskDelete(void *handle) {
  (void)handle;
}

/* WF22-DIAG host stubs: the diagnostic task identity/watermark. Host
 * values are placeholders (task names/stack depths are not modeled);
 * real task/stack evidence comes from the target capture. */
static inline char *pcTaskGetName(void *handle) {
  (void)handle;
  return (char *)"host-stub";
}
static inline unsigned uxTaskGetStackHighWaterMark(void *handle) {
  (void)handle;
  return 0;
}
static inline void *xTaskGetCurrentTaskHandle(void) { return (void *)0; }
