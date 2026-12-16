/* Host-test stub of esp_timer.h: microsecond clock for main/sht45.c.
 * Advanced nominally by the FreeRTOS delay stub (one full 10 ms quantum
 * per tick at the emulated 100 Hz). */
#ifndef HOST_STUB_ESP_TIMER_H
#define HOST_STUB_ESP_TIMER_H

#include <stdint.h>

extern int64_t host_stub_fake_us;

static inline int64_t esp_timer_get_time(void) {
  return host_stub_fake_us;
}

#endif
