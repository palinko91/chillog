# WF06 independent code review: HTTP availability and first-frame legend

Status: HOST VERIFIED; TARGET BUILD AND ENABLED-RADIO ACCEPTANCE PENDING
User request: inspect published WF06 code and prepare fixes for AP-associated
but unavailable website and visibly uneven legend spacing, preserving functions.
Baseline: exact remote commit df1d654c59a642ea6e4f5cff8bfc7f8004e25f17;
selected source files reproduced locally with Git blob verification.
Owned paths: Wi-Fi/service lifecycle, HTTP serving/request boundaries, legend,
and focused host regressions. No changes to generated EEZ files, storage,
partitions, sensor acquisition, SDK versions, recording or unlock behaviour.
Evidence: prior 12-case Wi-Fi and web suites pass on the baseline; their mocks
always succeed at HTTP startup and dispatch STA_START only after enable returns.
OBSERVED code defects: failed HTTP startup is never retried while radio stays
on; STA_START during startup is rejected before the power flag is set; legend
is measured before its temperature text exists and not relaid out on update.
The actual device outage cause remains UNKNOWN until enabled-radio HTTP/logs.
Plan: reproduce failures, make minimal production fixes, verify production HTTP
handlers with host transport fixtures, native first-frame renders, and existing
regressions; deliver a patch against the exact published commit.
Checks: host-only in this environment, existing compiler/Node/LVGL; no installs,
network writes, SDK build, flash, serial, recording deletion, push, CI or merge.
Rollback: retain published baseline; apply/revert only the review patch.
Host results: original early-start, failed-HTTP retry and parked-GOT_IP cases
reproduced; corrected lifecycle passes original 12 cases plus six review cases.
Production HTTP handlers execute with host transport fixtures under ASan/UBSan:
startup/registration rollback, all embedded routes, nonblocking connection,
fragmented and oversized bodies, escaped credentials, >1024-byte inventories,
empty/error lists, escaped status, CSV transfer and read-only health. Original
256-byte request and large-list stack overflows both reproduced under ASan.
Bounded JSON helpers pass 10000 deterministic round-trip/malformed-input cases.
Native suite rebuilt all 483 LVGL C files and passes existing interaction,
overlay, Clear and period gates plus first-boot Dark/Light x Celsius/Fahrenheit.
Web page tests cover pending/success/failure/timeout, restored Disconnect,
recording exports and the original clock contract. Probe tested against a
loopback fixture only. No ESP-IDF build, flash, serial, RF or real device HTTP.
The user's actual network outage cause is still UNKNOWN pending those gates.
Next: apply exact patch on WSL, run required gates and guarded SDK build, then
authorised app-only flash and enabled-radio serial + real HTTP verification.
