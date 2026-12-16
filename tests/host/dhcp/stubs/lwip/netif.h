#pragma once
/* Mechanical netif stub: up-flag plus IPv4 info, mirroring what the pinned
 * server start/stop paths consult. */
#include "lwip/arch.h"
#include "lwip/ip_addr.h"

#define NETIF_FLAG_UP 0x01U
struct netif {
  ip_addr_t ip_addr;
  ip_addr_t netmask;
  ip_addr_t gw;
  u8_t flags;
};

static inline int netif_is_up(const struct netif *netif) {
  return netif != NULL && (netif->flags & NETIF_FLAG_UP) != 0;
}
