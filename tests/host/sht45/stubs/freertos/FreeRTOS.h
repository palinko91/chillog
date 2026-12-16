/* Host-test stub of FreeRTOS delay/tick helpers used by main/sht45.c.
 * Emulates the flashed CONFIG_FREERTOS_HZ=100 (10 ms quantum) so the
 * conversion-wait guarantee is testable: vTaskDelay(n) records n and
 * advances the fake microsecond clock by n full quanta (nominal). The
 * production defect was vTaskDelay(pdMS_TO_TICKS(10)) == 1 tick, whose
 * real elapsed time is 0-10 ms depending on tick phase (never guaranteed).
 *
 * WF15b masking fix: this stub previously used CEILING division while the
 * device's SMP kernel TRUNCATES ((ms*HZ)/1000), so pdMS_TO_TICKS(15)
 * evaluated to 2 ticks here but 1 tick on target — the host suite passed a
 * fix that never worked on device. The stub now uses the truncating device
 * formula so host and target agree exactly.
 */
#ifndef HOST_STUB_FREERTOS_H
#define HOST_STUB_FREERTOS_H

#include <stdint.h>

typedef unsigned int TickType_t;

#define HOST_STUB_HZ 100
#define HOST_STUB_TICK_US (1000000 / HOST_STUB_HZ)

/* pdMS_TO_TICKS with the flashed 100 Hz rate, truncating exactly like the
 * device SMP kernel ((ms*HZ)/1000): 10 and 15 ms are 1 tick, 20 ms is 2. */
#define pdMS_TO_TICKS(ms) (((TickType_t)(ms) * HOST_STUB_HZ) / 1000u)

extern int64_t host_stub_fake_us;
extern unsigned int host_stub_last_delay_ticks;

static inline void vTaskDelay(TickType_t ticks) {
  host_stub_last_delay_ticks = (unsigned int)ticks;
  host_stub_fake_us += (int64_t)ticks * HOST_STUB_TICK_US;
}

#endif
