#pragma once
#include "esp_err.h"
#include "esp_wifi.h"
typedef void esp_netif_t;
typedef struct {
  esp_netif_t *esp_netif;
  esp_ip4_addr_t ip;
  uint8_t mac[6];
  char hostname[1];
} ip_event_assigned_ip_to_client_t;

/* Supported DHCP-server option contract (mirrors the documented
 * esp_netif API: SET is rejected once the server has started, GET is
 * rejected while it is stopped). This models the API rules only — the
 * packet-level DHCP behavior is covered separately against the real
 * pinned dhcpserver.c in tests/host/dhcp. */
typedef enum {
  ESP_NETIF_OP_START = 0,
  ESP_NETIF_OP_SET,
  ESP_NETIF_OP_GET,
  ESP_NETIF_OP_MAX
} esp_netif_dhcp_option_mode_t;
typedef enum {
  ESP_NETIF_SUBNET_MASK = 1,
  ESP_NETIF_DOMAIN_NAME_SERVER = 6,
  ESP_NETIF_ROUTER_SOLICITATION_ADDRESS = 32,
  ESP_NETIF_REQUESTED_IP_ADDRESS = 50,
  ESP_NETIF_IP_ADDRESS_LEASE_TIME = 51
} esp_netif_dhcp_option_id_t;
#define ESP_ERR_ESP_NETIF_DHCP_ALREADY_STARTED 100
#define ESP_ERR_ESP_NETIF_DHCP_ALREADY_STOPPED 101

esp_err_t esp_netif_init(void);
esp_err_t esp_event_loop_create_default(void);
esp_netif_t *esp_netif_create_default_wifi_ap(void);
esp_netif_t *esp_netif_create_default_wifi_sta(void);
esp_netif_t *esp_netif_get_handle_from_ifkey(const char *if_key);
esp_err_t esp_netif_dhcps_option(esp_netif_t *esp_netif,
                                 esp_netif_dhcp_option_mode_t opt_op,
                                 esp_netif_dhcp_option_id_t opt_id, void *opt_val,
                                 uint32_t opt_len);
