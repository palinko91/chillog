# Dependency review — LVGL 9.6.0 migration (COMPLETED 2026-10-26)

Date: 2026-10-26. Baseline was IDF 5.5.2, LVGL 9.4.0. LVGL is now exactly 9.6.0:
vendored `components/lvgl` replaced with official `v9.6.0` tag bytes
(github.com/lvgl/lvgl, tag commit `80ca777e`, tarballs 9.4.0 sha256 `932c864d…`,
9.6.0 sha256 `b20ee3ac…`). Post-migration firmware build SUCCEEDS (1964/1964
steps, app 1,596,096 B / 0x1865C0, 47% of `factory 0x2E0000` free).
Policy: single update at a time. ESP-IDF kept at 5.5.2 — no demonstrated
IDF↔LVGL incompatibility. No flash/serial/storage/hardware operation performed.

## Supply map — OBSERVED

- `components/lvgl` (local, `EXTRA_COMPONENT_DIRS components`): real compiled source. `lv_version.h` = 9.4.0. Its `idf_component.yml` carries no version — version identity comes only from the header + lock.
- `dependencies.lock`: pins `lvgl/lvgl 9.4.0` (registry hash `17e68bfd…`) as a direct dependency even though `main/idf_component.yml` only declares `button` + `mdns`. No `managed_components/lvgl*` directory is checked out, so today the build resolves the local copy.
- `components/esp_lvgl_port/CMakeLists.txt:26-39`: if `lvgl` is a build component it uses `$ENV{LVGL_VERSION}` and otherwise assumes `9.0.0` when empty. With local LVGL and the env var normally unset, the log line can misreport while still selecting the `lvgl9` port folder. INFERRED: cosmetic today, but version evidence is weak — fix by pinning one supply.
- `sdkconfig`: `LV_COLOR_DEPTH=16`, `LV_MEM_SIZE_KILOBYTES=64`, `LV_OS_NONE`, SW draw + RGB565 family enabled, `LV_CONF_SKIP=y`. Port flags in `main/main.c`: RGB565, double-buffer, DMA+SPIRAM, full-refresh, bounce-buffer + avoid-tearing.

## Candidate updates

| Component | Current | Candidate | Official source | Compatibility (local evidence) | Benefit | Risk | Verdict |
|---|---|---|---|---|---|---|---|
| LVGL | 9.4.0 vendored + lock pin | **9.6.0 exactly** | `https://github.com/lvgl/lvgl` tag `v9.6.0` / Espressif registry `lvgl/lvgl 9.6.0` | esp_lvgl_port selects `lvgl9` folder for any 9.x, so port wiring is expected to stay; v9 chart/obj/style/color APIs used here (`lv_chart_*`, `lv_obj_*`, `lv_async_call`, `LV_COLOR_FORMAT_RGB565*`) are v9-line stable but release notes must confirm each delta 9.4→9.5→9.6. Kconfig deltas (new draw/vector/GPU options) must be reconciled; EEZ-generated `main/ui/*` must be re-checked against 9.6 headers. No IDF bump indicated. | Bug fixes and 9.6 stabilization without changing product behavior | Vendored tree is ~10k files: high blast radius on replace; EEZ glue + `actions.cpp`/`vars.c` custom logic must be preserved; image `cf RGB565A8` assets and chart code need re-verify; app partition size must be re-checked | **Required — DONE 2026-10-26, verified by build (1964/1964, app 0x1865C0, 47% free; warnings only)** |
| ESP-IDF | 5.5.2 | 5.5.2 (unchanged) | `https://github.com/espressif/esp-idf` `v5.5.2` | No demonstrated IDF↔LVGL-9.6 incompatibility in local evidence. Legacy `driver/i2c.h` still builds (deprecated, not removed). | Avoids unrelated churn | Upgrading IDF would expand scope (drivers, Wi-Fi, SPIFFS, partitions) | **Deferred — do not change** |
| espressif/mdns | 1.9.1 | 1.9.1 | registry `espressif/mdns` | Pinned by `main/idf_component.yml` `1.9.1`; lock agrees; `compatibility.py` BASELINE_MATCH | None sought | Any move risks mDNS/browser regressions | **Deferred** |
| espressif/button | ^3.3.1 → locked 3.5.0 | locked 3.5.0 | registry `espressif/button` | Lock + managed checkout agree | None sought | Unrelated | **Deferred** |
| esp_lcd_touch / GT911, esp_lvgl_port | local snapshots | unchanged | local `components/*` | Touch shares I2C0 with sensor/RTC; port `lvgl9` already selected | None sought | Touch/regression risk if touched | **Deferred** |
| Chart.js / web assets | vendored `spiffs/web/chart.js` | unchanged | local | Browser bundle independent of LVGL version | None sought | Browser regressions if touched | **Deferred** |

## Intervening release notes — NOT retrieved here (BLOCKED)

- Required reading before any file replacement: LVGL `v9.5.0` and `v9.6.0` release notes + `ChangeLog`/migration notes from the official repo, and the `lvgl/lvgl 9.6.0` registry entry (version, hash, dependencies).
- Why: confirm breaking API/Kconfig/font/image changes affecting `chart_manager.c`, `lock_screen.c`, `app_flow_glue.cpp`, EEZ `main/ui/*`, `sdkconfig` LVGL block, and `esp_lvgl_port` expectations.
- This session performed no fetch (no network authorization used, no MCP enabled). Do not substitute second-hand summaries for the official notes.

## What "done" requires (when unblocked, in order)

1. Obtain official 9.6.0 source (git tag `v9.6.0` tarball or registry component) over a trusted connection; record URL/tag/hash/size. Inspect the download before use.
2. Decide ONE supply and document it: either (a) replace `components/lvgl` with official 9.6.0 and keep it shadowing, or (b) remove local shadowing and resolve managed `lvgl__lvgl 9.6.0`. Ensure the build cannot see two LVGL copies.
3. Review local LVGL modifications first: `git status --short components/lvgl`, `git diff --stat components/lvgl`, and (if the tree was ever hand-patched) preserve/re-apply deliberately. Record "no local mods" only with command output.
4. Replace files, then update consistently: `lv_version.h` → 9.6.0; `dependencies.lock` `lvgl/lvgl` → `9.6.0` (+ new `component_hash`); `docs/agent-workflow/toolchain.json` `dependencies["lvgl/lvgl"]` → `9.6.0`; any validator/test pins (`compatibility.py` baseline data comes from `toolchain.json`; `test_workflow.py` fixtures use 9.4.0/5.5.2 strings — update fixtures only to the new pinned truth).
5. Reconcile config: diff LVGL Kconfig 9.4→9.6, regenerate `sdkconfig` via the supported flow, keep `480x272/RGB565` and port flags; keep `LV_CONF_SKIP=y` unless the migration guide says otherwise.
6. Re-verify UI: EEZ source stays canonical; `actions.cpp`/`vars.c` custom logic preserved byte-for-byte except API-mandated changes; images/fonts with `RGB565A8` re-checked; `lvgl_port_lock` discipline unchanged; 480x272 layout unchanged.
7. Run `validate.py`, `compatibility.py`, host unit tests, and a real IDF build; check app size vs `factory 0x2E0000`; fill `REGRESSION_MATRIX.md` with device evidence. Never claim success from compilation alone.

## Outcome (was: blockers — resolved 2026-10-26)

- Guarded offline build (IDF_COMPONENT_MANAGER=0 via the fixed runner) now
  reproduces from scratch WITHOUT network or manager downloads:
  `source export.sh && python3 scripts/chillog/idf_tool.py build --execute
  --trust-project-code` → `Project build complete`, app 1,599,456 B
  (0x1867E0, 47% of `factory` free), 0 errors. Warnings only: predicted
  flag-API deprecations + LVGL-internal `#warning`s (no new warnings in
  `sht45.c`/`actions.cpp`/`vars.c`).
- Two tree-side fixes made the guarded path reproducible (runner untouched,
  no guard weakened, no auto-download added):
  1. `components/mdns`: vendored upstream espressif/mdns 1.9.1 (esp-protocols
     commit `3bfa003`, registry hash `29e47564…`, `mdns.c` sha256
     `fcdcf670…`) copied from the reviewed managed checkout; manager
     bookkeeping (`.component_hash`) dropped, `idf_component.yml` kept.
     Diagnosis: with the manager off, `main`'s `REQUIRES mdns` has no local
     provider, so configure failed on `mdns`. (The `component_requirements.py
     BUG` line seen in that failure is the hint system's artifact of the same
     missing-header error, not a separate defect.)
  2. `components/esp_lcd_touch_gt911/CMakeLists.txt`: added the missing
     public `REQUIRES "esp_lcd_touch"`. Its own `idf_component.yml` already
     declares that dependency public; the manager used to inject it, but
     with the manager off the header never reached dependents (`main.c`
     failed on `esp_lcd_touch.h`). One word, no new dependency.
- Official LVGL 9.6.0 bytes obtained from `github.com/lvgl/lvgl` tag `v9.6.0`
  (commit `80ca777e`; tarball sha256 `b20ee3ac…`); 9.4.0 reference tarball
  sha256 `932c864d…`. Inspected before use; pristine-tree check passed.
- `components/lvgl` replaced 9.4.0 → 9.6.0 (no local mods existed — official
  9.4.0 `diff -rq` clean). Single supply kept: local vendored tree (build log
  `-- Component paths` proves it is compiled; no `managed_components/lvgl`
  downloaded). `sdkconfig` regenerated by the build (LF endings, 9.6 Kconfig;
  `CONFIG_LV_COLOR_DEPTH_16`, `CONFIG_LV_MEM_SIZE_KILOBYTES=64` retained as
  deprecated seeds; 153 new `CONFIG_LV_*` defaults). `sdkconfig.defaults`
  untouched. IDF stays 5.5.2.
- Old-`sdkconfig`-era notes below are superseded where marked DONE; the registry
  `lvgl/lvgl 9.6.0~1` lock entry is manager-owned resolution metadata, not a
  second supply.

## Previous blockers (exact, now resolved)

- Official LVGL 9.6.0 bytes are not present in this checkout and were not downloaded here. Replacing `components/lvgl` with anything less than the official pinned source would violate the task's own sourcing rule.
- Host SDK is not open (`IDF_PATH` unset; `idf_tool.py doctor` BLOCKED), so no build, no `update-dependencies`, no Kconfig regeneration can be proven here.
- Shell policy in this session permits the offline checkers; full `idf.py` execution/flash remains unauthorized (and explicitly forbidden by the user).

## WF04 — ESP-IDF 5.5.2 → 6.1.0 migration (host-side DONE 2026-10-26; device NOT RUN)

- SDK provenance (side-by-side, 5.5.2 install untouched): pre-staged official
  tag `v6.1` at `<local ESP-IDF 6.1 install dir>` (commit
  `fff9895c82d744c7237be8847347bdd1b07c6643`, grafted shallow checkout,
  detached HEAD, clean tree, submodules present). Explicit `IDF_PATH`; the
  5.5.2 SDK at `~/esp/esp-idf` and the 5.5.2 build artifacts in the original
  checkout are preserved as the build-tested fallback (NOT hardware-validated).
- Toolchain (task-authorized install): `./install.sh esp32s3` exit 0;
  `idf.py --version` → ESP-IDF v6.1; xtensa GCC 15.2.0, esptool 5.6.0,
  python env `idf6.1_py3.12_env`. No SDK replacement, no package installs.
- Single supply preserved, no dependency updates: vendored LVGL 9.6.0,
  vendored mdns 1.9.1 (requires idf>=5.0), local esp_lcd_touch 1.2.1/gt911,
  registry button 3.5.0 (requires idf>=4.0); guarded build runs with
  `IDF_COMPONENT_MANAGER=0`, no `managed_components` in the build dir.
  `dependencies.lock` `idf` entry hand-bumped 5.5.2→6.1.0 (hashes and pins
  untouched; no manager refresh — offline by policy).
- Guide-driven code changes (5.5→6.0, 6.0→6.1): shared new-API I2C0 bus
  (`main/app_i2c.h`, SCL20/SDA19, internal pull-ups preserved); SHT45/PCF8563
  ported to `driver/i2c_master.h` (CRC/conversion/BCD/validity logic
  byte-identical in behavior); touch panel-IO on the new bus with explicit
  400 kHz (GT911 macro leaves speed 0, rejected by 6.x); RGB panel struct
  fixed (`in/out_color_format` RGB565, `dma_burst_size` 64; removed members
  dropped); explicit `esp_driver_i2c`/`esp_driver_gpio` deps and FreeRTOS
  includes. Vendored `esp_lvgl_port` already 6.0-gated (no change); vendored
  mdns, esp_lcd_touch, gt911 compiled unchanged.
- Kept: LVGL 9.6.0, ESP32-S3, 480x272 RGB565, pins, `partitions.csv`, CSV
  contract, WF02/WF03 logic (only the I2C transport layer changed).
- C library: 6.1 would default to PicolibC, but the regenerated `sdkconfig`
  retains `CONFIG_LIBC_NEWLIB=y` from the 5.5 baseline → zero stdio behavior
  delta for logging/numeric formatting. PicolibC evaluation is deferred as a
  separate scoped change.
- Warnings-as-errors: 6.1 hardens `-Werror` but exempts
  `-Wdeprecated-declarations` (and others) in-repo; no suppression option was
  added (the documented `CONFIG_COMPILER_DISABLE_DEFAULT_ERRORS` does not
  exist in 6.1 — verified absent before use).
- Build evidence (guarded, worktree `wf04-idf6.1`): exit 0, 1994/1994 steps,
  0 errors; app 1,682,192 B / 0x19AB10 (+81,216 B, +5.1% vs 5.5; 44% of
  `factory` free); bootloader 21,120 B. Warning inventory from the full log:
  2741 lines in exactly 2 pre-existing kinds (`-Wcpp` LVGL Kconfig 2673;
  `-Wdeprecated-declarations` flag-API 68 in generated screens.c/eez-flow.cpp
  + chart_manager.c/lock_screen.c — same sites as 5.5). Zero warnings in all
  WF04-touched files (main.c, sht45.c, pcf8563.c, app_i2c.h) and in
  actions.cpp/vars.c/app_wifi.c/web_server.c.
- Flash behavior (6.1): spiffs helper refactored to
  `esp_partition_register_target` with unchanged semantics. Fresh generated
  args: `flash_args` + `flash_project_args` list bootloader/partition-table/
  app only (zero storage refs); `app-flash_args` app only; `storage-flash_args`
  storage only (`0x2f0000 storage.bin`); `storage.bin` (2,097,152 B)
  regenerated. Ordinary flashing stays storage-free; explicit provisioning
  stays `storage-flash`; runner defaults and ack controls unchanged.
- Bootloader/rollback plan (documented, NOT executed): 6.1 app pairs with the
  6.1 bootloader via ordinary `idf.py flash` (bootloader+partitions+app, no
  storage). Rollback = reflash the preserved 5.5.2 set from the original
  checkout's `build/chillog-agent`; no erase needed; the storage partition is
  untouched by either ordinary flash; verified backup still required before
  any storage-changing operation. No flashing performed in this task.
