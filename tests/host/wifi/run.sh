#!/bin/sh
# Wi-Fi requested-vs-actual lifecycle tests: the real main/app_wifi.c with
# stubbed ESP-IDF drivers, a mock event bus and in-memory NVS. No hardware,
# network, SDK or installs. Exit 0 = all pass.
set -eu
cd "$(dirname "$0")"
cc -std=c99 -Wall -Wextra -pthread \
  -I stubs -I ../../../main \
  ../../../main/app_wifi.c test_wifi_state.c -o test_wifi -lm
./test_wifi
./test_wifi early-start
./test_wifi ordering
./test_wifi driver-error
./test_wifi no-creds
./test_wifi http-retry
./test_wifi parked-ip
./test_wifi mdns-retry
./test_wifi scan-failure
./test_wifi manual-sntp-recording
./test_wifi manual-sntp-pending
./test_wifi manual-sntp-interleave
./test_wifi bootsync-no-creds
./test_wifi bootsync-success
./test_wifi bootsync-timeout
./test_wifi bootsync-no-internet
./test_wifi bootsync-sta-fail
./test_wifi bootsync-manual-on
./test_wifi bootsync-manual-on-at-deadline
./test_wifi bootsync-manual-off
./test_wifi bootsync-recording
./test_wifi bootsync-cancel-during-startup
./test_wifi bootsync-apply-past-deadline
./test_wifi bootsync-sntp-pending
./test_wifi bootsync-sntp-interleave
./test_wifi bootsync-recording-skip
./test_wifi bootsync-before-window
./test_wifi bootsync-repeat
./test_wifi bootsync-late-events
./test_wifi bootsync-disconnect-during
./test_wifi bootsync-mode-fail
./test_wifi bootsync-forget-during
./test_wifi scan-json | python3 -c 'import json,sys; rows=json.load(sys.stdin); assert 1 <= len(rows) < 20; assert rows[0]["ssid"] == "Cafe\"Lab\\office\n"; print("PASS review: bounded, escaped scan JSON remains valid at capacity.")'
