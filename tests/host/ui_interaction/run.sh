#!/bin/sh
# Interaction regression suite (lock/threshold/notice/period/clock host checks).
# Native LVGL harness + production loader/period/clock tests; disposable /tmp
# fixtures only. No ESP-IDF, no hardware, no network, no installs.
# Renders and build objects go to /tmp (never into Git). Exit 0 = all pass.
# Node check runs only when node exists; otherwise it is reported unavailable.
set -eu
cd "$(dirname "$0")"
REPO="$(cd ../../.. && pwd)"
# Disposable build directory: a fixed default goes stale across checkouts
# (build.py pins the LVGL tree a directory was created for and refuses a
# foreign one), so default to a fresh mktemp dir. An explicit
# CHILLOG_UI_BUILD still reuses that directory (and still refuses loudly on
# a tree mismatch instead of mixing objects).
if [ -n "${CHILLOG_UI_BUILD:-}" ]; then
  OUT="$CHILLOG_UI_BUILD"
else
  OUT="$(mktemp -d "${TMPDIR:-/tmp}/chillog-ui-interaction.XXXXXX")"
  trap 'rm -rf "$OUT"' EXIT
fi
RENDERS="${CHILLOG_UI_RENDERS:-/tmp/chillog-ui-renders}"

python3 build.py --repo "$REPO" --out "$OUT"
mkdir -p "$RENDERS"
"$OUT/visual_review" "$RENDERS"
mkdir -p "$RENDERS/boot-dark-f" "$RENDERS/boot-light-c" "$RENDERS/boot-light-f"
CHILLOG_LEGEND_ONLY=1 CHILLOG_TEST_BOOT_F=1 "$OUT/visual_review" "$RENDERS/boot-dark-f"
CHILLOG_LEGEND_ONLY=1 CHILLOG_TEST_BOOT_LIGHT=1 "$OUT/visual_review" "$RENDERS/boot-light-c"
CHILLOG_LEGEND_ONLY=1 CHILLOG_TEST_BOOT_LIGHT=1 CHILLOG_TEST_BOOT_F=1 "$OUT/visual_review" "$RENDERS/boot-light-f"
python3 test_chart_loader.py --repo "$REPO" --build "$OUT"
python3 test_chart_handoff.py --repo "$REPO" --build "$OUT"
python3 test_boot_poll.py --repo "$REPO" --build "$OUT"
python3 test_format_awake.py --repo "$REPO"
python3 test_live_history.py --repo "$REPO" --build "$OUT"
python3 test_device_state.py --repo "$REPO" --build "$OUT"
python3 test_recorder.py --repo "$REPO" --build "$OUT"
python3 test_live_nav.py --repo "$REPO" --build "$OUT"
python3 test_catalog_names.py --repo "$REPO"
python3 test_catalog_eez.py --repo "$REPO" --build "$OUT"
python3 review_retry_budget.py --repo "$REPO"
python3 review_large_start.py --repo "$REPO" --build "$OUT" --case large-start
python3 test_clock_api.py --repo "$REPO"
if command -v node >/dev/null 2>&1; then
  node test_clock_client.js "$REPO"
else
  echo "SKIP: node unavailable; embedded clock-client JS check not run (not a pass)."
fi
cc -std=c11 -Wall -Wextra -Werror -I"$REPO/main" test_clear_decide.c -o /tmp/chillog-ui-clear-test
/tmp/chillog-ui-clear-test
cc -std=c11 -Wall -Wextra -Werror -I"$REPO/main" "$REPO/main/log_period.c" \
  test_log_period.c -o /tmp/chillog-ui-period-test
/tmp/chillog-ui-period-test
