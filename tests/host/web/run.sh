#!/bin/sh
# Precision website host checks: app.js units, page scripts with DOM/fetch
# fixtures, and embedded-route wiring. No browser, network, SDK or installs.
# Node checks run only when node exists; otherwise reported unavailable.
set -eu
cd "$(dirname "$0")"
REPO="$(cd ../../.. && pwd)"
python3 test_web_routes.py "$REPO"
python3 test_http_server.py "$REPO"
if command -v node >/dev/null 2>&1; then
  node test_app_unit.js "$REPO"
  node test_pages.js "$REPO"
  node test_live_follow.js "$REPO"
else
  echo "SKIP: node unavailable; embedded page-JS checks not run (not a pass)."
fi
