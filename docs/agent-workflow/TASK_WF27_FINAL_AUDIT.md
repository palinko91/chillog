# TASK_WF27_FINAL_AUDIT — final source-audit repair batch

Branch: `wf27-final-audit-fixes` from verified master `a0c4144` (clean tree,
no worktree changes; stash on `wf06-usability-web` and `~/chillog-recovery/`
untouched).

Skill: chillog-delivery (only). No flash/reset/serial/real format/recording
deletion/cleanup/battery/master push-merge. Publish only the review branch.

## Kit disposition (OBSERVED)

- Extracted kit = `/tmp/opencode/chillog-final-package` (WF26R3 quoted-ctype;
  no REPORT.md in folder — report role served by `REVIEW_NOTES.md` +
  `IMPLEMENTATION_PROMPT.md`, `provenance.json` head `1351c89`).
- Master `a0c4144` already contains the kit substance: recording-clock guard
  (`s_rec_hold`, drop log line), `mutating_request_allowed` on all 8 POST
  handlers, quote-aware ctype boundary, `esp_random` tokens. `git apply
  --check wf26r3-full.patch` against master fails (already integrated) —
  kit superseded, no kit application in this task.

## Observable outcome

Five separate reviewable commits (F1, F2, F3, F4, T1) + evidence/state commits.
Host suites + validators green; one guarded ESP-IDF 6.1 build, storage-safe
app-flash args; no device I/O.

## Findings triage (OBSERVED unless noted)

### F1 — Clear admission bypasses the shared resolver (OBSERVED)
- `main/clear_hold.c capture_target()` builds probe path as hardcoded
  `/storage/logs/%s` + raw selection name; never calls
  `chillog_store_resolve()`. Qualified `sd:name.csv` probes
  `/storage/logs/sd:name.csv` → always missing → Clear can never arm for SD.
- Dispatch (`chillog_delete_selected_log` → `delete_log_file`) DOES resolve
  correctly — admission and dispatch disagree.
- No format exclusion around probe or dispatch: `app_format_is_busy()`
  prechecks only (TOCTOU vs confirm/drain).
- Fix: resolve admission probe via shared resolver; acquire
  `app_format_reader_enter()` across probe open (press) and across dispatch
  delete, release on every path; keep thresholds 3000/10000, recording/pending
  guards, identical-basename safety via qualified identities.
- Proof: host gesture-path tests (virtual LVGL tick harness): SD + internal
  admission, identical basenames, missing target, recording/pending refusal,
  hold thresholds unchanged, no format during admitted Clear, safe BUSY refusal.

### F2 — format-drain missing on normal SD access (OBSERVED)
Lease holders today: catalog scan (`app_flow_glue.cpp`), chart load
(`chart_manager.c`), web download/list (`web_server.c`). Missing:
- `app_storage_status_refresh()` — SD capacity + `detect_sd_fs_type`
  (`f_getfree` loop) under `s_busy`-flag check only; in-flight query races
  confirm→drain (readers==0) → format beneath it.
- `update_storage_fullness()` (`app_flow_glue.cpp`) — `app_format_is_busy()`
  precheck, then `app_storage_capacity(SD)` unleashed.
- `app_storage_pick_session()` — SD capacity queries with NO busy check at
  all; executor checks busy only after the pick (TOCTOU both ways).
- `delete_log_file()` unlink + `chillog_delete_all_logs()` opendir loop —
  busy precheck only, dir lifetime unheld.
- Fix: `app_format_reader_enter()` before entering SD work, exit on every
  path; worker verify/cache-commit path becomes an explicit narrow owner
  route while public lifecycle stays BUSY; keep cached-only UI/HTTP behavior,
  drain timeout, replay guards, recording/pending protection, internal fallback;
  no portMUX across FS. Proof: cross-TU forced-interleaving host tests
  (not only held test leases).

### F3 — browser CSV parsing lax vs TFT (INFERRED, to verify in `main/web/app.js`)
- Brief: make browser parsing strict + consistent with TFT channel bounds;
  reuse existing strict numeric helper; invalid fields → gaps; valid
  zero/negative/decimal/exponent survive; test via summary/chart consumers;
  raw CSV/download bytes unchanged. Also probe impossible-calendar-date
  handling in `parseTimeMs` before deciding the minimal fix. Preserve
  timestamp/timezone semantics.

### F4 — dormant RTC read-validation path (to verify in `main/pcf8563.c`)
- Brief: host-test the read path: reject VL, invalid BCD/calendar values,
  deterministic tm/DST init, keep local-time convention at boot; never set
  system time from untrusted RTC. No RTC on hardware; no wiring claims.

### T1 — stale/broken host gates (to verify by running suites)
- Brief: update resource diagnostic mocks, host feature/header declarations,
  disposable test dirs; replace obsolete stress string asserts with real
  coverage of current implementation. No restored unsafe APIs, no weakened
  errors, no relabeled skips.

## Non-goals

Presentation, Wi-Fi ownership/boot-sync, explicit browser time policy, CSV
schema, partitions/GPIOs, resource placement, recording preservation
unchanged. No TLSF reinvestigation without new evidence. No cosmetic edits.

## Proof plan

Affected canonical host suites + full native UI/catalog runs, `validate.py`,
`compatibility.py`, one guarded 6.1 build (`idf_tool.py build --execute
--trust-project-code` with provisioned venv python + sourced 6.1 SDK).
Exact image identity + storage-safe flash args recorded. Same-agent diff
review, honestly labeled.
