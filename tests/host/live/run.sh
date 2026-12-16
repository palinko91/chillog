#!/bin/sh
# WF28 shared live-feed host unit tests (production main/live_feed.c with
# stub FreeRTOS/ESP headers, disposable /tmp output, no hardware).
# Exit 0 = all pass.
set -eu
cd "$(dirname "$0")"
gcc -std=c11 -Wall -Wextra -Werror -D_GNU_SOURCE \
  -fsanitize=address,undefined -fno-omit-frame-pointer -g \
  -I ../../../main -I ../ui_interaction/stubs \
  ../../../main/live_feed.c test_live_feed.c -o /tmp/chillog-live-test \
  -lm -pthread
ASAN_OPTIONS=detect_leaks=0 /tmp/chillog-live-test
echo "PASS: live feed host units (lifecycle, rollover, cursors, threads)."
# Allocation-failure injection: mutex creation forced to NULL. The same
# production TU must fail safe (explicit failure values, no state change).
gcc -std=c11 -Wall -Wextra -Werror -D_GNU_SOURCE \
  -fsanitize=address,undefined -fno-omit-frame-pointer -g \
  -I ../../../main -I stubs_fail -I ../ui_interaction/stubs \
  ../../../main/live_feed.c test_live_feed_fail.c -o /tmp/chillog-live-fail-test \
  -lm -pthread
ASAN_OPTIONS=detect_leaks=0 /tmp/chillog-live-fail-test
echo "PASS: live feed allocation-failure units."
