#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "app_wifi.h"
#include "json_string.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "esp_attr.h"
#include "esp_event.h"
#include "esp_http_server.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_sntp.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "mdns.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "pcf8563.h"
#include "ui/vars.h"
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <time.h>

// Forward declarations for web server functions
httpd_handle_t start_webserver(void);
void stop_webserver(void);

static const char *TAG = "APP_WIFI";

#define AP_SSID "*Chillog*"
#define AP_CHANNEL 1
#define AP_MAX_CONN 4
#define WIFI_MAX_RETRY 5

// Owned STA retry schedule (Stage 1 repair): every automatic esp_wifi_connect
// is issued from exactly one place — sta_poll_due() in the monitor loop —
// never synchronously inside an event callback and never while a blocking
// sleep holds the event task. Delays in seconds; index 0 is the first
// attempt after STA_START (driver-startup settle so the connect is never
// issued during esp_wifi_start), indices 1..5 are the five bounded retries
// after each STA_DISCONNECTED: 1/2/4/8/16 s backoff.
#define STA_FIRST_ATTEMPT_DELAY_S 1
static const int k_sta_backoff_s[WIFI_MAX_RETRY] = {1, 2, 4, 8, 16};

// AP DHCP lease hygiene (Stage 1 repair): 5-minute leases so a stale entry
// (phone gone without RELEASE, randomized-MAC rotation) expires quickly via
// the normal SDK timer instead of lingering for the 120-minute default.
// The option value is in lease-units (60 s here), so 5 x 60 s = 300 s wire.
#define AP_DHCP_LEASE_UNITS 5
#define AP_DHCP_LEASE_UNIT_S 60

static app_wifi_sta_status_t s_sta_status = APP_WIFI_STA_DISCONNECTED;
static bool s_sta_configured = false;
static char s_sta_ssid[33] = {0};
static char s_sta_ip[16] = {0};
static int8_t s_rssi = -127;

static char *s_scan_json = NULL;
static portMUX_TYPE s_scan_lock = portMUX_INITIALIZER_UNLOCKED;
static volatile bool s_scan_in_progress = false;
// Scan buffers live in PSRAM (allocated once at init): only touched by the
// scan-result formatter (event task) and the HTTP JSON reader, never in ISR
// or hot paths. Keeps ~4 KB of internal RAM free for Wi-Fi/mDNS/ESP-timer
// allocations — internal exhaustion previously panicked the device on an
// incoming AP auth frame (NO_MEM in the hostap timer path).
#define SCAN_JSON_SIZE 2048
#define SCAN_MAX_RECORDS 20
static wifi_ap_record_t *s_scan_records = NULL;
static volatile bool s_scan_requested = false;

static int s_retry_count = 0;
static bool s_web_started = false;
static bool s_mdns_started = false;
static bool s_wifi_power_on = false;
// Generation bumped on every explicit power_on/power_off: a due automatic
// attempt fires only when its tag matches, so a stale event or timer from a
// previous radio session can never start a connect in the new one.
static uint32_t s_radio_gen = 0;
// Owned automatic STA attempt: monotonic deadline (0 = none) + the
// generation that armed it. Armed by event handlers, fired by the monitor.
static int64_t s_sta_due_us = 0;
static uint32_t s_sta_due_gen = 0;
// Cached AP netif for the supported DHCP-lease option path (init only).
static esp_netif_t *s_ap_netif = NULL;
// Last verified wire lease in seconds (0 = not yet verified this session).
static uint32_t s_dhcp_lease_s = 0;
static bool s_dhcp_lease_verified = false;
static bool s_dhcp_verify_logged = false;
static int64_t s_next_radio_retry_us;
static int64_t s_next_web_retry_us;
static int64_t s_next_mdns_retry_us;
#define SERVICE_RETRY_US (5LL * 1000 * 1000)
// Set by an explicit Disconnect request: the next STA_DISCONNECTED event is
// the local stack echoing that request, not a roaming/failure signal, so it
// must not consume the retry budget or restart the STA.
static bool s_sta_user_disconnect = false;
static bool s_sta_associated = false;

// Stage 2 boot sync: one explicit radio owner (OFF / BOOT_SYNC /
// MANUAL_ON) plus the single automatic window. The window is station-only
// (no AP, HTTP or mDNS), bounded by one nonblocking 30 s monotonic
// deadline covering association, DHCP, DNS and SNTP together, and ends
// with the radio OFF. Manual intent always wins: ON takes ownership,
// OFF cancels. The monitor owns every transition; event callbacks only
// arm flags.
#define BOOTSYNC_WINDOW_US (30LL * 1000 * 1000)
static app_wifi_owner_t s_owner = APP_WIFI_OWNER_OFF;
// True once the automatic window has run, been skipped, or been taken over:
// it never runs again in this boot.
static bool s_bootsync_consumed = false;
// Monotonic deadline of the running window (0 = none).
static int64_t s_bootsync_deadline_us = 0;
// Set by the sync callback on trusted time, by STA failure, or by the
// recording gate; the monitor performs the actual shutdown (nonblocking).
static bool s_bootsync_synced = false;
static bool s_bootsync_failed = false;
static bool s_bootsync_finish_pending = false;
// True while the running SNTP session was started by the automatic window
// (manual sessions keep the existing always-apply behavior).
static bool s_sntp_auto = false;
// Latched the moment the recording gate cancels the window: startup must
// never re-enable time application afterward (a cancellation landing inside
// esp_sntp_init() would otherwise be overwritten), and the apply path below
// drops anything past the deadline. Cleared only when a new window begins.
static bool s_bootsync_cancelled = false;
// Cleared by the recording gate: further automatic applications are dropped
// at the SDK time-application point (sntp_sync_time override below).
static bool s_time_apply_allowed = true;
// Recording-clock guard (F1 completion, both automatic SNTP owners): one
// coherent protocol serializes automatic SNTP application at
// sntp_sync_time() with recording-start admission + timestamp capture,
// for boot-owned AND manual-owned sessions alike. s_rec_hold covers the
// pending interval from the Start tap (set synchronously before the session
// clock is read) until recorder_poll() settles the Start (failure clears
// it; success sets logging_active first, then clears it). All three sides
// — begin(), the apply point, and hold_clear() — take s_rec_mu; the apply
// point and the hold/release hold it only across flag/deadline reads plus
// settimeofday, never across the notification callback (RTC I/O), SNTP
// stop, Wi-Fi, or filesystem work. begin() spins boundedly without ever
// blocking the UI task; any contention resolves to drop/refuse, the safe
// direction in both cases (a refused tap is retried; a dropped response is
// retried by the SNTP poll). No portMUX is used here.
static SemaphoreHandle_t s_rec_mu = NULL;
static bool s_rec_hold = false;
#define REC_CLOCK_SPIN_ITERS 4000
// Owned SNTP notification target (the SDK keeps its own static copy).
static void (*s_time_sync_cb)(struct timeval *tv) = NULL;
// Defined with the event handlers below; referenced by sntp_start_owned.
static void sntp_sync_cb(struct timeval *tv);

// Single owner for automatic STA attempts. True only when an automatic
// connect may be armed or fired: radio on, a saved network exists, and no
// intentional Disconnect/Forget parked the STA. Manual sessions additionally
// require the user's requested state; the automatic boot window runs with
// the requested state OFF by design. Readiness is STA-side only (STA_START
// event / successful driver start); AP_START is deliberately NOT required.
static bool sta_auto_allowed(void) {
  if (!s_wifi_power_on || !s_sta_configured || s_sta_user_disconnect)
    return false;
  if (s_owner == APP_WIFI_OWNER_BOOT_SYNC)
    return true;
  return get_var_wifi_state() != 0;
}

// STA events are live for the current owner only: the manual session needs
// the requested state, the automatic window needs itself.
static bool sta_events_live(void) {
  if (!s_wifi_power_on || s_sta_user_disconnect || !s_sta_configured)
    return false;
  if (s_owner == APP_WIFI_OWNER_BOOT_SYNC)
    return true;
  return get_var_wifi_state() != 0;
}

// Arm one automatic attempt delay_s seconds from now. No-ops when an
// attempt is already due (no duplicates) or the STA is already connected.
static void sta_arm_due(int delay_s) {
  if (s_sta_due_us != 0 || s_sta_status == APP_WIFI_STA_CONNECTED)
    return;
  s_sta_due_us = esp_timer_get_time() + (int64_t)delay_s * 1000000;
  s_sta_due_gen = s_radio_gen;
}

// Exactly one place issues automatic esp_wifi_connect calls, driven by the
// monitor loop (no blocking sleeps, no event-task connects). A driver error
// consumes the attempt like a failed join: the bounded backoff continues
// instead of wedging or storming.
static void sta_poll_due(void) {
  if (s_sta_due_us == 0 || esp_timer_get_time() < s_sta_due_us)
    return;
  uint32_t gen = s_sta_due_gen;
  s_sta_due_us = 0;
  if (gen != s_radio_gen || !sta_auto_allowed() ||
      s_sta_status == APP_WIFI_STA_CONNECTED ||
      s_sta_status == APP_WIFI_STA_FAILED) {
    return; // stale generation, manual intent, or terminal state won
  }
  esp_err_t err = esp_wifi_connect();
  if (err == ESP_OK) {
    s_sta_status = APP_WIFI_STA_CONNECTING;
    ESP_LOGI(TAG, "STA connecting to %s", s_sta_ssid);
  } else {
    ESP_LOGW(TAG, "STA connect failed: %s; backoff continues",
             esp_err_to_name(err));
    if (s_owner == APP_WIFI_OWNER_BOOT_SYNC) {
      // Single automatic attempt: a refused connect ends the window with
      // the radio OFF (monitor-owned shutdown), never a retry.
      s_bootsync_failed = true;
      return;
    }
    // Driver refused the attempt: account it as a failure so the budget
    // stays bounded, then schedule the next backoff step (or park FAILED).
    if (s_retry_count < WIFI_MAX_RETRY) {
      int delay_s = k_sta_backoff_s[s_retry_count];
      s_retry_count++;
      s_sta_status = APP_WIFI_STA_CONNECTING;
      ESP_LOGI(TAG, "Retry connecting to the AP (%d/%d) in %ds", s_retry_count,
               WIFI_MAX_RETRY, delay_s);
      s_sta_due_us = esp_timer_get_time() + (int64_t)delay_s * 1000000;
      s_sta_due_gen = s_radio_gen;
    } else {
      s_sta_status = APP_WIFI_STA_FAILED;
      ESP_LOGI(TAG, "Failed to connect to the AP");
    }
  }
}

// Single owned SNTP lifecycle: exactly one client, started once per radio
// session and stopped with it. auto_boot marks a boot-window session for the
// recording guard below; manual sessions keep the existing always-apply
// behavior. Server, timezone and immediate-RTC handling are identical for
// both owners (browser time-setting priority is structural: HTTP only runs
// with the radio manually on, which always consumes the automatic window).
static void sntp_start_owned(bool auto_boot) {
  // Claim ownership BEFORE starting the client: a recording cancellation
  // landing inside esp_sntp_init() must find the auto flag set (so the
  // stop path engages) and must not be re-enabled below. The allow flag is
  // only (re-)armed when no cancellation was recorded.
  s_sntp_auto = auto_boot;
  if (auto_boot && !s_bootsync_cancelled)
    s_time_apply_allowed = true;
  if (!esp_sntp_enabled()) {
    ESP_LOGI(TAG, "Initializing SNTP");
    esp_sntp_setoperatingmode(SNTP_OPMODE_POLL);
    esp_sntp_setservername(0, "pool.ntp.org");
    s_time_sync_cb = sntp_sync_cb;
    esp_sntp_set_time_sync_notification_cb(sntp_sync_cb);
    esp_sntp_init();

    // Project-local timezone (single definition shared with boot RTC sync
    // and the explicit browser clock path).
    pcf8563_init_timezone();

    // Update Hardware RTC immediately only if the system clock is
    // already valid (e.g. retained RTC time); the sync callback handles
    // the first real SNTP acquisition. Never fabricate a date:
    // an unsynced clock keeps the ID_ fallback elsewhere.
    time_t now;
    struct tm timeinfo;
    time(&now);
    localtime_r(&now, &timeinfo);
    if (timeinfo.tm_year > 100) { // Valid year
      pcf8563_set_time(&timeinfo);
    }
  }
}

static void sntp_stop_owned(void) {
  // Halt the client so no further response can arrive. Ownership is
  // deliberately kept: a response already in flight must still hit the
  // drop gate in sntp_sync_time() above (allowed is already false here).
  // Ownership is released by takeover/manual start, never by the stop.
  if (s_sntp_auto && esp_sntp_enabled())
    esp_sntp_stop();
}

// Strong override of the IDF weak sntp_sync_time()
// (components/lwip/apps/sntp/sntp.c, ESP-IDF 6.1 — esp_sntp.h documents this
// as the supported app customization point). The SDK applies a received
// response with settimeofday() HERE, before invoking the notification
// callback, so gating only the callback would let a late response move the
// clock mid-recording. This gate runs at the application point itself: a
// recording-cancelled automatic window drops the response entirely (no clock
// change, no notification, no RTC mirror), as does any automatic response
// arriving past the 30 s window deadline even if the monitor has not run
// yet. Allowed automatic syncs and all manual sessions apply exactly like
// the SDK default. Nobody in-tree reads sntp_get_sync_status(), so the
// SDK-internal status counter is not replicated here.
void sntp_sync_time(struct timeval *tv) {
  if (tv == NULL)
    return;
  // One protocol for both automatic owners: the boot-owned window keeps
  // its cancellation latch and 30 s deadline enforcement, and BOTH owners
  // serialize with recording-start admission. The whole decision (boot
  // latch/deadline plus hold/active) is read under s_rec_mu, and an
  // admitted application runs under it too — so a Start forced between
  // the read and the application contends and is refused instead of
  // straddling the session timestamp. A missing or contended mutex
  // resolves to drop (safe direction, retried by the SNTP poll). The
  // notification callback (RTC mirror) below never runs under the mutex.
  bool drop = true;
  if (s_rec_mu && xSemaphoreTake(s_rec_mu, 0) == pdTRUE) {
    if (s_sntp_auto) {
      bool past_deadline = (s_bootsync_deadline_us != 0 &&
                            esp_timer_get_time() >= s_bootsync_deadline_us);
      drop = !s_time_apply_allowed || past_deadline || s_rec_hold ||
             get_var_logging_active();
    } else {
      // Manual session: the hold covers the pending interval (tap, before
      // the session clock is read) through Start settlement;
      // logging_active covers the open session.
      drop = s_rec_hold || get_var_logging_active();
    }
    if (!drop)
      settimeofday(tv, NULL);
    xSemaphoreGive(s_rec_mu);
  }
  if (drop) {
    ESP_LOGI(TAG, "%s SNTP response dropped (recording active, admission in progress, cancelled, or past deadline)",
             s_sntp_auto ? "Boot sync: late" : "Manual");
    return;
  }
  // Applied under the guard above; only the notification (RTC mirror)
  // remains, outside the mutex like before.
  if (s_time_sync_cb != NULL)
    s_time_sync_cb(tv);
}

// End the automatic window: stop owned SNTP (no further response can be
// applied), disconnect STA, stop the radio, park state. Owner-checked so a
// delayed boot event can never shut down a manually enabled radio.
static void bootsync_finish(const char *why) {
  if (s_owner != APP_WIFI_OWNER_BOOT_SYNC)
    return;
  ESP_LOGI(TAG, "Boot sync finished (%s); radio OFF", why);
  sntp_stop_owned();
  s_time_apply_allowed = false;
  s_wifi_power_on = false;
  s_radio_gen++; // stale boot arming can never fire elsewhere
  s_bootsync_deadline_us = 0;
  s_bootsync_synced = false;
  s_bootsync_failed = false;
  s_bootsync_finish_pending = false;
  s_sta_user_disconnect = true;
  s_sta_associated = false;
  esp_wifi_disconnect();
  esp_wifi_stop();
  s_sta_status = APP_WIFI_STA_DISCONNECTED;
  s_sta_ip[0] = '\0';
  s_rssi = -127;
  s_owner = APP_WIFI_OWNER_OFF;
  s_bootsync_consumed = true;
}

// Start the one automatic window: station-only (WIFI_MODE_STA — no AP),
// no HTTP/mDNS by construction, one 30 s monotonic deadline. Caller owns
// the preconditions (unconsumed, requested OFF, creds present, idle).
static void bootsync_begin(void) {
  ESP_LOGI(TAG, "Boot sync: station-only time sync, 30 s window");
  s_owner = APP_WIFI_OWNER_BOOT_SYNC;
  s_retry_count = 0;
  s_sta_due_us = 0;
  s_radio_gen++;
  s_sta_user_disconnect = false;
  s_sta_associated = false;
  s_sta_ip[0] = '\0';
  s_rssi = -127;
  s_sta_status = APP_WIFI_STA_DISCONNECTED;
  s_bootsync_synced = false;
  s_bootsync_failed = false;
  s_bootsync_finish_pending = false;
  s_sntp_auto = false;
  s_bootsync_cancelled = false;
  s_time_apply_allowed = true;
  // STA_START may be delivered on the event task before esp_wifi_start()
  // returns. Arm the callback guard before starting; roll back on error.
  s_wifi_power_on = true;
  s_bootsync_deadline_us = esp_timer_get_time() + BOOTSYNC_WINDOW_US;
  // Station-only is mandatory for the window (no AP): a mode failure ends
  // it before the radio starts rather than beaconing an unserved AP.
  if (esp_wifi_set_mode(WIFI_MODE_STA) != ESP_OK) {
    ESP_LOGE(TAG, "Boot sync station mode failed; window skipped");
    s_wifi_power_on = false;
    s_owner = APP_WIFI_OWNER_OFF;
    s_bootsync_deadline_us = 0;
    s_bootsync_consumed = true;
    return;
  }
  esp_err_t err = esp_wifi_start();
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "Boot sync radio start failed: %s", esp_err_to_name(err));
    s_wifi_power_on = false;
    s_owner = APP_WIFI_OWNER_OFF;
    s_bootsync_deadline_us = 0;
    s_bootsync_consumed = true;
    return;
  }
  esp_wifi_set_ps(WIFI_PS_NONE);
}

// Manual ON during the automatic window takes ownership: normal AP+STA/web
// behavior from here. The old boot deadline is cancelled and the generation
// bumped, so no stale boot event can ever turn this session off.
static void bootsync_takeover_manual(void) {
  ESP_LOGI(TAG, "Boot sync: manual ON takes over (AP+STA+web)");
  s_owner = APP_WIFI_OWNER_MANUAL_ON;
  s_radio_gen++;
  s_bootsync_deadline_us = 0;
  s_bootsync_synced = false;
  s_bootsync_failed = false;
  s_bootsync_finish_pending = false;
  s_bootsync_consumed = true;
  s_sta_user_disconnect = false;
  esp_wifi_set_mode(WIFI_MODE_APSTA);
  if (s_sta_status == APP_WIFI_STA_CONNECTED) {
    // The boot attempt already holds a station IP: inherit it and its SNTP
    // session as manual-owned; nothing is due.
    s_sntp_auto = false;
    s_sta_due_us = 0;
  } else {
    // Fresh bounded attempt under manual ownership.
    s_retry_count = 0;
    s_sta_due_us = 0;
    s_sta_status = APP_WIFI_STA_CONNECTING;
    sta_arm_due(STA_FIRST_ATTEMPT_DELAY_S);
  }
  s_next_web_retry_us = s_next_mdns_retry_us = 0;
}

app_wifi_owner_t app_wifi_get_owner(void) { return s_owner; }

bool app_wifi_bootsync_active(void) {
  return s_owner == APP_WIFI_OWNER_BOOT_SYNC;
}

void app_wifi_bootsync_cancel_for_recording(void) {
  if (s_owner != APP_WIFI_OWNER_BOOT_SYNC) {
    // A Start may be accepted before the first monitor iteration, while
    // its file open is still pending and logging_active is false. Consume
    // that boot attempt now; it must not start SNTP behind this session.
    if (s_owner == APP_WIFI_OWNER_OFF && !s_bootsync_consumed) {
      s_bootsync_cancelled = true;
      s_time_apply_allowed = false;
      s_bootsync_consumed = true;
      ESP_LOGI(TAG, "Boot sync skipped: recording requested before window");
    }
    return;
  }
  // Runs at the head of action_start_logging(), before the session clock is
  // read: further automatic applications are dropped at the SDK
  // time-application point (synchronous flag), the SNTP client is halted so
  // no late response can arrive afterward, and the monitor performs the
  // radio shutdown (nonblocking — never block the UI thread here).
  ESP_LOGI(TAG, "Boot sync cancelled: recording starting");
  s_bootsync_cancelled = true;
  s_time_apply_allowed = false;
  sntp_stop_owned();
  s_bootsync_finish_pending = true;
  s_bootsync_consumed = true;
}

bool app_wifi_rec_clock_begin(void) {
  // Bounded try-spin: never blocks the UI task. Each iteration is one
  // atomic take attempt; the SNTP side holds the mutex only across a flag
  // check plus settimeofday, so exhaustion means an application is
  // genuinely in flight and the tap must be refused (never queued behind
  // a clock step the session timestamp would then straddle).
  if (!s_rec_mu)
    return false;
  for (int i = 0; i < REC_CLOCK_SPIN_ITERS; i++) {
    if (xSemaphoreTake(s_rec_mu, 0) == pdTRUE) {
      s_rec_hold = true;
      xSemaphoreGive(s_rec_mu);
      return true;
    }
  }
  return false;
}

void app_wifi_rec_clock_hold_clear(void) {
  // Synchronized release: the hold is cleared under the same mutex the
  // apply point holds across its decision, so clearing can never land
  // between a guard read and its settimeofday. Bounded spin keeps the
  // UI-thread failure path nonblocking; the apply side holds the mutex
  // only briefly, so exhaustion is not expected — if it ever happens the
  // hold is kept (safe direction: the next Start is refused with retry
  // instead of straddling a clock step) and the failure is logged.
  if (!s_rec_mu) {
    s_rec_hold = false;
    return;
  }
  for (int i = 0; i < REC_CLOCK_SPIN_ITERS; i++) {
    if (xSemaphoreTake(s_rec_mu, 0) == pdTRUE) {
      s_rec_hold = false;
      xSemaphoreGive(s_rec_mu);
      return;
    }
  }
  ESP_LOGW(TAG, "Recording-clock hold release contended; hold kept, retry Start");
}

bool app_wifi_rec_clock_guarded(void) {
  // Best-effort observer for tests/diagnostics: a contended or missing
  // mutex reads as guarded (an application is in flight, the safe answer).
  if (s_rec_mu && xSemaphoreTake(s_rec_mu, 0) == pdTRUE) {
    bool guarded = s_rec_hold || get_var_logging_active();
    xSemaphoreGive(s_rec_mu);
    return guarded;
  }
  if (!s_rec_mu)
    return s_rec_hold || get_var_logging_active();
  return true;
}

// Supported DHCP-lease path: configure 5-minute leases on the AP netif.
// Must run before the DHCP server starts (SET is rejected once started);
// failures only downgrade to the SDK default, never block the AP.
static void dhcp_configure_lease(void) {
  if (s_ap_netif == NULL)
    return;
  uint32_t lease_units = AP_DHCP_LEASE_UNITS;
  esp_err_t err = esp_netif_dhcps_option(s_ap_netif, ESP_NETIF_OP_SET,
                                         ESP_NETIF_IP_ADDRESS_LEASE_TIME,
                                         &lease_units, sizeof(lease_units));
  if (err == ESP_OK) {
    ESP_LOGI(TAG, "AP DHCP lease set to %u x %us (%us)",
             (unsigned)AP_DHCP_LEASE_UNITS, (unsigned)AP_DHCP_LEASE_UNIT_S,
             (unsigned)(AP_DHCP_LEASE_UNITS * AP_DHCP_LEASE_UNIT_S));
  } else {
    ESP_LOGW(TAG, "AP DHCP lease kept at SDK default: %s",
             esp_err_to_name(err));
  }
}

// Verify the effective lease via the supported GET once the server is up.
// Retried by the monitor until it succeeds (bounded logging: one warning).
static void dhcp_poll_verify(void) {
  if (s_dhcp_lease_verified || s_ap_netif == NULL || !s_wifi_power_on)
    return;
  uint32_t lease_units = 0;
  esp_err_t err = esp_netif_dhcps_option(s_ap_netif, ESP_NETIF_OP_GET,
                                         ESP_NETIF_IP_ADDRESS_LEASE_TIME,
                                         &lease_units, sizeof(lease_units));
  if (err == ESP_OK) {
    s_dhcp_lease_verified = true;
    s_dhcp_lease_s = lease_units * AP_DHCP_LEASE_UNIT_S;
    ESP_LOGI(TAG, "AP DHCP effective lease: %u x %us = %us",
             (unsigned)lease_units, (unsigned)AP_DHCP_LEASE_UNIT_S,
             (unsigned)s_dhcp_lease_s);
  } else if (!s_dhcp_verify_logged) {
    s_dhcp_verify_logged = true;
    ESP_LOGW(TAG, "AP DHCP lease not yet readable: %s",
             esp_err_to_name(err));
  }
}

// NVS helpers
static void save_sta_credentials(const char *ssid, const char *password) {
  nvs_handle_t nvs;
  if (nvs_open("wifi", NVS_READWRITE, &nvs) == ESP_OK) {
    nvs_set_str(nvs, "ssid", ssid);
    nvs_set_str(nvs, "password", password);
    nvs_set_u8(nvs, "valid", 1);
    nvs_commit(nvs);
    nvs_close(nvs);
    ESP_LOGI(TAG, "Credentials saved to NVS");
  }
}

static bool load_sta_credentials(char *ssid, char *password) {
  nvs_handle_t nvs;
  bool found = false;
  if (nvs_open("wifi", NVS_READONLY, &nvs) == ESP_OK) {
    uint8_t valid = 0;
    nvs_get_u8(nvs, "valid", &valid);
    if (valid) {
      size_t s_len = 33, p_len = 65;
      if (nvs_get_str(nvs, "ssid", ssid, &s_len) == ESP_OK &&
          nvs_get_str(nvs, "password", password, &p_len) == ESP_OK) {
        found = true;
      }
    }
    nvs_close(nvs);
  }
  return found;
}

static void wifi_event_handler(void *arg, esp_event_base_t event_base,
                               int32_t event_id, void *event_data) {
  (void)arg;
  // Concise event-driven Wi-Fi diagnostics: transitions only, SSIDs only,
  // never passwords. Disconnect reasons and STA channels discriminate a
  // dead radio from a roaming phone or a channel-hopping STA.
  if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_AP_START) {
    ESP_LOGI(TAG, "AP started (requested=%ld)",
             (long)get_var_wifi_state());
  } else if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_AP_STOP) {
    ESP_LOGI(TAG, "AP stopped (requested=%ld)",
             (long)get_var_wifi_state());
  } else if (event_base == WIFI_EVENT &&
             event_id == WIFI_EVENT_AP_STACONNECTED) {
    wifi_event_ap_staconnected_t *e = (wifi_event_ap_staconnected_t *)event_data;
    ESP_LOGI(TAG, "Phone joined AP " MACSTR " aid=%d", MAC2STR(e->mac),
             (int)e->aid);
  } else if (event_base == WIFI_EVENT &&
             event_id == WIFI_EVENT_AP_STADISCONNECTED) {
    wifi_event_ap_stadisconnected_t *e =
        (wifi_event_ap_stadisconnected_t *)event_data;
    // Numeric reason only (no secrets): 3/8 = the phone left on its own,
    // 4/5 = the AP removed it. Discriminates phone-side drops from
    // AP-side kicks when associations flap without completing DHCP.
    ESP_LOGI(TAG, "Phone left AP " MACSTR " aid=%d reason=%d (radio %s)",
             MAC2STR(e->mac), (int)e->aid, (int)e->reason,
             s_wifi_power_on ? "on" : "OFF");
  } else if (event_base == WIFI_EVENT &&
             event_id == WIFI_EVENT_AP_PROBEREQRECVED) {
    // Visible phone intent even when association never completes: a tap on
    // the AP in the phone's Wi-Fi list normally emits directed probes first.
    // STACONNECTED absence with probes present means assoc/auth dies after
    // contact; absence of both means the phone never really transmits.
    // Logging only — never touches power, config or retry state. MAC/RSSI
    // logging matches the existing join lines; no passwords involved.
    wifi_event_ap_probe_req_rx_t *pr =
        (wifi_event_ap_probe_req_rx_t *)event_data;
    ESP_LOGI(TAG, "AP probe " MACSTR " rssi=%d (radio %s)", MAC2STR(pr->mac),
             (int)pr->rssi, s_wifi_power_on ? "on" : "OFF");
  } else if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_START) {
    if (!sta_auto_allowed()) {
      // Delayed callback after an explicit OFF (or with no live owner):
      // never restart the radio.
      ESP_LOGI(TAG, "STA_START ignored: radio explicitly off");
      return;
    }
    if (s_sta_configured && !s_sta_user_disconnect) {
      // Readiness reached (driver started, STA interface up). Arm the first
      // saved-network attempt after a short settle — the monitor owns the
      // actual connect, so it can never run during esp_wifi_start() (the
      // prime storm suspect) or inside this event callback. Duplicate
      // STA_START events and an in-flight attempt arm nothing new. AP_START
      // is not awaited: STA readiness is STA-side only.
      if (s_sta_due_us == 0 && s_sta_status != APP_WIFI_STA_CONNECTED &&
          s_sta_status != APP_WIFI_STA_CONNECTING) {
        s_sta_status = APP_WIFI_STA_CONNECTING;
        sta_arm_due(STA_FIRST_ATTEMPT_DELAY_S);
        ESP_LOGI(TAG, "STA started, first attempt to %s in %ds", s_sta_ssid,
                 STA_FIRST_ATTEMPT_DELAY_S);
      }
    }
  } else if (event_base == WIFI_EVENT &&
             event_id == WIFI_EVENT_STA_CONNECTED) {
    if (!sta_events_live()) return;
    s_sta_associated = true;
    wifi_event_sta_connected_t *e = (wifi_event_sta_connected_t *)event_data;
    ESP_LOGI(TAG, "STA connected on channel %d", (int)e->channel);
  } else if (event_base == WIFI_EVENT &&
             event_id == WIFI_EVENT_STA_DISCONNECTED) {
    wifi_event_sta_disconnected_t *disc =
        (wifi_event_sta_disconnected_t *)event_data;
    // Numeric reason only (no secrets); common codes named for triage.
    const char *why = "other";
    switch (disc ? disc->reason : 0) {
    case 2: why = "auth-expire"; break;
    case 3: why = "auth-leave"; break;
    case 8: why = "assoc-leave"; break;
    case 201: why = "no-ap-found"; break;
    case 202: why = "auth-fail"; break;
    case 203: why = "assoc-fail"; break;
    case 204: why = "handshake-timeout"; break;
    case 205: why = "connection-fail"; break;
    default: break;
    }
    if (s_owner == APP_WIFI_OWNER_BOOT_SYNC) {
      // Single attempt, no bounded retries inside the window: any failure
      // ends the attempt; the monitor shuts the radio down (no retry later
      // in this boot either).
      ESP_LOGI(TAG, "STA disconnected reason=%d (%s) during boot sync; ending window",
               disc ? disc->reason : -1, why);
      s_sta_ip[0] = '\0';
      s_rssi = -127;
      s_sta_associated = false;
      s_bootsync_failed = true;
      return;
    }
    if (!s_wifi_power_on || get_var_wifi_state() == 0) {
      // Delayed callback after an explicit OFF: never mutate STA state or
      // restart the radio. power_off() already parked the state.
      // (The automatic window runs with the requested state OFF by design,
      // so it is handled by the owner branch above, never here.)
      ESP_LOGI(TAG, "STA disconnected reason=%d (%s) ignored: radio off",
               disc ? disc->reason : -1, why);
      return;
    }
    ESP_LOGI(TAG, "STA disconnected reason=%d (%s)", disc ? disc->reason : -1,
             why);
    s_sta_ip[0] = '\0';
    s_rssi = -127;
    s_sta_associated = false;
    if (s_sta_user_disconnect) {
      // Local echo of app_wifi_disconnect(): stay parked, keep the AP.
      // Keep the user's choice until Connect or a fresh radio enable.
      s_sta_status = APP_WIFI_STA_DISCONNECTED;
      ESP_LOGI(TAG, "STA intentional disconnect; AP stays up");
      return;
    }
    if (!s_sta_configured) {
      // Forget (or never configured): no network to retry, never FAILED.
      s_sta_status = APP_WIFI_STA_DISCONNECTED;
      ESP_LOGI(TAG, "STA not configured; AP stays up");
      return;
    }
    if (s_sta_due_us != 0) {
      // An automatic attempt is already armed but unfired: this event is a
      // duplicate/stale echo of the same failure, not a new one. It must
      // not consume the retry budget again; the armed schedule stands.
      ESP_LOGI(TAG, "STA disconnected reason=%d (%s) duplicate while retry due; schedule kept",
               disc ? disc->reason : -1, why);
      return;
    }
    if (s_retry_count < WIFI_MAX_RETRY) {
      int delay_s = k_sta_backoff_s[s_retry_count];
      s_retry_count++;
      s_sta_status = APP_WIFI_STA_CONNECTING;
      ESP_LOGI(TAG, "Retry connecting to the AP (%d/%d) in %ds", s_retry_count,
               WIFI_MAX_RETRY, delay_s);
      sta_arm_due(delay_s);
    } else {
      s_sta_status = APP_WIFI_STA_FAILED;
      ESP_LOGI(TAG, "Failed to connect to the AP");
    }
  } else if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_SCAN_DONE) {
    if (!s_wifi_power_on || get_var_wifi_state() == 0) return;
    // A scan is an explicit, infrequent action. Use temporary PSRAM rather
    // than growing internal BSS or putting 2 KB on the event-task stack.
    char *scan_json = heap_caps_malloc(SCAN_JSON_SIZE,
                                     MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!scan_json) {
      s_scan_in_progress = false;
      ESP_LOGW(TAG, "Scan results unavailable: PSRAM allocation failed");
      return;
    }
    uint16_t ap_count = SCAN_MAX_RECORDS;
    esp_err_t err = esp_wifi_scan_get_ap_records(&ap_count, s_scan_records);
    if (err != ESP_OK) ap_count = 0;
    if (ap_count > SCAN_MAX_RECORDS) ap_count = SCAN_MAX_RECORDS;
    size_t written = 1;
    scan_json[0] = '[';
    for (unsigned i = 0; i < ap_count; i++) {
      const char *auth =
          (s_scan_records[i].authmode == WIFI_AUTH_OPEN) ? "open" : "secured";
      char ssid[33], quoted[6 * 32 + 3], item[256];
      memcpy(ssid, s_scan_records[i].ssid, 32); ssid[32] = '\0';
      if (!chillog_json_quote(quoted, sizeof(quoted), ssid)) continue;
      int len = snprintf(item, sizeof(item),
                         "%s{\"ssid\":%s,\"rssi\":%d,\"auth\":\"%s\"}",
                         written == 1 ? "" : ",", quoted,
                         (int)s_scan_records[i].rssi, auth);
      if (len < 0 || (size_t)len >= sizeof(item) ||
          written + (size_t)len + 2 > SCAN_JSON_SIZE) break;
      memcpy(scan_json + written, item, (size_t)len);
      written += (size_t)len;
    }
    scan_json[written++] = ']';
    scan_json[written] = '\0';
    // Publish one complete snapshot; HTTP must never read a half-built JSON
    // response while the event task is formatting scan results.
    portENTER_CRITICAL(&s_scan_lock);
    memcpy(s_scan_json, scan_json, written + 1);
    portEXIT_CRITICAL(&s_scan_lock);
    free(scan_json);
    s_scan_in_progress = false;
    ESP_LOGI(TAG, "Scan complete: %d APs found", ap_count);
  }
}

static void sntp_sync_cb(struct timeval *tv) {
  // Trusted time acquired (SNTP). Mirror it into the hardware RTC when one
  // is present so a later boot starts from a valid clock. No-op when the
  // RTC is unreachable (e.g. not fitted); the unsynced ID_ fallback stays.
  struct tm timeinfo;
  localtime_r(&tv->tv_sec, &timeinfo);
  if (timeinfo.tm_year > 100) { // Valid year
    if (pcf8563_set_time(&timeinfo) == ESP_OK) {
      ESP_LOGI(TAG, "SNTP synced, RTC updated");
    } else {
      ESP_LOGD(TAG, "SNTP synced, no RTC to update");
    }
    if (s_owner == APP_WIFI_OWNER_BOOT_SYNC) {
      // Fresh trusted time inside the automatic window: finish early via
      // the monitor (never stop the radio inside this callback).
      ESP_LOGI(TAG, "Boot sync: trusted time acquired");
      s_bootsync_synced = true;
    }
  }
}

static void ip_event_handler(void *arg, esp_event_base_t event_base,
                             int32_t event_id, void *event_data) {
  (void)arg;
  if (event_base == IP_EVENT && event_id == IP_EVENT_ASSIGNED_IP_TO_CLIENT) {
    const ip_event_assigned_ip_to_client_t *event = event_data;
    if (event && s_wifi_power_on && get_var_wifi_state() != 0) {
      char ip[16];
      esp_ip4addr_ntoa(&event->ip, ip, sizeof(ip));
      ESP_LOGI(TAG, "AP DHCP assigned client IP %s", ip);
    }
    return;
  }
  if (event_base == IP_EVENT && event_id == IP_EVENT_STA_GOT_IP) {
    if (!sta_events_live() || !s_sta_associated) {
      // Ignore stale IP events after OFF, Disconnect, Forget, or before a
      // fresh association. They must not resurrect a parked connection.
      ESP_LOGI(TAG, "GOT_IP ignored: no active STA association requested");
      return;
    }
    ip_event_got_ip_t *event = (ip_event_got_ip_t *)event_data;
    esp_ip4addr_ntoa(&event->ip_info.ip, s_sta_ip, sizeof(s_sta_ip));
    s_sta_status = APP_WIFI_STA_CONNECTED;
    s_retry_count = 0;
    s_sta_due_us = 0; // success wins: cancel any armed retry
    ESP_LOGI(TAG, "Got IP: %s", s_sta_ip);

    if (s_owner == APP_WIFI_OWNER_BOOT_SYNC) {
      // Station-only window: SNTP only (no AP/HTTP/mDNS). The sync callback
      // ends the window early on trusted time; the deadline covers the rest.
      ESP_LOGI(TAG, "Boot sync: station IP acquired, SNTP starting");
      sntp_start_owned(true);
      return;
    }

    // Manual session: owned SNTP lifecycle, always-apply behavior preserved.
    sntp_start_owned(false);
  }
}

static esp_err_t start_mdns(void) {
  esp_err_t err = mdns_init();
  if (err != ESP_OK) return err;
  err = mdns_hostname_set("chillog");
  if (err == ESP_OK) err = mdns_instance_name_set("Chillog Logger");
  if (err == ESP_OK) err = mdns_service_add(NULL, "_http", "_tcp", 80, NULL, 0);
  if (err != ESP_OK) {
    mdns_free();
    return err;
  }
  ESP_LOGI(TAG, "mDNS started: chillog.local");
  return ESP_OK;
}

static void stop_mdns(void) {
  mdns_free();
  ESP_LOGI(TAG, "mDNS stopped");
}

static char s_pending_pass[65] = {0};
static bool s_save_on_connect = false;

static esp_err_t app_wifi_power_on(void) {
  if (s_wifi_power_on)
    return ESP_OK;
  ESP_LOGI(TAG, "Powering ON WiFi, Webserver and mDNS");

  // Fresh attempts on every explicit enable: a previously exhausted retry
  // budget must not silently single-shot the next session.
  s_retry_count = 0;
  s_sta_due_us = 0; // no inherited schedule across radio sessions
  s_radio_gen++;    // stale arming from a previous session cannot fire here
  s_sta_user_disconnect = false;
  s_sta_associated = false;
  // Manual ownership from here (also restores APSTA after a station-only
  // boot window) and consumes the one automatic window for this boot.
  s_owner = APP_WIFI_OWNER_MANUAL_ON;
  s_bootsync_consumed = true;
  // STA_START may be delivered on the event task before esp_wifi_start()
  // returns. Arm the callback guard before starting; roll back on error.
  s_wifi_power_on = true;
  esp_wifi_set_mode(WIFI_MODE_APSTA);
  esp_err_t err = esp_wifi_start();
  if (err != ESP_OK) {
    s_wifi_power_on = false;
    s_next_radio_retry_us = esp_timer_get_time() + SERVICE_RETRY_US;
    ESP_LOGE(TAG, "Radio start failed: %s; retry in 5 s", esp_err_to_name(err));
    return err;
  }
  esp_wifi_set_ps(WIFI_PS_NONE);
  s_next_web_retry_us = s_next_mdns_retry_us = 0;
  return ESP_OK;
}

static void ensure_network_services(int64_t now_us) {
  if (!s_web_started && now_us >= s_next_web_retry_us) {
    s_web_started = start_webserver() != NULL;
    if (!s_web_started) {
      s_next_web_retry_us = esp_timer_get_time() + SERVICE_RETRY_US;
      ESP_LOGE(TAG, "HTTP unavailable; AP remains on; retry in 5 s");
    } else {
      ESP_LOGI(TAG, "HTTP ready on port 80");
    }
  }
  // Advertise a usable HTTP service. Direct IP remains usable if mDNS fails.
  if (s_web_started && !s_mdns_started && now_us >= s_next_mdns_retry_us) {
    esp_err_t err = start_mdns();
    s_mdns_started = err == ESP_OK;
    if (!s_mdns_started) {
      s_next_mdns_retry_us = esp_timer_get_time() + SERVICE_RETRY_US;
      ESP_LOGE(TAG, "mDNS unavailable: %s; retry in 5 s", esp_err_to_name(err));
    }
  }
}

static esp_err_t app_wifi_power_off(void) {
  if (!s_wifi_power_on)
    return ESP_OK;
  ESP_LOGI(TAG, "Powering OFF WiFi, Webserver and mDNS");

  // Reject callbacks throughout teardown, including while httpd_stop waits.
  s_wifi_power_on = false;
  s_owner = APP_WIFI_OWNER_OFF;
  s_radio_gen++; // any armed attempt from this session is now stale
  s_sta_due_us = 0;
  s_dhcp_lease_verified = false; // server restarts next enable: re-verify
  s_dhcp_verify_logged = false;
  s_sta_user_disconnect = true;
  s_sta_associated = false;
  s_save_on_connect = false;
  memset(s_pending_pass, 0, sizeof(s_pending_pass));
  if (s_mdns_started) {
    stop_mdns();
    s_mdns_started = false;
  }
  if (s_web_started) {
    stop_webserver();
    s_web_started = false;
  }
  esp_wifi_stop();
  s_sta_status = APP_WIFI_STA_DISCONNECTED;
  s_sta_ip[0] = '\0';
  s_rssi = -127;
  // A scan cannot complete on a stopped radio; drop the stale request so a
  // later enable starts clean instead of replaying it (or wedging on a lost
  // SCAN_DONE that will never arrive).
  s_scan_requested = false;
  s_scan_in_progress = false;
  s_next_radio_retry_us = s_next_web_retry_us = s_next_mdns_retry_us = 0;
  return ESP_OK;
}

esp_err_t app_wifi_init(void) {
  static bool inited = false;
  if (inited)
    return ESP_OK;
  // Scan buffers live in PSRAM (see decl): internal RAM stays free for
  // Wi-Fi/mDNS/ESP-timer allocations. Abort init if PSRAM is unavailable.
  s_scan_json = heap_caps_malloc(SCAN_JSON_SIZE, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  s_scan_records = heap_caps_malloc(SCAN_MAX_RECORDS * sizeof(wifi_ap_record_t),
                                    MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!s_scan_json || !s_scan_records) {
    ESP_LOGE(TAG, "Scan buffers unavailable: PSRAM allocation failed");
    return ESP_ERR_NO_MEM;
  }
  memcpy(s_scan_json, "[]", 3);

  // Recording-clock guard mutex (F1 completion): fail-closed creation —
  // without it begin() refuses every Start rather than admitting a
  // session whose timestamps an SNTP application could tear.
  if (!s_rec_mu)
    s_rec_mu = xSemaphoreCreateMutex();
  if (!s_rec_mu)
    ESP_LOGE(TAG, "Recording-clock guard unavailable; Start will be refused");

  ESP_ERROR_CHECK(esp_netif_init());
  ESP_ERROR_CHECK(esp_event_loop_create_default());
  s_ap_netif = esp_netif_create_default_wifi_ap();
  esp_netif_create_default_wifi_sta();
  // 5-minute AP DHCP leases via the supported option path, before the DHCP
  // server ever starts. Tolerated on failure: the AP still comes up with
  // the SDK default lease (verified live via dhcp_poll_verify).
  dhcp_configure_lease();

  wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
  ESP_ERROR_CHECK(esp_wifi_init(&cfg));

  ESP_ERROR_CHECK(esp_event_handler_instance_register(
      WIFI_EVENT, ESP_EVENT_ANY_ID, &wifi_event_handler, NULL, NULL));
  ESP_ERROR_CHECK(esp_event_handler_instance_register(
      IP_EVENT, IP_EVENT_STA_GOT_IP, &ip_event_handler, NULL, NULL));
  ESP_ERROR_CHECK(esp_event_handler_instance_register(
      IP_EVENT, IP_EVENT_ASSIGNED_IP_TO_CLIENT, &ip_event_handler, NULL, NULL));

  ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_APSTA));

  // Configure AP
  wifi_config_t ap_config = {
      .ap =
          {
              .ssid = AP_SSID,
              .ssid_len = strlen(AP_SSID),
              .channel = AP_CHANNEL,
              .max_connection = AP_MAX_CONN,
              .authmode = WIFI_AUTH_OPEN,
          },
  };
  ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &ap_config));

  // Load saved credentials
  char saved_ssid[33] = {0}, saved_pass[65] = {0};
  if (load_sta_credentials(saved_ssid, saved_pass)) {
    ESP_LOGI(TAG, "Found saved credentials for %s", saved_ssid);
    strncpy(s_sta_ssid, saved_ssid, sizeof(s_sta_ssid));
    s_sta_configured = true;

    wifi_config_t sta_config = {0};
    strncpy((char *)sta_config.sta.ssid, saved_ssid, 32);
    strncpy((char *)sta_config.sta.password, saved_pass, 64);
    esp_wifi_set_config(WIFI_IF_STA, &sta_config);
  } else {
    // Diagnostic visibility for the boot-sync gate below: SSID presence is
    // reported at load time (password never logged anywhere in this file).
    ESP_LOGI(TAG, "No saved Wi-Fi credentials");
  }

  inited = true;
  return ESP_OK;
}

void app_wifi_monitor(void) {
  int32_t state = get_var_wifi_state();
  int64_t now_us = esp_timer_get_time();

  // Automatic window first: manual intent always wins over boot timing.
  if (s_owner == APP_WIFI_OWNER_BOOT_SYNC) {
    if (state != 0) {
      // Manual ON takes ownership (normal AP+STA/web); the old boot
      // deadline is cancelled and can never fire again.
      bootsync_takeover_manual();
    } else if (s_sta_user_disconnect || !s_sta_configured) {
      // Manual cancel mid-window (Disconnect/Forget): end it, stay OFF.
      bootsync_finish("manual cancel");
    } else if (s_bootsync_synced || s_bootsync_failed ||
               s_bootsync_finish_pending ||
               (s_bootsync_deadline_us != 0 && now_us >= s_bootsync_deadline_us)) {
      bootsync_finish(s_bootsync_synced
                          ? "time synced"
                          : s_bootsync_finish_pending
                                ? "recording started"
                                : s_bootsync_failed ? "sta failed" : "timeout");
    }
  } else if (state == 1 && !s_wifi_power_on && now_us >= s_next_radio_retry_us) {
    ESP_LOGI(TAG, "Requested ON: powering on (requested=%ld)", (long)state);
    app_wifi_power_on();
  } else if (state == 0 && s_wifi_power_on) {
    ESP_LOGI(TAG, "Requested OFF: powering off (requested=%ld)", (long)state);
    app_wifi_power_off();
  }

  // One-shot automatic window: exactly one attempt per boot, only when the
  // user never asked for the radio and a saved network exists. No creds, an
  // explicit manual request, a parked STA, or an active recording: never
  // start (consumed).
  if (s_owner == APP_WIFI_OWNER_OFF && !s_bootsync_consumed &&
      !s_wifi_power_on) {
    if (state != 0 || s_sta_user_disconnect) {
      // Diagnostic only: records exactly why this boot never attempts the
      // automatic window (manual request state and parked flag are ints;
      // no SSID/password material is logged here).
      ESP_LOGI(TAG, "Boot sync skipped: manual intent (requested=%ld, parked=%d)",
               (long)state, (int)s_sta_user_disconnect);
      s_bootsync_consumed = true; // manual intent (or parked STA): no window
    } else if (!s_sta_configured) {
      ESP_LOGI(TAG, "Boot sync skipped: no saved network");
      s_bootsync_consumed = true; // no saved network: remain OFF
    } else if (get_var_logging_active()) {
      // Recording already running: the clock must not jump mid-session.
      ESP_LOGI(TAG, "Boot sync skipped: recording active");
      s_bootsync_consumed = true;
    } else {
      bootsync_begin();
    }
  }

  if (!s_wifi_power_on)
    return;
  // The single owner of automatic STA connects: fires armed attempts when
  // due (never a blocking sleep, never inside an event callback).
  sta_poll_due();
  if (s_owner == APP_WIFI_OWNER_BOOT_SYNC) {
    // Station-only window: no AP DHCP server to verify, no HTTP/mDNS to
    // start, no scan sweeps to disturb the attempt. The slow digest below
    // still logs the window for visibility.
  } else {
    // Confirm the effective AP DHCP lease once the server is up.
    dhcp_poll_verify();
    ensure_network_services(now_us);
  }

  // Slow truth digest (60 s): requested vs actual at a glance. No polling
  // spam; every transition is already logged where it happens.
  static int64_t s_last_digest_us = 0;
  if (now_us - s_last_digest_us > 60 * 1000 * 1000) {
    s_last_digest_us = now_us;
    wifi_sta_list_t ap_clients = {0};
    if (esp_wifi_ap_get_sta_list(&ap_clients) != ESP_OK)
      ap_clients.num = 0;
    ESP_LOGI(TAG, "WiFi digest: uptime=%lds requested=%ld power=on http=%d mdns=%d sta=%s ap_clients=%d",
             (long)(now_us / 1000000), (long)get_var_wifi_state(),
             (int)s_web_started, (int)s_mdns_started,
             app_wifi_get_sta_status_str(), (int)ap_clients.num);
  }

  if (s_scan_requested && !s_scan_in_progress &&
      s_owner != APP_WIFI_OWNER_BOOT_SYNC) {
    s_scan_requested = false;
    s_scan_in_progress = true;
    portENTER_CRITICAL(&s_scan_lock);
    memcpy(s_scan_json, "[]", 3);
    portEXIT_CRITICAL(&s_scan_lock);
    // A scan sweeps radio channels: AP clients may briefly roam. Expected.
    ESP_LOGI(TAG, "Starting async Wi-Fi scan");
    esp_err_t err = esp_wifi_scan_start(NULL, false); // Async scan
    if (err != ESP_OK) {
      s_scan_in_progress = false;
      ESP_LOGW(TAG, "Scan start failed: %s", esp_err_to_name(err));
    }
  }

  if (s_sta_status == APP_WIFI_STA_CONNECTED) {
    wifi_ap_record_t ap;
    if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
      s_rssi = ap.rssi;
    }
  }

  if (s_sta_status == APP_WIFI_STA_CONNECTED && s_save_on_connect) {
    save_sta_credentials(s_sta_ssid, s_pending_pass);
    s_save_on_connect = false;
    memset(s_pending_pass, 0, sizeof(s_pending_pass));
  }
}

const char *app_wifi_get_sta_status_str(void) {
  if (!s_wifi_power_on)
    return "off";
  switch (s_sta_status) {
  case APP_WIFI_STA_DISCONNECTED:
    return "disconnected";
  case APP_WIFI_STA_CONNECTING:
    return "connecting";
  case APP_WIFI_STA_CONNECTED:
    return "connected";
  case APP_WIFI_STA_FAILED:
    return "failed";
  default:
    return "unknown";
  }
}

bool app_wifi_is_sta_connected(void) {
  return s_sta_status == APP_WIFI_STA_CONNECTED;
}
bool app_wifi_is_sta_configured(void) { return s_sta_configured; }
bool app_wifi_is_enabled(void) { return s_wifi_power_on; }

esp_err_t app_wifi_get_sta_ssid(char *out_ssid, size_t out_len) {
  if (!out_ssid || !out_len)
    return ESP_ERR_INVALID_ARG;
  strncpy(out_ssid, s_sta_ssid, out_len);
  out_ssid[out_len - 1] = '\0';
  return ESP_OK;
}

esp_err_t app_wifi_get_sta_ip(char *out_ip, size_t out_len) {
  if (!out_ip || !out_len)
    return ESP_ERR_INVALID_ARG;
  strncpy(out_ip, s_sta_ip, out_len);
  out_ip[out_len - 1] = '\0';
  return ESP_OK;
}

int8_t app_wifi_get_rssi(void) { return s_rssi; }

const char *app_wifi_get_ap_ssid(void) { return AP_SSID; }
const char *app_wifi_get_ap_ip(void) { return "192.168.4.1"; }

uint32_t app_wifi_get_dhcp_lease_s(void) { return s_dhcp_lease_s; }

esp_err_t app_wifi_connect(const char *ssid, const char *password) {
  if (!s_wifi_power_on)
    return ESP_ERR_INVALID_STATE;
  if (!ssid || !ssid[0] || strlen(ssid) > 32 ||
      (password && strlen(password) > 64))
    return ESP_ERR_INVALID_ARG;

  if (s_owner == APP_WIFI_OWNER_BOOT_SYNC) {
    // Explicit connect is manual intent: take ownership first (AP+STA/web),
    // then proceed as a manual attempt.
    bootsync_takeover_manual();
  }

  ESP_LOGI(TAG, "Connecting to %s...", ssid);
  strncpy(s_sta_ssid, ssid, sizeof(s_sta_ssid));
  strncpy(s_pending_pass, password ? password : "", sizeof(s_pending_pass));
  s_save_on_connect = true;
  s_sta_user_disconnect = false;
  s_retry_count = 0;
  s_sta_due_us = 0; // manual attempt supersedes any armed automatic one
  s_sta_configured = true;
  s_sta_status = APP_WIFI_STA_CONNECTING;
  s_sta_associated = false;

  wifi_config_t sta_config = {0};
  strncpy((char *)sta_config.sta.ssid, ssid, 32);
  if (password)
    strncpy((char *)sta_config.sta.password, password, 64);

  esp_wifi_disconnect();
  esp_wifi_set_config(WIFI_IF_STA, &sta_config);
  esp_err_t err = esp_wifi_connect();
  if (err != ESP_OK) {
    // Driver refused the manual attempt: do not wedge in CONNECTING.
    // The owned scheduler retries with the normal bounded backoff.
    ESP_LOGW(TAG, "Manual connect failed: %s; backoff takes over",
             esp_err_to_name(err));
    sta_arm_due(k_sta_backoff_s[0]);
  }
  return err;
}

esp_err_t app_wifi_disconnect(void) {
  if (!s_wifi_power_on)
    return ESP_ERR_INVALID_STATE;
  s_sta_status = APP_WIFI_STA_DISCONNECTED;
  s_sta_due_us = 0; // intentional Disconnect parks the STA: nothing due
  s_sta_ip[0] = '\0';
  s_rssi = -127;
  s_save_on_connect = false;
  s_sta_user_disconnect = true;
  s_sta_associated = false;
  return esp_wifi_disconnect();
}

esp_err_t app_wifi_forget(void) {
  s_sta_configured = false;
  s_sta_ssid[0] = '\0';
  s_sta_ip[0] = '\0';
  s_rssi = -127;
  s_sta_status = APP_WIFI_STA_DISCONNECTED;
  s_sta_due_us = 0; // forgotten network: nothing may be due
  s_retry_count = 0;
  s_save_on_connect = false;
  s_sta_user_disconnect = true;
  s_sta_associated = false;

  // Clear stack config so it doesn't auto-reconnect from RAM
  wifi_config_t sta_config = {0};
  esp_wifi_set_config(WIFI_IF_STA, &sta_config);
  esp_wifi_disconnect();

  nvs_handle_t nvs;
  if (nvs_open("wifi", NVS_READWRITE, &nvs) == ESP_OK) {
    nvs_erase_all(nvs);
    nvs_commit(nvs);
    nvs_close(nvs);
    ESP_LOGI(TAG, "Credentials erased from NVS");
  }
  return ESP_OK;
}

void app_wifi_request_scan(void) {
  if (s_wifi_power_on)
    s_scan_requested = true;
}
bool app_wifi_scan_is_in_progress(void) { return s_scan_in_progress; }
void app_wifi_get_scan_json(char *out_json, size_t out_len) {
  if (!out_json || !out_len)
    return;
  portENTER_CRITICAL(&s_scan_lock);
  const char *json = strlen(s_scan_json) < out_len ? s_scan_json : "[]";
  strncpy(out_json, json, out_len);
  out_json[out_len - 1] = '\0';
  portEXIT_CRITICAL(&s_scan_lock);
}
