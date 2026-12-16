#ifndef APP_WIFI_H
#define APP_WIFI_H

#include "esp_err.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// STA connection states
typedef enum {
  APP_WIFI_STA_DISCONNECTED = 0,
  APP_WIFI_STA_CONNECTING,
  APP_WIFI_STA_CONNECTED,
  APP_WIFI_STA_FAILED
} app_wifi_sta_status_t;

// Radio ownership (Stage 2 boot sync): exactly one owner at a time.
// OFF = radio down. BOOT_SYNC = one automatic station-only window after
// boot (no AP/HTTP/mDNS, 30 s deadline, owned SNTP, then radio OFF).
// MANUAL_ON = the user's requested state owns the radio (AP+STA+web).
typedef enum {
  APP_WIFI_OWNER_OFF = 0,
  APP_WIFI_OWNER_BOOT_SYNC,
  APP_WIFI_OWNER_MANUAL_ON
} app_wifi_owner_t;

/**
 * @brief Initialise APSTA interfaces and load saved credentials without
 *        starting the radio. app_wifi_monitor() follows the UI's requested
 *        power state (OFF by default); enabling starts the AP and saved STA.
 *
 * @return esp_err_t ESP_OK on success
 */
esp_err_t app_wifi_init(void);

/**
 * @brief Monitor WiFi events and handle periodic tasks.
 */
void app_wifi_monitor(void);

// Getters for status
const char *app_wifi_get_sta_status_str(void);
bool app_wifi_is_sta_connected(void);
bool app_wifi_is_sta_configured(void);
bool app_wifi_is_enabled(void);
esp_err_t app_wifi_get_sta_ssid(char *out_ssid, size_t out_len);
esp_err_t app_wifi_get_sta_ip(char *out_ip, size_t out_len);
int8_t app_wifi_get_rssi(void);

// Getters for AP
const char *app_wifi_get_ap_ssid(void);
const char *app_wifi_get_ap_ip(void);

// Last verified AP DHCP wire lease in seconds (0 = not yet verified this
// radio session). Diagnostic only; never blocks the AP.
uint32_t app_wifi_get_dhcp_lease_s(void);

// Actions
/**
 * @brief Attempt to connect to a WiFi network.
 *        Does NOT save to NVS immediately. Only saves on successful IP
 * acquisition. Wait for completion via status polling.
 */
esp_err_t app_wifi_connect(const char *ssid, const char *password);

/**
 * @brief Disconnect STA but keep credentials.
 */
esp_err_t app_wifi_disconnect(void);

/**
 * @brief Disconnect STA and erase credentials from NVS.
 */
esp_err_t app_wifi_forget(void);

// Scan functionality
void app_wifi_request_scan(void);
bool app_wifi_scan_is_in_progress(void);
void app_wifi_get_scan_json(char *out_json, size_t out_len);

// Stage 2 boot sync: which owner currently holds the radio.
app_wifi_owner_t app_wifi_get_owner(void);
bool app_wifi_bootsync_active(void);

/**
 * @brief Recording gate: cancel any automatic boot-sync time adjustment
 *        before a session begins. Drops further SNTP applications at the
 *        SDK time-application point and schedules radio shutdown via the
 *        monitor (nonblocking). Safe to call when no sync is running.
 */
void app_wifi_bootsync_cancel_for_recording(void);

/**
 * @brief Recording-clock guard: serializes automatic SNTP application
 *        with recording-start admission + timestamp capture, for
 *        boot-owned AND manual-owned sessions under one protocol.
 *
 *        action_start_logging() calls begin() after its gates and before
 *        reading the session clock; recorder_poll() clears the hold on
 *        Start failure, and right after setting logging_active on Start
 *        success (flag first, then clear — an observer between the two
 *        writes still sees an active session). A Stop completion needs no
 *        call: the hold is already clear and logging_active is false.
 *
 *        begin() is nonblocking (bounded try-spin, no scheduler block);
 *        false means an SNTP application is in flight — the tap must be
 *        refused with a retry notice, never queued behind the clock.
 *        sntp_sync_time() takes the same mutex with a zero timeout and
 *        drops on contention (safe direction, retried by the SNTP poll);
 *        hold_clear() releases under the same mutex with a bounded spin.
 *        The mutex is held only across flag/deadline reads plus
 *        settimeofday — never across the notification callback (RTC I/O),
 *        SNTP stop, Wi-Fi, or filesystem work. No portMUX is used.
 */
bool app_wifi_rec_clock_begin(void);
void app_wifi_rec_clock_hold_clear(void);
bool app_wifi_rec_clock_guarded(void);

#ifdef __cplusplus
}
#endif

#endif // APP_WIFI_H
