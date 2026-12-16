#!/bin/sh
# Build and run the WF18 shared-storage-logic host unit tests (production
# main/storage_logic.c, libc only, disposable /tmp fixtures, no hardware).
# Exit 0 = all pass.
set -eu
cd "$(dirname "$0")"
gcc -std=c99 -Wall -Wextra -Werror -I ../../../main \
  ../../../main/storage_logic.c test_storage_logic.c -o /tmp/chillog-storage-test
/tmp/chillog-storage-test
