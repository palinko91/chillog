#pragma once
/* Mechanical IP-address stub with REAL lwIP byte-order semantics:
 * addresses are stored in network byte order; ip4_addr1..4 read raw bytes;
 * netcmp compares masked network-order words. Only the helpers the pinned
 * dhcpserver.c uses are provided. ip_addr_t is unified with ip4_addr_t:
 * the server only ever carries IPv4 values through it. */
#include "lwip/arch.h"
#include <string.h>

typedef struct ip4_addr {
  u32_t addr;
} ip4_addr_t;
typedef struct ip4_addr ip_addr_t;

/* Real lwIP semantics: IP4_ADDR stores network byte order, i.e. the macro
 * byte-swaps the host-order construction (PP_HTONL). */
#define LWIP_MAKEU32(a, b, c, d) \
  ((((u32_t)((a) & 0xff)) << 24) | (((u32_t)((b) & 0xff)) << 16) | \
   (((u32_t)((c) & 0xff)) << 8) | ((u32_t)((d) & 0xff)))
/* Compile-time byte swap, identical math to lwIP's PP_HTONL. */
#define PP_HTONL(x) \
  ((((x) & 0xff000000UL) >> 24) | (((x) & 0x00ff0000UL) >> 8) | \
   (((x) & 0x0000ff00UL) << 8) | (((x) & 0x000000ffUL) << 24))
#define IP4_ADDR(ipaddr, a, b, c, d) \
  ((ipaddr)->addr = PP_HTONL(LWIP_MAKEU32(a, b, c, d)))
#define IP_ADDR_ANY ((const ip_addr_t *)0)
#define ip_2_ip4(ipaddr) (ipaddr)
#define ip4_addr_set(dest, src) ((dest)->addr = (src)->addr)
#define ip4_addr_copy(dest, src) ((dest)->addr = (src).addr)
#define ip4_addr_isany_val(_a) ((_a).addr == 0)
static inline int ip4_addr_isany(const ip4_addr_t *addr) {
  return addr == NULL || addr->addr == 0;
}
#define ip4_addr_netcmp(addr1, addr2, mask) \
  (((addr1)->addr & (mask)->addr) == ((addr2)->addr & (mask)->addr))
#define ip4_addr1(ipaddr) (((const u8_t *)(ipaddr))[0])
#define ip4_addr2(ipaddr) (((const u8_t *)(ipaddr))[1])
#define ip4_addr3(ipaddr) (((const u8_t *)(ipaddr))[2])
#define ip4_addr4(ipaddr) (((const u8_t *)(ipaddr))[3])
#define IPADDR4_INIT(u32val) { (u32val) }

