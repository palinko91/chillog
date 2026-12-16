# Current state

## Release snapshot (2026-12-16)

- The public repository history is a **single root commit**
  (`feat: secure and sanitize public Chillog release`). Earlier development
  history was intentionally replaced; commit hashes quoted in retained
  task packets are archival references to that replaced history.
- This file replaces a long internal session diary. Session-level device
  records (flash logs, serial captures, network observations from one
  development machine) were removed during privacy sanitization; the
  durable engineering decisions and results are summarized below. Task
  packets (`TASK_*.md`) are retained as the design/acceptance record.
- Firmware: ESP32-S3, ESP-IDF 6.1.0, vendored LVGL 9.6.0, 480x272 RGB565
  TFT with GT911 touch, SHT45 temperature/humidity sensor, PCF8563 RTC,
  shared I2C0 bus on SCL20/SDA19.
- Optional MAX17048 battery monitor included (read-only; see
  `TASK_MAX17048_DIAG.md`). Physical battery power design remains
  **NOT APPROVED** — see `docs/hardware/POWER_REVIEW.md`.

## Product summary

- Chillog is a temperature/humidity logger. It records timestamped CSV
  sessions with units, timestamps, and threshold flags, browsable on the
  touchscreen and through the ESP32-hosted web dashboard (chart view,
  settings, LIVE follow, CSV/image export).
- Recording storage is on microSD (FAT32/exFAT via a project-local FatFs
  override whose divergence from the pinned SDK is gated by an override
  verification test), with the internal SPIFFS image as fallback and for
  the served web assets. New logs prefer SD, then internal storage.
  Recorded sessions are never silently overwritten.
- The device access point is `*Chillog*` at the product-default
  `192.168.4.1`, also reachable as `chillog.local`. Station (STA) mode,
  boot-time clock sync, and AP fallback are product features; user Wi-Fi
  credentials are entered on the device Settings page and stored only in
  the device's own NVS.
- Ordinary `idf.py flash` (app-flash) deliberately omits the SPIFFS
  storage image, so routine updates cannot overwrite recorded sessions;
  the storage image is still built and explicit storage provisioning is a
  separate, acknowledged operation. Formatting an SD card is an explicit,
  guarded owner operation shared by TFT and web.

## Architecture decisions (distilled)

- **UI ownership:** `eez_project/Chillog.eez-project` is the UI source.
  Generated `main/ui/screens.c`/`ui.c` remain consistent with it; the
  handwritten native layer (`main/theme_manager.c`, actions, flow glue)
  owns presentation (themes, layout anchors, locks) without changing
  EEZ Flow behavior. The TFT is 480x272 RGB565; GPIO8/9 are LCD data.
- **Sensor integrity:** the SHT45 path validates CRC and conversion
  timing; a failed read is missing/invalid data (explicit placeholders on
  TFT/web), never a fabricated zero. Actual fitted-sensor identity is
  documented as user-confirmed SHT45 (see `POWER_REVIEW.md`).
- **Chart/catalog memory:** the EEZ catalog is published from PSRAM-owned
  memory after a boot-loop/OOM failure mode was found with large cards;
  chart loading is backgrounded with explicit ownership so a selection
  cannot race a still-loading file, and reduced "overview" rendering of
  very long recordings is labelled as such on the TFT.
- **Recording ownership:** one owner arbitrates recording start/stop,
  selection, and LIVE/history views; limits are read-only while a
  recording is owned; the browser LIVE follow, Resume, and freeze
  behaviors follow the same state machine as the TFT.
- **Clock authority:** a single guarded SNTP owner updates the RTC
  (timezone initialized before first sync, invalid epochs rejected);
  boot-time sync is time-boxed with AP fallback, and the radio turns off
  by design when no sync window/connectivity is needed.
- **Wi-Fi reliability:** a pinned, host-tested DHCP server behavior and
  bounded station policies (attempt budgets, randomized-MAC tolerance,
  AP kept alive during station trouble) — see `TASK_WF07_WIFI_BOOTSYNC.md`
  and the `tests/host/dhcp` / `tests/host/wifi` suites.
- **Web security model:** every read and mutation endpoint is gated by
  request-authority checks (live serving identity + same-origin for
  mutations); Content-Type parameters are parsed quote-aware; CSV chart
  parsing is strict about fields/bounds; SD format/delete operations run
  under an explicit owner with admission checks shared by TFT and web.
- **FatFs:** project-local override of the SDK FatFs (minimal, documented
  hunks) enabling exFAT; `components/fatfs/verify_override.py` gates
  divergence from the pinned SDK v6.1 sources.
- **Battery monitoring (optional):** `main/max17048.c` polls
  VERSION/VCELL/SOC read-only every 10 s in its own task, publishes an
  explicit validity snapshot, drives the existing EEZ
  `battery_percentage` variable only on valid polls (TFT shows `%`, else
  `n/a`), and exposes `battery_valid`/`battery_pct`/`battery_v` on
  `/api/health` (nulls while unavailable). No register writes, no
  quick-start/calibration. This is software only; it does not approve
  any battery wiring (see `POWER_REVIEW.md`).

## Verification status

- 16 host suites under `tests/host/` cover sensors, Wi-Fi/DHCP, web
  handlers/pages, storage, format, RTC/clock, live feed, log sessions,
  resources, synthetic generation, stress, FatFs exFAT, UI interaction
  (native 480x272 renders through production theme code), and the
  MAX17048 monitor. Run any suite with `tests/host/<name>/run.sh`.
- Offline workflow checks: `scripts/chillog/validate.py` (structure) and
  `scripts/chillog/compatibility.py` (toolchain/partition agreement).
- Firmware builds go through the guarded runner
  `scripts/chillog/idf_tool.py build` (dry-run by default; ESP-IDF 6.1.0
  per `toolchain.json`). A green host/build gate is not proof of correct
  readings, display, or charging safety on hardware.
- During development the firmware was device-verified across recording,
  storage, formatting, chart, web LIVE, settings, and sync flows using
  authorized, guarded app-only flashes; those session logs were internal
  records and are not published.

## Open gates

- **Battery power design NOT APPROVED:** charger/boost model, protection
  path, cell topology details, gauge grounding (common GND pads must not
  bypass protection), VDD-to-Bat sensing for 1S, and USB power isolation
  all remain open. No battery pack should be energized from this
  repository alone; see `docs/hardware/POWER_REVIEW.md`.
- **On-target MAX17048 accuracy** (reading vs measured cell voltage under
  load) has not been established by this release process; the monitor is
  host-tested and build-proven only.
- Ordinary app-flash protects recorded sessions by construction, but
  storage-changing operations (full flash, SD format) remain destructive
  by design and require explicit authorization and backups.

## Contributor notes

- Start from `AGENTS.md`, this file, and the relevant `TASK_*.md` packet.
  Hardware-facing work also needs `docs/hardware/BASELINE.md` and
  `POWER_REVIEW.md`.
- `.vscode/`, `.cache/`, Eclipse metadata, and test binaries are
  gitignored local artifacts — do not commit them.
- Never flash, erase, or format storage as a routine debugging step;
  prefer app-only builds and host suites first.
