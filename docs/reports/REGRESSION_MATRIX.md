# Regression matrix — LVGL 9.6.0 migration (COMPLETED host-side 2026-10-26; device run NOT RUN)

Date: 2026-10-26. Source commit `84517c8`. Host: Python 3.12.3, OpenCode v2.1.4, ESP-IDF 5.5.2 at `<local ESP-IDF install dir>` (activated via `export.sh`; xtensa-esp32s3-elf GCC 14.2.0, esptool v4.11.dev2).
Rule: PASS = demonstrated; FAIL = demonstrated breakage; BLOCKED = cannot run here (reason given); NOT RUN = deferred, needs device/steps below.
A green host check or a successful compile is NOT proof of correct readings, display, charging, or preserved data.

## Host / workflow gates (this session)

| # | Check | Method | Result | Evidence |
|---|---|---|---|---|
| H1 | Workflow structure | `python3 scripts/chillog/validate.py` | PASS | `{"status":"PASS","counts":{"skills":8,"agents":2,"commands":6,"helpers":4}}` exit 0 |
| H2 | Local baseline agreement | `python3 scripts/chillog/compatibility.py` | PASS (BASELINE_MATCH) | target esp32s3, flash 16MB, idf 5.5.2, lvgl 9.6.0 (lock `9.6.0~1` + vendored `include/lvgl/lv_version.h`), partitions match |
| H3 | Helper unit tests | `python3 -m unittest discover -s tests/agent_workflow -p "test_*.py"` | PASS | `Ran 48 tests … OK (~6.3s)` — full suite incl. Hotfix-01 bounded PolicyMutation fixture |
| H4 | SDK metadata | activated ESP-IDF 5.5.2 env (`export.sh`) | PASS | `version.cmake` 5.5.2; tools in `<local ESP-IDF tools dir>`; `idf_tool.py doctor` without env stays truthfully BLOCKED (IDF_PATH unset) — plan-only gate, not the build path |
| H5 | Build plan (no execute) | `python3 scripts/chillog/idf_tool.py build` | DRY_RUN (plan only) | Guarded runner keeps CM=0; configure now resolves (vendored `mdns` + gt911 `REQUIRES` fix). DRY_RUN remains plan-only by design |
| H6 | Real firmware build, manager path (activated `idf.py -C . -B build/chillog-agent build`) | PASS both | Baseline 9.4.0: 1894/1894, 0 errors, warning-clean project sources. 9.6.0: 1964/1964, 0 errors; warnings only: LVGL-internal deprecation `#warning`s + flag-API `-Wdeprecated-declarations` (see verdict). Toolchain GCC 14.2.0, esptool v4.11.dev2 |
| H6b | Guarded offline build, fixed runner + CM=0, no manager/network (activated `export.sh`, then `python3 scripts/chillog/idf_tool.py build --execute --trust-project-code`) | PASS | From-scratch configure + full compile; one link failure on missing `esp_lcd_touch.h` diagnosed (manager-injected yml dep invisible with CM=0) and fixed in-tree (gt911 `REQUIRES` + vendored `components/mdns`). Final with WF02+WF03: `Project build complete`, app 1,600,976 B (0x186DD0, 47% free), 0 errors. Runner guards unchanged |
| H7 | App size vs partition | `viewe_7.bin` vs `factory 0x2E0000` (3,014,656 B) | PASS | Baseline 1,545,152 B (0x1793C0, 49% free). 9.6.0: 1,596,096 B (0x1865C0, 47% free). Delta +50,944 B (+3.3%) |

## Functional regressions (source expectation vs demonstration)

| Feature | Expected behavior (source) | Test method | Result | Evidence / on-device steps |
|---|---|---|---|---|
| Sensor sampling | 1 Hz `sht45_read` (0xFD, 10 ms, SHT4x formulas); display updates on success | Code read `sht45.c`, `actions.cpp:30-93` | NOT RUN (device) | On device: observe temp/RH refresh each second; cover sensor to see change; capture log `T=… RH=…` |
| Invalid sensor reading | Missing/invalid, never fabricated/stale zero | Production `sht45.c` + host tests `tests/host/sht45` (10 cases) + firmware build | PASS host; device NOT RUN | Fixed: CRC-8 on both words (`ESP_ERR_INVALID_CRC`, outputs untouched); transport errors propagate; task exposes nan/-1 + `sensor_valid=false`, skips CSV/chart/thresholds, recovers automatically. Invalid-sample policy: no row is written; gaps mark missed samples. Device: disconnect/shield sensor, confirm UI flag + log gap |
| Logging start | Creates unique `/storage/logs/<start>--.csv` (never overwrites) with `#` threshold line + header; refuses when storage unavailable/full; chart cleared | Production `actions.cpp` + host tests `tests/host/log_session` (7 cases) + firmware build (0 errors) | PASS host; device NOT RUN | Refusals: storage unavailable, <8 KB free, header-write failure (temp file removed, it holds no session data). Device: start with valid RTC, unsynced RTC (`ID_` fallback + `_2` chain on collision), full FS; verify header via download |
| Logging stop | `fclose`-checked close + rename to unique `<start>-<end>.csv` (`_2…` on collision, never overwrite); temp name kept on close/rename failure | Production code + firmware build; rename-chain logic host-tested via `log_session_unique_path` | PASS host; device NOT RUN | Device: stop same-day (expect `-…_2.csv` if a session exists) and cross-day; verify rename; verify list order newest-first |
| CSV consistency | `timestamp,temp,humidity,temp_alert,humid_alert`; threshold `#` line; parser skips header, validates fields | Read sample `spiffs/logs/*.csv` + `chart_manager.c` parser | NOT RUN (device round-trip) | Host disposable check (allowed): copy a fixture CSV to /tmp, parse timestamp/columns/alert flags; Device: download session, check columns, alert `1` on threshold breach, empty fields otherwise |
| Storage-full handling | Clean refusal, no truncation/corruption; partial file kept, session stopped, never claims recording | Production `actions.cpp` (precheck + checked rows + fclose) + firmware build (0 errors) | PASS host; device NOT RUN (destructive — disposable fixture only, verified backup first) | Precheck: refuse start below 8 KB free. Mid-session: checked `fprintf`/`fflush` → stop, keep partial, `logging_active=false`. Host FS differs from SPIFFS (no journaling); durable unit = closed+renamed file. Power-loss during write may lose the tail — documented, not tested here |
| Time sync | Authority: browser > SNTP > RTC > unsynced fallback | Code read `pcf8563.c`, `app_wifi.c:124-154`, `web_server.c:256-281` | NOT RUN | Device: (a) cold boot with valid RTC → system matches; (b) STA connect → SNTP + TZ + RTC writeback; (c) POST `/api/time` → system+RTS update. Record all three clocks |
| Touchscreen navigation | 480x272 GT911, correct orientation; menus reachable | Code read `main.c` touch init + EEZ `screens` | NOT RUN | Device: tap each screen/edge; confirm no mirror/swap; record mis-touches |
| Charts | Temp+humid series + threshold lines, correct ranges/units | Code read `chart_manager.c:253-359` | NOT RUN | Device: load each sample CSV, toggle °C/°F, confirm ranges (−10..50 °C / 14..122 °F, 0–100%), no jank at max points |
| UI responsiveness | LVGL task unblocked; 20 ms tick, chart refresh via `lv_async_call` | Code read locking discipline | NOT RUN | Device: scroll chart + toggle logging; watch for stutter; capture tick overruns if any |
| Wi-Fi reconnects | AP+STA, retry ×5, RSSI, scan, NVS creds | Code read `app_wifi.c` | NOT RUN | Device: power-cycle AP, wrong password (expect `failed`), correct (expect `connected` + IP); confirm 5-retry cap, no hot loop |
| Browser downloads/exports | `/`, `/web/*`, `/logs/*`, `/api/list`, CSV download intact | Code read `web_server.c` + `spiffs/web/*` | NOT RUN | Device: from STA/AP IP: list sessions, download CSV, compare bytes to device copy; check `..` blocked (expect 404) |
| Backlight/lock | Brightness var → LEDC; 15 s idle → overlay; swipe ≥130 px <3 s unlocks | Code read `main.c`, `lock_screen.c`, `vars.c` | NOT RUN | Device: set brightness, idle 15 s, swipe short (stay locked) vs long (unlock), hold >3 s (relock path) |
| Battery indicator | Placeholder `0` (no gauge driver) | Code read `vars.c` | NOT RUN (by design) | Device: confirm it stays a placeholder; do NOT wire/energize pack (NOT APPROVED) |

## LVGL 9.4.0 → 9.6.0 migration verdict — DONE host-side 2026-10-26

- Files changed: `components/lvgl` 9.4.0 → official 9.6.0 (tag `v9.6.0`, commit
  `80ca777e`; pristine-tree check passed, no local mods existed); `dependencies.lock`
  (manager-refreshed:esp_lcd_touch Linux path + registry `lvgl/lvgl 9.6.0~1` metadata),
  `sdkconfig` (build-regenerated: LF endings, 9.6 Kconfig, 153 new `CONFIG_LV_*`
  defaults; `sdkconfig.defaults` untouched), `docs/agent-workflow/toolchain.json`
  (9.6.0), `scripts/chillog/compatibility.py` (new header path + `~suffix` parse),
  `tests/agent_workflow/test_workflow.py` (9.6.0 fixtures), this file,
  `DEPENDENCY_REVIEW.md`, `CURRENT_STATE.md`. No product-code changes: `main/`,
  EEZ source, 480x272 layout, `actions.cpp`/`vars.c` logic all byte-identical.
- Single supply kept: local vendored tree (build log `-- Component paths` proves it
  compiles; no `managed_components/lvgl` downloaded). IDF stays 5.5.2.
- Build evidence: 9.6.0 compiles 1964/1964 with 0 errors. All project-source warnings
  are the migration-guide-predicted flag-API deprecations (`-Wdeprecated-declarations`:
  `chart_manager.c:355`, `lock_screen.c:46,141,142`, generated `screens.c`/`eez-flow.cpp`
  sites) plus LVGL-internal `#warning`s. Flag-API migration (incl. generated files)
  is tracked follow-up, not part of this change — old API still works, removed in v10.
- Sensor CRC/error-handling: DONE (WF02). Session-loss fixes: DONE host-side
  (WF03, this change).
- WF03 (recorded-session preservation, DONE host-side): `format_if_mount_failed`
  is now false (mount failure preserves sessions, storage reports unavailable);
  recording/storage/file ops serialized by a log mutex (consistent log-mutex →
  LVGL-lock order); unique session filenames (`_2…`, never overwrite, host-tested);
  start refused when unavailable/<8 KB free/header-write fails; per-row
  `fprintf`/`fflush` and `fclose` checked (partial file kept, session stopped);
  file list degrades to "No logs" instead of stale. Provisioning is explicit:
  until 2026-10-25 full `idf.py flash` included `storage.bin @ 0x2F0000`
  (data-destructive) while routine app-flash (`app-flash_args`: only
  `0x10000 viewe_7.bin`) omitted it; since the 2026-10-25 correction
  (`FLASH_IN_PROJECT` removed) ordinary `idf.py flash` also omits storage and
  the standalone `storage-flash_args` op (`0x2f0000 storage.bin`) is the only
  provisioning path (manual authorized use; flash-args evidence read from
  `build/chillog-agent/`, no flashing executed).
- Correction 2026-10-25 (one-line `main/CMakeLists.txt` fix, guarded build
  exit 0, no flash executed): `FLASH_IN_PROJECT` removed, so ordinary
  `idf.py flash` (`flash_args` + `flash_project_args`) now lists only
  bootloader/app/partition-table — zero storage refs, sessions safe by
  construction. `app-flash_args` still lists only `0x10000 viewe_7.bin`;
  `storage-flash_args` still lists only `0x2f0000 storage.bin` (explicit
  provisioning, manual authorized use; no runner path writes storage and no
  new runner action was added); `storage.bin` (2,097,152 B) regenerated at
  build. `--full-flash` still requires `--ack-storage-overwrite` (conservative
  guard retained). SDK basis: ESP-IDF 5.5.2 `spiffs/project_include.cmake`
  builds the image as an unconditional `ALL` target and always creates the
  `storage-flash` target — only `flash` membership depended on the flag.
- Next on-device steps (NOT RUN — no device authorized): repeat the device column
  above; re-check 480x272 RGB565 rendering, GT911 orientation, EEZ screens, chart
  APIs, `RGB565A8` images, lock/threading, and a disposable storage-full fixture
  before calling the migration good. A green build is not proof of correct readings,
  display, charging, or preserved data.

## WF04 — ESP-IDF 5.5.2 → 6.1.0 migration verdict (DONE host-side 2026-10-26; device run NOT RUN)

Branch `wf04-idf6.1` (worktree `/tmp/opencode/chillog-wf04`), base `602567c`.
Host: Python 3.12.3, ESP-IDF 6.1.0 (`~/.espressif/v6.1/esp-idf`, tag v6.1,
commit `fff9895`), xtensa GCC 15.2.0, esptool v5.6.0. Rule unchanged:
PASS = demonstrated; NOT RUN = deferred, needs device/steps below. A green
build is not proof of correct readings, display, charging, or preserved data.

## Host / workflow gates (WF04)

| # | Check | Method | Result | Evidence |
|---|---|---|---|---|
| W1 | Workflow structure | `python3 scripts/chillog/validate.py` | PASS | `counts: skills 8, agents 2, commands 6, helpers 4`, exit 0 |
| W2 | Local baseline agreement | `python3 scripts/chillog/compatibility.py` | PASS (BASELINE_MATCH) | target esp32s3, flash 16MB, idf 6.1.0, lvgl 9.6.0, partitions match |
| W3 | Helper unit tests | `python3 -m unittest discover -s tests/agent_workflow -p "test_*.py"` | PASS | `Ran 48 tests … OK` (fixtures moved to idf 6.1.0) |
| W4 | Sensor host tests | `sh tests/host/sht45/run.sh` (production `sht45.c`, new-API stubs) | PASS | ALL PASS, exit 0 — same vectors: nominal 25.0 °C/50.0 %, CRC faults rejected outputs-untouched, transport faults, clamps 100 %/0 %, NULL, probe, recovery |
| W5 | Session host tests | `sh tests/host/log_session/run.sh` | PASS | ALL PASS, exit 0 (unchanged code) |
| W6 | Guarded 6.1 firmware build | fixed runner `build --execute --trust-project-code` (CM=0) | PASS | exit 0, 1994/1994 steps, 0 errors. App 1,682,192 B / 0x19AB10 (+5.1% vs 5.5), 44% of `factory 0x2E0000` free. Bootloader 21,120 B. Warnings: 2741 lines in 2 pre-existing kinds only (`-Wcpp` LVGL Kconfig; `-Wdeprecated-declarations` flag-API at the same sites as 5.5); zero warnings in main.c/sht45.c/pcf8563.c/app_i2c.h and actions.cpp/vars.c/app_wifi.c/web_server.c |
| W7 | Flash args (fresh `build/chillog-agent/`) | read generated args + images, no flashing | PASS | `flash_args` + `flash_project_args`: bootloader + partition-table + app only (zero storage refs). `app-flash_args`: app only. `storage-flash_args`: `0x2f0000 storage.bin` only. `storage.bin` 2,097,152 B regenerated. Ordinary flashing storage-free; explicit provisioning intact |

## Functional regressions (WF04 delta vs 5.5 baseline)

| Feature | Change under 6.1 | Test method | Result |
|---|---|---|---|
| I2C (GT911/SHT45/PCF8563) | One shared new-API bus (SCL20/SDA19, pull-ups, 400 kHz); touch IO + explicit speed; per-device handles | W4 host (SHT45 incl. CRC/transport/clamp/recovery) + W6 build (0 errors) | PASS host; device NOT RUN |
| RGB display/LVGL port | Panel struct (`in/out_color_format` RGB565, `dma_burst_size` 64); vendored `esp_lvgl_port` already 6.0-gated, unchanged; LVGL 9.6.0, PSRAM FB, bounce-buffer + avoid-tearing config unchanged | W6 build (0 errors, 0 new warnings) | PASS host; device NOT RUN |
| Wi-Fi/HTTP/mDNS/RTC/SNTP | No code change (already on `esp_sntp.h`, `WIFI_IF_*`; vendored mdns 1.9.1 compiled unchanged) | W6 build | PASS host; device NOT RUN |
| C library/stdio | `sdkconfig` retains `CONFIG_LIBC_NEWLIB=y` → zero stdio delta (PicolibC deferred) | W4/W5 host + sdkconfig read | PASS host; device NOT RUN |
| Partitions/storage | `partitions.csv` unchanged; ordinary flash storage-free (re-proven W7) | W2 + W7 | PASS host |

## Rollback / flash plan (documented, NOT executed)

- 6.1 app pairs with the 6.1 bootloader: flash as a set via ordinary
  `idf.py flash` (bootloader + partition-table + app; storage omitted).
- Rollback to 5.5.2 = reflash the preserved 5.5.2 set from the original
  checkout's `build/chillog-agent` (bootloader + app + partition-table).
  No erase needed; the storage partition is untouched by either ordinary
  flash; verified backup still required before any storage-changing operation.
- No flashing, serial, device storage, battery, or FreeCAD operations were
  performed. On-device verification (display/touch, sensor, logging, charts,
  Wi-Fi/browser, storage-full fixture) is NOT RUN and still gates calling
  this migration good.

## WF04 first device run — USB-powered first boot (2026-10-26, PARTIAL)

Authorized scope only: identification, application-only flash, 2×30 s serial
captures (WF04 ELF decoding). `/dev/ttyUSB0` (CH340 1a86:7523) released after
each step. No full flash/erase/storage provisioning/destructive tests.

| # | Check | Result | Evidence |
|---|---|---|---|
| D1 | Chip identification (read-only esptool) | PASS | ESP32-S3 QFN56 rev v0.2, MAC `[redacted]`, 16 MB quad flash 3.3 V; app `0x10000`+`0x19AB10` fits `factory 0x2E0000` |
| D2 | Pre-flash firmware state | OBSERVED (boot-loop) | Old 5.5.2 app: GT911 I2C transaction failed → `ESP_ERROR_CHECK(app_touch_init())` abort every boot. User confirmed no backup needed |
| D3 | Application-only flash | PASS | Guarded runner `app-flash`, exit 0; esptool wrote only `0x10000 viewe_7.bin` (1,682,192 B, hash verified). Bootloader/partition-table/storage untouched |
| D4 | WF04 boot identity | PASS | POWERON; preserved 5.5.2 bootloader; expected partition table; app `0347d64`, ESP-IDF v6.1; PSRAM 8 MB OK. No crash/abort/reboot in ~60 s |
| D5 | Touch controller (GT911) | RESPONDS, function NOT verified | ID `0x39,0x31,0x31`, config v65 under new I2C stack; init passed (old firmware failed here). Screen touch behavior awaits user |
| D6 | SHT45 sensor | PASS (presence) | Found at 0x44, task running, zero read-failure warnings. Live values await user (display/browser) |
| D7 | PCF8563 RTC | NOT FOUND (hardware) | Probe fail at 0x51; graceful unsynced fallback (`ID_*` files consistent). RTC hardware/wiring = separate scoped follow-up |
| D8 | Storage preservation | PASS | Mount OK; all 8 pre-existing sessions listed after app-flash; 17% full; monitoring on |
| D9 | Wi-Fi | PARTIAL | Init OK, saved `home-network` credentials found; no connect confirmation in window (range unknown — user check) |
| D10 | Chart/UI | PASS (load), WATCH item | 500 points + thresholds loaded; `task_wdt` IDLE1 fires ~every 5 s with `taskLVGL` in chart redraw — warnings only, UI alive, NOT diagnosed (candidate follow-up, separate scope) |
| D11 | Display/backlight | NOT verified | `ledc: GPIO 2 is not usable` warning only; screen rendering awaits user |

Awaiting user observation: display rendering, touch across screen, live
temperature/humidity, clock display, Wi-Fi/browser reachability. Do not retry
flash automatically; no merge until the user confirms the visual checks.

## WF04 runtime fix — UI saturation (2026-10-26, host-side; device retest PENDING user flash)

Device evidence: taskLVGL pegs CPU1 inside full-screen chart redraws
(`lv_draw_line` ← `draw_series_line`, 500-point × 6-series software draw);
IDLE1 starved → `task_wdt` fires every 5 s (warnings only, no panic);
display flashes, touch/labels frozen. No zero-delay busy loop in project
tasks; LVGL indev polling is automatic once the task breathes; GT911 reads
worked at init. Saturation unmasked (not necessarily caused) by WF04: the
old firmware never got past touch init on this unit.
Fix (all reversible; watchdog and its timeout unchanged):
- `sdkconfig.defaults`: `CONFIG_FREERTOS_IN_IRAM=y`,
  `CONFIG_RINGBUF_IN_IRAM=y` (6.0 moved them to flash; guide-prescribed
  restoration for this perf-critical task).
- `chart_manager_update_chart`: a 2-point threshold shortcut was tried and
  reverted before building — lv_chart draws only contiguous valid points,
  so sparse series would not render as full-width lines. Threshold cost
  unchanged; fix relies on IRAM placement + refresh bound.
- `CONFIG_LV_DEF_REFR_PERIOD` 33→66 ms (logger UI unaffected; also the
  indev poll period).
Not changed: full_refresh/tearing setup, touch path (verified polled),
SHT45 path (acquisition healthy), LEDC GPIO2 (root-caused benign: our own
`gpio_config` reserves the pin; LEDC still routes — verified in 6.1
`ledc.c`/`gpio.c`), partitions, runner/permissions.
Clock policy (no UI dependency): SNTP stays event-driven/async; new
`sntp_sync_cb` writes a present RTC only after trusted sync (valid year,
silent no-op without RTC); immediate write kept only for an already-valid
clock; unsynced sessions keep the honest `ID_` fallback.
Guarded rebuild: exit 0, 0 errors, app 1,682,176 B / 0x19AB00 (44% free);
warning inventory identical to pre-fix (2741 lines, same 2 kinds, zero in
touched files); flash args still storage-free (verified post-build).
Retest (needs user-run app-only flash + 5 min observation): stable UI
without TWDT fires, touch response, live sensor values, clock state,
Wi-Fi reachability. Re-verify from serial + user observation.

## WF04 five-minute no-reset capture (2026-10-26) — UI saturation NOT fixed

Guarded `app-flash` exit 0 (only `0x10000`, hash verified; bootloader,
partitions, storage untouched). Rebuilt at flash time, so the flashed app
reports `6ebd53d-dirty`, file SHA-256 `9a439de5…ff7768cd`.
Single 300 s no-reset capture (uptime continuous, no boot markers, no
crash/abort/reboot/panic in window):
- FAIL: 62 × `task_wdt` IDLE1 fires, exactly 5.0 s apart, taskLVGL always
  in `lv_draw_line` ← `draw_series_line` chart redraw. IRAM placement +
  66 ms refr did not break the saturation. Decoded evidence preserved in
  the runner output file for this run.
- PASS: `--no-reset` attach verified (no reset on connection); continuous
  uptime across the window.
- UNVERIFIED: numeric sensor readings (DEBUG-only, no warnings seen but no
  numeric proof), touch events, Wi-Fi/browser (radio off by UI design),
  SNTP sync, on-screen rendering.
No further flashing. Physical display/touch/values/clock/browser stay
pending user observation.

## WF04-UI01 — actual UI fault: LVGL heap OOM + silent assert spin — FIXED, device-proven (2026-10-26)

Demonstrated cause: 64 KB built-in LVGL heap OOMs inside `lv_draw_line` on
the first full redraw of the 500-point chart (crowded mode, ~20 KB transient
per series; TWDT PC 0x42065CC6 = `LV_ASSERT_MALLOC` line, addr2line-verified
on the flashed ELF). The default LVGL assert handler is an inline `while(1);`
(LVGL logging compiled out): taskLVGL spins forever holding the LVGL mutex —
IDLE1 starved (TWDT every 5 s, first at 6.5 s), esp_timer/sensor tasks wedged
on the mutex, touch never polled. Bisection: chart-off = 0 TWDT/120 s, LVGL
idle 97-100%, live samples; data-only (2 series) = same hang, 24 ms rebuild
(hang is in the redraw, not the build).
Fix (production chart intact): `CONFIG_LV_USE_CLIB_MALLOC=y` (system heap;
~20 KB line buffers spill to 8 MB PSRAM, small objects stay internal; no
static DRAM growth — a 128 KB static pool does NOT link — and no vendored
changes) + thresholds as `DRAW_POST_END` overlay (4 two-point lines replace
4 heap-heavy series; data series/ranges/scroll/live updates unchanged) +
kept rate-limited instrumentation (sensor 10 s, heartbeat 5 s, ui_tick 60 s,
chart timing). Watchdog/timeout unchanged. A 256 KB `lv_mem_add_pool`
candidate was tried and failed loudly at boot (TLSF pools capped by
LV_MEM_SIZE; abort before user code, no storage writes) and replaced same
session. Only `0x10000` ever written; bootloader/partitions/storage
untouched; 8 sessions preserved.
Automated acceptance, 300 s no-reset capture on app `824290c-dirty`
(`viewe_7.bin` 1,681,296 B / 0x19A790, file SHA-256
`b71cb447…537ea`, ESP-IDF v6.1; superseding bisection binaries
`43e06fd7…6c8b63ab6d` and `85d10486…5878f2f38` recorded in TASK_WF04_UI01):
- PASS: 0 task-watchdog events (was 62x/300 s on identical chart data).
- PASS: 62/62 heartbeats, idle 97-100%; 5/5 ui_tick summaries, no lock wait.
- PASS: 31/31 numeric samples, T ~23.3-23.4 C / H ~49.3-49.6%, 1 Hz,
  valid=1, zero read failures.
- PASS: no crash/panic/abort/reboot (monotonic uptime ~26-336 s).
- UNVERIFIED (user-gated): touch response, visible display quality; touch
  input events, Wi-Fi/browser (radio off by UI design), SNTP sync.
| D10 | Chart/UI | PASS (redraw + thresholds overlay + live path) | 500 points + thresholds render without TWDT; numeric samples live; touch/display quality awaits user |
| D11 | Display/backlight | NOT verified | `ledc: GPIO 2 is not usable` warning only; rendering awaits user |
| D12 | WF05 Precision theme (Dark default) | PASS (automated) | NVS fresh → Dark default applied pre-frame; 300 s no-reset: 0 TWDT/crash, 31 samples 1 Hz valid, 62 heartbeats idle 96-100%, heap ~7.84 MB stable; Light/unseen states user-gated |
| D13 | WF05 bindings preservation | PASS (static + boot) | `eez_project/*` + `main/ui/*` byte-identical; no draw→destructive-action dispatch exists; boot capture shows normal flow/chart/sensor activity |
| D14 | WF05 visual repair (icons/rail/lock) | PASS (automated) | Guarded build 0 errors, 0 warnings in touched files; app-flash 0x10000 only; 300 s no-reset: 0 TWDT/crash, 31×1 Hz valid samples, 63 heartbeats idle 88-96%, heap stable; rail overflow root-caused + fixed, Lucide ARGB8888 icons, per-state styling, rebuilt lock; visible acceptance user-gated |
| D15 | WF05 layout pass (tabs/date/axis/lock) | PASS (automated) | Grouped Menu via re-parenting (Flow untouched); measured rail captions (Start/Stop wording); same-day date collapse; 4 range-bound axis labels; DISABLED nav styling on Flow-owned state; lock + hint. Build 0 errors/0 touched warnings; app-flash 0x10000 only; 300 s no-reset: 0 TWDT/crash, 31×1 Hz valid, 63 heartbeats idle 90-93%, heap stable; visible acceptance user-gated |
| D16 | WF05 interaction-fix-v2 (lock/thumb, notices, threshold tx, Start-End seconds, /clock, 4-limit reload) | PASS (host + guarded build; device pending) | v2 patch applies clean on checkpointed v1 (`e098e9b`); preflight/applied-preflight PASS; same-agent review: invariants intact (130 px/3 s/15 s recognizer, 500-pt/2-series/overlays, CLIB/66 ms, 5 CSV cols, filenames, no history rewrite); one-line CMake deviation (CONFIGURE_DEPENDS reverted, script-mode illegal). Host: v2 focused checks + new in-repo `tests/host/ui_interaction/run.sh` ALL PASS; validate/compat/sht45/log_session/workflow ALL PASS. Guarded 6.1 build 0 errors, app 1,757,728 B/0x1AD220 (42% free), 0 touched-file warnings, log_period linked, app-flash only 0x10000. Device flash/monitor//clock/physical acceptance NOT RUN |
| D16b | WF06 Clear-hold + dashed limits (native) | PASS (host + guarded build; device pending) | Single-owner Clear gesture (Flow detached, 1 native cb, flow_events[27]==0); boundaries 2999/3000/9999/10000, exactly-once, over-hold/cancel/guard/failure paths, no accumulation; production dashed 6/4 overlay on real renders (in-range/out-of-range skip/coincident/close/°F/500-pt); Limits key fits. Build 0 errors, 0 touched warnings; suites ALL PASS |
| D16c | WF06 Precision website (embedded) | PASS (host + guarded build; device pending) | Canonical main/web/ (shell/themes/recordings/settings/clock), embedded via EMBED_FILES, routes before SPIFFS catch-all, MIME/no-store, /clock contract kept, textContent-only rendering; stale spiffs/web removed (samples kept). Host page/route/unit tests ALL PASS. Build 0 errors, app 2,042,448 B (32% free), byte-exact embed sizes, storage-free flash args. Served bytes + live HTTP need device proof |
