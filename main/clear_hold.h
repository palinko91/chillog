#pragma once

// WF06 Clear-hold gesture: single owner of Clear deletion dispatch.
//
// The generated Flow PRESSED/RELEASED handler on the Clear button is detached
// at runtime (same pattern as the v2 threshold-field precedent), so this
// module alone decides and dispatches. One monotonic elapsed value drives
// both the progress display and the release decision; nothing is deleted
// while the button is held.

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
  CLEAR_HOLD_NONE = 0,    // < 3000 ms: release cancels, no deletion
  CLEAR_HOLD_CURRENT = 1, // 3000..9999 ms: release deletes the selected log
  CLEAR_HOLD_ALL = 2      // >= 10000 ms: release deletes all logs
} clear_hold_action_t;

// Pure decision boundary (integer ms, floored display never arms early).
// Unit-tested directly: 2999->NONE, 3000->CURRENT, 9999->CURRENT,
// 10000->ALL.
static inline clear_hold_action_t clear_hold_decide(int32_t elapsed_ms) {
  if (elapsed_ms < 3000)
    return CLEAR_HOLD_NONE;
  if (elapsed_ms < 10000)
    return CLEAR_HOLD_CURRENT;
  return CLEAR_HOLD_ALL;
}

// Monotonic microsecond clock. Firmware: ESP timer. Host harness: virtual
// LVGL tick time via -DCHILLOG_HOST_VIRTUAL_TIME (documented fixture).
int64_t clear_hold_now_us(void);

// Install the native owner once (safe to call on every theme apply).
void clear_hold_init(void);

// Per-tick service: progress updates (~66 ms throttle), target/recording/
// screen validation, result linger. Call with the LVGL lock held, after the
// Flow tick — same context as theme_sync_dynamic().
void clear_hold_tick(void);

#ifdef __cplusplus
}
#endif
