#!/bin/sh
# Smoke check for the synthetic-recording generator (stdlib only, no device).
# Never generates the full 2 GB workload here: 3 files x 50 rows only.
set -eu
cd "$(dirname "$0")"
python3 test_generator_smoke.py
