# Task WF17: SD-inserted boot loop — diagnose, then SD support

Status: ACTIVE (Stage 0 diagnosis in progress; no firmware change yet)
User request:
- Investigate the newly reported SD-inserted boot loop, then implement SD
  support once the cause is understood. Device boot-loops after power-off,
  inserting a freshly formatted 32 GB card described as "FAT formatted",
  power-on, and USB reattach to WSL. Exact filesystem type and actual reset
  cause unverified.
Baseline commit and dirty paths:
- Published master `aebb2b4` (verified `refs/heads/master` and
  `refs/remotes/origin/master`); accepted firmware `d6fa9ff`, image
  2,122,208 B, SHA-256 `dc605e51fab3a46c17f6a5264d0d6bb20fd60030f9130e8fa37a580a071b9c39`.
- Work branch `wf17-sd-boot-diag`, worktree `/tmp/opencode/chillog-sd`
  (clean, from `aebb2b4`). Original checkout (detached `a67eb94`, dirty)
  and all detached worktrees preserved and untouched, including
  `/tmp/opencode/chillog-wf15` (clean master worktree used read-only for
  source/ELF evidence).
Observed problem or desired behavior:
- OBSERVED (30 s `--no-reset` capture, `/dev/ttyUSB0` CH340, 2026-10-28):
  the device abort-reboots in a loop. Decoded with the MATCHING build ELF
  (`/tmp/opencode/chillog-wf15/build/chillog-agent/viewe_7.elf`, contains
  `d6fa9ff`, image SHA prefix `27ddb370c` == boot print): `assert failed:
  xQueueReceive queue.c:1531 (( pxQueue ))` at
  `chart_handoff_poll (main/app_flow_glue.cpp:156)` called from
  `ui_tick_timer_cb (main/main.c:175)`, then `RTC_SW_CPU_RST` reboot and an
  identical fresh boot (bootloader 5.5.2, app `d6fa9ff`, ESP-IDF v6.1).
- Root mechanism (source-verified, no guessing): `s_result_queue` is NULL
  because the ONLY creation site (`ensure_chart_worker()`,
  `app_flow_glue.cpp:559`) runs lazily inside the saved-selection request
  path. With an empty file list the boot log shows `filename='No logs'`,
  `arraySize=1`, `points=0` — no request ever runs, queues stay NULL — but
  the 20 ms `ui_tick` timer (`main.c:502`) calls `chart_handoff_poll()`
  unconditionally, and `xQueueReceive(NULL, ...)` asserts. Deterministic
  software init-order bug; needs no SD hardware to fire.
- INFERRED (strong, pending card-removed control): the SD card is NOT the
  cause. Master sources contain ZERO SD code (`sdmmc`/`esp_vfs_fat`/`sdspi`
  absent from `main/*.c/*.h`), so no FAT mount failure path exists to blame.
  The assert precedes any storage access beyond the SPIFFS list already shown.
- UNKNOWN, blocking only dependent claims: physical card presence during the
  capture (not visually verified); exact card filesystem (exFAT vs FAT32);
  board revision and physical SD routing/schematic; whether the 'No logs'
  list with 14%/271 KB used reflects user deletion or a listing defect
  (recorded without inferring deletion; app-flash writes app region only).
Acceptance conditions:
- Stage 0: card-removed vs card-inserted captures compared; reset cause named
  from read evidence; backtrace decoded with matching ELF (DONE for the
  NULL-queue assert); pin/board evidence recorded; no reflash/format/erase/
  credential-clear/deletion; manufacturer example inspected as reference only.
- Stage 1 (only after boot stability understood): shared storage abstraction
  per the user prompt (internal SPIFFS kept; FAT32 mount at boot without
  format; healthy-writable-SD preference with destination identity; per-
  recording Start-time destination binding; stop-with-error semantics;
  both stores browsable; qualified identities; LVGL-thread discipline;
  Chillog-dir scoping; power-on-insertion only). Host + guarded-build proof,
  then authorized target proof with `logging=0` verified first.
Non-goals:
- No battery/charger/rewiring work; no erase/eFuse/Secure-Boot; no push/merge/
  CI; no manufacturer-example flash; no card format or file deletion; no
  hot-swap claim; no display claim from serial evidence.
Owned paths:
- This packet `docs/agent-workflow/TASK_WF17_SD_BOOT_DIAG.md` (new worktree
  only). No firmware files touched yet.
Relevant skill (one primary):
- `embedded-debug-entry` (boot-loop triage; routes to serial/pins as needed).
Evidence already available:
- Serial: 30 s `--no-reset` on verified CH340 `/dev/ttyUSB0` (user `dialout`,
  port free before/after). Boot identity `d6fa9ff`, ELF SHA `27ddb370c`,
  ESP-IDF v6.1, GT911 v65, SHT45 @0x44 valid 1 Hz, PCF8563 absent (known),
  LEDC GPIO2 warning (known benign), storage mount OK 14%/271 KB with
  `'No logs'` list, boot-sync start then assert at ~2.1 s, reboot, repeat.
- Source: `main/app_flow_glue.cpp:73-86` (queues NULL until created),
  `:126-144` (lazy creation), `:149-156` (unguarded poll — defect site),
  `:559` (sole creation call), `main/main.c:167-175,499-502` (unconditional
  poll from 20 ms timer). Addr2line with matching ELF confirms both app
  frames. `main/main.c:55-77` + `main/app_i2c.h:17-18`: LCD uses
  1,3-9,14-16,21,39-42,45-48 + BL2; I2C uses 19/20 — candidate SD SPI
  10/11/12/13 free IN SOURCE; schematic/physical routing UNKNOWN.
- Baseline: `aebb2b4` == local and origin master; `d6fa9ff` record
  matches running identity; no SD driver in
  master firmware sources.
Unknowns that block only dependent actions:
- Card-removed boot behavior (user comparison pending) — blocks any claim
  that the card is exonerated on-target vs only by code reasoning.
- Exact card filesystem + adapter + slot seating — blocks any mount design
  assumptions (design for FAT32-only after verification, probe don't assume).
- Board schematic revision + physical SD routing — blocks pin assignment.
- 'No logs' vs 271 KB used — blocks storage-forensics claims; not needed for
  the NULL-queue fix.
Implementation steps (short):
1. DONE: verify source/running identity; confirm no SD code; capture and
   decode the loop with the matching ELF. 2. User-controlled comparison
   (card out → boot; card in → boot; report reset lines + file list). 3. Fix
   init order (e.g., create queues/worker at startup or NULL-guard the poll;
   smallest complete change with recovery paths) — AFTER stability is
   understood, not in this packet. 4. Then Stage 1 SD design/implement/
   host-proof/guarded-build/target-proof per prompt.
Focused checks and expected result:
- `validate.py` PASS; `compatibility.py` BASELINE_MATCH (idf 6.1.0);
  host suites for the touched area ALL PASS; guarded 6.1 build exit 0 with
  storage-safe flash args; bounded `--no-reset` captures 0 abort/TWDT with
  `logging=0`; card-removed control boots clean.
Hardware/serial/storage/network actions already authorized:
- This task authorizes bounded `--no-reset` monitoring on `/dev/ttyUSB0`
  via the fixed runner (executed: one 30 s capture). No flash/erase/format/
  storage-write/credential/network/MCP/battery actions authorized or run.
Data preservation / rollback:
- No recordings created/deleted; no storage/partition/NVS writes; port
  released after capture. Fix rollback = app-flash preserved `d6fa9ff`
  image; no erase. Original dirty checkout + detached worktrees untouched.
Stop condition:
- Stage 0 diagnosis is COMPLETE (card exonerated, cause proven on-target).
  Minimal fix implemented + host/build proven; target proof (flash + boot
  acceptance) is the remaining gate and needs explicit flash authorization.
  Never claim boot-loop resolution or working SD storage without target
  evidence. Stage 1 SD work starts only after the flashed fix boots clean.
Next action:
- STAGE 0 CONTROL COMPLETE (2026-10-29): user removed the SD card (power
  off → card out → power on) and reports the device is STILL in a boot
  loop. Card exonerated by user observation.
- Bounded 30 s `--no-reset` capture with the card OUT (guarded runner, exit
  124 = bounded timeout, `output_limit_hit=false`): 14 identical
  boot→assert→reboot cycles, same signature as card-in — boot `d6fa9ff`,
  sample ok, `'No logs'`, boot-sync start, `assert failed: xQueueReceive
  queue.c:1531 (( pxQueue ))` at `chart_handoff_poll`, `RTC_SW_CPU_RST`.
  14x `App version`, 14x `chart_handoff_poll`, 0 TWDT, 0 Guru Meditation.
  Cause confirmed on-target, card-independent.
- FIX IMPLEMENTED (host + build proven, NOT flashed): `chart_handoff_poll()`
  NULL-guards `s_result_queue` (early-tick no-op until the first
  saved-selection request creates the queues). 2 files, +12 lines.
  Host: WF13 handoff suite ALL PASS incl. new WF17 static regression gate
  (fails on pre-fix source, passes post-fix). Guarded 6.1 build exit 0:
  `viewe_7.bin` 2,122,208 B / 0x2061E0 (30% free), SHA-256
  `87174b8437d19f426dc4805c62047b9d5736c384f93214f25c146cc8a5e366a8`;
  app-flash args list only `0x10000` (storage-safe); zero warnings in the
  touched TU (only the pre-existing vendored LVGL deprecation warning).
- AUTHORIZED FLASH DONE (user 2026-10-29): pre-flash `logging=0` x15 /
  `logging=1` x0 (safe); DRY_RUN then guarded app-flash exit 0, only
  `0x10000`, hash verified, zero storage refs. Runner rebuilt at flash from
  the committed tree: flashed image `viewe_7.bin` 2,122,208 B, SHA-256
  `bcd244a7…79923fba`, app `78ce928`, ELF `1839f4759…` (version string now
  clean; same fix content as authorized `87174b84…` build).
- TARGET PROOF, card OUT: fresh POWERON boot 0 assert/reboot/panic
  (`78ce928`, `'No logs'`, 271 KB preserved, boot-sync → SNTP → radio OFF
  ~8.2 s); 120 s `--no-reset` 0 errors, uptime monotonic, 26 heartbeats
  idle 87–94%, 1 Hz valid `logging=0`, 4/4 RESOURCE snapshots flat
  (103323/39828/61440, alloc_fail=0). Empty-storage startup stable.
- RUNTIME REGRESSION (new `test_boot_poll.c/.py` in `run.sh`): strict host
  queue fixture aborts on NULL like FreeRTOS; production pre-creation poll
  returns (pre-fix code SIGABRTs — demonstrated), post-creation poll
  publishes 20 fixture points then idles. Full ui_interaction `run.sh`
  exit 0 (72 PASS). Test-only changes; firmware untouched since flash.
- NEXT: user-gated card-in boot comparison (step 6) and user-created short
  recording + reboot (step 7). No flash performed for those; no SD claims
  until observed.
- STEPS 6+7 COMPLETE ON-TARGET (user 2026-10-29 + serial proof):
  card-in boot reported STABLE by the user; 60 s `--no-reset` with card in
  (post-recording+reboot): 0 assert/reboot/panic/TWDT/E-lines, uptime
  monotonic (65→96 s in-window, samples #60–#110), 12 heartbeats idle
  94–98%, 1 Hz valid `logging=0`, 2/2 RESOURCE snapshots flat.
  Fresh attach-reset boot, card IN, saved file present: single POWERON, app
  `78ce928`, 0 assert/reboot; user recording `20261029-002802` listed
  (`'No logs'` gone), storage 14%/273 KB (+2 KB user recording, no
  deletion/format); saved-load worker path live — 23-point full scan,
  staged apply, `Chart published` gen=2; boot-sync → trusted SNTP → radio
  OFF; sensors valid. Saved-file startup proven. SD mounting/recording
  still NOT claimed — stability only.
