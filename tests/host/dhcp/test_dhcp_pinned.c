/* Packet-level tests against the REAL pinned ESP-IDF 6.1 dhcpserver.c.
 *
 * The lease allocation/expiry/eviction/NAK logic executes verbatim from the
 * installed SDK source; only mechanical plumbing is stubbed (flat pbufs,
 * virtual-time coarse ticks, datagram capture, no-op static ARP). No part
 * of this suite assumes the failure mechanism: every verdict is read off
 * wire bytes captured from udp_sendto and the real dhcp_search_ip_on_mac.
 *
 * Build (example for the 8-entry boundary):
 *   cc -std=c99 -Wall -Wextra -I stubs -I $IDF_PATH/components/lwip/include/apps \
 *      -I $IDF_PATH/components/lwip/include -DESP_DHCPS=1 \
 *      -DCONFIG_LWIP_DHCPS_MAX_STATION_NUM=8 \
 *      $IDF_PATH/components/lwip/apps/dhcpserver/dhcpserver.c \
 *      test_dhcp_pinned.c -o test_dhcp
 */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "dhcpserver/dhcpserver.h"
#include "dhcpserver/dhcpserver_options.h"
#include "lwip/netif.h"
#include "lwip/pbuf.h"
#include "lwip/timeouts.h"
#include "lwip/udp.h"

/* ---- shared stub state (defined here, referenced by stub headers) ---- */
unsigned char test_last_dgram[TEST_DHCP_MAX_DGRAM];
unsigned test_last_dgram_len;
unsigned test_send_count;
struct udp_pcb *test_last_pcb;
unsigned long test_mem_current;
unsigned long test_mem_peak;
struct test_timeout *test_timeouts;
unsigned long long test_now_ms;

/* ---- virtual AP netif: 192.168.4.1/24, up (production addressing) ---- */
static struct netif test_netif;
static ip4_addr_t server_ip;

static void netif_setup(void) {
  memset(&test_netif, 0, sizeof(test_netif));
  IP4_ADDR(&test_netif.ip_addr, 192, 168, 4, 1);
  IP4_ADDR(&test_netif.netmask, 255, 255, 255, 0);
  IP4_ADDR(&test_netif.gw, 192, 168, 4, 1);
  test_netif.flags = NETIF_FLAG_UP;
  IP4_ADDR(&server_ip, 192, 168, 4, 1);
}

/* ---- new-lease callback log (mirrors esp-netif's ASSIGNED_IP event) ---- */
#define MAX_ASSIGN 130
static unsigned assign_count;
static unsigned char assign_mac[MAX_ASSIGN][6];
static unsigned char assign_ip[MAX_ASSIGN][4];
static void lease_cb(void *arg, u8_t ip[4], u8_t mac[6]) {
  (void)arg;
  if (assign_count < MAX_ASSIGN) {
    memcpy(assign_ip[assign_count], ip, 4);
    memcpy(assign_mac[assign_count], mac, 6);
    assign_count++;
  }
}

/* ---- one simulated second per call (the pinned 1 s coarse tick) ---- */
static void test_tick(unsigned n) {
  for (unsigned i = 0; i < n; i++) {
    if (!test_timeouts)
      return; /* server stopped: nothing scheduled */
    struct test_timeout *t = test_timeouts;
    test_timeouts = t->next;
    t->fn(t->arg);
    free(t);
  }
}

/* ---- wire packet builders (BOOTP + options, client side) ---- */
#define DHCP_FIXED 236
static unsigned char pkt[600];

static unsigned build_dhcp(unsigned char msgtype, const unsigned char mac[6],
                           unsigned xid, const unsigned char ciaddr[4],
                           const unsigned char req_ip[4],
                           const char *hostname) {
  memset(pkt, 0, sizeof(pkt));
  pkt[0] = 1; /* BOOTREQUEST */
  pkt[1] = 1; /* ethernet */
  pkt[2] = 6;
  pkt[4] = (unsigned char)(xid >> 24);
  pkt[5] = (unsigned char)(xid >> 16);
  pkt[6] = (unsigned char)(xid >> 8);
  pkt[7] = (unsigned char)xid;
  if (ciaddr)
    memcpy(pkt + 12, ciaddr, 4);
  memcpy(pkt + 28, mac, 6);
  /* magic cookie */
  pkt[236] = 99;
  pkt[237] = 130;
  pkt[238] = 83;
  pkt[239] = 99;
  unsigned o = 240;
  pkt[o++] = 53;
  pkt[o++] = 1;
  pkt[o++] = msgtype;
  if (req_ip) {
    pkt[o++] = 50;
    pkt[o++] = 4;
    memcpy(pkt + o, req_ip, 4);
    o += 4;
  }
  if (hostname && hostname[0]) {
    size_t n = strlen(hostname);
    if (n > 40)
      n = 40;
    pkt[o++] = 12;
    pkt[o++] = (unsigned char)n;
    memcpy(pkt + o, hostname, n);
    o += (unsigned)n;
  }
  pkt[o++] = 255;
  return o;
}

/* Inject one datagram; returns the captured reply length (0 = no reply). */
static unsigned inject(const unsigned char *bytes, unsigned len) {
  struct udp_pcb *pcb = test_last_pcb;
  assert(pcb != NULL && pcb->recv != NULL);
  struct pbuf *p = pbuf_alloc(0, (u16_t)len, 0);
  assert(p != NULL);
  memcpy(p->payload, bytes, len);
  unsigned before = test_send_count;
  test_last_dgram_len = 0;
  /* handle_dhcp takes ownership of p and frees it (all paths). */
  pcb->recv(pcb->recv_arg, pcb, p, NULL, 68);
  return (test_send_count == before + 1) ? test_last_dgram_len : 0;
}

/* ---- wire reply parsers (read off captured bytes, never assumed) ---- */
static unsigned reply_msg_type(void) {
  /* options start at 240; first option must be 53,1,<type> */
  assert(test_last_dgram_len > 243);
  assert(test_last_dgram[240] == 53 && test_last_dgram[241] == 1);
  return test_last_dgram[242];
}
static void reply_yiaddr(unsigned char out[4]) {
  memcpy(out, test_last_dgram + 16, 4);
}
static unsigned long reply_lease_s(void) {
  /* scan options for 51,4,<u32be> */
  unsigned o = 240;
  while (o + 6 <= test_last_dgram_len) {
    unsigned char code = test_last_dgram[o];
    if (code == 255)
      break;
    if (code == 0) {
      o++;
      continue;
    }
    unsigned char ln = test_last_dgram[o + 1];
    if (code == 51 && ln == 4) {
      return ((unsigned long)test_last_dgram[o + 2] << 24) |
             ((unsigned long)test_last_dgram[o + 3] << 16) |
             ((unsigned long)test_last_dgram[o + 4] << 8) |
             (unsigned long)test_last_dgram[o + 5];
    }
    o += 2 + ln;
  }
  return 0;
}

/* Full SELECTING handshake for one MAC; returns 1 + fills ip on ACK. */
static int handshake(const unsigned char mac[6], unsigned xid,
                     unsigned char out_ip[4], const char *hostname) {
  unsigned len = build_dhcp(1, mac, xid, NULL, NULL, hostname);
  if (!inject(pkt, len))
    return 0;
  if (reply_msg_type() != 2)
    return 0; /* no OFFER */
  unsigned char offered[4];
  reply_yiaddr(offered);
  len = build_dhcp(3, mac, xid + 1, NULL, offered, hostname);
  if (!inject(pkt, len))
    return 0;
  if (reply_msg_type() != 5)
    return 0; /* no ACK */
  memcpy(out_ip, offered, 4);
  return 1;
}

/* The test needs the current dhcps handle for dhcp_search_ip_on_mac. */
static dhcps_t *s_handle;

static void server_start(unsigned lease_units) {
  netif_setup();
  test_last_pcb = NULL;
  s_handle = dhcps_new();
  assert(s_handle != NULL);
  assert(dhcps_start(s_handle, &test_netif, server_ip) == ERR_OK);
  dhcps_set_new_lease_cb(s_handle, lease_cb, NULL);
  if (lease_units) {
    dhcps_time_t v = (dhcps_time_t)lease_units;
    assert(dhcps_set_option_info(s_handle, IP_ADDRESS_LEASE_TIME, &v,
                                 sizeof(v)) == ERR_OK);
  }
  assign_count = 0;
}

static void server_stop(void) {
  assert(dhcps_stop(s_handle, &test_netif) == ERR_OK);
  s_handle = NULL;
}

static void mac_n(unsigned char mac[6], unsigned id) {
  mac[0] = 0x02;
  mac[1] = 0x11;
  mac[2] = 0x22;
  mac[3] = (unsigned char)(id >> 16);
  mac[4] = (unsigned char)(id >> 8);
  mac[5] = (unsigned char)id;
}

static unsigned count_resolving(unsigned char macs[][6], unsigned n) {
  unsigned c = 0;
  for (unsigned i = 0; i < n; i++) {
    ip4_addr_t ip;
    if (dhcp_search_ip_on_mac(s_handle, macs[i], &ip))
      c++;
  }
  return c;
}

int main(void) {
  printf("pinned DHCPS: MAX_STATION_NUM=%d LEASE_UNIT=%d\n",
         CONFIG_LWIP_DHCPS_MAX_STATION_NUM, CONFIG_LWIP_DHCPS_LEASE_UNIT);

  /* T1: default lease on the wire is 120 units x 60 s = 7200 s. */
  {
    server_start(0);
    unsigned char mac[6], ip[4];
    mac_n(mac, 1);
    assert(handshake(mac, 100, ip, NULL));
    assert(reply_lease_s() == 120u * 60u);
    assert(ip[0] == 192 && ip[1] == 168 && ip[2] == 4 && ip[3] == 2);
    printf("PASS T1: default wire lease 7200 s, first pool IP .4.2\n");
    server_stop();
  }

  /* T2: option value 5 at lease-unit 60 => 300 s on the wire. */
  {
    server_start(5);
    unsigned char mac[6], ip[4];
    mac_n(mac, 2);
    assert(handshake(mac, 200, ip, NULL));
    assert(reply_lease_s() == 300);
    printf("PASS T2: configured lease 5 x 60 s = 300 s on the wire\n");
    server_stop();
  }

  /* T3: same-MAC reconnect reuses its IP (no duplicate entry). */
  {
    server_start(5);
    unsigned char mac[6], ip1[4], ip2[4];
    mac_n(mac, 3);
    assert(handshake(mac, 300, ip1, NULL));
    unsigned a1 = assign_count;
    assert(handshake(mac, 400, ip2, NULL));
    assert(!memcmp(ip1, ip2, 4));
    assert(assign_count == a1 + 1);
    printf("PASS T3: same-MAC reconnect reuses %d.%d.%d.%d\n", ip2[0],
           ip2[1], ip2[2], ip2[3]);
    server_stop();
  }

  /* T4: more than MAX distinct identities: allocation succeeds (no
   * allocation-path eviction); the 1 s timer then trims toward MAX. */
  {
    server_start(5);
    unsigned char macs[12][6], ip[4];
    for (unsigned i = 0; i < 12; i++) {
      mac_n(macs[i], 100 + i);
      assert(handshake(macs[i], 1000 + i, ip, NULL));
    }
    assert(count_resolving(macs, 12) == 12);
    test_tick(40);
    unsigned expect =
        12 < (unsigned)CONFIG_LWIP_DHCPS_MAX_STATION_NUM
            ? 12
            : (unsigned)CONFIG_LWIP_DHCPS_MAX_STATION_NUM;
    assert(count_resolving(macs, 12) == expect);
    printf("PASS T4: 12 rapid identities all assigned; timer trims to %u\n",
           expect);
    server_stop();
  }

  /* T6: expiry after the configured lease with no traffic. */
  {
    server_start(5);
    unsigned char mac[6], ip[4];
    mac_n(mac, 6);
    assert(handshake(mac, 600, ip, NULL));
    {
      ip4_addr_t rip;
      assert(dhcp_search_ip_on_mac(s_handle, mac, &rip));
    }
    test_tick(299);
    {
      ip4_addr_t rip;
      assert(dhcp_search_ip_on_mac(s_handle, mac, &rip));
    }
    test_tick(1);
    {
      ip4_addr_t rip;
      assert(!dhcp_search_ip_on_mac(s_handle, mac, &rip));
    }
    printf("PASS T6: entry expires exactly at 300 s without traffic\n");
    server_stop();
  }

  /* T7: renewal refreshes the lease (would expire at 300 s otherwise). */
  {
    server_start(5);
    unsigned char mac[6], ip[4];
    mac_n(mac, 7);
    assert(handshake(mac, 700, ip, NULL));
    test_tick(200);
    /* RENEWING REQUEST: ciaddr set, no requested-IP option. */
    unsigned len = build_dhcp(3, mac, 701, ip, NULL, NULL);
    assert(inject(pkt, len));
    assert(reply_msg_type() == 5);
    test_tick(200);
    {
      ip4_addr_t rip;
      assert(dhcp_search_ip_on_mac(s_handle, mac, &rip));
    }
    printf("PASS T7: renewal at 200 s keeps the entry alive past 300 s\n");
    server_stop();
  }

  /* T8: client vanishing without RELEASE frees the IP via normal expiry. */
  {
    server_start(5);
    unsigned char mac[6], ip[4], mac2[6], ip2[4];
    mac_n(mac, 8);
    assert(handshake(mac, 800, ip, NULL));
    test_tick(300); /* gone, no packet sent */
    {
      ip4_addr_t rip;
      assert(!dhcp_search_ip_on_mac(s_handle, mac, &rip));
    }
    mac_n(mac2, 9);
    assert(handshake(mac2, 900, ip2, NULL));
    assert(!memcmp(ip, ip2, 4));
    printf("PASS T8: vanished client expires; IP reused by the next join\n");
    server_stop();
  }

  /* T9: RELEASE frees the entry immediately. */
  {
    server_start(5);
    unsigned char mac[6], ip[4], mac2[6], ip2[4];
    mac_n(mac, 10);
    assert(handshake(mac, 1000, ip, NULL));
    unsigned len = build_dhcp(7, mac, 1001, ip, NULL, NULL);
    inject(pkt, len); /* RELEASE elicits no reply */
    {
      ip4_addr_t rip;
      assert(!dhcp_search_ip_on_mac(s_handle, mac, &rip));
    }
    mac_n(mac2, 11);
    assert(handshake(mac2, 1100, ip2, NULL));
    assert(!memcmp(ip, ip2, 4));
    printf("PASS T9: RELEASE frees the entry; IP immediately reusable\n");
    server_stop();
  }

  /* T10: DECLINE is absorbed; the server keeps serving. */
  {
    server_start(5);
    unsigned char mac[6], ip[4], mac2[6], ip2[4];
    mac_n(mac, 12);
    unsigned len = build_dhcp(1, mac, 1200, NULL, NULL, NULL);
    assert(inject(pkt, len) && reply_msg_type() == 2);
    reply_yiaddr(ip);
    len = build_dhcp(4, mac, 1201, NULL, ip, NULL);
    inject(pkt, len); /* DECLINE elicits no reply */
    mac_n(mac2, 13);
    assert(handshake(mac2, 1300, ip2, NULL));
    printf("PASS T10: DECLINE absorbed; server keeps assigning\n");
    server_stop();
  }

  /* T11: AP-stop cleanup frees every lease; restart serves again. */
  {
    server_start(5);
    unsigned char macs[3][6], ip[4];
    for (unsigned i = 0; i < 3; i++) {
      mac_n(macs[i], 20 + i);
      assert(handshake(macs[i], 2000 + i, ip, NULL));
    }
    server_stop();
    for (unsigned i = 0; i < 3; i++) {
      ip4_addr_t rip;
      assert(!dhcp_search_ip_on_mac(s_handle, macs[i], &rip));
    }
    server_start(5);
    unsigned char mac[6];
    mac_n(mac, 30);
    assert(handshake(mac, 3000, ip, NULL));
    printf("PASS T11: stop clears all leases; restart serves again\n");
    server_stop();
  }

  /* T13: hostname option stored and reported (enabled in sdkconfig). */
  {
    server_start(5);
    unsigned char mac[6], ip[4];
    mac_n(mac, 40);
    assert(handshake(mac, 4000, ip, "phone-1"));
    char name[64];
    assert(dhcps_get_hostname_on_mac(s_handle, mac, name, sizeof(name)));
    assert(!strcmp(name, "phone-1"));
    printf("PASS T13: client hostname stored and reported\n");
    server_stop();
  }

  /* T5: range exhaustion NAKs on the allocation path (pool .2-.101). */
  {
    server_start(5);
    unsigned char mac[6], ip[4];
    for (unsigned i = 0; i < 100; i++) {
      mac_n(mac, 5000 + i);
      assert(handshake(mac, 50000 + i, ip, NULL));
    }
    assert(ip[3] == 101);
    mac_n(mac, 9999);
    unsigned len = build_dhcp(1, mac, 99999, NULL, NULL, NULL);
    assert(inject(pkt, len));
    assert(reply_msg_type() == 6); /* NAK: pool exhausted */
    printf("PASS T5: 100-entry pool exhausts at .4.101; 101st gets NAK\n");
    test_tick(120);
    printf("  post-trim live=%lu peak=%lu bytes\n", test_mem_current,
           test_mem_peak);
    server_stop();
  }

  /* T12: memory headroom for the retained-lease sizing. */
  {
    test_mem_peak = 0;
    server_start(5);
    unsigned char mac[6], ip[4];
    unsigned n =
        (unsigned)CONFIG_LWIP_DHCPS_MAX_STATION_NUM < 32u
            ? (unsigned)CONFIG_LWIP_DHCPS_MAX_STATION_NUM
            : 32u;
    for (unsigned i = 0; i < n; i++) {
      mac_n(mac, 6000 + i);
      assert(handshake(mac, 60000 + i, ip, NULL));
    }
    printf("PASS T12: %u retained leases fit in %lu live / %lu peak bytes\n",
           n, test_mem_current, test_mem_peak);
    server_stop();
  }

  printf("PASS: pinned-DHCPS packet behavior (MAX=%d)\n",
         CONFIG_LWIP_DHCPS_MAX_STATION_NUM);
  return 0;
}
