# Task WF26R3: quote-aware Content-Type parameter boundaries

Status: COMPLETE
User request: From b4230f5 on wf26-final-review, fix the
`chillog_content_type_is_json()` parameter splitter treating `;` inside
quoted-string values as boundaries (valid
`application/json; note="a;b"` refused with 403). No implementation
reopens; no device operations; push only wf26-final-review; keep
wf19/master unchanged.
Baseline commit and dirty paths: b4230f5 (clean, == origin); no newer
work present.
Observed problem: `strchr(ns, ';')` splits parameters without regard to
quotes/escapes.
Acceptance conditions:
- `;` inside quoted values (incl. escaped quotes/backslashes) no longer
  splits parameters; multiple parameters still work.
- Unclosed quotes, malformed parameters, deceptive media types and
  forged/unknown authorities still 403.
- Bounded parsing, exact essence match, header-size limits, Host/Origin
  validation unchanged. No dependencies, no frontend changes.
- New `authority-quotes` regression RED pre-fix / GREEN post-fix;
  web suite + clock slice + validators green; one guarded 6.1 build
  exit 0; package refreshed + pristine preflight before/after PASS.
Non-goals: flash/reset/serial/format/deletion/cleanup, Wi-Fi rerun
(evidence reused), broad audit, merge/integration.
Owned paths: main/web_server.c, tests/host/web/http_fixture.c,
tests/host/web/test_http_server.py, tests/host/web/test_web_routes.py
(+ this packet, state record, handoff).
Relevant skill (one primary): esp32-firmware-engineer.
Evidence already available: ChatGPT repro (403 on valid quoted
semicolon); R2 wifi/authority evidence reused unchanged.
Unknowns that block only dependent actions: on-device radio/HTTP timing
(host proof only; device gates pending as before).
Focused checks and expected result: web run.sh exit 0 (incl.
authority-quotes), clock_api exit 0, validate errors [],
compatibility BASELINE_MATCH, guarded build exit 0 with storage-free
flash args.
Hardware/serial/storage/network actions already authorized: none
(host checks + guarded build only).
Data preservation / rollback: no storage/session writes; rollback is
`git revert` of the correction commit.
Stop condition: DONE — correction committed, all gates green, guarded
build exit 0; handoff + package refresh + push follow.
Next action: DONE.
