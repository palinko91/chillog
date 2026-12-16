# Task README_REFRESH: current hardware and installation guide

Status: COMPLETE
User request: Replace the outdated demo README with a practical Chillog parts/build/install guide; final wiring will be supplied later.
Baseline commit and dirty paths: ad3134b99e9d8715e230be663fb06ffa3aaf7eac on master; remote-only documentation edit, no local user checkout touched.
Observed problem or desired behavior: README describes an upstream 7-inch 800x480 demo and PlatformIO flow, while the current project is a 480x272 ESP-IDF 6.1 logger with SHT45, SD storage, and web LIVE.
Acceptance conditions: Document current features, required USB-build parts, planned UPS/1S3P HG2 battery parts, current connection references, and first-install/update/storage-provisioning differences.
Non-goals: Firmware changes, power-design approval, final wiring, hardware operations, dependency upgrades, or branch creation.
Owned paths: README.md; this task packet; CURRENT_STATE.md append only.
Relevant skill (one primary): None needed; repository documentation.
Evidence already available: Current source/config/CMake/component lock, accepted state records, official ESP-IDF 6.1 and SHT45 references.
Unknowns that block only dependent actions: Exact final power module/protection/wiring and board revision compatibility; no battery assembly is represented as tested.
Implementation steps (short): Replace README; verify source-backed details and link targets; publish one docs-only commit on master with an expected-head check.
Focused checks and result: README Markdown/relative links/source-detail review PASS; python3 scripts/chillog/validate.py exit 0 (PASS); python3 scripts/chillog/compatibility.py exit 0 (BASELINE_MATCH). No firmware build or hardware test for this documentation-only change.
Hardware/serial/storage/network actions already authorized: GitHub documentation update; no device, serial, flash, or card operations.
Data preservation / rollback: No firmware or recordings modified; normal revert of this documentation commit.
Stop condition: README and workflow record published and read back.
Next action: User supplies the final wiring diagram and exact power-component details later.
