# Precision website host tests

Host checks for the WF06 embedded website (`main/web/`): shared-library
units, exact page scripts executed with DOM/fetch fixtures, and the
firmware route/contract wiring. No browser, network, SDK, install or
hardware. Disposable fixtures only.

## Run

```sh
bash tests/host/web/run.sh
```

Node is required for the page-JS checks (reported SKIP when absent, never a
pass); the route test needs only Python 3.

## What runs

1. `test_web_routes.py` parses `main/web_server.c` and `main/CMakeLists.txt`:
   canonical `main/web/` set present, explicit `EMBED_FILES` (no
   `CONFIGURE_DEPENDS`), embedded symbols, preserved URLs (`/`,
   `/web/index.html`, `/web/wifi.html`, `/web/settings.html`,
   `/web/app.css`, `/web/app.js`, `/web/chart.js`, `/clock`), MIME types,
   `no-store` headers, untouched API shapes (`/api/list`, `/api/time`,
   Wi-Fi endpoints, `/logs/`), handler capacity, embedded-before-SPIFFS
   registration order, and removal of the stale SPIFFS root route.
2. `test_app_unit.js` (node) tests `main/web/app.js`: CSV parsing
   (threshold comments, NaN gaps, malformed rows), period display branches
   (active/known/unknown/interrupted/legacy bounds), hostile-filename
   download URIs, badge allowlist, localStorage theme persistence.
3. `test_pages.js` (node + `vm`) executes the exact served page scripts:
   recordings list/selection/period (seconds), solid measurements with
   dashed 6/4 limits, gaps, alert summary, selection-preserving theme
   toggle, encoded CSV download, image export, empty/error states; settings
   status/scan/connect/forget with safe textContent rendering and the
   Settings→`/clock` link; shell checks (nav, `aria-current`, theme button,
   clock back-links, no `innerHTML` assembly).

## Limits

Fixtures substitute the browser, Chart.js rendering, ESP HTTP server and
the phone network; they are not visual proof or a real HTTP round-trip.
Target gates stay separate: guarded ESP-IDF build (app fit, embed linkage),
app-only flash, served-asset identity on the device (`/`, `/clock`,
MIME/cache headers), and physical phone/desktop inspection.
