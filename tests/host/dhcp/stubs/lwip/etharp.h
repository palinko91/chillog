#pragma once
/* Mechanical etharp stub: static entries are invisible on the host; the
 * lease behavior under test does not depend on them. */
#include "lwip/arch.h"
#include "lwip/err.h"
#include "lwip/ip_addr.h"
#include "lwip/prot/ethernet.h"

static inline err_t etharp_add_static_entry(const ip4_addr_t *ipaddr,
                                            struct eth_addr *ethaddr) {
  (void)ipaddr;
  (void)ethaddr;
  return ERR_OK;
}
static inline void etharp_remove_static_entry(const ip4_addr_t *ipaddr) {
  (void)ipaddr;
}
