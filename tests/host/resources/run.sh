#!/bin/sh
# WF27 repaired host gate (POSIX sh; the repo invokes suites as `sh run.sh`).
set -eu
repo_root="$(cd "$(dirname "$0")/../../.." && pwd)"
resource_build="$(mktemp -d "${TMPDIR:-/tmp}/chillog-resources.XXXXXX")"
trap 'rm -rf "$resource_build"' EXIT
cc -std=c11 -Wall -Wextra -Werror -pedantic -g -O1 -pthread \
  -fsanitize=address,undefined -fno-omit-frame-pointer \
  -I"$repo_root/tests/host/resources/stubs" -I"$repo_root/main" \
  "$repo_root/tests/host/resources/test_resources.c" \
  -Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc,--wrap=free \
  -o "$resource_build/test_resources"
ASAN_OPTIONS=detect_leaks=0 "$resource_build/test_resources"
