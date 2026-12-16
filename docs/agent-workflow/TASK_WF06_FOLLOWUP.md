# Task WF06-followup: Wi-Fi reliability + 3 presentation corrections

Status: ACTIVE
User request: (1) Wi-Fi becomes unavailable after enabling — diagnose actual
cause (screen-off coincidence NOT established) and fix: OFF-by-default,
explicit ON persists across lock/backlight-off/inactivity/menu/recording
changes, STA failure must not kill AP, manual OFF stops radio+services with
no delayed restart, no ON-persistence across reboot; (2) evenly spaced
3-cell chart legend (Temperature/Humidity/Limits, centered groups, °C/°F,
drawn dashed swatch); (3) Clear short-release text without the tofu square
("Nothing deleted") + glyph/clipping audit; (4) clock controls embedded in
Settings (one action, /clock kept compatible, single implementation).
Baseline commit and dirty paths: `54a31fd` (clean) in /tmp/opencode/chillog-wf06,
branch wf06-usability-web. Others untouched.
Observed problem or desired behavior: user-reported Wi-Fi loss after enable
(cause unknown); "Released □ nothing deleted" tofu (em-dash missing from
Montserrat 14? verify); legend cells uneven; clock needs extra navigation.
Acceptance conditions: requested-ON survives lock/off/STA-fail (proven by
serial + live HTTP across screen-off); explicit OFF stays off; defaults OFF;
dash thresholds + Clear still accepted; legend equal cells both themes/units;
Clear messages use covered glyphs, boundaries unchanged; Settings clock sets
time in one click, /clock compatible; existing suites + guarded build green;
app-flash + 300 s no-reset green.
Non-goals: LVGL upgrade, NVS ON-persistence, keeping display awake,
timeout inflation, EEZ regen, merge/push/CI, folder cleanup, battery work.
Owned paths: main/app_wifi.{c,h}, main/web_server.{c,h}, main/main.c,
screen/lock power paths, main/theme_manager.{c,h}, main/clear_hold.c,
main/web/*, tests/host/{ui_interaction,web}/, docs.
Relevant skill (one primary): chillog-delivery.
Evidence already available: v2+WF06 host suites green; guarded build green;
300 s stability green; Wi-Fi radio off-by-default by design.
Unknowns that block only dependent actions: on-device touch/HTTP reachability
(user-gated); whether the phone leaves the AP vs device-side loss.
Implementation steps (short):
 1. Trace wifi_state writers + radio/server/mDNS lifecycle; add concise
    event-driven diagnostics (no passwords, no polling spam).
 2. Fix measured cause minimally; host-test state machine incl. OFF-stays-off.
 3. Legend 3-cell layout + both-theme/unit renders; Clear text fix + glyph audit.
 4. Settings clock controls (reuse /api/time contract); /clock compatible.
 5. Suites + guarded build + app-flash + 300 s monitor incl. screen-off HTTP.
 6. Docs + commit(s); physical checklist left to user.
Focused checks and expected result: extended run.sh suites ALL PASS;
validate/compat/sht45/log_session/workflow ALL PASS; build 0 errors, fit,
no new warnings; flash app-only; monitor 0 TWDT/panic, valid samples,
stable heap; live HTTP across lock/off if testable from here.
Hardware/serial/storage/network actions already authorized: CH340
/dev/ttyUSB0 app-flash + bounded --no-reset monitor; preserve/finish active
recording before reset; no full-flash/erase/storage writes/real deletions.
Data preservation / rollback: app-flash only; recordings never deleted by
tests; rollback = app-flash 70abb77 image.
Stop condition: acceptance proven or only user-gated physical/network checks
remain.
Next action: trace Wi-Fi enable/disable/start/stop paths.

## Latest user observations (2026-10-26, after `3f3844f`, pre-review)

USER-OBSERVED (on-device, reported by the user; NOT host-test results):
- Legend spacing is still visually unacceptable: on the TFT,
  Temperature/Humidity look crowded while Limits looks isolated.
  (Discrepancy vs host evidence: native 480x272 renders place group
  centres at chart-local 72/216/360 with even 144 px cells and passing
  bounds/glyph audits. The renders are host LVGL output, not display
  proof — the reviewer should treat the on-screen photo as ground
  truth for spacing.)
- The phone CAN connect to the Chillog AP, but the website then fails
  to load. (Narrows the fault: AP association works; the failure is at
  or above the HTTP/serving layer, not the radio/AP bring-up. No
  serial log of an enabled-radio session exists yet.)
- The Wi-Fi problem remains unresolved. Previous radio-OFF runtime
  captures (0 TWDT, stable heap, valid samples) prove serial stability
  with the radio OFF only; they establish nothing about network
  reliability. AGREED — kept as an open gate, not a pass.

What this changes for review scope: please compare the previously
working web/network implementation (pre-WF06: SPIFFS-served pages,
prior URI/handler wiring) against the WF06 serving path
(`main/web_server.c` EMBED_FILES table, `/` + `/web/*` handlers before
the SPIFFS catch-all, handler cap 12->16, no-store, MIME table) and the
WF06-follow-up `main/app_wifi.c` state machine. No new firmware was
built or flashed for this publication task.
