#!/bin/sh
# WF18-exFAT: prove the PROJECT-LOCAL FatFs (components/fatfs, FF_FS_EXFAT=1)
# against disposable file-backed FAT32 + exFAT images. Compiles the actual
# override sources (ff.c + ffunicode.c) with the override ffconf.h — NOT the
# installed SDK copy — plus test-local OS/disk glue (no hardware, no OS
# mkfs tools, no installs). Exit 0 = all pass.
set -eu
cd "$(dirname "$0")"
REPO="$(cd ../../.. && pwd)"
FATFS="$REPO/components/fatfs"
OUT=/tmp/opencode/chillog-fatfs-exfat-test

# Reproducibility gate: override must be minimal vs the pinned SDK.
IDF_PATH="${IDF_PATH:-$HOME/.espressif/v6.1/esp-idf}" \
  python3 "$FATFS/verify_override.py"

# Mirror the firmware's resolved sdkconfig macro set (see sdkconfig.h in
# this dir); undefined-on-target macros stay undefined here too.
# shellcheck disable=SC2086
gcc -std=c99 -Wall -Wextra -Werror \
  -I . \
  -I "$FATFS/src" \
  "$FATFS/src/ff.c" "$FATFS/src/ffunicode.c" \
  ffsystem_host.c diskio_host.c test_fatfs_exfat.c \
  -o "$OUT"
"$OUT"
