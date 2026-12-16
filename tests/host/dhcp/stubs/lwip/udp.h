#pragma once
/* Mechanical UDP stub: captures every sent datagram (wire proof) and
 * records the recv callback so the harness can inject crafted packets. */
#include "lwip/arch.h"
#include "lwip/err.h"
#include "lwip/ip_addr.h"
#include "lwip/netif.h"
#include <stdlib.h>
#include <string.h>

struct udp_pcb;
typedef void (*udp_recv_fn)(void *arg, struct udp_pcb *pcb, struct pbuf *p,
                            const ip_addr_t *addr, u16_t port);

struct udp_pcb {
  udp_recv_fn recv;
  void *recv_arg;
  struct netif *bound_netif;
};

/* Capture of the most recent datagram (OFFER/ACK/NAK bytes under test). */
#define TEST_DHCP_MAX_DGRAM 1500

extern unsigned char test_last_dgram[TEST_DHCP_MAX_DGRAM];
extern unsigned test_last_dgram_len;
extern unsigned test_send_count;
extern struct udp_pcb *test_last_pcb;

static struct udp_pcb *udp_new(void) {
  struct udp_pcb *pcb = (struct udp_pcb *)calloc(1, sizeof(*pcb));
  test_last_pcb = pcb;
  return pcb;
}
static inline void udp_remove(struct udp_pcb *pcb) { free(pcb); }
static inline void udp_disconnect(struct udp_pcb *pcb) { (void)pcb; }
static inline void udp_bind_netif(struct udp_pcb *pcb, struct netif *netif) {
  if (pcb)
    pcb->bound_netif = netif;
}
static inline err_t udp_bind(struct udp_pcb *pcb, const ip_addr_t *ip,
                             u16_t port) {
  (void)pcb;
  (void)ip;
  (void)port;
  return ERR_OK;
}
static inline void udp_recv(struct udp_pcb *pcb, udp_recv_fn recv,
                            void *recv_arg) {
  if (pcb) {
    pcb->recv = recv;
    pcb->recv_arg = recv_arg;
  }
}

static inline err_t udp_sendto(struct udp_pcb *pcb, struct pbuf *p,
                               const ip_addr_t *dst_ip, u16_t dst_port) {
  (void)pcb;
  (void)dst_ip;
  (void)dst_port;
  test_send_count++;
  test_last_dgram_len = 0;
  if (p && p->payload && p->tot_len <= TEST_DHCP_MAX_DGRAM) {
    memcpy(test_last_dgram, p->payload, p->tot_len);
    test_last_dgram_len = p->tot_len;
  }
  return ERR_OK;
}
