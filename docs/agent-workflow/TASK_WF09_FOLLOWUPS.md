# Task WF09: recording filenames, website °C/°F toggle, TFT Wi-Fi-off slash

Status: authorized follow-ups on branch `wf08-bootsync-mobile` (worktree
`/tmp/opencode/chillog-bootsync`) from verified HEAD `73a0606` (clean).
Preserves the liked website, limits, hamburger, red Wi-Fi-off indicator
and all working functions. One skill: chillog-delivery.

## 1. Recording filenames (firmware `log_session.*`, `actions.cpp` + host tests)

Demonstrated cause (traced against pinned sources, not guessed):
- `CONFIG_SPIFFS_OBJ_NAME_LEN=32` (sdkconfig:2928). Pinned IDF 6.1
  `spiffs_hydrogen.c` rejects any `strlen(path) > OBJ_NAME_LEN-1` in
  open/stat/rename/remove; VFS strips the `/storage` mount prefix, so the
  stored object name is `/logs/<file>`; `esp_spiffs.c` maps
  `SPIFFS_ERR_NAME_TOO_LONG` to `ENAMETOOLONG`.
- Arithmetic: `/logs/`(6)+`2026.10.27`(10)+`-`(1)+`2026.10.27`(10)+`.csv`(4)
  = 31 chars + NUL = 32: exactly at the limit. `+_2` = 33 + NUL = 34:
  over the limit, so `rename()` fails with `ENAMETOOLONG`.
- `log_session_unique_path` treats EVERY `stat` failure as free
  (log_session.c:38-40), including `ENAMETOOLONG`. On the device the
  `_2` final candidate stats `ENAMETOOLONG` (not `ENOENT`), the helper
  returns it as free, `rename()` fails, and `action_stop_logging` keeps
  the temp `--` name (with `log_period_finish` end metadata already
  written) — exactly the phone listing `2026.10.27--.csv` /
  `2026.10.27--_2.csv`.
- Host POSIX tests pass because the host enforces no such budget.

Fix (no SPIFFS reconfig/reformat/flash-storage):
- NEW recordings use a start-based compact stem `YYYYMMDD-HHMMSS`
  (e.g. `20261027-164406`, 15 chars) or `ID_UUUUUU` fallback; temp
  `<stem>-.csv`, final `<stem>.csv`, collisions `<stem>_2.._100`
  (temp `<stem>_2-.csv`). Longest in-budget through the whole range.
- Full Start/End timestamps stay in CSV metadata + TFT/website period
  displays; dotted `s_start_date_str` display label unchanged.
- Retain no-overwrite, `ID_` fallback, temp-vs-final distinction,
  checked writes/flush/close, honest failure (temp kept + log).
- Budget validation of every candidate (dir text + suffix + ext + NUL);
  only genuine `ENOENT` means free; other `stat` errors refuse safely.
- Legacy `*_--*` files keep listing/download/period support; nothing is
  renamed/migrated/deleted automatically.

Proof: allocator tests enforcing the real budget (sdkconfig value fed
in via `-D`), same-day/same-second collisions, full `_100` range,
`ID_` fallback, `ENOTDIR`/`ENAMETOOLONG` stat errors, exhaustion,
finalization-failure path (temp kept). POSIX-only tests insufficient.

## 2. Website °C/°F toggle (web_server.c, settings.html, app.js + tests)

- Accessible toggle in Settings (`role=radiogroup`, `aria-pressed`,
  existing `.btn` styling). Reuses GET `/api/unit`; adds smallest
  validated POST `/api/unit` (`{"temp_unit_celsius":bool}` → echo,
  400 on malformed, no-store). Handler only writes the existing EEZ
  var (no LVGL calls from the HTTP task); the LVGL tick syncs the TFT
  switch and chart/lock re-read the getter — same ownership as today.
- Display-only: CSV bytes, alerts, stored thresholds, timestamps
  untouched (already converted at render via `dispTemp` for values,
  limits, axis ranges, summaries, labels). Unit stays RAM-scoped
  (existing persistence policy). Pending/disabled/failure states honest.
- Tests: POST success both directions, reload/readback, malformed 400,
  failure revert, no-fetch-on-load, CSV-bytes-identical under both
  units, route capacity.

## 3. TFT Wi-Fi-off slash (`theme_manager.c` + harness test)

- `{{3,3},{21,21}}` → centered `{{7,7},{17,17}}` inside the 24 px icon
  box. Red `theme_temp`, width 3, rounded, non-clickable, created once,
  visibility inherited from the Flow-owned OFF icon. Geometry/touch/
  EEZ/control logic untouched.
- Harness asserts endpoints symmetric about center (12,12), inside the
  glyph box, shorter than before, plus existing color/contrast/single-
  child/no-accumulation gates.

Proof overall: recording/web/UI suites, validate.py, compatibility.py,
guarded IDF 6.1 build (storage-safe flash args), website toggle shots
in both themes, small TFT icon render, then authorized app-only flash
(logging inactive verified, only 0x10000) + bounded captures.

Non-goals: push, merge, CI, erase/storage-flash, credential clearing,
recording deletion, recovery cleanup, redesign, unrelated polish.
