# Task WF08: Stage 2 boot-time clock sync + mobile website refinement

Status: authorized, implementing on branch `wf08-bootsync-mobile` (worktree
`/tmp/opencode/chillog-bootsync`) from verified local master `e4730eb`
(content-clean except the pre-existing `.vscode/settings.json` edit, which is
preserved untouched). Stage 2 does not exist yet; this task implements it.

## 1. Boot-time clock sync (firmware, `main/app_wifi.{c,h}` + recording gate)

One explicit owner: `OFF / BOOT_SYNC / MANUAL_ON` in `app_wifi.c`. Monitor-
driven only (500 ms main loop, never blocking; UI/touch/sensors/recording
stay responsive).

- Trigger (once per boot): owner OFF, unconsumed, requested var 0, saved
  creds present, no recording active → `bootsync_begin()`: `WIFI_MODE_STA`,
  `esp_wifi_start`, one STA attempt via the owned STA_START arming. No creds
  → consumed, remain OFF. Manual var 1 at boot → normal manual ON, consumed.
  Recording already active → consumed, skipped.
- Window: one nonblocking 30 s monotonic deadline from begin, covering
  assoc+DHCP+DNS+SNTP. No backoff retries inside the window; any STA failure
  ends the attempt immediately. No AP, HTTP, mDNS, DHCP-verify or scan sweep
  in BOOT_SYNC (monitor skips them by owner).
- GOT_IP in BOOT_SYNC → owned SNTP start (same server/TZ/RTC-mirror path as
  manual, flagged boot-owned). Valid-year sync in `sntp_sync_cb` sets the
  early-finish flag; the monitor performs shutdown (never in callbacks).
- Finish (success/timeout/failure/recording-cancel): stop owned SNTP,
  disconnect STA, `esp_wifi_stop`, park state, mark consumed. Radio OFF, no
  retry later in the boot. Requested var untouched (stays 0); the manual
  button keeps working normally afterwards; lock/backlight paths untouched.
- Manual ON mid-window → `bootsync_takeover_manual()`: owner MANUAL_ON,
  gen bump (old deadline/arming can never fire), mode back to APSTA, normal
  AP+STA/web; connected STA inherited, otherwise fresh bounded attempt.
  Deadline checked first vs state so ON-at-deadline still wins.
  Manual takeover then OFF → existing power_off path, stays OFF.
  `app_wifi_connect` during BOOT_SYNC = manual intent → takeover first.
  `app_wifi_disconnect`/`forget` during BOOT_SYNC → finish window, stay OFF.
- Recording gate: `app_wifi_bootsync_cancel_for_recording()` is the first
  statement of `action_start_logging()` (before the session clock is read):
  clears the apply flag, `esp_sntp_stop()`, arms monitor-owned shutdown,
  marks consumed.
- SDK time-application path (pinned IDF 6.1.0
  `components/lwip/apps/sntp/sntp.c`, OBSERVED): weak `sntp_sync_time()`
  runs `settimeofday()` FIRST (IMMED default; tree never sets SMOOTH) and
  only then invokes the notification callback. Gating just the callback
  would let a late response move the clock mid-recording — insufficient.
  Therefore app_wifi.c provides the SDK-sanctioned strong
  `sntp_sync_time()` override (documented in `esp_sntp.h` as the app
  customization point): boot-owned responses apply only while allowed;
  recording-cancelled windows drop them entirely (no clock jump, no notify,
  no RTC mirror). Manual sessions keep the exact existing always-apply
  behavior. Nobody in-tree reads `sntp_get_sync_status()` (verified).
- Browser `/api/time` path untouched (priority preserved structurally:
  HTTP only runs with the radio manually on, which consumes/cancels boot
  sync). TZ (CET/CEST), valid-year RTC mirror, ID_ fallback, no fabricated
  dates: unchanged.
- TFT unchanged: boot-sync never touches `get_var_wifi_state` or any LVGL
  object, so the manual toggle and the "Connect to Chillog Wi-Fi" invitation
  (a manual-flow EEZ message) cannot be confused. Serial diagnostics only.

## 2. Mobile website (`main/web/`, embedded, no CDN/framework/fonts)

- Compact header ≤640 px: brand + theme control + hamburger (`#menuBtn`,
  `aria-expanded`/`aria-controls`, truthful); nav destinations move into the
  toggled panel (`#siteNav`). Desktop CSS unchanged. Shared
  `Chillog.initMenu` in app.js (fixture-safe APIs only: no classList,
  getAttribute reads, or unguarded document/window listeners): click
  toggles, Escape closes + refocuses the button, focus moves into the menu
  on open, link click closes. No innerHTML anywhere (static checks kept).
- Tighter mobile card padding/spacing; Start/End readable; CSV/Export row
  (`.actions`) wraps to a clean stack via flex-basis.
- Chart: full plotting width, stable responsive height
  (`clamp(260px, 50vh, 380px)` desktop 360 px max class), legend spacing via
  padding/boxWidth, axis `ticks.precision` (temp 2, humid 0), temperature
  axis min-span enforcement through new pure helper
  `Chillog.axisRange(values, limits, minSpan)` (node-tested): all valid
  data + relevant limits included, samples/CSV untouched. Solid data,
  dashed [6,4] limits, NaN gaps, touch tooltips: preserved.

## Proof

- Host: new wifi scenarios (no-creds, success, no-internet≈timeout,
  timeout, failed-connect, manual ON/OFF incl. at deadline, late events
  after cancel, recording-cancel incl. drop at the application point,
  repeated boot/mode cycles without duplicate services) + stub updates
  (`esp_sntp_stop`, `WIFI_MODE_STA`, mode record, logging_active fixture,
  SNTP/pcf counters); extended web tests (menu behavior, axis helper,
  all existing contracts). Suites: wifi, dhcp, web, sht45, log_session,
  ui_interaction, validate.py, compatibility.py.
- Guarded IDF 6.1 build (exit 0, storage-safe flash args), then two
  reviewable commits (firmware / website).
- Browser: headless Chromium screenshots at ~320/390/430/768/1280 CSS px ×
  dark/light; report which were actually rendered.
- Device (authorized app-only 0x10000 + bounded --no-reset): verify logging
  inactive + identity first; flash; capture boot sync → radio OFF → manual
  Wi-Fi; memory vs 1286ada baseline; heap/alloc-fail/watchdog/reset
  evidence. Host/serial/browser/user-observed kept distinct; unavailable
  checks marked pending, never passing.

Non-goals: push, merge, CI, erase/storage-flash, credential clearing,
recording deletion, battery/wiring, LVGL upgrade, EEZ regen, OTA,
partitions, SDK installs.
