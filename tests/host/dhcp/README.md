# Pinned DHCPS packet tests

Drives the **real** ESP-IDF 6.1 `dhcpserver.c` (installed SDK source,
compiled verbatim) with crafted DHCP wire packets. Only mechanical
plumbing is stubbed (`stubs/`: flat pbufs, virtual-time coarse ticks,
datagram capture, no-op static ARP, exact live/peak heap accounting).
No mocks of the allocation/expiry/eviction logic — every verdict is read
off captured OFFER/ACK/NAK bytes and the real `dhcp_search_ip_on_mac`.

## Run

```sh
bash tests/host/dhcp/run.sh
```

Needs only `cc` plus the installed SDK (`IDF_PATH`, defaulting to the
project's 6.1 install). Without the SDK the suite reports
`DHCP-SKIPPED` (held pending, never a pass).

## What runs (for both MAX_STATION_NUM=8 and =32)

- T1 default wire lease 7200 s; first pool IP `.4.2`.
- T2 `dhcps_set_option_info(lease=5)` (the exact function the firmware's
  `esp_netif` SET path reaches) => 300 s on the wire.
- T3 same-MAC reconnect reuses its IP.
- T4 12 rapid identities: all assigned (no allocation-path eviction);
  the 1 s timer trims toward MAX afterwards.
- T6 exact expiry at 300 s without traffic.
- T7 renewal at 200 s keeps the entry alive past 300 s.
- T8 vanished client (no RELEASE) expires; IP reused.
- T9 RELEASE frees immediately; IP reused.
- T10 DECLINE absorbed; server keeps assigning.
- T11 AP-stop cleanup frees all leases; restart serves again.
- T13 client hostname stored/reported.
- T5 100-entry pool exhausts at `.4.101`; the 101st identity gets a NAK.
- T12 retained-lease heap footprint (sizing proof for the 32 cap).

## Limits

Stubs model packet I/O, time and ARP, not RF or phone behavior. Passes
prove the pinned server's packet-level behavior, not over-the-air
reachability — live AP/DHCP acceptance stays a device gate.
