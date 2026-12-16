#pragma once
/* Minimal DHCP-client-timer constants with the real default values.
 * Only the coarse-timer period is used by the pinned server under test. */
#include "lwip/arch.h"
#define DHCP_COARSE_TIMER_SECS 60
#define DHCP_COARSE_TIMER_MSECS (DHCP_COARSE_TIMER_SECS * 1000UL)
