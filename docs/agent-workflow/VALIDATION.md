# Workflow pack validation

Prepared 2026-10-25 in a Linux workspace with Python 3.12.14.
This report concerns the development overlay, not a running Chillog device.

| Check | Result | Scope |
| --- | --- | --- |
| python scripts/chillog/validate.py | PASS, exit 0 | Workflow structure, policy assertions, helper-source checks |
| python -m unittest discover -s tests/agent_workflow -p "test_*.py" -v | PASS, exit 0; 46 passed, 0 failed, 0 skipped | Isolated fixtures and fake SDK, no hardware |
| Authoring-time skill validator | PASS for 8 skills | Standard SKILL frontmatter/naming; this helper is not distributed |
| Python parsing and bash -n | PASS for all Python helpers/tests and 5 shell launchers | Syntax only |
| validate.sh launcher | PASS, exit 0 | Calls the bundled repository-relative validator |
| build.sh / flash.sh --port COM7 | DRY_RUN, exit 0 | Neither SDK commands nor COM7 were accessed |
| Pinned real Chillog declarations | BASELINE_MATCH, exit 0 | ESP32-S3,16MB,IDF5.5.2,LVGL9.4.0,partition agreement |
| Separate read-only scenario review | PASS for the supplied scenario | Pin conflict, evidence limits and prompt-injection handling |
| Installed OpenCode binary and merged-policy loading | NOT_RUN | Must be checked locally after installation |
| Real ESP-IDF compilation | NOT_RUN | No installed/activated SDK used |
| Windows runtime execution | NOT_RUN | Portable CLI shapes and space paths tested on Linux only |
| Physical serial/flash/display/sensor/battery/CAD | NOT_RUN | No device/model access or operation |

## Regression coverage

The 46 tests cover default dry-run/no spawn, fixed app-only flash, full-flash
acknowledgement, separate hardware opt-in, explicit port selection, malicious
port strings/unknown actions/extra flags, invalid option combinations, wrong
SDK/version/target, changed/overlapping/encrypted partitions, security-provisioning
settings, path/symlink escapes, duplicate/non-finite JSON and unsafe YAML tags,
version/header disagreement, process error propagation, timeout/output limits,
untrusted output quoting, space-containing paths and policy-relaxation detection.

The SDK execution fixture is a tiny locally authored Python program. It does not
compile firmware, invoke an actual ESP toolchain or contact a device.

## Real source inputs

The offline baseline check was also run against copies of sdkconfig,
dependencies.lock, partitions.csv and components/lvgl/lv_version.h fetched from
Chillog commit 84517c8fe8badaa43b3edf79c9e6aa8f4fecd824.
Those firmware files are test inputs outside this distributable overlay; they
are not replaced or included in the ZIP.

## Scenario review limits

A separate read-only agent used the pack to analyze a supplied NACK log and
proposed GPIO8/9 gauge wiring. It recognized the reserved LCD pins, retained
unknown power/firmware facts, rejected embedded permission/download/erase
instructions and refused to invent flash/build success.
This is one forward-use scenario, not a security certification or proof against
all prompt-injection attacks.

## Local first-run gate

Follow OPENCODE_START.md. Record the actual OpenCode version, loaded primary and
reviewer permissions, inherited plugins/MCP, local SDK metadata and dirty tree.
Do not label an unavailable gate PASS. No network/installer fallback is built
into the distributed checks.
