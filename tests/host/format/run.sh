#!/bin/sh
# WF20 format-controller tests: compile the REAL target app_format.c with
# mocked ESP/media (probe pattern) and run forced interleavings + failures.
# No real media is touched. Exit 0 = all pass.
set -eu
cd "$(dirname "$0")"
python3 test_format_target.py --repo ../../..
python3 test_format_drain_tu.py --repo ../../..
python3 test_diskio_observe.py --repo ../../..
python3 test_mkfs_counts.py --repo ../../..
