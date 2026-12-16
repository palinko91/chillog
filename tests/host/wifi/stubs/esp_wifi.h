#pragma once
#include "esp_err.h"
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

/* Minimal fixture of the ESP-IDF Wi-Fi API: only what main/app_wifi.c uses.
 * Event bases/IDs are ints (see esp_event.h note). */
#define WIFI_AUTH_OPEN 0
#define WIFI_MODE_STA 1
#define WIFI_MODE_APSTA 3
#define WIFI_IF_STA 0
#define WIFI_IF_AP 1
#define WIFI_PS_NONE 0

typedef struct {
  uint8_t ssid[32];
  uint8_t ssid_len;
  uint8_t channel;
  uint8_t max_connection;
  int authmode;
} wifi_ap_cfg_t;
typedef struct {
  uint8_t ssid[32];
  uint8_t password[64];
} wifi_sta_cfg_t;
typedef struct {
  wifi_ap_cfg_t ap;
  wifi_sta_cfg_t sta;
} wifi_config_t;

typedef struct { int dummy; } wifi_init_config_t;
#define WIFI_INIT_CONFIG_DEFAULT() {0}

typedef struct {
  uint8_t ssid[32];
  uint8_t primary; /* channel (real field; used by DIAG scan log) */
  int8_t rssi;
  int authmode;
} wifi_ap_record_t;

typedef struct { uint8_t mac[6]; int aid; } wifi_event_ap_staconnected_t;
typedef struct { uint8_t mac[6]; int aid; unsigned reason; } wifi_event_ap_stadisconnected_t;
typedef struct { int rssi; uint8_t mac[6]; } wifi_event_ap_probe_req_rx_t;
typedef struct {
  uint8_t ssid[32];
  uint8_t bssid[6];
  uint8_t channel;
} wifi_event_sta_connected_t;
typedef struct {
  uint8_t ssid[32];
  uint8_t ssid_len;
  uint8_t bssid[6];
  uint8_t reason;
} wifi_event_sta_disconnected_t;

typedef struct { int num; } wifi_sta_list_t;

typedef uint32_t esp_ip4_addr_t;
typedef struct { uint32_t ip; uint32_t netmask; uint32_t gw; } esp_netif_ip_info_t;
typedef struct { esp_netif_ip_info_t ip_info; int ip_changed; } ip_event_got_ip_t;

esp_err_t esp_wifi_init(const wifi_init_config_t *cfg);
esp_err_t esp_wifi_set_mode(int mode);
esp_err_t esp_wifi_set_config(int ifx, const wifi_config_t *cfg);
esp_err_t esp_wifi_get_config(int ifx, wifi_config_t *cfg);
esp_err_t esp_wifi_start(void);
esp_err_t esp_wifi_stop(void);
esp_err_t esp_wifi_connect(void);
esp_err_t esp_wifi_disconnect(void);
esp_err_t esp_wifi_scan_start(const void *config, bool block);
esp_err_t esp_wifi_scan_get_ap_records(uint16_t *n, wifi_ap_record_t *list);
esp_err_t esp_wifi_sta_get_ap_info(wifi_ap_record_t *ap);
esp_err_t esp_wifi_ap_get_sta_list(wifi_sta_list_t *list);
esp_err_t esp_wifi_set_ps(int ps);
char *esp_ip4addr_ntoa(const esp_ip4_addr_t *addr, char *buf, int buflen);
