# Task WF05-PRECISION-UI: native Precision theme (Dark/Light) + awake lock restyle

Status: REPAIR PASS in progress (branch wf05-precision-ui, worktree /tmp/opencode/chillog-precision).
Visual repair authorized by CHILLOG_WF05_VISUAL_REPAIR.md (2026-10-26):
native icon rail, fixed nav, themed states, rebuilt lock composition.
Implementation commits: icon-rail repair + zero-churn battery follow-up;
docs recorded in the commit closing this section.

## Stage 1 gate result (verified, not assumed)

- EEZ Studio GUI installed: `<local EEZ Studio install dir>\EEZ Studio.exe`.
  `--version`/`--help` probes return empty output, exit 0 — no scriptable/headless
  export available to this session. The supported route is the Windows GUI Build
  against workspace `<local EEZ projects dir>\Chillog\` (project + `src/ui/*`
  outputs byte-identical to firmware `main/ui/*` for screens.c/screens.h/ui.c;
  firmware `actions.h`/`vars.h`/`vars.c`/`actions.cpp` carry handwritten logic).
- Consequence: NO regenerated-code path available here. Do NOT fabricate
  `screens.c`/`ui.c`/`eez-flow.*` and do NOT hand-patch them. `eez_project/*.eez-project`
  and ALL of `main/ui/*` stay byte-identical (verified by diff at finish).
- Implementation route: narrow native bridge — new `main/theme_manager.*`
  (palettes from `palette.json`, NVS persistence, runtime styling of the existing
  `objects.*` tree + Appearance panel creation) plus restyle of the handwritten
  `main/chart_manager.c` colors and `main/lock_screen.c` drawing. EEZ named-style
  migration inside the `.ez-project` remains a user-with-GUI follow-up (smallest
  export step: open `<local EEZ projects dir>\Chillog\Chillog.eez-project` in
  EEZ Studio → Build → copy `src/ui/*` over `main/ui/*` except handwritten files).

## Observable outcome

- Dark (default) / Light palettes per `palette.json`, applied to main, Menu,
  dialogs, keyboard, chart/grid/thresholds, lock overlay; Appearance selector in
  Menu (appended Display panel, existing geometry untouched); choice persisted in
  NVS (`chillog_ui`/`theme`), restored before first frame, survives reboot.
- Spec geometry anchors (rail order preserved, larger date nav targets, legend,
  plot area) via idempotent runtime positioning; overlay geometry stays
  content-derived. All functions/bindings/flows preserved; no new deps, no SVG
  runtime, only +Montserrat 18 (measured footprint).
- Proven: host suites PASS, guarded 6.1 build 0 errors, app fits, flash args
  storage-free, app-only flash + 300 s no-reset run (0 TWDT, live samples,
  heap stats), repeated theme toggles without growth (host reasoning + device
  evidence where observable).

## Non-goals

EEZ-source restyle/regeneration, web dashboard restyle, battery/FreeCAD,
STA/clock/RTC fixes, destructive storage tests, merge/push/CI.

## Owned paths

- NEW: `main/theme_manager.h`, `main/theme_manager.c`,
  `docs/agent-workflow/TASK_WF05_PRECISION_UI.md` (this file).
- EDIT: `main/main.c`, `main/chart_manager.c`, `main/lock_screen.c`,
  `sdkconfig.defaults` (+1 font line), `docs/agent-workflow/CURRENT_STATE.md`,
  `docs/reports/REGRESSION_MATRIX.md`.
- FROZEN: `eez_project/*`, `main/ui/*`, partitions, `spiffs/*`, pins, CSV format.

## Risks / unknowns (block only dependents)

- Physical appearance/touch/lock-gesture verdicts need the user (both themes).
- No LVGL draw-event path reaches native delete/start/stop: verified — those
  actions are reachable only via button RELEASED + hold-time/`logging_active`
  guards (eez-project flow trace). No masking; nothing to fix here.
- LVGL pool stats meaningless under CLIB allocator; use heap_caps stats.
