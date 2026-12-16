#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    size_t internal_free, internal_min, internal_largest;
    size_t dma_free, dma_largest;
    size_t psram_free, psram_largest;
    uint32_t allocation_failures;
} app_resource_snapshot_t;

/* One owner (app_main). No files, NVS writes, radio control or LVGL calls. */
void app_resources_init(void);
void app_resources_read(app_resource_snapshot_t *out);
void app_resources_log(const char *phase);
void app_resources_poll(bool radio_on);
/* WF22-DIAG stale retry flags (implemented in catalog_publish.c; C linkage
 * so the C recorder task can report publish failures without EEZ types).
 * Explicit triggers reset the tick budget; failures only arm it. */
void catalog_note_explicit_trigger(void);
void catalog_note_publish_result(bool ok);
bool catalog_retry_armed(void);
bool catalog_retry_tick_due(int64_t now_us);
/* WF22-DIAG (diagnostic run only): one-line integrity + task/stack/heap
 * snapshot for the named Start-publish stage. Logs current task name,
 * handle, RAW stack high-water mark in bytes (the SDK API already returns
 * bytes; no *4 conversion), heap snapshot, and the all-heaps integrity
 * verdict. No heap allocation; modest stack use (~one log line). Returns
 * true when all heaps pass integrity. Callers must stop at the first
 * false and keep the previous catalog (never continue through known
 * corruption).
 * Two modes (see CONFIG_CHILLOG_DIAG_FULL_HEAP, default lean):
 * - full: today's behavior — per-stage integrity walk + snapshot + LOGI.
 * - lean: accumulate only (stage count, min high-water mark, callback
 *   microseconds); no heap walk, no snapshot, no UART. A single guarded
 *   snapshot is emitted by app_resources_diag_transition_done().
 * Lean is a display-overhead comparison, NOT a corruption repair: with no
 * per-stage walk, a recurring corruption would surface as the original
 * panic instead of a refusal. */
bool app_resources_diag(const char *tag);
/* True when full per-stage heap diagnostics are enabled (Kconfig).
 * Callers use it to skip their own trailing measurements in lean mode;
 * the transition report covers them. */
bool app_resources_diag_full(void);
/* Per-transition accumulator (reset at each Start/Stop/scan entry by the
 * caller via app_resources_diag_accum_reset; timings accumulate inside
 * app_resources_diag in both modes). No heap access, no UART, no locks —
 * safe to call from any task context, never from display ISRs (nothing
 * here belongs in an ISR). */
void app_resources_diag_accum_reset(void);
void app_resources_diag_accum_get(uint32_t *stages, uint32_t *min_hw,
                                  int64_t *total_us);
/* End-of-transition report (call once per Start/Stop/scan completion).
 * Full mode: one compact total-microseconds line (per-stage lines already
 * logged). Lean mode: ONE integrity check; on success one guarded snapshot
 * + compact line (name, stages, min high-water bytes, diagnostic
 * microseconds, key heap numbers, allocation-failure count); on failure
 * LOGE CORRUPT and false (caller arms the stale retry; recording and
 * finalized files are untouched). Returns the integrity verdict. */
bool app_resources_diag_transition_done(const char *name);

#ifdef __cplusplus
}
#endif
