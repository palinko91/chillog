# WF14 — Sensor timing, invalid display, TFT scaling, browser explore

Worktree `/tmp/opencode/chillog-wf13` (branch `wf13-ui-handoff`, HEAD `cf64715`;
flashed `1d5fce8`, binary `c4619358…`, docs-only diff to HEAD).
One skill: sensor-driver-integration. Original checkout, recovery images,
staged work, existing CSVs untouched.

## Observable outcome

- No NaN-temp/0%-humidity confusion during recording: confirmed timing +
  invalid-display defects fixed; unavailable readings explicitly shown;
  genuine 0% humidity still displays as 0%.
- TFT temperature axis follows the data (live current ±10 °C stable;
  saved valid min/max + padding; humidity fixed 0–100 %); labels, plot
  ranges and threshold overlays agree.
- Browser chart supports zoom/pan/reset with easy hover (timestamp +
  temperature + humidity per point); timestamp spacing and NaN gaps kept.

## Traced facts (OBSERVED)

- `main/sht45.c:83`: `vTaskDelay(pdMS_TO_TICKS(10))`; `sdkconfig`:
  `CONFIG_FREERTOS_HZ=100` → 1 tick = 10 ms quantum; `vTaskDelay(1)`
  waits for the next tick boundary (0–10 ms elapsed), NOT a guaranteed
  10 ms. Comment claims ~9 ms conversion. Short waits risk pre-conversion
  reads → `INVALID_CRC`/`INVALID_RESPONSE`.
- `main/ui/actions.cpp:58–174`: sensor loop 1 s; success publishes vars +
  (if logging) SPIFFS row + live point + locked chart rebuild; failure sets
  temp `NAN`, humidity `-1.0f`, valid false, no row/point, `log_tick=0`.
- EEZ labels: temp `current_temp + unit` (NAN → "nan"), humidity
  `"RH " + current_humidity + "%"` (int var; invalid −1 → "RH −1%").
  Lock screen already shows "Waiting for sensor" when invalid.
- TFT ranges fixed: temp −10..50 °C / 14..122 °F, humidity 0..100 %;
  axis labels fixed strings; overlay maps with the same fixed bounds.
- Browser `renderChart`: category labels = recorded timestamps (spacing =
  sample order), NaN gaps (`spanGaps` unset → gaps), default tooltips,
  no zoom/pan/reset controls.

## Design

- SHT45: wait `pdMS_TO_TICKS(15)` (2 ticks at 100 Hz = 10–20 ms elapsed,
  always ≥ conversion); comment records the 1-tick guarantee defect.
  Log command-to-read elapsed us + `esp_err_to_name` on every failure
  (error type already logged; add elapsed); DEBUG success line gains
  elapsed. No protocol/CRC/formula change.
- Cadence: per-tick timings (read, LVGL-lock wait, log-mutex wait,
  fprintf+fflush, chart rebuild) accumulated; INFO summary every 60 ticks
  + immediate WARN on log-mutex timeout (existing) — no threshold or
  watchdog change.
- Invalid TFT: `theme_sync_dynamic` (under LVGL lock, after Flow) overrides
  the two status labels only while `!valid || !finite(temp) || humidity<0`:
  temp `--°C`/`--°F`, humidity `RH --%`. Valid path untouched (genuine 0 %
  still `RH 0 %`). Generated `screens.c`/`ui.c`/EEZ project untouched.
- TFT ranges: `chart_manager` computes the temp range per rebuild —
  live (`logging=1`): current ±10 °C (F: ±18) expanded to visible valid
  history + enabled thresholds, integer-snapped with 1° hold hysteresis;
  saved: valid data min/max ∪ enabled thresholds + padding
  (max(1 °C/2 °F, 10 % span) per side, min-span guard), integer-snapped.
  Humidity stays 0–100 %. Shared statics feed plot ranges, axis labels
  (via getters) and the threshold overlay map. Empty/no-valid falls back
  to the previous fixed ranges.
- Browser: windowed view `[lo,hi]` over full arrays (spacing/gaps kept);
  buttons Zoom in/out, Pan ◀/▶, Reset; tooltips `mode:index, intersect:false`
  with title=timestamp and per-dataset `Temperature: X °C / Humidity: Y %`
  (`no data` for NaN, limits lines skipped in tooltip via filter).
  Pure `zoomWindow()` helper in `app.js` (node-tested); DOM wiring only in
  `index.html`. No new deps, no CSV/format change.

## Proof

- Host: sht45 transport mock (short-wait regression: 1-tick may elapse <8 ms
  by phase; 2-tick always ≥10 ms), invalid-display (valid 0 % vs invalid),
  live/saved range math incl. hysteresis/padding/empty/fallback/°F,
  label/overlay agreement, web zoom/hover units; existing suites preserved.
- Target: guarded 6.1 build; app-only flash after `logging=0` gate;
  boot check; user-started `logging=1` + selection switches under bounded
  `--no-reset` captures with phased timings, memory, alloc-fail, stackHW.
  Measured results reported separately from visual checks.

## Non-goals

No Wi-Fi/design/chart-reduction reinvestigation, no EEZ/generated edits,
no partition/pin/SDK changes, no merge/push/CI, no storage-flash/erase/
deletion, no battery work.
