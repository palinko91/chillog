# WF13 — Safe background-loader handoff and responsive recording selection

Branch `wf13-ui-handoff`, worktree `/tmp/opencode/chillog-wf13`,
from verified master `a67eb947da0c07bfaa9263eadcb63d50194e07c4` (WF12 accepted).
One skill: esp32-firmware-engineer. Original checkout, recovery images,
worktrees, stash, credentials, recordings untouched.

## Observable outcome

- Selecting short → long → short → long stays responsive; long-file
  request-to-publication ~2 s is worker time, UI lock held only for
  ~20 ms rebuild + bounded snapshot apply, no 600 ms stall.
- Worker makes no LVGL calls (incl. `lv_async_call`); UI publication
  performs no filesystem reads; points/limits/period/filename/generation
  publish as one coherent result; latest wins; cancel/clear/delete/start
  transitions safe; failures keep current chart.

## Owning paths

- `main/log_period.{h,c}` — pure snapshot reader + UI-lock applier.
- `main/chart_manager.{h,c}` — thread-safe staging, period snapshot,
  timings, PSRAM policy.
- `main/app_flow_glue.cpp` — bounded request/result queues, one worker,
  UI-lock poll, no `lv_async_call` from worker.
- `main/main.c` — poll under existing `ui_tick` lock (one acquisition).
- `tests/host/ui_interaction/` — handoff/ownership/period-pairing coverage.

## Traced facts (OBSERVED, verified 2026-10-28)

- `chart_apply_async_cb` (glue) runs on LVGL task, does `fopen` +
  `log_period_select` (head+2 KiB tail, `fseek`/`fread`) before
  `chart_manager_apply_staged` + `chart_manager_update_chart`.
- `chart_load_worker` calls `lv_async_call` directly (no port lock).
  Vendored `components/lvgl/src/misc/lv_async.c:44-67` proves
  `lv_async_call` = `lv_malloc` + `lv_timer_create` (timer-list mutation),
  not a thread-safe mailbox.
- WF12 acceptance: 3,786-row `20261028-075537.csv` → 468 pts overview,
  req→pub ~2,010 ms, rebuild 20.2 ms, one 602 ms `ui_tick` lock-wait
  (establishes a wait, not its cause), Wi-Fi STA settled 89,079 free /
  39,828 min / 47,104 largest / 0 alloc-fail.

## Design

- `log_period_snapshot_t` (start/end/first/last + has_start/has_end, 20 B
  fields): `log_period_read_snapshot(FILE*, snap)` pure (bounded 2×2 KiB,
  restores `ftell`, no globals); `log_period_apply_snapshot(snap, filename)`
  UI-lock only (sets selection, active-recording override
  `s_selected=s_active` when names match, else file snapshot; preserves
  Start/End, Data/to, ID_/unsynced, `Recording...` semantics).
- Worker (already open FILE for two-pass scan) reads period snapshot
  alongside scan into worker-local PSRAM staging; UI apply copies
  snapshot under lock — no second `fopen`, no UI-task file I/O.
- Bounded ownership: request queue (len 4, filename copy per item, gen) +
  result queue (len 2, gen+filename+timings) + chart-manager mutex guarding
  `s_request_*`/`s_stage_*`/`s_staged_valid`; single worker (prio 3, 4 KiB,
  PSRAM staging, no per-selection alloc, no file-size buffer); double
  staging (scan buffer + publish buffer, both `EXT_RAM_BSS_ATTR`) so worker
  never overwrites a result the UI is consuming; latest wins via drain +
  gen re-validation at run, publish, and poll; clear/delete/start bump gen
  + invalidate under mutex; failures/queue-full/alloc-fail drop without
  stale publication or leak.
- UI poll `chart_handoff_poll()` (non-blocking `xQueueReceive(0)`, no FS,
  no blocking wait) called from existing `ui_tick_timer_cb` under the same
  `lvgl_port_lock` acquisition; on match: `apply_staged` (points+limits+
  period+filename+gen, one critical section) + `update_chart` rebuild.
  Worker sends via `xQueueSend(0)` (overwrite-oldest on full), never
  `lv_async_call`/`lv_*`/`port_lock`.
- Diagnostics (bounded, rare, thresholds unchanged): worker scan_us,
  req→pub latency, apply+rebuild us, existing `ui_tick` wait/run +
  `chart_update` enter/exit + heartbeat/resource snapshots; stack
  high-water on worker completion; 200 ms stall warning unchanged.

## Proof

- Host: new `test_chart_handoff.c` (no-LVGL-in-worker grep + no-FS-in-UI
  grep as build assertions, rapid short/long + stale, cancel mid-scan,
  clear/delete/start, queue-full, IO-fail, period/limits pairing, 50×
  repeat no-accumulation) with pthread deterministic interleavings;
  existing `validate.py`, `compatibility.py`, wifi/web/sht45/log_session/
  dhcp/resources/ui_interaction suites.
- Target: guarded 6.1 build (fixed runner, installed SDK), app-flash only
  `0x10000` after `logging=0` gate, boot + `--no-reset` short→long→short→
  long with per-phase timings, memory, alloc-fail, stack margin vs WF12.
- Preserve: 500-point cap, overview buckets, gaps, limits, C/F, website,
  CSV, Wi-Fi/boot-sync, observer, SDK/LVGL/pins/partitions; generated/EEZ
  untouched.

## Non-goals

No rendering-engine rewrite, no watchdog/threshold change, no merge/push/
CI, no storage-flash/erase/deletion, no battery work.
