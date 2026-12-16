#!/bin/sh
# WF27 dormant-RTC read-validation host tests: production main/pcf8563.c
# compiled unchanged with stubbed ESP-IDF platform + scriptable I2C
# registers and a settimeofday catcher. No RTC hardware is required or
# assumed; nothing here claims physical RTC acceptance. Exit 0 = all pass.
set -eu
cd "$(dirname "$0")"
gcc -std=c99 -D_GNU_SOURCE -Wall -Wextra \
  -I stubs -I stubs/driver -I ../../../main \
  -Dsettimeofday=host_settimeofday \
  ../../../main/pcf8563.c test_rtc_validate.c -o /tmp/chillog-rtc-test
TZ=UTC /tmp/chillog-rtc-test
