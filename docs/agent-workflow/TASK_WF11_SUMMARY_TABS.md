# Task WF11: browser recording summary + TFT Settings-tab separation

Status: COMPLETE
User request: Implement two restrained improvements from the accepted baseline (b144872): (1) collapsed-by-default browser "Recording summary" from the already-loaded recording; (2) elegant TFT Display/Logging/Limits tab styling polish only.
Baseline commit and dirty paths: b144872 (local master tip, verified = origin/master). Worktree /tmp/opencode/chillog-polish, branch wf11-summary-tabs, clean checkout of b144872. Working master checkout intact (mode-bit dirt + pre-existing .vscode edit untouched).
Observed problem or desired behavior: (1) No in-browser min/max/average/valid-count/duration view of the loaded recording. (2) Settings tabs lack separators, selected-tab tint/underline, and crisp active/inactive contrast.
Acceptance conditions: (1) <details><summary> collapsed by default; single-pass bounded stats; NaN/Infinity skipped, zeroes kept; temp in selected unit, raw Celsius + CSV untouched; honest empty states; no new deps/server/chart changes. (2) Thin muted separators, subtle selected tint + short accent underline, text contrast in both themes; positions/touch/callbacks/keyboard/behavior/palette unchanged; no per-frame allocs or new timers.
Non-goals: No screenshot infrastructure, no repeated historical test campaigns, no merge/push/CI, no device/flash/serial/storage/network/credential/battery work, no redesign.
Owned paths: main/web/app.js, main/web/index.html, main/web/app.css, tests/host/web/test_app_unit.js, main/theme_manager.c.
Relevant skill (one primary): chillog-delivery.
Evidence already available: b144872 verified (= origin/master); parseCSV/formatPeriod/dispTemp/fmtNum2 contracts + web suites; theme_manager tab geometry (track 20,47 404x32; buttons 3+i*134,3 130x26); show_menu_tab owns selection.
Unknowns that block only dependent actions: On-device visual acceptance (user-gated); live HTTP round-trip (radio OFF, no touch automation).
Implementation steps (short): 1) app.js: summarizeRecording + formatSummary + formatDuration (pure, single-pass). 2) index.html: details/summary wiring + renderSummary per load. 3) app.css: minimal details spacing. 4) Focused node tests appended in test_app_unit.js. 5) theme_manager.c: once-created separators + single accent underline, styled per theme, moved on selection. 6) Focused + relevant existing checks, one guarded build, same-agent diff review, two commits, CURRENT_STATE update.
Focused checks and expected result: node test_app_unit.js PASS; tests/host/web/run.sh PASS; validate.py PASS; compatibility.py BASELINE_MATCH; tests/host/ui_interaction/run.sh PASS (tab bounds/behavior); guarded 6.1 build exit 0, storage-free flash args. No screenshots.
Hardware/serial/storage/network actions already authorized: None in this task.
Data preservation / rollback: No storage/CSV/NVS changes; rollback = delete branch / checkout b144872 files. Commits: (1) website summary, (2) TFT tabs.
Stop condition: Both commits on wf11-summary-tabs, all focused + relevant checks green, CURRENT_STATE updated, handoff with visual checklist. No merge/push.
Next action: Implement app.js summary helpers.
