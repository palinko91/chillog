# Task README_ASSETS: document enclosure, wiring, and parts list

Status: ACTIVE
User request: Bring README up to date, document new /assets/ hardware files, commit/push to GitHub master for MakerWorld preparation.
Baseline commit and dirty paths: origin/master 06f1bbd (clean worktree /tmp/opencode/chillog-readme-pub); main checkout detached at a67eb94 with extensive pre-existing WIP left untouched; new untracked assets house/, part_list.txt, wiring.png copied into worktree.
Observed problem or desired behavior: origin/master README (169 lines) is current for firmware but predates assets/house/*.stl, Chillog.FCStd, assets/wiring.png, assets/part_list.txt; needs enclosure section (STL vs editable source), wiring section embedding wiring.png, part_list link, organized asset table with real filenames.
Acceptance conditions: Polished open-hardware README with only verified features/specs; enclosure STL vs FCStd links; wiring.png embedded and linked; part_list.txt linked; asset table uses exact filenames; every relative link resolves; no renames/duplicates; no invented specs/dimensions/print settings; no MakerWorld branding/affiliation/health claims; battery assembly stays marked planned/not validated.
Non-goals: Enclosure geometry changes, firmware changes, power-design approval, print tuning, dependency upgrades, unrelated WIP.
Owned paths: README.md, assets/house/Chillog.FCStd, assets/house/*.stl, assets/wiring.png, assets/part_list.txt; this packet; CURRENT_STATE.md append in main checkout.
Relevant skill (one primary): chillog-delivery
Evidence already available: main/main.c 480x272 RGB565; assets verified (FCStd zip 165 entries; 4 binary STL triangle counts; wiring.png 11590x9311 RGB; no .scad); validate.py errors []; POWER_REVIEW battery NOT APPROVED; pinmap GPIO8/9 LCD, I2C 20/19.
Unknowns that block only dependent actions: Physical enclosure fit, print settings, wiring correctness on hardware, charger/protection/cell topology approval — documentation only, no energization.
Implementation steps (short): Copy assets into clean worktree; update README paragraphs + add Enclosure/wiring section + asset table; verify links/images/secrets/validation; commit selected paths; fast-forward push to master; verify remote.
Focused checks and expected result: Relative-link resolution PASS; wiring.png render check PASS; secrets scan PASS; python scripts/chillog/validate.py PASS; compatibility BASELINE_MATCH; git diff review PASS.
Hardware/serial/storage/network actions already authorized: GitHub documentation push to master (fast-forward only); no flash/serial/storage/battery/install/CI.
Data preservation / rollback: Docs + asset addition only; revert single commit; main-checkout WIP untouched; no storage operations.
Stop condition: Commit pushed to origin/master, links verified, CURRENT_STATE updated.
Next action: Perform README edit and verification in worktree.
