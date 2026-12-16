#!/usr/bin/env python3
"""Verify the project-local FatFs override against the pinned SDK install.

Asserts every file under components/fatfs/ (except PROVENANCE.md and this
script) is byte-identical to $IDF_PATH/components/fatfs, and that
src/ffconf.h differs ONLY by the documented FF_FS_EXFAT 0->1 hunk.
Exit 0 = override is minimal and reproducible. Stdlib only.
"""
import difflib
import os
import sys

SKIP = {"PROVENANCE.md", "verify_override.py"}


def main() -> int:
    idf = os.environ.get("IDF_PATH")
    if not idf:
        print("IDF_PATH is not set; point it at the pinned ESP-IDF v6.1 install")
        return 2
    sdk = os.path.join(idf, "components", "fatfs")
    here = os.path.dirname(os.path.abspath(__file__))
    if not os.path.isdir(sdk):
        print("SDK fatfs component not found: %s" % sdk)
        return 2
    failures = []
    for root, _dirs, files in os.walk(here):
        for name in sorted(files):
            if name in SKIP:
                continue
            local = os.path.join(root, name)
            rel = os.path.relpath(local, here)
            ref = os.path.join(sdk, rel)
            if not os.path.isfile(ref):
                failures.append("extra file with no SDK counterpart: %s" % rel)
                continue
            with open(local, "rb") as f:
                got = f.read()
            with open(ref, "rb") as f:
                want = f.read()
            if rel == os.path.join("src", "ffconf.h"):
                if got == want:
                    failures.append("ffconf.h unexpectedly identical to SDK")
                    continue
                old = want.decode("utf-8").splitlines()
                new = got.decode("utf-8").splitlines()
                diff = list(difflib.unified_diff(old, new, lineterm=""))
                added = [l for l in diff if l.startswith("+") and not l.startswith("+++")]
                removed = [l for l in diff if l.startswith("-") and not l.startswith("---")]
                if not any(l[1:].split() == ["#define", "FF_FS_EXFAT", "1"] for l in added):
                    failures.append("ffconf.h hunk lacks FF_FS_EXFAT 1: %r" % added)
                if not any(l[1:].split() == ["#define", "FF_FS_EXFAT", "0"] for l in removed):
                    failures.append("ffconf.h hunk lacks removal of FF_FS_EXFAT 0: %r" % removed)
                if len(added) != 6 or len(removed) != 2:
                    failures.append(
                        "ffconf.h hunk is not the documented 6+/2- comment hunk: +%d/-%d"
                        % (len(added), len(removed))
                    )
            elif rel in (os.path.join("diskio", "diskio_sdmmc.c"),
                         os.path.join("diskio", "diskio_sdmmc.h")):
                # WF25 narrowly scoped format observation, corrected WF25b
                # (see PROVENANCE.md): job/drive-bound counters + enable/
                # snapshot API + hook call sites + read-only VBR plan snoop.
                # No TRIM/discard/erase call may be added, removed or reordered
                # here; any diff line touching sdmmc_erase_sectors, f_mkfs,
                # disk_ioctl or the ff_*_impl table fails below.
                old = want.decode("utf-8").splitlines()
                new = got.decode("utf-8").splitlines()
                diff = list(difflib.unified_diff(old, new, lineterm=""))
                added = [l for l in diff if l.startswith("+") and not l.startswith("+++")]
                removed = [l for l in diff if l.startswith("-") and not l.startswith("---")]
                if removed:
                    failures.append("diskio hook removes SDK lines in %s" % rel)
                blob = "\n".join(l[1:] for l in added)
                if rel.endswith(".h"):
                    markers = ["ff_sdmmc_format_begin", "ff_sdmmc_format_end",
                               "ff_sdmmc_format_reset", "ff_sdmmc_format_stats",
                               "FF_SDMMC_ERASE_ACTIVE", "WF25"]
                else:
                    markers = ["ff_sdmmc_format_begin", "s_fmt_mux",
                               "fmt_parse_plan", "FF_SDMMC_ERASE_ACTIVE", "WF25"]
                for marker in markers:
                    if marker not in blob:
                        failures.append("diskio hook missing marker %s in %s" % (marker, rel))
                for banned in ["sdmmc_erase_sectors(", "f_mkfs(", "disk_ioctl(",
                               ".write =", ".read =", ".ioctl ="]:
                    if banned in blob:
                        failures.append("diskio hook touches IO path %s in %s" % (banned, rel))
            elif rel == "CMakeLists.txt":
                # WF25 dependency hunk: esp_timer for TRIM timing only.
                old = want.decode("utf-8").splitlines()
                new = got.decode("utf-8").splitlines()
                diff = list(difflib.unified_diff(old, new, lineterm=""))
                added = [l for l in diff if l.startswith("+") and not l.startswith("+++")]
                removed = [l for l in diff if l.startswith("-") and not l.startswith("---")]
                if len(added) != 1 or len(removed) != 1:
                    failures.append("CMakeLists.txt hunk is not the documented 1-line change")
                else:
                    if "esp_timer" not in added[0] or "WF25" not in added[0]:
                        failures.append("CMakeLists.txt hunk lacks esp_timer/WF25 marker")
                    if "esp_timer" in removed[0]:
                        failures.append("CMakeLists.txt hunk unexpectedly removes esp_timer")
            elif got != want:
                failures.append("modified file outside documented hunk: %s" % rel)
    # SDK files missing locally (would silently drop sources from the build).
    for root, _dirs, files in os.walk(sdk):
        for name in sorted(files):
            rel = os.path.relpath(os.path.join(root, name), sdk)
            if not os.path.isfile(os.path.join(here, rel)):
                failures.append("SDK file missing from override: %s" % rel)
    if failures:
        print("OVERRIDE VERIFY FAILED (%d):" % len(failures))
        for f in failures:
            print("  - %s" % f)
        return 1
    print("OVERRIDE VERIFY PASS: 3 documented hunks, rest byte-identical to SDK v6.1")
    return 0


if __name__ == "__main__":
    sys.exit(main())
