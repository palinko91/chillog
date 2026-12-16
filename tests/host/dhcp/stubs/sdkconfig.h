#pragma once
/* Test-local sdkconfig: mirrors the production sdkconfig values for the
 * DHCPS knobs under test. MAX_STATION_NUM may be overridden on the compiler
 * command line (-D) to probe the 8 vs 32 capacity boundary. */
#include <stdint.h>
#ifndef CONFIG_LWIP_DHCPS
#define CONFIG_LWIP_DHCPS 1
#endif
#ifndef CONFIG_LWIP_DHCPS_REPORT_CLIENT_HOSTNAME
#define CONFIG_LWIP_DHCPS_REPORT_CLIENT_HOSTNAME 1
#endif
#ifndef CONFIG_LWIP_DHCPS_LEASE_UNIT
#define CONFIG_LWIP_DHCPS_LEASE_UNIT 60
#endif
#ifndef CONFIG_LWIP_DHCPS_MAX_STATION_NUM
#define CONFIG_LWIP_DHCPS_MAX_STATION_NUM 32
#endif
#ifndef CONFIG_LWIP_DHCPS_MAX_HOSTNAME_LEN
#define CONFIG_LWIP_DHCPS_MAX_HOSTNAME_LEN 64
#endif
#ifndef CONFIG_LWIP_DHCPS_STATIC_ENTRIES
#define CONFIG_LWIP_DHCPS_STATIC_ENTRIES 1
#endif
