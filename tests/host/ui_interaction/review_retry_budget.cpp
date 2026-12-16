// Fixed-contract retry probe (adapts the review kit's bug demo).
//
// The kit's original probe returned success when ten same-timestamp ticks
// were all granted (the bug: failed publishes reset the budget). After the
// WF22 retry repair, failed attempts must NOT replenish the budget, an
// explicit trigger resets it, and success disarms. This probe asserts the
// FIXED behavior, driving the real flag/budget functions including the
// failure callback (not bare tick_due calls).
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstdlib>

#include "catalog_publish.h"
#include "app_resources.h"  // stale-retry flag declarations (shared C linkage)

// Test-local host shims (this binary never links eez-flow.cpp or LVGL):
// heap_caps maps to the host heap; eez::free frees catalog blocks the same
// way (compatible: same underlying heap).
void *heap_caps_malloc(size_t size, uint32_t caps) {
  (void)caps;
  void *p = malloc(size ? size : 1);
  if (!p) abort();
  return p;
}
void heap_caps_free(void *p) { free(p); }

namespace eez {
void free(void *p) { ::free(p); }
}  // namespace eez

static int failures_in_a_row = 0;

int main() {
  // Disarmed idle: nothing granted.
  assert(!catalog_retry_armed());
  assert(!catalog_retry_tick_due(1000000));

  // Explicit trigger, then one failed publish: armed, full budget.
  catalog_note_explicit_trigger();
  catalog_note_publish_result(false);
  assert(catalog_retry_armed());

  // Successive failures must not replenish the 1 Hz / 3-attempt budget:
  // at a frozen timestamp exactly one attempt is granted, then denied.
  unsigned attempts = 0;
  for (int i = 0; i < 10; ++i) {
    if (catalog_retry_tick_due(1000000)) {
      ++attempts;
      catalog_note_publish_result(false);  // the attempt itself failed
      ++failures_in_a_row;
    }
  }
  printf("same-timestamp attempts=%u (cap=3), failures_seen=%d\n", attempts,
         failures_in_a_row);
  assert(attempts == 1);  // first tick consumes the single same-stamp slot
  assert(catalog_retry_armed());

  // Time advances: the remaining two budgeted attempts are granted, then cut.
  assert(catalog_retry_tick_due(2000001));
  catalog_note_publish_result(false);
  assert(catalog_retry_tick_due(3000002));
  catalog_note_publish_result(false);
  assert(!catalog_retry_tick_due(4000003));
  assert(!catalog_retry_tick_due(5000004));
  assert(catalog_retry_armed());  // still stale, budget exhausted

  // A fresh explicit trigger replenishes the budget.
  catalog_note_explicit_trigger();
  assert(catalog_retry_tick_due(6000000));
  catalog_note_publish_result(false);
  assert(catalog_retry_tick_due(7000001));
  catalog_note_publish_result(false);

  // Success disarms immediately.
  catalog_note_publish_result(true);
  assert(!catalog_retry_armed());
  assert(!catalog_retry_tick_due(8000000));

  printf("RETRY_FIXED_CONTRACT_PASS\n");
  return 0;
}
