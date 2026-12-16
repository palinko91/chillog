#!/bin/sh
# Build and run the log_session host unit tests (production
# main/log_session.c, disposable /tmp fixtures, no hardware/SDK).
# The real SPIFFS object-name budget comes from the repo sdkconfig and is
# fed to the test binary: POSIX enforces no such limit, so without this
# the budget assertions below would test nothing.
# Exit 0 = all pass.
set -eu
cd "$(dirname "$0")"
BUDGET=$(sed -n 's/^CONFIG_SPIFFS_OBJ_NAME_LEN=//p' ../../../sdkconfig)
if [ -z "$BUDGET" ]; then
  echo "CONFIG_SPIFFS_OBJ_NAME_LEN missing from sdkconfig; refusing to test a guessed budget."
  exit 2
fi
case "$BUDGET" in
  ''|*[!0-9]*) echo "Non-numeric SPIFFS budget: $BUDGET"; exit 2;;
esac
gcc -std=c99 -Wall -Wextra -I ../../../main \
  -DCHILLOG_EXPECT_SPIFFS_OBJ_NAME_LEN="$BUDGET" \
  ../../../main/log_session.c test_log_session.c -o test_log_session
./test_log_session
