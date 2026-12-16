# Task WF26R2: recording-clock serialization (both SNTP owners) + HTTP authority/origin/media-type validation

Status: COMPLETE
User request: Continue WF26 source-review corrections from published commit
d29953a0c9f8f3f181aefd4c8287cb6882f79620 on wf26-final-review. Fix the two
confirmed gaps, add regression tests, run affected checks + one guarded
ESP-IDF 6.1 build, update handoff + integration package, verify package
preflight/application on a pristine tree, push only wf26-final-review.
No flash, reset, serial capture, format, deletion, cleanup, unrelated
redesign. Keep wf19 and master unchanged.
Baseline commit and dirty paths: d29953a (clean worktree
/tmp/opencode/chillog-final-review). Main checkout dirty work preserved
untouched; no writer conflicts (one writer per path/worktree).
Observed problem or desired behavior:
1. sntp_sync_time() serializes recording-start admission only in the
   manual-session branch. The boot-owned branch calls settimeofday outside
   the recording/application mutex, and hold release is an unlocked write.
   A blocked boot-owned application in flight does not refuse Start.
2. Mutating POSTs compare Origin against Host only (matching-untrusted
   pair passes), accept https origins, substring-match Content-Type
   (text/plain; note=application/json passes), and state/CSV GET reads
   have no Host/authority gate at all.
Acceptance conditions:
- One coherent guard protocol for boot- and manual-owned automatic time
  application, Start admission, hold settlement and synchronized hold
  release. Start stays bounded and refuses with retry when application is
  in flight. Boot cancellation/deadline, pending-to-active protection,
  failed-Start recovery, manual ownership and explicit /api/time policy
  preserved. Mutex docs match behavior. No portMUX across
  settimeofday/RTC/SDK/filesystem.
- Host validated against live serving identities (AP IP, STA IP,
  chillog.local; no hardcoded home-network addresses) on all state/CSV
  reads and mutations. Browser POST origins validated as full
  scheme+host+port (http only, port 80). Content-Type parsed as exact
  case-insensitive essence with valid optional parameters.
  Malformed/truncated headers rejected. Non-browser clients, AP/STA/mDNS
  aliases and JSON parameters preserved. No CORS/login/frontend redesign.
- Deterministic host tests: both interleave orders in both ownership
  modes, pending Start, failed Start, subsequent recovery (boot-path RED
  demonstrated pre-fix); matching-untrusted Origin/Host, unknown-Host
  reads, scheme/port mismatches, deceptive media types, legitimate
  aliases/params (forged/token tests retained). Missing sntp_sync_time
  forward declaration added (GCC14 implicit-declaration error).
- wifi/web/format/ui suites PASS, validate.py PASS, compatibility.py
  BASELINE_MATCH, one guarded ESP-IDF 6.1 build exit 0, integration
  package preflight BEFORE/AFTER PASS on pristine tree, push
  wf26-final-review only.
Non-goals: flash/reset/serial/format/deletion/cleanup, exFAT/hardware
acceptance, login flow, CORS, frontend redesign, merge/integration.
Owned paths: main/app_wifi.{c,h}, main/web_server.c,
tests/host/wifi/test_wifi_state.c + run.sh,
tests/host/web/http_fixture.{c,h} + test_http_server.py +
test_web_routes.py (+ this packet, handoff, checkpoint, package).
Relevant skill (one primary): esp32-firmware-engineer.
Evidence already available: WF26R1 checkpoint/handoff, ChatGPT repro
notes in the user request, pinned SDK tcpip_callback stop semantics.
Unknowns that block only dependent actions: on-device radio/SNTP timing
and live-browser exploit behavior (host proof only; device gates pending).
Implementation steps (short):
1. Clock: unify sntp_sync_time under s_rec_mu for both owners
   (check+apply inside, notify outside); mutex-protected hold_clear;
   contention-safe guarded(); truthful header docs.
2. Clock tests: forward decl + boot-sntp-pending + boot-sntp-interleave;
   run.sh entries; RED demo pre-fix, GREEN post-fix.
3. HTTP: serving-identity Host gate on reads + mutations; strict
   origin (scheme/host/port) + essence media-type parsers; wire into all
   state/CSV handlers; keep static shell open.
4. HTTP tests: fixture default Host + STA-IP setter; authority/media-type
   matrix; retain format-guard/token cases.
5. Suites + validators + guarded build; two commits (clock, HTTP);
   handoff/package refresh; pristine-tree preflight; push branch only.
Focused checks and expected result: tests/host/wifi/run.sh exit 0,
tests/host/web/run.sh exit 0, format + ui_interaction suites exit 0,
scripts/chillog/validate.py errors [], compatibility.py BASELINE_MATCH,
idf_tool build --execute exit 0 with storage-free flash args.
Hardware/serial/storage/network actions already authorized: none in this
task (host checks + guarded build only).
Data preservation / rollback: no storage/session writes; rollback is
`git revert` of the two commits or app-flash of d29953a; branch-only work.
Stop condition: acceptance proven with exact commands/exit codes, or a
blocking failure recorded with evidence.
Next action: DONE — both commits on wf26-final-review, all gates green,
guarded 6.1 build exit 0; handoff + package refresh + push follow.
