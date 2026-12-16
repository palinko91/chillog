#!/bin/sh
# Build and run the SHT45 host unit tests (production main/sht45.c + stubs).
# No ESP-IDF, no hardware, no network. Exit 0 = all pass.
set -eu
cd "$(dirname "$0")"
gcc -std=c99 -Wall -Wextra \
  -I stubs -I stubs/driver -I ../../../main \
  ../../../main/sht45.c test_sht45.c -o test_sht45 -lm
./test_sht45
