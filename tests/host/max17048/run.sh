#!/bin/sh
# Build and run the MAX17048 host unit tests (production main/max17048.c +
# stubs). No ESP-IDF, no hardware, no network. Exit 0 = all pass.
set -eu
cd "$(dirname "$0")"
gcc -std=c99 -Wall -Wextra \
  -I stubs -I stubs/driver -I ../../../main \
  ../../../main/max17048.c test_max17048.c -o test_max17048 -lm
./test_max17048
