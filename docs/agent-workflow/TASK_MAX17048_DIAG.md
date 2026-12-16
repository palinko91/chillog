# Task MAX17048-DIAG: read-only gauge detection and measurement

Status: ACTIVE
User request:
Narrowly scoped MAX17048 diagnostic for Chillog (detection and measurement
first; detection/measurement only). Context: gauge physically connected but
battery percentage does not update; published firmware has a placeholder
battery variable; verify whether any MAX17048 reader exists. Battery contacts
were temporarily hand-held: no powered testing until the user confirms stable,
insulated connections. Primary reference:
https://www.analog.com/media/en/technical-documentation/data-sheets/max17048-max17049.pdf
Baseline commit and dirty paths:
HEAD `a67eb94` (detached), NOT the `06f1bbde` tip named in the request; the
tree carries extensive uncommitted work (see `git status --short`: modified
`main/*`, `tests/host/*`, deleted TASK_WF12 files, staged CURRENT_STATE
deletions). No fetch/pull performed; no newer/local work touched or reconciled.
New/owned paths below are strictly additive except one hook line in
`main/main.c`.
Observed problem or desired behavior:
- OBSERVED: no MAX17048 reader exists in firmware. `main/ui/vars.c:17-19`
  holds `s_battery_percentage = 0` with a trivial getter/setter; the only
  writers are the EEZ Flow binding (`main/ui/ui.c:1192`) and nothing calls
  `set_var_battery_percentage` from sensor/clock/network code (grep-verified).
  The status bar honestly shows "n/a" (`main/theme_manager.c:71,832-836`:
  generated % label hidden, native "n/a" label).
- OBSERVED: shared bus is I2C0 SCL20/SDA19 (`main/app_i2c.h`, created once in
  `main/main.c:272-288`, used by SHT45/PCF8563/GT911). GPIO8/9 are LCD data
  (`EXAMPLE_LCD_GPIO_DATA0=GPIO_NUM_8`, `DATA3=GPIO_NUM_9` in `main/main.c`):
  never use them for I2C.
- OBSERVED: battery proposal NOT APPROVED (`docs/hardware/POWER_REVIEW.md`):
  gauge front/rear GND pads are common (bridging them can bypass a low-side
  protection switch), VDD-to-Bat must be retained for 1S sensing, charger/
  protection/topology/USB isolation unknown.
Acceptance conditions:
1. Source/wiring assumptions verified and recorded (this file + report).
2. Minimal read-only diagnostic exists: probe 0x36 only with bounded timeouts;
   read VERSION 0x08 / VCELL 0x02 / SOC 0x04 as MSB-first 16-bit words;
   decode per datasheet (VCELL (raw>>4)*1.25 mV, SOC raw/256 %); report raw
   words, voltage, SOC, per-transaction errors. No reset/quick-start/cal/model/
   config writes. Missing/failed stays unavailable, never fabricated 0%.
   I2C work runs in its own FreeRTOS task (never LVGL/timer callbacks).
3. Host decoding + error-path tests pass; guarded ESP-IDF 6.1 build passes.
4. No UI/recording/partition/pin behavior changes; no flash/monitor/storage/
   hardware action runs here. Target 60 s capture stays USER-GATED (secure
   contacts + logging=0 + explicit flash authorization required first).
Non-goals:
No battery UI integration, no recording-contract changes, no formatting/
deletion/charging/discharging experiments, no regression retests, no branch
cleanup, no publication, no Arduino-scanner replacement, no bus recreation.
Owned paths:
`main/max17048.h`, `main/max17048.c`, `tests/host/max17048/*`,
`docs/agent-workflow/TASK_MAX17048_DIAG.md`, `main/main.c` (one hook line +
one include), `docs/agent-workflow/CURRENT_STATE.md` (handoff note only).
Relevant skill (one primary):
battery-charger-fuel-gauge-integration (gauge ground/VDD sensing rules,
read-only sensing with explicit unavailable states, no protection bypass).
Evidence already available:
AGENTS.md, CURRENT_STATE.md, BASELINE.md, SECURITY.md, POWER_REVIEW.md,
skill notes, `app_i2c.h`, SHT45/PCF8563 drivers, `vars.c`, `theme_manager.c`
battery "n/a" path, pin defines in `main.c`.
Unknowns that block only dependent actions:
Exact breakout model/revision + product link/photos; what its 3V/VIN, battery
terminals, VDD jumper and GND pads actually connect to; charger/boost/protection
topology, cell spec, B-/OUT- arrangement; multimeter voltage at gauge Bat/GND;
whether VIN pull-ups are at 3.3 V logic. NONE of these block software prep;
they gate only the powered target test.
Implementation steps (short):
1. Add `main/max17048.{h,c}` (decode + probe/read + bounded diag task).
2. Hook `max17048_diag_start()` in `app_main` after `action_sensor_init()`.
3. Add `tests/host/max17048/` focused tests + `run.sh`.
4. Run: new suite, `validate.py`, `compatibility.py`, guarded 6.1 build.
5. Report; stop. Ask the user only for the wiring unknowns + test go-ahead.
Focused checks and expected result:
`tests/host/max17048/run.sh` ALL PASS; `validate.py` PASS;
`compatibility.py` BASELINE_MATCH (idf 6.1.0); guarded
`idf_tool.py build --execute --trust-project-code` exit 0, 0 errors, flash args
storage-free (app-flash only `0x10000`).
Hardware/serial/storage/network actions already authorized:
None in this session. No flash/monitor/storage-write/hardware/network action
is authorized here; the target test needs fresh explicit authorization plus the
user's secure-contacts confirmation.
Data preservation / rollback:
Diagnostic performs zero storage/NVS writes and never touches the logging
path. Rollback: delete the owned new files + revert the one `main.c` hook
hunk; application-only reflash of the prior image; no erase, storage untouched.
Stop condition:
Stop after the diagnostic code + host proof + build proof + handoff report.
Do NOT flash, monitor, or integrate the on-screen battery display.
Next action:
Implement the diagnostic, run focused checks + guarded build, update
CURRENT_STATE.md, hand off with the wiring questions and the gated test plan.

## Production integration addendum (2026-12-16, supersedes the stop condition above)

The diagnostic was recovered from the old detached checkout and integrated
as optional production monitoring; the original diagnostic task/API is
unchanged. Added on top of it:

- `max17048_poll_once()` / `max17048_get_battery()` / `max17048_monitor_start()`:
  10 s periodic polls in a dedicated FreeRTOS task on the shared I2C0 bus,
  an explicit validity snapshot, and EEZ `battery_percentage` publishing
  (rounded/clamped) on valid polls only — failed polls leave the variable
  untouched and mark the snapshot invalid (never a fabricated 0 %).
- `main/main.c`: `max17048_monitor_start()` after `action_sensor_init()`.
- `main/theme_manager.c`: the generated % label is styled into the battery
  slot and toggled per tick from snapshot validity; invalid/absent shows
  the native `n/a` label instead (hard-coded always-`n/a` removed).
- Web: `/api/health` gains `battery_valid`/`battery_pct`/`battery_v`
  (nulls while unavailable); the dashboard shows `Battery NN% · V` or
  `Battery n/a`, polled every 10 s. Recording/CSV contracts unchanged.
- Tests: monitor poll/snapshot/publishing cases in
  `tests/host/max17048/`, battery-visibility scenario in
  `tests/host/ui_interaction/`, and `/api/health` battery cases in
  `tests/host/web/` (null and valid paths through production handlers).

Still true and unchanged: the gauge is OPTIONAL, the driver is read-only
(no register/config writes), and the physical battery proposal remains
NOT APPROVED (`docs/hardware/POWER_REVIEW.md`). No physical compatibility
is claimed by this software integration.
