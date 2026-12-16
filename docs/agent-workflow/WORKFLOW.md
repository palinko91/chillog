# Development workflow

## One owner, finite outcome

Default to one active implementation agent using the selected model. Work in a
topic branch if the checkout is clean and the task benefits from isolation.
Never reset, stash or overwrite somebody else's edits just to obtain a clean tree.
No automatic commit/push: checkpoint locally in CURRENT_STATE.md; make a Git
commit when the user authorizes that repository action.

## Task sequence

1. Read the current handoff and relevant code. Use repository facts before asking
   for information already recorded. Missing hardware detail blocks only dependent work.
2. Define one outcome, non-goals, owned paths and acceptance checks.
3. For a failure, gather evidence and rank mechanisms before implementing a fix.
4. Change the smallest complete slice. Reuse native ESP-IDF/LVGL facilities.
5. Run relevant validation once, repair failures, and rerun affected checks only.
6. Review error handling, race/lifetime issues and data preservation.
7. Save a handoff with actual evidence and stop when the outcome is satisfied.

Use TASK_TEMPLATE.md and EVIDENCE_TEMPLATE.md for nontrivial changes. Do not
create elaborate milestone administration for a one-line documentation correction.

## Proof levels

| Result | What it establishes |
| --- | --- |
| Workflow validator pass | The supplied development files satisfy local structural/security checks |
| Baseline match | Local target/version declarations agree with recorded values |
| Host unit test pass | The tested helper/logic behavior works in that host environment |
| Firmware build pass | SDK/toolchain compiled the tested checkout/configuration |
| Simulator/UI preview | Layout/logic exercised in that preview, not physical touch/tearing |
| Hardware test | Only the explicitly measured behavior on the stated board/wiring |

Record PASS, FAIL, BLOCKED or NOT_RUN. Separate mocks/fixtures from physical
measurements. Capture command, exit code, checkout/diff state, tool versions,
test counts and limitations. A pre-existing result is reusable only if its
inputs remain unchanged. Independent review must identify the separate reviewer;
a second reading by the implementation agent is a self-review.

## Gates by change

- Documentation/workflow: offline validator and affected helper tests.
- Sensor/data logic: host regressions where feasible, ESP-IDF build, eventual
  identity/CRC/error-path tests on the real sensor.
- Logging/time/storage: preserve real CSVs; exercise repeated sessions, restarts,
  bad time, full storage and interrupted writes in disposable fixtures first.
- LVGL/EEZ: preserve the .eez-project source, v9 APIs, UI thread ownership,
  data bindings, enabled/pressed states and 480x272 dimensions. Build and
  inspect screenshots, then label touch/hardware tests still pending.
- Wi-Fi/web: bounded request parsing/response handling, reconnect/stop behavior,
  CSV downloads, no credential exposure, and UI-thread responsiveness.
- Power/battery/housing: exact parts/pins/power-path evidence first. No automatic
  energization, fault injection, CAD macro execution or electronics modifications.

## Resuming

Read CURRENT_STATE.md, DECISIONS.md and the active task/evidence packet.
Do not replay old prompts or reload all source repositories.
A blocker needs an owner and a next action, not repeated retries.
