# WF15b — LIVE navigation entry, Start/Stop off-UI-task, SHT45 wait, toolbar row, ID-fallback check

Branch `wf15-live-history-zoom`, worktree `/tmp/opencode/chillog-wf15`,
continuing from `7399870` (never from master). One skill: chillog-delivery.
Original checkout untouched. `logging=0` verified 2026-10-28 (idle,
T ~22.3/H ~46.2); re-verify before any flash. No merge/push/CI/
storage-flash/erase/cleanup.

Preserved: frozen history (rebuild 0 on-device), user CSV check, coherent
stop-while-history, 3,786→468 twin, handoff pairing/cancellation/resources.

## 1. LIVE entry (defect, root-caused)

`action_start_logging` never calls `update_log_files_list`, so the active
temp session has no list entry: Prev/Next walk saved files only and index 0
is the newest saved file. LIVE is unreachable until Stop finalizes it.
Fix: while logging, prepend one logical `LIVE` sentinel at position 0
(membership by sentinel, never by fs order/temp pattern/clock names);
saved files (minus the active temp name by identity) follow. Index 0 +
logging resolves to `show_live` (no open-file scan); same-file reselect
skips; LIVE-selected Stop transitions to the finalized file via the rename
map; history selection preserved by identity. Start refreshes the list
(LIVE@0 selected). No auto-return-to-LIVE, no acquisition pause. Delete
paths refuse LIVE; Flow delete-all/current refuse while logging (recordings
preserved). Proof: mapping unit tests + extended live/history integration
(500+ samples return-to-LIVE, stop from LIVE/history, rename, closed bytes).

## 2. Start/Stop off the UI task (holder established, node narrowed)

Port source proves `lvgl_port_lock(0)` blocks forever (recursive) and
taskLVGL holds it across `lv_timer_handler`, so button callbacks run with
the mux held. Start/Stop do synchronous SPIFFS writes there (mkdir/fopen/
header fflush; metadata fflush/fclose/rename + unique-stem probes +
opendir/stat scan) plus up-to-1000 ms log-mutex takes. Device phases prove
the ~1 s runs are FLOW on transitions (892,044/1,137,809 us; theme/poll/
rebuild ≤1.8 ms) with matching sensor waits. Fix: UI requests stay fast
(validate, bootsync-cancel, clock/stem snapshot, display/LED state,
chart clear, list refresh, enqueue); the sensor task (existing log-mutex
owner, never LVGL-held during FS) executes open/header/finalize/rename and
posts a completion; the existing ui_tick poll applies it (begin/finish/
renamed/list). Two len-1 queues, non-blocking sends, refusal (UI) /
retry-next-loop (sensor) — never silent latest-wins drops. Exactly-once via
pending slot + queue fullness; duplicate taps refused with truthful
pending/running/stopped state. Boot-sync cancel + request-time clock,
checked writes, failure paths (temp kept/removed as today) preserved.
Narrow phases added: eez_flow_tick vs tick_screen split; per-action
request latency + background FS breakdown. No threshold/priority change.

## 3. SHT45 wait (demonstrated, not assumed)

SDK SMP `pdMS_TO_TICKS` truncates: 15 ms → 1 tick at HZ=100 (WF14's fix was
a no-op; host stub used ceiling division and masked it). Datasheet SHT4x
tMEAS,h: typ 6.9 / max 8.3 ms; unready reads NACK the read header → the
observed sub-8 ms INVALID_RESPONSE signature. Fix: `pdMS_TO_TICKS(20)` = 2
ticks under both formulas → 10–20 ms elapsed, always ≥ 8.3 ms max, in the
sensor task (no LVGL/shared-timer blocking). Cadence (~1 Hz), gaps and
no-stale/no-zero policy preserved. Stub corrected to the truncating
formula + mapping regression tests (15→1 trap, 20→2, worst ≥ 8.3 ms).
The 617 ms outlier stays explicitly unresolved (preemption/I2C candidates).

## 4. Toolbar row (user screenshot: icons cover legend)

Zoombar becomes a normal-flow row above the canvas in the chart card:
right-aligned compact group with reserved height; no overlay on legend/
plot/axes/tooltips. Reset icon → circular arrow; aria-label `Reset view`,
title `Show full recording`. 40–44 px targets, focus, gestures, hover,
themes, seconds ticks, units/limits/CSV/summary preserved; no new deps.
Geometry checked at 320/390/430 px + desktop both themes with available
tools (no new screenshot infra); fixture DOM asserts order/no-overlay.

## 5. ID_002183.csv (check, don't invent)

Determine clock trust at session #1 Start (RTC absent; STA/SNTP state;
boot-sync cancel semantics). ID_ fallback is expected when the clock is
untrusted, including boot-sync-cancelled starts. Document; fix only a
demonstrated validity/identity defect; no renames, no fabricated dates.

VERDICT (2026-10-28, from `/tmp/wf15-300s-live.log`, old app `e0fc01a`):
EXPECTED fallback, no defect, no code change. Session #1 Start at uptime
~2184 s created `ID_002183-.csv` (uptime 2183 s) ~3 s after `Got IP` +
`Initializing SNTP` with no SNTP sync observed anywhere in-window; STA
IP is not trusted time, so the unsynced-clock branch correctly refused to
fabricate a date. Boot-sync cancel printed nothing (owner was not
BOOT_SYNC at 36 min uptime — a user/reconnect STA, not boot-sync), so no
cancel semantics involved. Stop renamed temp→`ID_002183.csv` coherently;
the file served over `/logs/ID_002183.csv` (browser check). Session #2
then opened timestamped (`20261028-154858-.csv`), proving the fallback is
per-session clock trust, not a stuck state. RTC absent at 0x51 (known
hardware state). No renames, no fabricated dates, no clock-guard changes.

## Proof & delivery

Focused regressions: real Prev/Next + refreshes while recording;
return-to-LIVE past 500 samples; stops from history/LIVE; rename/selection
stability; closed-file bytes; duplication/failure/pending; handoff/period/
chart contracts; sensor wait mapping; toolbar geometry/gestures. Separate
reviewable commits. Canonical suites + gates + final guarded 6.1 build.
Flash only after fresh `logging=0` (app-only `0x10000`, hash+identity;
if recording, leave it and report). Final bounded `--no-reset` capture for
user Start → 0→1→2→3→2→1→0 → history → Stop → Start (agent touches no
recordings). Report phased before/after, maxima, sensor/memory/alloc/stack
under comparable conditions. Checkpoint before tight context.
