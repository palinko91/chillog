# Task WF04-UI01: Establish and fix the actual LVGL UI fault

Status: COMPLETE (2026-10-26; code committed on branch wf04-idf6.1)
User request: Resume Chillog's focused UI/runtime repair; establish and fix the
actual UI fault (5 s TWDT IDLE1 starvation in chart redraw), restore full chart
functionality, prove 5 min zero-TWDT with live sensor samples.
Baseline commit: worktree /tmp/opencode/chillog-wf04, branch wf04-idf6.1,
started at 824290c clean tree. SDK 6.1 (fff9895), toolchain esp-15.2.0,
LVGL 9.6.0 (vendored esp_lvgl_port 2.7.0). Final code committed (see
CURRENT_STATE); flashed/dirty identities recorded below.
Observed problem: screen blanks/flashes every 5-10 s, touch dead, values
frozen. 62x task_wdt IDLE1 fires / 300 s, taskLVGL always in
lv_draw_line <- draw_series_line. IRAM placement + 66 ms refr did NOT fix it.
Demonstrated cause (measured, not inferred): the LVGL built-in heap is
64 KB; the first full redraw of the 500-point chart (crowded mode, ~20 KB
transient per series) OOMs inside lv_draw_line (TWDT PC = LV_ASSERT_MALLOC
line, verified by addr2line on the flashed ELF). The default LVGL assert
handler is an inline `while(1);` (LVGL logging compiled out, so no message),
so taskLVGL spins forever holding the LVGL mutex: IDLE1 starved (TWDT every
5 s, first at 6.5 s = 1.5 s chart build + 5 s timeout), the esp_timer task
wedges on the mutex (no lv_tick, no heartbeat, no ui_tick), the sensor task
wedges on the mutex (no samples), touch never polled. Proven by bisection:
chart-off = 0 TWDT/120 s with heartbeat idle 97-100%; data-only (2 series) =
same hang signature with 24 ms rebuild; sources + Kconfig + link experiments
closed the loop (a 128 KB static pool does NOT link: dram0_0_seg overflow;
a 256 KB runtime pool is rejected: TLSF pools are capped by LV_MEM_SIZE).
Acceptance conditions:
- Production chart functionality restored: 2 data series + 4 post-draw
  threshold overlay lines, live updates, ranges, scrolling — DONE.
- 300 s no-reset capture with zero task-watchdog events — DONE (0 vs 62).
- Timer handler returns (5 s heartbeat, idle 97-100%) — DONE (62/62).
- Input polling/flush progress: handler loop demonstrably turns
  (heartbeat + ui_tick progress; no touch events with user absent). Flush
  completion inferred from completed refr cycles. Touch/display quality
  stays UNVERIFIED (user-gated).
- Valid numeric sensor samples keep updating — DONE (T ~23.3-23.4 C,
  H ~49.3-49.6%, 1 Hz x 300 s, zero read failures).
- No crash/reboot — DONE (monotonic uptime ~26 s -> ~336 s).
Fix (from evidence, minimal, reversible): CONFIG_LV_USE_CLIB_MALLOC=y
(system heap; ~20 KB line buffers spill to the 8 MB PSRAM automatically via
SPIRAM_USE_MALLOC, small objects stay internal; no static DRAM growth, no
vendored changes) + threshold overlay (4 two-point DRAW_POST_END lines
replace 4 heap-heavy full-length threshold series; data series untouched) +
kept rate-limited instrumentation (sensor summary 10 s, heartbeat 5 s,
ui_tick summary 60 s, chart timing per rebuild).
Non-goals: clock/Wi-Fi changes, erase/storage provisioning/deletion,
battery, merge, push, CI or FreeCAD operations.
Owned paths: main/chart_manager.c, main/main.c, main/ui/actions.cpp,
sdkconfig, sdkconfig.defaults, docs/agent-workflow/TASK_WF04_UI01.md,
docs/agent-workflow/CURRENT_STATE.md, docs/reports/REGRESSION_MATRIX.md.
Relevant skill (one primary): lvgl-integration.
Unknowns that block only dependent actions: physical touch response and
visible display quality (user observes when present); full on-device ELF
hash strings (bootloader prints first 8 hex only — recorded as such).
Flashed identities (app-only 0x10000, hash verified each time):
- D1 bisect chart-off: viewe_7.bin 1,681,424 B, SHA-256
  43e06fd7c64c6bbafadec3b2b957d786362ab07efe2bf40d81f0666c8b63ab6d,
  app 824290c-dirty. 120 s no-reset: 0 TWDT, heartbeat idle 97-100%.
- D1b data-only: 1,683,168 B, SHA-256
  85d104868599bbdbfa06fc34696f763d4a5e9262c332f484ac752c85878f2f38,
  app 824290c-dirty. 150 s boot capture: 30 TWDT (unchanged signature),
  rebuild 24 ms for 2 series, first TWDT at 6.5 s; 8 sessions + 17%/320 KB
  confirmed; GT911/SHT45 OK, RTC absent at 0x51 (as before).
- P1 (superseded same session, boot-looped, replaced): 256 KB PSRAM pool via
  lv_mem_add_pool -> returns NULL (TLSF cap) -> loud abort, reboot loop.
  Device never reached user code; no storage writes; no sessions harmed.
- P2-final (production, acceptance PASS): 1,681,296 B, SHA-256
  b71cb4478ae9e1cfa6f2b57a78b0b42b7e1987db0bd0273059d256f05e1d86e7,
  app 824290c-dirty, ESP-IDF v6.1. 300 s no-reset: 0 TWDT, 62 heartbeats,
  31 sample summaries, 5 ui_tick summaries, zero failures/resets.
Data preservation / rollback: app-only flashes only; bootloader, partition
table and storage untouched throughout; rollback = reflash a prior app
binary, no erase.
Stop condition: acceptance proven and committed. Touch/display observation
remains with the user.
Next action: user observes display/touch; then merge decision per the
REGRESSION_MATRIX device column.
