# Task WF18: shared internal-flash + microSD storage (Stage 1)

Status: ACTIVE (packet + investigation; implementation next)
Branch/worktree: `wf18-sd-storage` (new) from `wf17-sd-boot-diag@658edd8`
  — carries the accepted NULL-queue fix; NEVER restart from older master.
User request: implement Stage 1 SD support per the 9-point spec after the
  boot baseline is understood (it is: WF17 proven on-target). Card is OUT
  now; earlier card-in captures are history, not current state.
Baseline: HEAD `658edd8`; flashed `78ce928` image SHA-256
  `bcd244a7…79923fba` (recovery at `~/chillog-recovery/wf17-78ce928/`).
  Empty- and saved-startup proven; SD mounting/recording unimplemented.

## Investigation results (source-read, no firmware changed yet)

Recording path (all verified in tree):
- Boot mount: `main.c app_spiffs_init()` → SPIFFS `/storage`, label
  `storage`, `max_files=5`, `format_if_mount_failed=false` (never formats).
- UI Start: `actions.cpp action_start_logging()` validates, snapshots
  stem/clock/thresholds, `cmd.dir="/storage/logs"`, enqueues; sensor task
  re-verifies (`esp_spiffs_info("storage")` + 8 KB floor) then
  `recorder_exec_start()` opens `<stem>-.csv`, writes header; rows via
  checked `fprintf`+`fflush`; any write failure stops the session, keeps
  the partial file, never claims recording continues (reuse for SD).
  Stop: `recorder_exec_stop(path, stem, "/storage/logs", ...)` finalize+rename.
  Binding already = full path in `s_current_log_path` — keep that pattern.
- Naming: `log_session.h` libc-only allocator; temp `<stem>-.csv`, final
  `<stem>.csv`, `_2.._100`, ENOENT-only free check, SPIFFS 32-byte budget
  (`/logs/<file>` incl NUL). FAT needs its own budget (LFN 255).
- Listing: `app_flow_glue update_log_files_list()` scans `/storage/logs`
  (`STORAGE_BASE_PATH`), publishes basenames; no LIVE entry while idle.
  Deletes build `/storage/logs/<name>` directly (3 sites + clear-hold).
- Chart: `chart_manager.c:713` hardcodes `"/storage/logs/%s"` — must route
  through the new resolver. Worker scan already FS-boundaried (WF13 gates).
- Website: `web_server.c` `STORAGE_BASE_PATH "/storage"`, `/api/list`
  scans `/storage/logs`, download `GET /logs/<name>` → `/storage/logs/<name>`.
- Capacity: `update_storage_fullness()` (`esp_spiffs_info`) → TFT var
  `sdcard_fullness_percentage`, 10-min `ESP_TIMER_TASK` timer (not LVGL).
  Arithmetic is 64-bit-safe (`used * 100ULL`).

Pin/peripheral compatibility (SOURCE observations; physical routing UNKNOWN):
- Candidate SD SPI (manufacturer 04_sd): MOSI 11 / MISO 13 / SCLK 12 / CS 10.
- Firmware uses: LCD data 1,3-9,14-16,21,45-48 + sync 39-42 + BL 2; I2C 19/20.
  10/11/12/13 appear NOWHERE in firmware sources (LCD/I2C/touch/sensor/RTC).
- Not ESP32-S3 strapping pins (0/3/45/46). RGB panel uses GDMA, not SPI;
  SPI2_HOST is free (SPI3 is octal flash/PSRAM — must NOT touch).
- `sdkconfig`: FATFS enabled but `CONFIG_FATFS_LFN_NONE=y` — 15-char stems
  REQUIRE LFN (`CONFIG_FATFS_LFN_HEAP=y`); `VOLUME_COUNT=2` suffices;
  4096 max-sector OK for 512 B media. SPI master driver available.
- Manufacturer example is NOT in the repo and will NOT be flashed (it
  writes a test file to the card). Installed ESP-IDF 6.1 `sdspi`
  driver/headers are the implementation reference (pinned SDK, read-only).
- Board revision + physical SD routing/schematic: UNKNOWN — user/schematic
  confirmation pending; no pin claim beyond source-compatibility.

## Design (one shared abstraction, new `main/app_storage.{c,h}`)

1. Boot mount (`app_main`, after SPIFFS, before touch/UI; bounded, fast-fail
   with no card): SDSPI SPI2_HOST MOSI11/MISO13/SCLK12/CS10, DMA auto,
   mount `/sdcard`, `format_if_mount_failed=false`, `max_files=5`.
   Card dir `/sdcard/chillog` (mkdir if absent; NEVER touch other card
   content; never format).
2. Health (no probe files on the card): mount OK + FAT type + free-cluster
   query OK. Write errors surface per-session via the existing
   write-failure path (stop + explicit error + partial preserved).
3. Destination pick (sensor executor, re-verified at Start): SD if
   healthy && free >= threshold; else internal if >= 8 KB; else refuse.
   `cmd.dir` carries the chosen dir (`/sdcard/chillog` vs `/storage/logs`);
   full path in `s_current_log_path` REMAINS the Start-time binding —
   no mid-session migration, removal/write failure stops that session
   with an explicit error (reuse actions.cpp failure block, dest-aware log).
4. Qualified identities: internal entries stay bare (`name.csv`, backward
   compatible = internal); SD entries qualified (`sd:name.csv`).
   Resolver validates (no `/`, no `..`, `.csv` suffix; SD confined to
   `/sdcard/chillog`) and maps to full paths for list/select/chart-scan/
   download/delete. Identical basenames on both stores cannot collide or
   retarget.
5. Browsing on both stores: merged list (newest-first across stores?
   keep per-store mtime sort, stable qualified order — decide in code,
   host-tested); chart worker resolves qualifier; LIVE/ownership/stale-gen/
   overview/period/limits logic untouched; CSV bytes identical on both.
6. Capacity per filesystem, 64-bit arithmetic: SPIFFS `esp_spiffs_info`;
   FAT `esp_vfs_fat_info("/sdcard")`. TFT icon kept; percentage var =
   active recording's store while logging, else preferred store (SD if
   healthy else internal); source discoverable via website badge + serial
   truth + TFT source text (new var or list affordance — decide in code,
   minimal UI diff, generated files untouched).
7. Delete scope (explicit BEFORE enabling across stores): single delete
   resolves qualifier (active session refused as today); delete-all covers
   BOTH stores' Chillog recordings only (`/storage/logs/*.csv` +
   `/sdcard/chillog/*.csv`), never the active session, per-store honest
   counts; never outside the Chillog dir.
8. Threading: mount at boot; capacity in the existing ESP_TIMER_TASK timer
   + sensor-executor queries (never LVGL); file IO in sensor/worker tasks
   only; chart poll stays FS-free (WF13 gates extended to the resolver).
9. Power-on insertion only (no CD pin in candidate set). No hot-swap claim.
   Removal mid-session → write/flush fails → existing stop-with-error path.

## Non-goals / boundaries

No format/erase/partition/BSP/version changes; no display-stack, resource,
CSV, Wi-Fi, clock changes; no manufacturer-example flash; no auto test
files or real-card deletions; no push/merge/CI/battery. sdkconfig delta is
exactly the LFN mode (+ Tuyển build-system normalization, recorded).

## Verification plan

- New `tests/host/storage/` (libc-only logic: qualifier parse/format,
  per-dest budget, capacity math inc. >4 GB-safe 64-bit, delete scoping,
  dest pick matrix, duplicate basenames) with disposable fixtures for
  missing/unusable/full/read-only media, fallback, LIVE/history, stale
  loads, downloads. Retain boot-poll empty-startup coverage.
- Affected suites: full `ui_interaction/run.sh`, log_session, sht45, wifi,
  web, validate, compatibility. Guarded 6.1 build exit 0, storage-safe
  flash args, zero touched warnings; memory (internal free/min/largest +
  alloc-fail) vs WF17 baseline (103323/39828/61440/0, radio-enabled).
- Target (user-coordinated, card OUT now): verify card FS type first;
  `logging=0` check; authorized app-only flash 0x10000; boot + `--no-reset`
  acceptance; user-created recordings to prove dest/browse/CSV round-trip.
  Keep boot-fix/SD/host/device evidence separate.

## Implementation progress (WF18 work, branch wf18-sd-storage @658edd8)

Shared core NEW: `main/storage_logic.{h,c}` (libc-only, host-tested):
qualified identities (`sd:name.csv` vs bare), resolver confined to the
Chillog dirs, qualifier inverse, per-store budgets, 64-bit capacity %,
Start-time pick (SD-first). ESP mount NEW: `main/app_storage.{c,h}`
(SDSPI SPI2 MOSI11/MISO13/SCLK12/CS10, mount `/sdcard`, no format, health
probe without card files, capacity via FAT/SPIFFS info, Chillog dir).
Integrations: boot mount + available-either-store (`main.c`); Start pick +
dest-bound stop dir + active-store getter + both-store deletes
(`actions.cpp`); merged list/scan-qualified-active/fullness per
active/preferred store (`app_flow_glue`); chart scan resolve
(`chart_manager.c`); list+download resolve (`web_server.c`); SD badge +
displayName (`web/app.js`, `index.html`); sdkconfig LFN_HEAP.
Host: new `tests/host/storage` (parse/resolve/qualify/budget/capacity/
pick/duplicates) + web `sd-stores` case + page badge test + strict-queue
runtime still green. Pre-existing host fixtures extended only (shared
queue stub aborts on NULL; `device_test_opendir` SD path; build.py TU
lists).
Proven: storage-logic ALL PASS; full ui_interaction run.sh exit 0 (73
PASS, incl. new sd-scoped-delete); web run.sh exit 0 (incl. sd-stores +
badge + displayName units); log_session/sht45/wifi/dhcp/resources/
validate/compatibility ALL PASS. Guarded 6.1 build exit 0, 0 new warnings
(only pre-existing generated-screens LVGL deprecations), app 2,210,960 B
/ 0x21ACD0 (27% free), app-flash only 0x10000, image SHA-256
`dd660130…49923fba` (unflashed build; includes LFN_HEAP: tracked
sdkconfig + defaults both updated, resolved config verified
`CONFIG_FATFS_LFN_HEAP=y`).
Memory baseline for target comparison (WF17 radio-enabled periodic):
internal 103323 / min 39828 / largest 61440, alloc_fail=0, heap ~7.55 MB.
Target memory + device gates pending user-coordinated testing (card OUT
now; verify FS type, logging=0, authorized app-flash, boot + no-reset,
user-created recordings for dest/browse/CSV round-trip).
Known residual: TFT shows qualified identities verbatim (incl. "sd:"
prefix and longer labels); physical routing/schematic unconfirmed
(source-compatible only); delete-all covers both Chillog dirs with
per-store logs (scope stated in code + packet).

## Next action (device testing, user-coordinated; no flash yet)

1. User verifies card filesystem type (FAT32 vs exFAT) on PC.
2. Confirm `logging=0` via short `--no-reset` capture, then authorized
   app-only flash 0x10000 (verify first, write only the app region).
3. Power-off → card in → power-on: boot + bounded `--no-reset` acceptance
   (no assert/reboot/panic/TWDT; sensors/UI/resources healthy; memory vs
   baseline 103323/39828/61440/0).
4. User-created recordings on SD (preferred) — prove destination truth,
   TFT browse, website list/badge/download, CSV round-trip byte-identical;
   internal fallback + delete scoping per packet. No auto test files, no
   formatting, no real-card deletions by the agent.
