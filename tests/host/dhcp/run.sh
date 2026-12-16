#!/bin/sh
# Pinned-DHCPS packet behavior: the REAL ESP-IDF 6.1 dhcpserver.c driven with
# crafted DHCP wire packets. No mocks of the allocation/eviction logic.
# Needs only cc + the installed SDK (IDF_PATH or the default location).
# Exit 0 = all pass for the probed MAX_STATION_NUM boundary.
set -eu
cd "$(dirname "$0")"

if [ -z "${IDF_PATH:-}" ]; then
  IDF_PATH="$HOME/.espressif/v6.1/esp-idf"
fi
if [ ! -f "$IDF_PATH/components/lwip/apps/dhcpserver/dhcpserver.c" ]; then
  echo "DHCP-SKIPPED: pinned dhcpserver.c not found at $IDF_PATH (no SDK)."
  echo "Held pending: install/provide the SDK, do not mark as passed."
  exit 3
fi
SDK_INCLUDE_APPS="$IDF_PATH/components/lwip/include/apps"
SDK_INCLUDE_LWIP="$IDF_PATH/components/lwip/include"
SDK_SRC="$IDF_PATH/components/lwip/apps/dhcpserver/dhcpserver.c"

for MAX in 8 32; do
  echo "--- pinned DHCPS with MAX_STATION_NUM=$MAX ---"
  cc -std=c99 -Wall -Wextra \
    -I stubs -I "$SDK_INCLUDE_APPS" -I "$SDK_INCLUDE_LWIP" \
    -DESP_DHCPS=1 -DCONFIG_LWIP_DHCPS_MAX_STATION_NUM="$MAX" \
    -w "$SDK_SRC" \
    test_dhcp_pinned.c -o test_dhcp_"$MAX"
  ./test_dhcp_"$MAX"
done
