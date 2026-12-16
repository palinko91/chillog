# WF15 — Independent live/history viewing, measured responsiveness, compact browser zoom

Branch `wf15-live-history-zoom`, worktree `/tmp/opencode/chillog-wf15`,
from verified tip `5b3b79b` (contains published master `a67eb94` + WF13/WF14).
One skill: chillog-delivery. Original checkout (`a67eb94` + staged WF12
deletions/reverts, `.vscode` change, mode-bit noise) untouched; no restore,
unstage or commit there. No merge/push/CI/storage-flash/erase/battery work.

User evidence (display-state, not storage proof): while recording, an older
closed recording's chart kept receiving new readings; the user-downloaded
older CSV showed no unexpected newer records. Verdict: display-state bug.

## 1. Live/history ownership (commit 1)

OBSERVED cause: `g_chart_data` is one shared buffer = live rolling buffer +
displayed view. `chart_manager_add_point()` appends every logged sample to it
and the sensor task rebuilds the chart from it — even while a historical file
is displayed. Recorded limits of a viewed file are written into the live
settings vars (`apply_threshold_stage`), so browsing also perturbs future
alert calculations. Selection is a numeric index into an mtime-sorted list, so
stop-time rename/re-sort silently retargets the viewed file.

Fix (identity separation, not refresh suppression):
- `s_live_data`: authoritative live rolling ring (PSRAM, 500 pt, bounded).
  `add_point` appends to live always; to the view only while showing live.
- `g_chart_data`: displayed view only. `show_live()` copies live→view
  (catch-up, no history mixed; wholesale replace, never a merge).
- Sensor task: status vars + `log_period_sample` always; chart rebuild only
  while showing live (history views stay frozen read-only snapshots).
- View thresholds: staged/recorded limits publish into a view snapshot used
  by the overlay/axis for history; live views keep reading the settings vars.
  Browsing never writes settings vars or alert inputs. Intentional edits
  preserved (vars remain the recording/alert source; new headers unchanged).
- `log_period`: active-name/selection-name accessors + `active_renamed()`
  for the temp→final transition. Selecting the active file shows live
  (never scans the open file); stopping while history is selected keeps the
  history view and closes the active session.
- List refresh preserves selection by filename (rename-aware), else index 0.
  Same-file reselection skips rescans.
- No full-file RAM copies; one extra bounded PSRAM block; no per-selection
  growth; 500-pt cap, overview, gaps, C/F, website, CSV, Wi-Fi/boot-sync,
  observer, SDK/LVGL/pins/partitions preserved; generated/EEZ untouched.

Proof: new `test_live_history` (production `chart_manager.c`+`log_period.c`,
fopen-redirected tmpfiles): start→view old short/long→new samples→return
live; stop-while-history; rapid/stale worker completions (pthread);
history-vs-active limit isolation; closed-file hashes unchanged +
active-writes-isolated + no cross-session points. Existing suites preserved
(handoff pairing expectations updated where they encoded var-writes).

## 2. Measured responsiveness (commit 2)

Existing captures (WF14 record): sensor LVGL-wait max 895,135 µs; `ui_tick`
run max 1,102,431 µs; 0 TWDT/panic; cause of both maxima unestablished.
Established by source read (no assumption): LVGL mux is recursive and held by
taskLVGL across `lv_timer_handler` (events+render+flush); tick/theme/poll do
no FS; lock order log→LVGL holds, chart-mutex try-only under LVGL, worker
touches neither LVGL nor log mutex (no circular dependency).

Correction (evidence-supported only):
- Phased `ui_tick` run timers: Flow / theme-sync / handoff-poll-apply /
  rebuild avg+max per 60 s window + named slow-phase WARN (>200 ms, existing
  threshold, once per window). Thresholds/window/watchdog unchanged.
- Sensor cadence: explicit rebuild-us phase split out of `held`.
- History-view rebuild skip (commit 1) removes the per-second
  ~4–21 ms LVGL critical section + full invalidation while browsing.
- No FS/network moved on assumption; no sampling/priority/render changes;
  no warning hidden. Unreproduced maxima / unmeasured phases (render/flush
  cost) reported precisely, not inferred.

Proof: host suites; phased numbers from the coordinated capture below.

## 3. Compact browser chart navigation (commit 3)

Replace Zoom in/out + ◀/▶ + full-width Reset with one compact top-right
toolbar: magnifier-plus, magnifier-minus, Reset/Fit icon buttons (inline SVG,
currentColor, Precision palette; 40–44 px targets; native buttons with
accessible names, titles, visible focus). Pan arrows removed.
- Desktop: wheel over the plot zooms recording time anchored at the cursor;
  button-drag pans; hover keeps tooltips; plot-only handling (legend clicks,
  page scroll outside, browser Ctrl/Cmd zoom preserved); pointer capture +
  release-outside/cancel/resize correct.
- Touch: pinch zoom + horizontal drag pan; vertical page scroll preserved
  (`touch-action: pan-y`); tooltips + buttons remain.
- One window: temp/humid/limits slice together; bounds + min-zoom valid for
  empty/short/long; Reset restores full recording; theme/unit keep the window
  where valid; summary stays full-recording; CSV/samples untouched.
- Close zoom: seconds on ticks (span-based, string slicing only); full
  timestamps stay in tooltips; timezone semantics unchanged.
- Reuse `zoomWindow` (buttons/reset/bounds) + vendored Chart.js; new pure
  `zoomAt`/`panBy` helpers; rAF-coalesced gesture renders (no per-event
  rebuild); no new deps/CDN/fonts/plugins/upgrades. Fix the sliced-window
  tick-index bug (`data.times[value]` → window `times[value]`).

Proof: node unit tests (zoomAt/panBy/clamp/ticks-seconds/themes/units/gaps/
limits/summary) + page tests (toolbar DOM/labels/focus, gesture lifecycle via
fixtures, legend intact); real-browser wheel/drag/reset inspection where a
real browser exists (no new screenshot infra; config assertions are not
rendered proof).

## Verification & delivery

Focused suites: live/history ownership + immutability; handoff/period/chart +
cancellation; browser window/gesture/ticks/themes/units/gaps/limits/summary;
`validate.py` + `compatibility.py` + affected suites. Guarded ESP-IDF 6.1
build (installed SDK, no installs) committed before flash. Authorized
guarded app-only flash after `logging=0` (plan preview, `0x10000` only, hash
+ identity, bootloader/partitions/storage/recordings/credentials/settings
preserved). Then ONE bounded `--no-reset` capture ≤300 s while the user
starts a recording, browses short/long history, returns live, stops while
viewing history (agent creates/deletes no recordings). Wi-Fi ON/STA-connected
parity; long file `20261028-075537.csv` (3,786 rows / 468 overview) unchanged.
Report: phased latency, lock/run maxima, internal free/min/largest, PSRAM,
alloc-fails, worker stack margin (verified units). Checkpoint before tight
context. Finish: commits, causes/fixes, exact checks, flashed identity,
before/after numbers, limits, one short user checklist. Host tests vs
rendering vs serial vs user observations kept separate.
