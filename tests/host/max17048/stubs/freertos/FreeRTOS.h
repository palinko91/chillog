/* Host-test stub of FreeRTOS delay/task helpers used by main/max17048.c.
 * xTaskCreate is stubbed to refuse task creation (returns 0) so host tests
 * exercise only the decode/probe/read paths; the diagnostic task body runs
 * on target only. vTaskDelay/vTaskDelete are no-ops. */
#ifndef HOST_STUB_FREERTOS_H
#define HOST_STUB_FREERTOS_H

#include <stdint.h>

typedef unsigned int TickType_t;
typedef int BaseType_t;
typedef void *TaskHandle_t;

#define pdMS_TO_TICKS(ms) ((TickType_t)(ms))

/* Snapshot mutex used by the production monitor: no-op on host (the test
 * binary is single-threaded; task creation below is refused). */
typedef int portMUX_TYPE;
#define portMUX_INITIALIZER 0
#define portMUX_INITIALIZE 0 /* ESP-IDF 6.1 spelling used by production code */
#define portMUX_INITIALIZER_UNLOCKED 0 /* static initializer used by production code */
#define portENTER_CRITICAL(mux) ((void)(mux))
#define portEXIT_CRITICAL(mux) ((void)(mux))
static inline void vTaskDelay(TickType_t ticks) { (void)ticks; }
static inline void vTaskDelete(void *task) { (void)task; }
static inline BaseType_t xTaskCreate(void (*fn)(void *), const char *name,
                                     unsigned stack, void *arg, unsigned prio,
                                     void **handle) {
  (void)fn;
  (void)name;
  (void)stack;
  (void)arg;
  (void)prio;
  (void)handle;
  return 0; /* host: refuse task creation; target uses the real scheduler */
}

#endif
