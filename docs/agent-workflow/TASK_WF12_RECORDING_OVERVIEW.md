# WF12 — Full-session recording overviews on the TFT

Branch `wf12-recording-overview`, worktree `/tmp/opencode/chillog-overview`,
from verified master `ebe42e3a0cd4765f9b73c884505ea2b27aa10b86` (clean;
original checkout's mode-bit noise + `.vscode` edit untouched).
One skill: chillog-delivery. Device runs accepted firmware `5b6a6d3`
(recorded; not re-verified from here).

## Observable outcome

- Saved CSVs with ≤500 data rows plot every row, with gaps as gaps
  (no zero-fill, no trace joining across missing readings).
- Longer saved CSVs plot a labeled overview (≤500 pts/series) spanning the
  whole period: endpoints kept, temp AND humidity extrema retained,
  chronological, honestly lossy.
- Live rolling 500-point view unchanged. MAX_CHART_POINTS=500, two series,
  dashed threshold overlay, CLIB/PSRAM profile unchanged. No CSV rewritten.

## Non-goals

No UI/Wi-Fi reinvestigation, no EEZ/generated changes, no partition/pin/
website/CSV-format change, no merge/push/CI, no storage flash/erase.

## Owning paths

- `main/chart_manager.{h,c}` — parser, scan/reduce core, staging+generation.
- `main/app_flow_glue.cpp` — selection ownership, worker task, async apply.
- `main/ui/actions.cpp` — invalidate on delete (start already clears).
- `main/theme_manager.c` — restrained overview indication only.
- `tests/host/ui_interaction/` — extended canonical harness (no new infra).

## Traced facts (OBSERVED)

- `parse_data_line` uses `strtok`: `col` counts tokens, not columns, so
  `ts,,53,,` shifts humidity into the temp slot; empty fields collapse.
- Invalid temp/humid and out-of-range values are stored as `0.0`
  (fabricated zero); both-invalid rows are discarded (traces join gaps).
- `(int32_t)(float*10)` in `update_chart` has no invalid mapping; NaN/Inf
  would be UB (today unreachable only because the parser zeroes/rejects).
- `chart_manager_load_csv` stops after the first 500 points; `log_period`
  tail scan already spans the full period (existing period test proves End
  past row 500 — the chart just never shows it).
- Selection path: `update_display_date` → `schedule_chart_update` (coalesced
  `lv_async_call`) → `update_chart_with_selected_file` runs the FULL scan
  synchronously **on the LVGL task**. A full-file scan there would block
  UI/timer callbacks — hence a worker task is required, not optional.
- Live path (sensor task: `chart_manager_add_point` + update under
  `lvgl_port_lock`) is separate and stays untouched.
- Supported gap primitive (vendored `lv_chart.h:26`): `LV_CHART_POINT_NONE`
  (`INT32_MAX`); draw code breaks lines at it (verified `lv_chart.c`
  1142/1160). Scaled values (≤1220) never collide with it.
- Point `timestamp` fields have no readers outside chart_manager; period
  labels come from `log_period`. `chart_manager_clear()` is called on
  recording start (actions.cpp:440); deletes go through
  `chillog_delete_selected/all_logs` → `update_log_files_list`.
- Threshold lines: empty value (`humid_upper=`) → `atof("")=0.0` + enabled
  (same zero-fabrication class as data; legacy files ship empty pairs).

## Design (commit 1: parser + reduction core, sync)

- Position-preserving field split (no `strtok` for data rows); strict
  `strtof` + `isfinite` + per-channel ranges (T −40..125 °C, H 0..100 %).
  Invalid → per-channel invalid flag; genuine `0`/`0.0` stays valid.
- `chart_data_point_t` gains `temp_valid`/`humid_valid`. Both-invalid rows
  with a timestamp are KEPT as gap points. Timestamp-less rows still skipped.
- `chart_manager_display_value(float, valid, is_temp)` pure helper maps
  invalid → `LV_CHART_POINT_NONE`, valid → scaled int; `update_chart` uses
  it (no float→int cast of non-finite anywhere).
- Threshold values: empty/malformed → key ignored (never zero-enabled).
- Two-pass bounded scan (`rewind` between): pass 1 counts data rows with the
  same row classifier; pass 2 fills. N≤500 → every row (full detail+gaps).
  N>500 → 124 equal-sample-count buckets × up to 4 extremum rows
  (temp-min, temp-max, humid-min, humid-max; values are real recorded rows,
  deduped, chronological) + forced first/last rows → ≤498 points.
  Buckets are equal in sample order (≈ uniform time at fixed log interval);
  equal x-spacing therefore stays honest; no dates fabricated.
- Gap rule: all-invalid buckets emit one NONE point; sub-bucket gaps may be
  absorbed (documented; view is labeled overview, never lossless).
- `chart_manager_load_csv` keeps its signature: scan → staging → apply
  (threshold vars applied exactly as today, on the caller task).

## Design (commit 2: background ownership + indication, async)

- `request_saved_load()` (LVGL task) bumps generation, snapshots filename.
  Worker task (prio 3, 4 KB stack, notify-driven, created lazily once) runs
  `run_pending_load(gen)`: scan into PSRAM staging (`EXT_RAM_BSS_ATTR`,
  second 52 KB block), gen-checked every 128 rows + yield; fopen/scan
  failure → staged untouched. Success → heap `gen` + `lv_async_call`.
- Apply callback (LVGL task): re-open file for `log_period_select`
  (bounded head+2 KiB tail); failure → drop staged, keep current chart.
  `apply_staged(gen)` applies only on generation match, then glue calls
  `update_chart`. Stale/rapid/clear/delete/start transitions can never
  overwrite the current view or live data.
- Invalidate: inside `chart_manager_clear()` (covers recording start) +
  both delete functions in actions.cpp (covers delete-to-empty where no new
  request follows). Selection changes self-invalidate via new generation.
- Worker never calls LVGL nor writes EEZ/log_period vars (thresholds applied
  on LVGL task from staged raw values).
- Overview indication: `theme_sync_dynamic` appends ` (overview)` to the
  period values when `chart_manager_is_overview()` (ASCII-only, bounds-
  asserted by the harness `check_labels` guard).

## Proof

- New `test_chart_overview.c` (production `chart_manager.c`, tmpfile
  fixtures): empty/1/499/500/501/long; independent missing channels;
  genuine zero; nan/inf/abc/out-of-range; consecutive gaps; post-500 temp +
  humid spikes incl. near-end; chronological/endpoint/cap/gap assertions;
  C-source values stay Celsius; rapid/cancel/IO-fail/transition protocol;
  live rolling 600→500 order. Old tests updated where they encoded the
  first-500 bug (justified in commit message).
- Harness: overview render (bands still 3+3 dashed), NONE readback at gaps,
  overview label present/absent, °F overview rebuild, unit-refresh kept.
- `validate.py` + `compatibility.py` gates; guarded 6.1 build; authorized
  app-only flash with logging-inactive gate, memory + load evidence.

## Checkpoints

the two development checkpoints (commit 1; commit 2 + flash).
