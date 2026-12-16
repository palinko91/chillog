# Wi-Fi host regression tests

Lifecycle tests for the real `main/app_wifi.c`: requested-vs-actual power
reconciliation, STA failure isolation, explicit-OFF durability and credential
handling. ESP-IDF drivers are stubbed (`stubs/`: mock event bus with
synchronous dispatch, in-memory NVS); the Flow-owned `wifi_state` variable
is a fixture.

## Run

```sh
bash tests/host/wifi/run.sh
```

Needs only `cc`. No hardware, network, SDK or installs.

## What runs

`test_wifi_state.c` drives the production monitor and event handlers:

1. Fresh boot defaults OFF; the monitor never powers the radio.
2. Explicit ON powers radio + HTTP + mDNS exactly once and stays on;
   the AP DHCP lease is configured pre-start (5 units) and verifies 300 s.
3. Requested ON persists across digest cycles (no display coupling).
4. Failure echoes exhaust the bounded budget over the 1/2/4/8/16 s backoff
   (bare events never fire a connect: no storm); status reports failed,
   radio/AP stay up.
5. Explicit OFF stops everything; delayed STA_DISCONNECTED / GOT_IP /
   STA_START never restart it and never resurrect state.
6. Re-enable restores a full retry budget (first attempt arms on STA_START,
   never inside driver startup); exhaustion still keeps the AP.
7. AP join/leave traffic changes neither power nor STA config.
8. Forget clears STA config + NVS; no phantom reconnect on STA_START.
9. GOT_IP connects services once and persists credentials.
10. Intentional STA disconnect parks without retry; AP stays up.
11. Rapid OFF/ON: stale echoes never wedge the new session's retry budget.
12. A scan pending across explicit OFF is dropped, never replayed.

Review scenarios (`run.sh`): STA_START delivered during `esp_wifi_start`
arms (never fires) the saved-network attempt; startup/retry ordering is
duplicate-safe and backoff-spaced; driver errors advance the bounded
backoff; without credentials nothing is ever armed; HTTP/mDNS/scan
recovery as before.

## Limits

Stubs model driver calls, not RF behavior, channel coexistence, phone
roaming or mDNS resolution. They prove the firmware's request/actual state
machine, not over-the-air reachability. Live association, channel, HTTP
and phone-side behavior stay device gates (bounded monitor captures).
