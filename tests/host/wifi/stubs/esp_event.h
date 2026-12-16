#pragma once
#include "esp_err.h"
#include <stdint.h>
/* Integer bases (real IDF uses unique string addresses; equality is what
 * production code relies on, and ints are unambiguous across host TUs). */
typedef int esp_event_base_t;
#define WIFI_EVENT 1
#define IP_EVENT 2
#define ESP_EVENT_ANY_ID -1
#define WIFI_EVENT_STA_START 10
#define WIFI_EVENT_STA_STOP 11
#define WIFI_EVENT_STA_CONNECTED 12
#define WIFI_EVENT_STA_DISCONNECTED 13
#define WIFI_EVENT_AP_START 20
#define WIFI_EVENT_AP_STOP 21
#define WIFI_EVENT_AP_STACONNECTED 22
#define WIFI_EVENT_AP_STADISCONNECTED 23
#define WIFI_EVENT_AP_PROBEREQRECVED 25
#define WIFI_EVENT_SCAN_DONE 24
#define IP_EVENT_STA_GOT_IP 30
#define IP_EVENT_ASSIGNED_IP_TO_CLIENT 31
typedef void (*esp_event_handler_t)(void *arg, esp_event_base_t base, int32_t id, void *data);
esp_err_t esp_event_handler_instance_register(esp_event_base_t base, int32_t id,
    esp_event_handler_t handler, void *arg, void **out);
/* Test seam: synchronously invoke matching registered handlers. */
void chillog_test_dispatch(esp_event_base_t base, int32_t id, void *data);
