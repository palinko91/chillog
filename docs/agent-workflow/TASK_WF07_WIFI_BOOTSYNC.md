# Task WF07: Wi-Fi reliability repair (Stage 1), then bounded boot-time clock sync (Stage 2)

Status: STAGE 1 MERGED TO LOCAL MASTER with user-observed Wi-Fi acceptance (recorded as observed only: connected + works well; CSV/STA/long-run/visual checks remain explicit pending gates). Stage 2 (boot clock) not started, parked on the wf07 branch task record.
User request: (1) Fix Wi-Fi reliability with the smallest supported repair:
one owner for radio startup + STA retry scheduling, saved-network connect
only after successful driver startup + readiness, five bounded retries with
1/2/4/8/16 s backoff, driver-error/intentional-Disconnect/Forget/delayed-event/
rapid-OFF→ON handling, AP kept while home-network is down, 5-minute DHCP leases via
supported esp-netif APIs before AP startup (option value 5 at lease-unit 60),
consider 32 retained leases subject to measured internal-memory headroom, no
private lease-list surgery, bounded HTTP/mDNS recovery, no passwords in logs.
(2) After Stage 1 live acceptance, add one bounded boot-time clock update:
OFF / BOOT_SYNC / MANUAL_ON ownership, one automatic station-only
sync window after app init when home-network credentials exist (no creds => radio
stays off), 30 s monotonic deadline covering connect+DHCP+DNS+SNTP, SNTP only
after usable STA IP, radio off after fresh success/timeout/failure, no later
auto-retry in that boot, manual ON takes ownership immediately (AP+STA+web)
and cancels auto shutdown, manual OFF cancels and stays off, manual intent
wins over delayed callbacks, mode-aware readiness (no AP_START wait in
station-only mode), one owned SNTP lifecycle, UTC + CET/CEST presentation
preserved, manual /api/time authority preserved, RTC updated only when present
(nonfatal absence), no fabricated date, unsynced/ID fallback preserved,
recording start cancels/defers the auto clock jump before recording begins
(recording never takes a mid-session jump; cancellation prevents application,
not just notification), honest temporary sync indication via the existing
presentation layer, layout/EEZ consistency, post-sync manual state OFF,
Wi-Fi stays ON through lock/backlight-off until manually disabled.
Preserve all current UI, website, recording and network functions in both stages.
Baseline commit and dirty paths: `ace502a86e34083829638f88fa5f2a83bf1ad6d4`
(branch wf06-usability-web) in /tmp/opencode/chillog-wf07 (new isolated
branch wf07-wifi-bootsync, clean). Main-repo stash (`DIAG AP-only +
disconnect-reason logging`, on wf06-usability-web) preserved untouched, not
applied. /tmp/opencode/chillog-wf06 (+ untracked host test binaries),
/tmp/chillog-restore/viewe_7-prod-352882a6.bin (production recovery image)
and the 70abb77 probe device state preserved.
Observed problem or desired behavior: production-line builds show a
serial-proven STA auth-expire storm (channel-hopping while it lasts) and
DHCP/HTTP absence after phone joins; identical-code builds diverge by run,
so transients dominate. Per the task, reboot recovery does NOT prove DHCP
exhaustion; IDF 6.1 eviction/timer behavior, ordering and reachability claims
below are reconciled against the pinned SDK before asserting any cause.
Acceptance conditions:
- Stage 1: host suites + gates + guarded 6.1 build green; focused tests for
  startup/retry ordering, duplicate/stale events, rapid toggles, intentional
  Disconnect keeping AP, no-creds / unavailable-home-network / home-network-without-internet
  behavior, packet-level DHCP behavior on the pinned implementation (>8
  identities, capacity boundary, same-MAC reconnect, expiry/renewal, clients
  vanishing without RELEASE); then LIVE (coordinated with phone actions):
  fresh boot -> home-network -> real clock sync -> radio off; timeout + takeover;
  AP join + automatic IP + direct-IP HTTP + website/assets/CSV; home-network HTTP via
  LAN IP + chillog.local; AP usable during home-network failure; lock-screen access;
  explicit OFF->ON; >=15 min continuous enabled-radio operation via bounded
  no-reset captures. SSID/subnet confirmed so home-network access is never mistaken
  for AP access. No radio-OFF stability substituted for network proof.
- Stage 2 (only after Stage 1 live acceptance): host tests for fresh-sync
  radio-off, deadline expiry, late IP/SNTP, manual ON immediately before
  success/timeout staying ON, manual OFF staying OFF, recording starting
  during boot sync, subsequent manual Wi-Fi/SNTP, repeated boots; live checks
  per the user list; recordings/CSV formats unchanged.
Non-goals: merge, push, CI, storage flash, erase, credential clearing,
recording deletion, battery/wiring work, LVGL upgrade, EEZ regen, OTA,
partition changes, any install/upgrade of SDK or packages.
Owned paths: main/app_wifi.{c,h}, main/web_server.{c,h}, main/main.c,
main/ui/actions.cpp (recording gate only), tests/host/wifi/,
tests/host/dhcp/ (new, pinned-behavior), docs/agent-workflow/TASK_WF07_*,
docs/agent-workflow/CURRENT_STATE.md (append only).
Relevant skill (one primary): esp32-firmware-engineer.
Evidence already available: pinned IDF 6.1.0 source (dhcpserver.c, esp_netif
DHCPS option path, Kconfig defaults); production app_wifi.c state machine +
12-case host lifecycle suite; night-close device scoreboard
(docs/agent-workflow/CURRENT_STATE.md tail); preserved recovery images.
Unknowns that block only dependent actions: live phone-side behavior
(join/leave timing, randomized MAC, auto-fallback to home-network), RF environment,
AP subnet vs home-network subnet identity during tests, free internal heap at runtime
(for the 32-lease sizing) — all gated to coordinated live captures.
Implementation steps (short):
  Stage 1:
  1. Reconcile SDK: allocation/NAK vs timer-eviction paths, AP-stop cleanup,
     esp_netif DHCPS SET-before-START rule, default 120x60 s leases.
  2. One radio/STA owner: readiness-gated first connect, 1/2/4/8/16 s bounded
     retries, error/intent/Forget/stale/rapid-toggle handling, AP preserved.
  3. DHCP: 5-min lease via esp_netif_dhcps_option before AP start + GET
     verify; evaluate 32-lease retention vs measured internal RAM.
  4. Host tests: ordering/duplicates/rapid-toggles/Disconnect/no-creds/
     dead-home-network/no-internet + pinned-DHCP packet-level suite.
  5. Suites + gates + guarded build; commit "Wi-Fi repair".
  6. Coordinated live acceptance (user phone actions); read captures first.
  Stage 2 (after Stage 1 live pass):
  7. Ownership states OFF/BOOT_SYNC/MANUAL_ON, 30 s window, owned SNTP,
     recording-cancel gate, honest indication, manual authority.
  8. Host tests for all Stage 2 cases; suites + build; commit "boot clock".
  9. Coordinated live checks; final report.
Hardware/serial/storage/network actions already authorized: guarded app-only
flash at 0x10000 (bootloader/partitions/storage/NVS preserved) + bounded
--no-reset monitoring, only with logging first verified inactive and only in
coordination with the user's phone actions; device currently runs the
historical 70abb77 probe — do NOT flash until the coordinated session.
No full-flash/erase/storage-flash/credential-clear/deletion/battery work.
Data preservation / rollback: app-flash only; recordings never deleted by
tests; rollback = app-flash preserved 70abb77-verified or 352882a6 image.
Stop condition: both stages live-proven, or only user-gated physical/network
checks remain (held explicitly pending, never claimed).
Next action: Stage 1 reconcile (done, recorded below) -> implement owned
retry + DHCP lease repair in main/app_wifi.c.
