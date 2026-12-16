# Task WF23: Storage format-confirmation button swap (destructive LEFT, Cancel RIGHT)

Status: ACTIVE
User request: Swap ONLY the TFT Storage format-confirmation modal buttons: red
destructive Format button to the LEFT, neutral Cancel to the RIGHT. Keep the
initial Storage-page Format button on the RIGHT. Reuse existing button objects;
preserve their callbacks, text, colors, dimensions, states, touch targets and
confirmation safeguards; positions/order only; no callback swaps. Warning
sentence, modal backdrop, typography and all other layout unchanged. No
renaming, redesign, website or backend changes. Reuse endurance acceptance (no
15-minute re-run). Build + app-only flash authorized after fresh logging=0,
BIN/ELF/map + checksums preserved, dry-run confined to app region 0x10000,
flash hash verified. Then user inspects popup in both themes and presses
Cancel (no format yet).
Baseline commit and dirty paths: bfb9e0e, clean tree, branch
wf19-sd-settings-format-stress, worktree /tmp/opencode/chillog-sd19. Device
reported running fa16bf3 (host-unverified). Master unchanged.
Observed problem or desired behavior: Confirmation Format sits at x=180 (right
of Cancel at x=20); a repeated tap at the initial Format location (Storage page
Format is on the RIGHT at x=208) can land on destructive confirmation.
Desired: destructive confirmation on the LEFT, Cancel on the RIGHT.
Acceptance conditions: (1) Modal shows red Format LEFT (x=20,w=208) + neutral
Cancel RIGHT (x=240,w=148), same y=152/h=44, 12px gap, same callbacks/text/
colors/dimensions/states; (2) Storage-page Format stays RIGHT; (3) host harness
verifies both themes, positions, bindings, mocked repeat-tap at initial Format
location never confirms; (4) guarded ESP-IDF 6.1 build exit 0, flash args
storage-free; (5) position change committed separately from device evidence.
Non-goals: No EEZ regen (modal buttons are native theme_manager.c objects, not
generated screens.c); no text/color/callback/backdrop/typography change; no
website/backend change; no endurance re-run; no format/backup yet; no cleanup,
recording repair, dataset regen, dep upgrades, unrelated UI or hardware work.
Owned paths: main/theme_manager.c (2 place() lines), tests/host/ui_interaction/
harness.c (position + repeat-tap assertions), docs/agent-workflow/
CURRENT_STATE.md + WF22 records (docs corrections, no rebuild).
Relevant skill (one primary): lvgl-ui.
Evidence already available: endurance PASS (min_hw 1008 B);
user-observed flicker gone (accept, no re-run); harness mocks formatter
(format_requests/cancels/confirms counters, never a real card).
Unknowns that block only dependent actions: Physical touch/render (user-gated);
actual SD card/mount identity (backup step); exFAT acceptance (pending unless
exercised). These block only flash-verify/backup/format steps, not the edit or
host checks.
Implementation steps (short): 1) Swap the two place() x-coords in
apply_menu_screen (confirm->x20, cancel->x240, sizes unchanged). 2) Extend
harness storage_presentation_tests with geometry + repeat-tap assertions both
themes. 3) Host UI checks + validate + compatibility. 4) Guarded 6.1 build,
warnings/flash-args review. 5) Commit position change separately. 6) Docs
corrections (endurance/flicker/diag_us/1008B) without rebuild. 7) Flash path
(logging=0, dry-run, hash) then user inspects popup + Cancel.
Focused checks and expected result: tests/host/ui_interaction/run.sh exit 0;
validate.py PASS; compatibility.py BASELINE_MATCH (idf 6.1.0, lvgl 9.6.0);
guarded build exit 0, 0 errors, zero warnings in touched files, app-flash args
list only 0x10000.
Hardware/serial/storage/network actions already authorized: App-only flash
after the four gates above; bounded monitors; port release after each step. No
format request/confirmation by agent; no real-card format before backup; no
erase/eFuse/full-flash.
Data preservation / rollback: App-flash only (bootloader/partitions/storage
untouched); rollback = app-flash prior image (fa16bf3 build). No
deletion/format by agent.
Stop condition: Position change committed + host/build proven + CURRENT_STATE
updated; user popup inspection + Cancel press pending; backup/format steps
await user actions.
Next action: Apply the two-line place() swap.
