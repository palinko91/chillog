#!/bin/sh
# WF19 shared storage-status pure-helper tests (libc only, no hardware).
set -eu
cd "$(dirname "$0")"
gcc -std=c99 -Wall -Wextra -Werror -DCHILLOG_HOST_TEST -I ../../../main \
  ../../../main/app_storage_status.c ../../../main/storage_logic.c test_storage_status.c -o /tmp/chillog-storage-status-test
/tmp/chillog-storage-status-test
