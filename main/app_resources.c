#include "app_resources.h"

#include "esp_attr.h"
#include "esp_err.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sdkconfig.h"
#include <stdatomic.h>
#include <stdint.h>

/* The failure hook may run in a low-level allocator/ISR context. Keep it
 * bounded and allocation-free: no printf/logging, heap inspection or locks.
 * A one-event latch preserves the first unreported failure; the counter
 * includes subsequent coalesced failures. Task-context polling does the I/O.
 */
_Static_assert(ATOMIC_INT_LOCK_FREE == 2, "resource hook needs lock-free uint atomics");
/* CMake enables hardware atomics for this TU, as the SDK does for its own
 * internal-memory atomic implementation. These operands MUST remain DRAM;
 * never add EXT_RAM_BSS_ATTR or move them into an external section. */
static DRAM_ATTR atomic_uint s_failures;
static DRAM_ATTR atomic_uint s_pending; /* 0=empty, 1=writer owns latch, 2=ready */
static DRAM_ATTR struct {
    uint32_t bytes, caps;
    uint64_t uptime_us;
} s_first;

/* Numeric evidence survives a software panic/reset, unlike ordinary BSS.
 * No pointers or credentials are retained. A checksum rejects a cold-boot
 * random/torn record. Power removal need not preserve RTC memory.
 */
typedef struct {
    uint32_t magic, bytes, caps, time_lo, time_hi, check;
} retained_failure_t;
static RTC_NOINIT_ATTR volatile retained_failure_t s_retained;
#define FAILURE_MAGIC UINT32_C(0x43484c32)

static uint32_t IRAM_ATTR failure_check(uint32_t bytes, uint32_t caps,
                                      uint32_t lo, uint32_t hi) {
    return FAILURE_MAGIC ^ bytes ^ caps ^ lo ^ hi ^ UINT32_C(0x97a651d3);
}

static void IRAM_ATTR allocation_failed(size_t bytes, uint32_t caps,
                                       const char *function_name) {
    (void)function_name; /* Never dereference a possibly flash-backed string. */
    atomic_fetch_add_explicit(&s_failures, 1u, memory_order_relaxed);
    unsigned empty = 0;
    if (!atomic_compare_exchange_strong_explicit(&s_pending, &empty, 1u,
                memory_order_acquire, memory_order_relaxed)) return;

    uint64_t now = (uint64_t)esp_timer_get_time();
#if SIZE_MAX > UINT32_MAX
    uint32_t n = bytes > UINT32_MAX ? UINT32_MAX : (uint32_t)bytes;
#else
    uint32_t n = (uint32_t)bytes;
#endif
    s_first.bytes = n;
    s_first.caps = caps;
    s_first.uptime_us = now;
    s_retained.magic = 0;
    s_retained.bytes = n;
    s_retained.caps = caps;
    s_retained.time_lo = (uint32_t)now;
    s_retained.time_hi = (uint32_t)(now >> 32);
    s_retained.check = failure_check(n, caps, (uint32_t)now, (uint32_t)(now >> 32));
    atomic_thread_fence(memory_order_release);
    s_retained.magic = FAILURE_MAGIC; /* commit last */
    atomic_store_explicit(&s_pending, 2u, memory_order_release);
}

static bool s_initialized;
static bool s_radio_seen, s_last_radio;
static int64_t s_next_log_us;
/* WF22 lean-comparison accumulator: stage count, min raw stack high-water
 * mark, and summed app_resources_diag callback microseconds for the current
 * Start/Stop/scan transition. Plain integers (single-writer: the esp_timer
 * task owns Start/Stop/scan transitions; boot publish runs on main before
 * the timer starts polling). No heap access, no UART here. */
static uint32_t s_accum_stages;
static uint32_t s_accum_min_hw;
static int64_t s_accum_us;
/* Full per-stage heap diagnostics (Kconfig, default lean). Read once at
 * init; lean is the display-overhead comparison build. */
static bool s_full_diag;

bool app_resources_diag_full(void) { return s_full_diag; }

void app_resources_diag_accum_reset(void) {
  s_accum_stages = 0;
  s_accum_min_hw = UINT32_MAX;
  s_accum_us = 0;
}

void app_resources_diag_accum_get(uint32_t *stages, uint32_t *min_hw,
                                  int64_t *total_us) {
  if (stages) *stages = s_accum_stages;
  if (min_hw)
    *min_hw = (s_accum_stages != 0) ? s_accum_min_hw : 0;
  if (total_us) *total_us = s_accum_us;
}

void app_resources_init(void) {
    if (s_initialized) return;
    retained_failure_t prev = {
        s_retained.magic, s_retained.bytes, s_retained.caps,
        s_retained.time_lo, s_retained.time_hi, s_retained.check
    };
    s_retained.magic = 0;
    if (prev.magic == FAILURE_MAGIC && prev.check == failure_check(
                prev.bytes, prev.caps, prev.time_lo, prev.time_hi)) {
        uint64_t when = ((uint64_t)prev.time_hi << 32) | prev.time_lo;
        ESP_LOGE("RESOURCE", "previous_boot_alloc_fail bytes=%lu caps=0x%08lx uptime_us=%llu",
                 (unsigned long)prev.bytes, (unsigned long)prev.caps,
                 (unsigned long long)when);
    }
    esp_err_t err = heap_caps_register_failed_alloc_callback(allocation_failed);
    if (err != ESP_OK) {
        ESP_LOGE("RESOURCE", "failed-allocation hook unavailable: %s", esp_err_to_name(err));
    }
    s_initialized = true;
    app_resources_diag_accum_reset();
#ifdef CONFIG_CHILLOG_DIAG_FULL_HEAP
    s_full_diag = true;
    ESP_LOGI("RESOURCE", "full per-stage heap diagnostics enabled");
#else
    s_full_diag = false;
#endif
    app_resources_log("app_start");
}

void app_resources_read(app_resource_snapshot_t *out) {
    if (!out) return;
    const uint32_t internal = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
    const uint32_t dma = MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA;
    const uint32_t psram = MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT;
    out->internal_free = heap_caps_get_free_size(internal);
    out->internal_min = heap_caps_get_minimum_free_size(internal);
    out->internal_largest = heap_caps_get_largest_free_block(internal);
    out->dma_free = heap_caps_get_free_size(dma);
    out->dma_largest = heap_caps_get_largest_free_block(dma);
    out->psram_free = heap_caps_get_free_size(psram);
    out->psram_largest = heap_caps_get_largest_free_block(psram);
    out->allocation_failures = atomic_load_explicit(&s_failures, memory_order_relaxed);
}

void app_resources_log(const char *phase) {
    app_resource_snapshot_t s;
    app_resources_read(&s);
    ESP_LOGI("RESOURCE", "phase=%s uptime_ms=%llu internal_free=%lu internal_min=%lu internal_largest=%lu dma_free=%lu dma_largest=%lu psram_free=%lu psram_largest=%lu alloc_fail=%lu",
             phase ? phase : "unspecified",
             (unsigned long long)(esp_timer_get_time() / 1000),
             (unsigned long)s.internal_free, (unsigned long)s.internal_min,
             (unsigned long)s.internal_largest, (unsigned long)s.dma_free,
             (unsigned long)s.dma_largest, (unsigned long)s.psram_free,
             (unsigned long)s.psram_largest, (unsigned long)s.allocation_failures);
    /* Engineering warning, not a proof of failure or a reason to reset. */
    if (s.internal_free < 32u * 1024u || s.internal_largest < 16u * 1024u) {
        ESP_LOGW("RESOURCE", "internal headroom below review target; inspect workload and allocation caps");
    }
}

void app_resources_poll(bool radio_on) {
    if (!s_initialized) return;
    bool failed = atomic_load_explicit(&s_pending, memory_order_acquire) == 2u;
    if (failed) {
        uint32_t bytes = s_first.bytes, caps = s_first.caps;
        uint64_t when = s_first.uptime_us;
        s_retained.magic = 0; /* clear before allowing a new writer */
        atomic_store_explicit(&s_pending, 0u, memory_order_release);
        ESP_LOGE("RESOURCE", "alloc_fail bytes=%lu caps=0x%08lx uptime_us=%llu total=%lu",
                 (unsigned long)bytes, (unsigned long)caps,
                 (unsigned long long)when,
                 (unsigned long)atomic_load_explicit(&s_failures, memory_order_relaxed));
    }
    int64_t now = esp_timer_get_time();
    if (failed || !s_radio_seen || radio_on != s_last_radio || now >= s_next_log_us) {
        app_resources_log(!s_radio_seen || radio_on != s_last_radio ?
                          (radio_on ? "radio_on" : "radio_off") : "periodic");
        s_radio_seen = true;
        s_last_radio = radio_on;
        s_next_log_us = now + 30LL * 1000 * 1000;
    }
}

bool app_resources_diag(const char *tag) {
  /* Timing accumulates in BOTH modes (two esp_timer reads: negligible next
   * to a heap walk or a UART line). The lean path below it does no heap
   * access and no UART; nothing here runs in a display interrupt. */
  int64_t t0 = esp_timer_get_time();
  /* Raw high-water mark in bytes (the SDK API already returns bytes;
   * no *4 conversion - see WF22 crash handoff). Diagnostic LOGI formatting
   * itself costs modest stack; interpret margins conservatively. */
  UBaseType_t hw = uxTaskGetStackHighWaterMark(NULL);
  const char *task = pcTaskGetName(NULL);
  s_accum_stages++;
  if ((uint32_t)hw < s_accum_min_hw) s_accum_min_hw = (uint32_t)hw;
  if (!s_full_diag) {
    s_accum_us += esp_timer_get_time() - t0;
    return true;
  }
  /* Integrity first: on a corrupt heap the snapshot walk below (largest
   * free block) would fault exactly like the production measurement did.
   * A false return lets the caller stop before touching the heap further. */
  bool ok = heap_caps_check_integrity_all(true);
  if (!ok) {
    ESP_LOGE("RESOURCE", "DIAG %s task=%s hw=%uB heap CORRUPT",
             tag ? tag : "?", task ? task : "?",
             (unsigned)hw);
    s_accum_us += esp_timer_get_time() - t0;
    return false;
  }
  app_resource_snapshot_t s;
  app_resources_read(&s);
  ESP_LOGI("RESOURCE",
           "DIAG %s task=%s hw=%uB internal_free=%lu internal_min=%lu "
           "internal_largest=%lu dma_free=%lu dma_largest=%lu psram_free=%lu "
           "alloc_fail=%lu heap_ok=1",
           tag ? tag : "?", task ? task : "?",
           (unsigned)hw, (unsigned long)s.internal_free,
           (unsigned long)s.internal_min, (unsigned long)s.internal_largest,
           (unsigned long)s.dma_free, (unsigned long)s.dma_largest,
           (unsigned long)s.psram_free,
           (unsigned long)s.allocation_failures);
  s_accum_us += esp_timer_get_time() - t0;
  return true;
}

bool app_resources_diag_transition_done(const char *name) {
  uint32_t stages = 0, min_hw = 0;
  int64_t total_us = 0;
  app_resources_diag_accum_get(&stages, &min_hw, &total_us);
  uint32_t fails = atomic_load_explicit(&s_failures, memory_order_relaxed);
  if (s_full_diag) {
    ESP_LOGI("RESOURCE", "DIAG %s done: stages=%lu min_hw=%luB diag_us=%lld alloc_fail=%lu",
             name ? name : "?", (unsigned long)stages, (unsigned long)min_hw,
             (long long)total_us, (unsigned long)fails);
    return true;
  }
  /* Lean: exactly one integrity check plus one guarded snapshot per
   * transition (vs per-stage walks). A recurring corruption surfaces here
   * as CORRUPT/false — or, if it strikes between the check and the read,
   * as the original fault, which ends this experiment with its evidence. */
  if (!heap_caps_check_integrity_all(true)) {
    ESP_LOGE("RESOURCE", "DIAG %s done: stages=%lu min_hw=%luB diag_us=%lld heap CORRUPT",
             name ? name : "?", (unsigned long)stages, (unsigned long)min_hw,
             (long long)total_us);
    return false;
  }
  app_resource_snapshot_t s;
  app_resources_read(&s);
  ESP_LOGI("RESOURCE",
           "DIAG %s done: stages=%lu min_hw=%luB diag_us=%lld internal_free=%lu "
           "internal_largest=%lu alloc_fail=%lu heap_ok=1",
           name ? name : "?", (unsigned long)stages, (unsigned long)min_hw,
           (long long)total_us, (unsigned long)s.internal_free,
           (unsigned long)s.internal_largest, (unsigned long)fails);
  return true;
}
