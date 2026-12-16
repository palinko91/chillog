# UI interaction host regression tests

Focused host checks for the WF05 interaction fixes (continuous lock-thumb
motion, compact notices, transactional threshold editing, recording Start/End
with seconds, honest historical ranges, `/clock` sync page, four-threshold
reload). Adapted from the supplied `chillog-interaction-fix-v2` validation
pack (file bytes verified against its `manifest.json`; only the `--repo`
default was pointed at this checkout). The external package remains the
provenance source; this directory is the canonical in-repo replacement.

## Run

```sh
bash tests/host/ui_interaction/run.sh
```

Optional overrides: `CHILLOG_UI_BUILD` (harness objects, default
`/tmp/chillog-ui-interaction`) and `CHILLOG_UI_RENDERS` (PPM renders, default
`/tmp/chillog-ui-renders`). Needs system `gcc`/`ar`/Python 3; `node` only for
the embedded clock-JS check (reported SKIP when absent, never a pass).

## What runs

1. `build.py` compiles the vendored LVGL 9.6 sources plus the production
   `theme_manager.c`, `lock_screen.c`, `log_period.c`, `chart_manager.c`,
   `clear_hold.c`, generated `screens.c`
   and Lucide descriptors into `visual_review` (host fixtures only).
   `chart_manager.c` is compiled with `-Dfopen=chillog_harness_fopen` so the
   production loader reads disposable host tmpfiles (v2 precedent);
   `clear_hold.c` with `-DCHILLOG_HOST_VIRTUAL_TIME` so its monotonic clock
   reads virtual LVGL tick time instead of the ESP timer.
2. `visual_review <renders>` asserts bounds, captions, Play/Stop glyphs,
   four-field pointer key sequences (incl. partial `28.` decimals, comma,
   negative/°C, invalid input), Save/Cancel/contextual Back, 60 theme cycles,
   unchanged 130 px recognizer, and writes both-theme PPM renders. It also
   exercises the actual production limit overlay on real renders (dashed 6/4
   gap structure vs solid data, out-of-range skip, coincident/close/°F,
   500-point cap) and the production Clear-hold gesture with mocked deletion
   callbacks (2999/3000/9999/10000 ms, exactly-once dispatch, cancel/guard/
   failure paths, no accumulation, zero Flow dispatches; `overlay-*` and
   `clear-hold-*` renders in both themes).
3. `test_chart_loader.py` compiles the production `chart_manager.c` loader
   (with `log_period.c`) against disposable 1901-row CSV tmpfiles: 500-point
   cap, end found beyond plotted points, all four thresholds restored,
   metadata comments never enabling threshold overlays.
4. `test_clock_api.py` compiles the actual `/api/time` helpers from
   `main/web_server.c` with HTTP fixtures: fragmented reads, size bounds,
   malformed/overflow/out-of-range epochs, failed clock, absent RTC. The host
   clock is never changed.
5. `test_clock_client.js` executes the exact embedded `/clock` page script
   with DOM/fetch fixtures (explicit click only, string-epoch contract).
6. `test_clear_decide.c` unit-tests the pure Clear-hold decision boundary
   (`clear_hold_decide`, no LVGL): 2999/3000/9999/10000.
7. `test_log_period.c` unit-tests production `main/log_period.c`: strict
   calendar/leap-day validation, seconds, legacy bounds, unknown/interrupted
   times, active/historical selection, preserved `FILE` position.
8. `test_device_state.py` compiles the real EEZ engine, generated screens,
   native `actions.cpp`, variables, recorder, catalog, chart and period code
   together. It covers pending/failed Start, pending Stop, Stop from LIVE or
   history, LIVE return with matching period, stale result rejection,
   selection retention during a pending load, an unknown clock, the real
   Prev/Next path (0→1→2→3→2→1→0) with >500 live samples, loading text, and
   no directory scans during UI Start/Stop completion. Each scenario checks
   the closed fixture CSV hash. Only ESP hardware/time and sensor-loop
   command execution are fixtures; no host clock or device is changed.
9. `test_recorder.py` exercises real background stdio and UI completion in
   a fresh disposable directory. `test_live_nav.py` runs the real EEZ
   Prev/Next buttons with simulated recorder transitions. Both are now part
   of this canonical runner, alongside live/history and handoff tests.

## Limits

The visual-only harness substitutes EEZ evaluation and ESP services. The
integrated state and navigation tests execute the actual EEZ engine; ESP
hardware, sensor execution and task scheduling still use host fixtures.
These tests are not an ESP emulator or physical display proof. ASan/UBSan
cover the integrated application. Alignment checking alone is disabled for
the unchanged generated EEZ asset translation units, whose packed 32-bit
image is not 8-byte aligned for an x86_64 host. Handwritten code retains
alignment checks. Process-lifetime LVGL/thread fixtures are excluded from
leak checking; this is not an exhaustive leak or task-race proof.
Target gates stay separate: guarded ESP-IDF build, app-only flash, bounded
`--no-reset` monitor, real `/clock` HTTP round-trip, and physical
touch/appearance acceptance.
