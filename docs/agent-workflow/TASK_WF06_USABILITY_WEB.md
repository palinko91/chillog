# Task WF06: usability + web — Clear progress, dashed limits, Precision website

Status: ACTIVE
User request: (1) Clear hold-progress card (0–10 s fill, 3 s/30% + 10 s markers,
release-dispatched single/delete-all, guards, honest results); (2) dashed chart
limit overlays via vendored LVGL dash; (3) redesigned Precision website served
from the app image (recordings/settings/clock shell, theme in browser,
period display, dashed web limits, safe rendering), no storage-flash.
Baseline commit and dirty paths: `6e88694` (clean) in new worktree
/tmp/opencode/chillog-wf06, branch wf06-usability-web. wf05-precision-ui,
/tmp/opencode/chillog-wf04 and the original checkout untouched.
Observed problem or desired behavior: Clear hold has no progress feedback and
its release dispatch lives in Flow bytecode (thresholds 3 s/10 s); limit
overlays are solid lines in the same colours as data; website (SPIFFS) does
not match Precision UI and cannot update via app-flash.
Acceptance conditions: native Clear tests (2999/3000/9999/10000 ms, exactly-
once, cancel paths, active-recording guard, failure messaging, no timer/cb
accumulation); dashed-overlay production-code tests + both-theme renders
(close/coincident limits, unit change, 500 points); website tests (nav, theme
persistence, clock link, Wi-Fi forms, selection, empty/error states, CSV/
image export); existing suites + guarded 6.1 build; 300 s no-reset monitor;
app-only flash; served-asset identity verified on device.
Non-goals: EEZ regenerated edits, LVGL upgrade, 500-point threshold series,
new NVS keys for web theme, generic upload endpoint, storage-flash/erase,
merge/push/CI, folder cleanup, battery work.
Owned paths: main/clear_hold.{c,h} (NEW), main/chart_manager.c,
main/theme_manager.{c,h}, main/ui/actions.{cpp,h}, main/web/* (NEW canonical
pages), main/web_server.c, main/CMakeLists.txt (EMBED_FILES only),
spiffs/web (remove stale page duplicates, keep chart.js), tests/host/
ui_interaction/*, docs (CURRENT_STATE, REGRESSION_MATRIX, this file).
Relevant skill (one primary): chillog-delivery.
Evidence already available: Clear Flow path (PRESSED/RELEASED → node 27;
actions delete_current/delete_all in actions.cpp:255/271, no result
reporting, no logging_active guard); SW renderer honors dash_width/gap
(lv_draw_sw_line.c:118); overlay draws 4×2-pt solid lines width 2
(chart_manager.c:279); handler cap 12, currently 10 registered; SPIFFS
serves /, /web/*, /logs/*.
Unknowns that block only dependent actions: on-device touch rendering and
real phone/AP HTTP reachability (user-gated); exact Flow bytecode release
thresholds (not decoded — native re-implements 3000/10000 ms per user spec,
Flow Clear events detached at runtime like the v2 threshold precedent).
Implementation steps (short):
 1. chart dash (6/4) + out-of-plot clamp + legend key; extend native tests.
 2. clear_hold module (monotonic ms, card UI, single-owner dispatch, guards,
    result states); detach generated Clear cb at runtime; extend tests.
 3. website (recordings/settings/clock) + embed serving + MIME/cache/order;
    host tests with fixtures; update clock-JS test to new source.
 4. Suites + guarded build + app-flash + 300 s monitor + served-asset check.
 5. Docs + commit(s); physical checklist left to user.
Focused checks and expected result: extended run.sh ALL PASS; validate/
compat/sht45/log_session/workflow ALL PASS; build 0 errors, fit + warnings
delta explained; flash_args app-only; monitor 0 TWDT/panic, valid samples,
stable heap.
Hardware/serial/storage/network actions already authorized: CH340
/dev/ttyUSB0 app-flash + bounded --no-reset monitor (existing guards);
recording must be finished/preserved before any reset; no full-flash/erase.
Data preservation / rollback: app-flash only; recordings never deleted by
tests (host fixtures disposable; no on-device delete-all test); rollback =
app-flash wf05 image (70abb77).
Stop condition: acceptance proven or only user-gated physical/network checks
remain.
Next action: implement chart dash + legend key.
