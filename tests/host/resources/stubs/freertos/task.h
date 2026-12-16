/* Host-test stub of freertos/task.h: declarations only; scriptable
 * definitions live in tests/host/resources/test_resources.c. */
#ifndef HOST_STUB_FREERTOS_TASK_H
#define HOST_STUB_FREERTOS_TASK_H

#include "FreeRTOS.h"

UBaseType_t uxTaskGetStackHighWaterMark(void *task);
const char *pcTaskGetName(void *task);

#endif
