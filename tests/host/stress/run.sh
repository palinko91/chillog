#!/bin/sh
# WF19 stress validation (host only, disposable /tmp, no 2GB fill, no real-card format).
set -eu
cd "$(dirname "$0")"
python3 test_stress.py
