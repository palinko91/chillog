/* WF06 Wi-Fi requested-vs-actual lifecycle tests: the REAL main/app_wifi.c
 * with stubbed ESP-IDF drivers (mock event dispatch, in-memory NVS).
 * No hardware, network, SDK or installs. Disposable state only.
 * Compile: cc -std=c11 -Wall -Wextra -I stubs -I ../../../main \
 *   ../../../main/app_wifi.c test_wifi_state.c -o test_wifi
 */
#include "app_wifi.h"
#include "esp_event.h"
#include "esp_http_server.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "mdns.h"
#include "nvs.h"
#include "pcf8563.h"
#include "ui/vars.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <sys/time.h>
#include <stdlib.h>
#include <pthread.h>
#include <time.h>

/* ---- requested state (Flow-owned var fixture) ---- */
static int32_t wifi_state;
int32_t get_var_wifi_state(void) { return wifi_state; }

/* ---- recording state fixture (actions.cpp gate input) ---- */
static bool logging_active;
bool get_var_logging_active(void) { return logging_active; }

/* ---- driver/web mocks (call counters + programmable behavior) ---- */
static int wifi_started, wifi_stopped, wifi_connects, wifi_disconnects;
static int wifi_mode = -1;
static int set_mode_failures; /* injected esp_wifi_set_mode driver errors */
static int wifi_scans, sta_ap_info_calls = 0, ap_list_num = 0;
static int web_started, web_stops;
static int mdns_started, mdns_stopped, sntp_inits, sntp_stops, pcf_sets, tz_inits;
static int64_t virtual_us;
static bool start_event_during_start;
static int http_failures;
static int mdns_failures, scan_start_failures;
static unsigned scan_fixture_count;
static int connect_failures; /* injected esp_wifi_connect driver errors */
void chillog_test_dispatch(esp_event_base_t base, int32_t id, void *data);
int64_t esp_timer_get_time(void) { return virtual_us; }

/* Attempted clock changes are counted, never applied: the production
 * sntp_sync_time override calls settimeofday() at the SDK application
 * point, and these tests must observe the attempt without moving the
 * host clock. Linked in place of libc settimeofday for every scenario. */
static int settimeofday_calls;
static struct timeval last_settimeofday_tv;
struct timezone;
/* Forced-interleaving gate: when armed, a call signals entry and blocks
 * until released, so the test can run Start admission exactly inside the
 * clock-application window (Gap-2 reproduction through the real path). */
static bool sotd_gate_armed;
static volatile bool sotd_entered;
static pthread_mutex_t sotd_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t sotd_cv = PTHREAD_COND_INITIALIZER;
int settimeofday(const struct timeval *tv, const struct timezone *tz) {
  (void)tz;
  settimeofday_calls++;
  if (tv)
    last_settimeofday_tv = *tv;
  if (sotd_gate_armed) {
    pthread_mutex_lock(&sotd_mu);
    sotd_entered = true;
    pthread_cond_signal(&sotd_cv);
    while (sotd_gate_armed)
      pthread_cond_wait(&sotd_cv, &sotd_mu);
    pthread_mutex_unlock(&sotd_mu);
  }
  return 0;
}
static void sotd_release(void) {
  pthread_mutex_lock(&sotd_mu);
  sotd_gate_armed = false;
  pthread_cond_broadcast(&sotd_cv);
  pthread_mutex_unlock(&sotd_mu);
}
static bool sotd_wait_entered(void) {
  struct timespec dl;
  clock_gettime(CLOCK_REALTIME, &dl);
  dl.tv_sec += 5;
  pthread_mutex_lock(&sotd_mu);
  while (!sotd_entered) {
    if (pthread_cond_timedwait(&sotd_cv, &sotd_mu, &dl) != 0)
      break;
  }
  bool entered = sotd_entered;
  pthread_mutex_unlock(&sotd_mu);
  return entered;
}
/* The production sntp_sync_time override (linked from main/app_wifi.c)
 * applies time at the SDK application point; the pthread helper below and
 * the scenarios call it directly to prove the recording guard at that
 * point, not just at the callback. Declared before first use: GCC 14
 * treats an implicit declaration as a hard error. */
void sntp_sync_time(struct timeval *tv);
static void *sntp_apply_thread(void *arg) {
  sntp_sync_time((struct timeval *)arg);
  return NULL;
}

/* ---- AP netif + DHCPS option fixture (documented API rules only) ---- */
static int ap_handle_obj, sta_handle_obj;
static bool dhcps_started;
static uint32_t dhcps_lease_units = 120; /* SDK default: 120 x 60 s */
static int dhcps_set_calls, dhcps_get_calls;
esp_netif_t *esp_netif_get_handle_from_ifkey(const char *if_key) {
  if (if_key && !strcmp(if_key, "WIFI_AP_DEF"))
    return (esp_netif_t *)&ap_handle_obj;
  return NULL;
}
esp_err_t esp_netif_dhcps_option(esp_netif_t *esp_netif,
                                 esp_netif_dhcp_option_mode_t opt_op,
                                 esp_netif_dhcp_option_id_t opt_id, void *opt_val,
                                 uint32_t opt_len) {
  dhcps_get_calls += (opt_op == ESP_NETIF_OP_GET);
  dhcps_set_calls += (opt_op == ESP_NETIF_OP_SET);
  if (esp_netif != (esp_netif_t *)&ap_handle_obj || opt_val == NULL ||
      opt_len != sizeof(uint32_t) ||
      opt_id != ESP_NETIF_IP_ADDRESS_LEASE_TIME)
    return ESP_ERR_INVALID_ARG;
  if (opt_op == ESP_NETIF_OP_SET) {
    if (dhcps_started)
      return ESP_ERR_ESP_NETIF_DHCP_ALREADY_STARTED;
    if (*(uint32_t *)opt_val != 0)
      dhcps_lease_units = *(uint32_t *)opt_val;
    else
      dhcps_lease_units = 120;
    return ESP_OK;
  }
  if (opt_op == ESP_NETIF_OP_GET) {
    if (!dhcps_started)
      return ESP_ERR_ESP_NETIF_DHCP_ALREADY_STOPPED;
    *(uint32_t *)opt_val = dhcps_lease_units;
    return ESP_OK;
  }
  return ESP_ERR_INVALID_ARG;
}

esp_err_t esp_wifi_init(const wifi_init_config_t *c) { (void)c; return ESP_OK; }
esp_err_t esp_wifi_set_mode(int m) {
  if (set_mode_failures > 0) { set_mode_failures--; return ESP_FAIL; }
  wifi_mode = m; return ESP_OK;
}
esp_err_t esp_wifi_set_config(int i, const wifi_config_t *c) { (void)i; (void)c; return ESP_OK; }
esp_err_t esp_wifi_get_config(int i, wifi_config_t *c) { (void)i; memset(c, 0, sizeof(*c)); return ESP_OK; }
esp_err_t esp_wifi_start(void) {
  wifi_started++;
  dhcps_started = true; /* AP up brings the DHCP server up (SDK behavior) */
  if (start_event_during_start)
    chillog_test_dispatch(WIFI_EVENT, WIFI_EVENT_STA_START, NULL);
  return ESP_OK;
}
esp_err_t esp_wifi_stop(void) {
  wifi_stopped++;
  dhcps_started = false;
  return ESP_OK;
}
esp_err_t esp_wifi_connect(void) {
  wifi_connects++;
  if (connect_failures > 0) {
    connect_failures--;
    return ESP_FAIL; /* injected driver error */
  }
  return ESP_OK;
}
esp_err_t esp_wifi_disconnect(void) { wifi_disconnects++; return ESP_OK; }
esp_err_t esp_wifi_scan_start(const void *c, bool b) { (void)c; (void)b; wifi_scans++; if(scan_start_failures){scan_start_failures--;return ESP_FAIL;} return ESP_OK; }
esp_err_t esp_wifi_scan_get_ap_records(uint16_t *n, wifi_ap_record_t *l) {
  unsigned count=scan_fixture_count;if(count>*n)count=*n;*n=(uint16_t)count;
  for(unsigned i=0;i<count;i++) {
    memset(&l[i],0,sizeof(l[i]));memset(l[i].ssid,1,32);
    if(i==0)snprintf((char *)l[i].ssid,sizeof(l[i].ssid),"Cafe\"Lab\\office\n");
    l[i].rssi=-50;l[i].authmode=WIFI_AUTH_OPEN;
  }
  return ESP_OK;
}
esp_err_t esp_wifi_sta_get_ap_info(wifi_ap_record_t *ap) { sta_ap_info_calls++; memset(ap, 0, sizeof(*ap)); return ESP_OK; }
esp_err_t esp_wifi_ap_get_sta_list(wifi_sta_list_t *l) { l->num = ap_list_num; return ESP_OK; }
esp_err_t esp_wifi_set_ps(int ps) { (void)ps; return ESP_OK; }
char *esp_ip4addr_ntoa(const esp_ip4_addr_t *a, char *b, int l) { (void)a; snprintf(b, (size_t)l, "192.0.2.50"); return b; }

httpd_handle_t start_webserver(void) {
  web_started++;
  if (http_failures > 0) { http_failures--; return NULL; }
  return (httpd_handle_t)1;
}
void stop_webserver(void) { web_stops++; }

esp_err_t mdns_init(void) { mdns_started++; if(mdns_failures){mdns_failures--;return ESP_FAIL;} return ESP_OK; }
esp_err_t mdns_hostname_set(const char *h) { (void)h; return ESP_OK; }
esp_err_t mdns_instance_name_set(const char *i) { (void)i; return ESP_OK; }
esp_err_t mdns_service_add(const char *a, const char *b, const char *c, uint16_t d, const void *e, uint8_t f) {
  (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; return ESP_OK;
}
void mdns_free(void) { mdns_stopped++; }

static bool sntp_on;
bool esp_sntp_enabled(void) { return sntp_on; }
void esp_sntp_setoperatingmode(int m) { (void)m; }
void esp_sntp_setservername(unsigned i, const char *n) { (void)i; (void)n; }
void esp_sntp_set_time_sync_notification_cb(void (*cb)(struct timeval *)) { (void)cb; }
/* Test hook modelling a cross-task recording cancellation landing inside
 * SNTP startup: when armed, the recording gate runs synchronously from
 * within esp_sntp_init(), i.e. between client init and any post-init flag
 * assignment in the production startup path. */
static bool cancel_inside_sntp_init;
void esp_sntp_init(void) {
  sntp_on = true;
  sntp_inits++;
  if (cancel_inside_sntp_init) {
    cancel_inside_sntp_init = false;
    app_wifi_bootsync_cancel_for_recording();
  }
}
void esp_sntp_stop(void) { sntp_on = false; sntp_stops++; }

esp_err_t pcf8563_set_time(const struct tm *t) { (void)t; pcf_sets++; return ESP_OK; }
/* Project-timezone initializer double: records SNTP-path installation (the
 * real string lives in main/pcf8563.c and is covered by the RTC suite). */
void pcf8563_init_timezone(void) { tz_inits++; }

esp_err_t esp_netif_init(void) { return ESP_OK; }
esp_err_t esp_event_loop_create_default(void) { return ESP_OK; }
esp_netif_t *esp_netif_create_default_wifi_ap(void) { return (esp_netif_t *)&ap_handle_obj; }
esp_netif_t *esp_netif_create_default_wifi_sta(void) { return (esp_netif_t *)&sta_handle_obj; }

/* ---- in-memory NVS fixture ---- */
static struct { char ns[16], key[32], sval[65]; uint8_t uval; bool isstr, used; } nvs_mem[16];
static bool nvs_has(const char *ns, const char *key) {
  for (unsigned i = 0; i < 16; i++)
    if (nvs_mem[i].used && !strcmp(nvs_mem[i].ns, ns) && !strcmp(nvs_mem[i].key, key))
      return true;
  return false;
}
static struct { char ns[16]; } open_ns;
esp_err_t nvs_open(const char *ns, unsigned mode, nvs_handle_t *out) {
  (void)mode; snprintf(open_ns.ns, sizeof(open_ns.ns), "%s", ns); *out = 1; return ESP_OK;
}
static int nvs_slot(const char *key, bool create) {
  for (unsigned i = 0; i < 16; i++)
    if (nvs_mem[i].used && !strcmp(nvs_mem[i].ns, open_ns.ns) && !strcmp(nvs_mem[i].key, key))
      return (int)i;
  if (!create)
    return -1;
  for (unsigned i = 0; i < 16; i++)
    if (!nvs_mem[i].used) {
      snprintf(nvs_mem[i].ns, sizeof(nvs_mem[i].ns), "%s", open_ns.ns);
      snprintf(nvs_mem[i].key, sizeof(nvs_mem[i].key), "%s", key);
      nvs_mem[i].used = true;
      return (int)i;
    }
  return -1;
}
esp_err_t nvs_get_u8(nvs_handle_t h, const char *k, uint8_t *o) {
  (void)h; int i = nvs_slot(k, false); if (i < 0 || nvs_mem[i].isstr) return ESP_FAIL;
  *o = nvs_mem[i].uval; return ESP_OK;
}
esp_err_t nvs_set_u8(nvs_handle_t h, const char *k, uint8_t v) {
  (void)h; int i = nvs_slot(k, true); if (i < 0) return ESP_FAIL;
  nvs_mem[i].uval = v; nvs_mem[i].isstr = false; return ESP_OK;
}
esp_err_t nvs_get_str(nvs_handle_t h, const char *k, char *o, size_t *l) {
  (void)h; int i = nvs_slot(k, false); if (i < 0 || !nvs_mem[i].isstr) return ESP_FAIL;
  snprintf(o, *l, "%s", nvs_mem[i].sval); *l = strlen(nvs_mem[i].sval) + 1; return ESP_OK;
}
esp_err_t nvs_set_str(nvs_handle_t h, const char *k, const char *v) {
  (void)h; int i = nvs_slot(k, true); if (i < 0) return ESP_FAIL;
  snprintf(nvs_mem[i].sval, sizeof(nvs_mem[i].sval), "%s", v); nvs_mem[i].isstr = true; return ESP_OK;
}
esp_err_t nvs_erase_all(nvs_handle_t h) {
  (void)h;
  for (unsigned i = 0; i < 16; i++)
    if (nvs_mem[i].used && !strcmp(nvs_mem[i].ns, open_ns.ns))
      nvs_mem[i].used = false;
  return ESP_OK;
}
esp_err_t nvs_commit(nvs_handle_t h) { (void)h; return ESP_OK; }
void nvs_close(nvs_handle_t h) { (void)h; }

/* ---- mock event bus (handlers registered by production init) ---- */
static struct { esp_event_base_t base; int32_t id; esp_event_handler_t fn; void *arg; } subs[8];
static int nsubs;
esp_err_t esp_event_handler_instance_register(esp_event_base_t b, int32_t id,
    esp_event_handler_t fn, void *arg, void **out) {
  assert(nsubs < 8); subs[nsubs].base = b; subs[nsubs].id = id;
  subs[nsubs].fn = fn; subs[nsubs].arg = arg; nsubs++;
  (void)out; return ESP_OK;
}
void chillog_test_dispatch(esp_event_base_t base, int32_t id, void *data) {
  for (int i = 0; i < nsubs; i++)
    if (subs[i].base == base && (subs[i].id == ESP_EVENT_ANY_ID || subs[i].id == id))
      subs[i].fn(subs[i].arg, base, id, data);
}
static void dispatch(int base, int id, void *data) { chillog_test_dispatch(base, id, data); }

/* ---- scenarios ---- */
static void reset_counts(void) {
  wifi_started = wifi_stopped = wifi_connects = wifi_disconnects = 0;
  wifi_scans = 0; web_started = web_stops = 0;
  mdns_started = mdns_stopped = 0; sntp_inits = 0;
  sntp_stops = 0; pcf_sets = 0; tz_inits = 0; settimeofday_calls = 0;
}

/* Boot-sync scenario helper: preset saved credentials, then the scenario
 * body runs its own init (wifi_state stays 0 unless the scenario drives
 * a manual takeover). */
static void bootsync_preset_creds(void) {
  nvs_handle_t n;
  nvs_open("wifi", NVS_READWRITE, &n);
  nvs_set_str(n, "ssid", "ExampleNet");
  nvs_set_str(n, "password", "fixture");
  nvs_set_u8(n, "valid", 1);
  nvs_close(n);
}

/* Valid-year tv anchored at the host clock: feeding it through the
 * production sntp_sync_time override exercises the allow path without
 * moving the host clock (settimeofday to the current time). */
static struct timeval bootsync_valid_tv(void) {
  struct timeval tv;
  gettimeofday(&tv, NULL);
  return tv;
}

/* Drive one boot-sync window to the first STA attempt:
 * init -> monitor (begin, STA mode) -> STA_START (arm) -> +1 s (fire). */
static void bootsync_to_first_attempt(void) {
  wifi_state = 0;
  assert(app_wifi_init() == ESP_OK);
  app_wifi_monitor(); /* begin: station-only, no AP/HTTP/mDNS */
  assert(app_wifi_bootsync_active());
  assert(app_wifi_get_owner() == APP_WIFI_OWNER_BOOT_SYNC);
  assert(wifi_started == 1 && wifi_mode == WIFI_MODE_STA);
  assert(web_started == 0 && mdns_started == 0);
  dispatch(WIFI_EVENT, WIFI_EVENT_STA_START, NULL);
  assert(wifi_connects == 0); /* armed, never fired in the handler */
  virtual_us += 1000000;
  app_wifi_monitor();
  assert(wifi_connects == 1); /* single owned fire */
  assert(wifi_started == 1 && web_started == 0 && mdns_started == 0);
}

/* Manual SNTP session for the recording-clock scenarios: the shared init
 * above already ran (manual ON); connect -> assoc -> GOT_IP starts owned
 * manual SNTP. Mirrors the parked-ip/connect setup exactly. */
static void manual_session_up(void) {
  assert(app_wifi_get_owner() == APP_WIFI_OWNER_MANUAL_ON);
  assert(app_wifi_connect("ExampleNet", "fixture") == ESP_OK);
  wifi_event_sta_connected_t associated = {0};
  dispatch(WIFI_EVENT, WIFI_EVENT_STA_CONNECTED, &associated);
  ip_event_got_ip_t got = {0};
  dispatch(IP_EVENT, IP_EVENT_STA_GOT_IP, &got);
  assert(app_wifi_is_sta_connected());
  assert(sntp_inits == 1);
  assert(tz_inits == 1); /* SNTP start installs the project zone */
}

int main(int argc, char **argv) {
  /* Stage 2 boot-sync scenarios live in their own dispatch below; keep them
   * out of the shared manual-session init (fresh process per scenario). */
  if (argc == 2 && strncmp(argv[1], "bootsync-", 9) != 0) {
    if (!strcmp(argv[1], "early-start")) {
      nvs_handle_t n;
      nvs_open("wifi", NVS_READWRITE, &n);
      nvs_set_str(n, "ssid", "ExampleNet");
      nvs_set_str(n, "password", "fixture");
      nvs_set_u8(n, "valid", 1);
      assert(app_wifi_init() == ESP_OK);
      assert(dhcps_set_calls == 1 && dhcps_lease_units == 5);
      start_event_during_start = true;
      wifi_state = 1;
      app_wifi_monitor();
      /* STA_START fired synchronously inside esp_wifi_start: the connect
       * must be armed, never issued during driver startup. */
      assert(wifi_connects == 0);
      assert(!strcmp(app_wifi_get_sta_status_str(), "connecting"));
      virtual_us += 1000000;
      app_wifi_monitor();
      assert(wifi_connects == 1);
      assert(app_wifi_get_dhcp_lease_s() == 300);
      puts("PASS review: legitimate STA_START during esp_wifi_start arms (not fires) the saved-network attempt; lease verified 300 s.");
      return 0;
    }
    if (!strcmp(argv[1], "ordering")) {
      /* Saved-network fixture must exist before the single init below:
       * init loads credentials once (guarded by its internal once-flag). */
      nvs_handle_t n;
      nvs_open("wifi", NVS_READWRITE, &n);
      nvs_set_str(n, "ssid", "ExampleNet");
      nvs_set_str(n, "password", "fixture");
      nvs_set_u8(n, "valid", 1);
    }
    assert(app_wifi_init() == ESP_OK);
    wifi_state = 1;
    if (!strcmp(argv[1], "http-retry")) http_failures = 1;
    if (!strcmp(argv[1], "mdns-retry")) mdns_failures = 1;
    app_wifi_monitor();
    if (!strcmp(argv[1], "http-retry")) {
      assert(app_wifi_is_enabled() && wifi_started == 1 && web_started == 1);
      for (int i = 0; i < 8; i++) app_wifi_monitor();
      assert(web_started == 1); /* no retry storm */
      virtual_us += 10000000;
      app_wifi_monitor();
      assert(web_started == 2 && wifi_started == 1);
      virtual_us += 10000000;
      app_wifi_monitor();
      assert(web_started == 2);
      puts("PASS review: failed HTTP startup recovers without cycling the radio.");
      return 0;
    }
    if (!strcmp(argv[1], "mdns-retry")) {
      assert(web_started==1&&mdns_started==1&&app_wifi_is_enabled());
      virtual_us+=10000000;app_wifi_monitor();
      assert(web_started==1&&mdns_started==2&&wifi_started==1);
      puts("PASS review: mDNS failure retries while HTTP and radio remain up.");
      return 0;
    }
    if (!strcmp(argv[1], "scan-json")) {
      scan_fixture_count=20;
      dispatch(WIFI_EVENT,WIFI_EVENT_SCAN_DONE,NULL);
      char json[2048];app_wifi_get_scan_json(json,sizeof(json));
      assert(strlen(json)<sizeof(json)&&json[strlen(json)-1]==']');
      puts(json);return 0;
    }
    if (!strcmp(argv[1], "scan-failure")) {
      scan_start_failures=1;app_wifi_request_scan();app_wifi_monitor();
      assert(!app_wifi_scan_is_in_progress());
      app_wifi_request_scan();app_wifi_monitor();
      assert(wifi_scans==2&&app_wifi_scan_is_in_progress());
      puts("PASS review: failed scan start releases busy state; another scan can start.");
      return 0;
    }
    if (!strcmp(argv[1], "parked-ip")) {
      ip_event_got_ip_t got = {0};
      wifi_event_sta_disconnected_t disc = {0};
      assert(app_wifi_connect("ExampleNet", "fixture") == ESP_OK);
      wifi_event_sta_connected_t associated = {0};
      dispatch(WIFI_EVENT, WIFI_EVENT_STA_CONNECTED, &associated);
      dispatch(IP_EVENT, IP_EVENT_STA_GOT_IP, &got);
      assert(app_wifi_is_sta_connected());
      assert(app_wifi_disconnect() == ESP_OK);
      dispatch(WIFI_EVENT, WIFI_EVENT_STA_DISCONNECTED, &disc);
      dispatch(IP_EVENT, IP_EVENT_STA_GOT_IP, &got);
      assert(!app_wifi_is_sta_connected());
      assert(!strcmp(app_wifi_get_sta_status_str(), "disconnected"));
      puts("PASS review: delayed GOT_IP cannot undo intentional STA disconnect.");
      return 0;
    }
    if (!strcmp(argv[1], "driver-error")) {
      /* esp_wifi_connect keeps failing: attempts advance the bounded
       * backoff without wedging or storming; AP stays up, then FAILED. */
      assert(app_wifi_connect("ExampleNet", "fixture") == ESP_OK);
      assert(wifi_connects == 1); /* manual attempt is immediate */
      connect_failures = 99;
      static const int delays[] = {1, 1, 2, 4, 8, 16};
      wifi_event_sta_disconnected_t disc = {0};
      for (int i = 0; i < 5; i++) {
        int before = wifi_connects;
        dispatch(WIFI_EVENT, WIFI_EVENT_STA_DISCONNECTED, &disc);
        assert(wifi_connects == before); /* armed, never fired in handler */
        virtual_us += (int64_t)delays[i + 1] * 1000000;
        app_wifi_monitor();
        assert(wifi_connects == before + 1); /* owned fire consumes budget */
      }
      dispatch(WIFI_EVENT, WIFI_EVENT_STA_DISCONNECTED, &disc);
      virtual_us += 16000000;
      app_wifi_monitor();
      assert(!strcmp(app_wifi_get_sta_status_str(), "failed"));
      assert(wifi_stopped == 0 && app_wifi_is_enabled());
      puts("PASS review: driver errors advance the bounded backoff; AP stays up, then FAILED.");
      return 0;
    }
    if (!strcmp(argv[1], "no-creds")) {
      /* No saved credentials and none supplied: STA_START arms nothing,
       * no connect is ever attempted, status never leaves disconnected. */
      assert(!app_wifi_is_sta_configured());
      dispatch(WIFI_EVENT, WIFI_EVENT_STA_START, NULL);
      dispatch(WIFI_EVENT, WIFI_EVENT_STA_START, NULL); /* duplicate */
      assert(!strcmp(app_wifi_get_sta_status_str(), "disconnected"));
      virtual_us += 30000000;
      for (int i = 0; i < 6; i++)
        app_wifi_monitor();
      assert(wifi_connects == 0);
      assert(!strcmp(app_wifi_get_sta_status_str(), "disconnected"));
      assert(wifi_stopped == 0 && app_wifi_is_enabled());
      puts("PASS review: without credentials no STA attempt is ever armed; AP stays up.");
      return 0;
    }
    if (!strcmp(argv[1], "ordering")) {
      /* Saved network, duplicate STA_STARTs, then failures: exactly one
       * armed attempt, backoff-spaced fires, no duplicates, no storm.
       * (Credentials were preset before the shared init above.) */
      wifi_state = 1;
      app_wifi_monitor(); /* radio on */
      dispatch(WIFI_EVENT, WIFI_EVENT_STA_START, NULL);
      dispatch(WIFI_EVENT, WIFI_EVENT_STA_START, NULL); /* duplicate */
      dispatch(WIFI_EVENT, WIFI_EVENT_STA_START, NULL); /* triplicate */
      assert(wifi_connects == 0); /* armed once, never fired in handler */
      virtual_us += 1000000;
      app_wifi_monitor();
      assert(wifi_connects == 1); /* single owned fire */
      static const int delays[] = {1, 2, 4, 8, 16};
      wifi_event_sta_disconnected_t disc = {0};
      for (int i = 0; i < 5; i++) {
        int before = wifi_connects;
        dispatch(WIFI_EVENT, WIFI_EVENT_STA_DISCONNECTED, &disc);
        dispatch(WIFI_EVENT, WIFI_EVENT_STA_DISCONNECTED, &disc); /* dup */
        assert(wifi_connects == before);
        virtual_us += (int64_t)delays[i] * 1000000;
        app_wifi_monitor();
        assert(wifi_connects == before + 1);
      }
      dispatch(WIFI_EVENT, WIFI_EVENT_STA_DISCONNECTED, &disc);
      virtual_us += 16000000;
      app_wifi_monitor();
      assert(!strcmp(app_wifi_get_sta_status_str(), "failed"));
      assert(wifi_stopped == 0 && app_wifi_is_enabled());
      puts("PASS review: startup/retry ordering is owned, duplicate-safe and backoff-spaced (1/2/4/8/16 s).");
      return 0;
    }
    if (!strcmp(argv[1], "manual-sntp-recording")) {
      /* Manual-session SNTP must never step the system clock inside an
       * open recording: CSV rows and the period display use the system
       * clock per row, so an automatic application mid-session would tear
       * the session's timestamps. Same recording-drop semantics as the
       * automatic window (no clock change, no notification, no RTC
       * mirror). Explicit browser time-sets (/api/time) are deliberate
       * user actions and stay unaffected. */
      assert(app_wifi_connect("ExampleNet", "fixture") == ESP_OK);
      wifi_event_sta_connected_t associated = {0};
      dispatch(WIFI_EVENT, WIFI_EVENT_STA_CONNECTED, &associated);
      ip_event_got_ip_t got = {0};
      dispatch(IP_EVENT, IP_EVENT_STA_GOT_IP, &got);
      assert(app_wifi_is_sta_connected());
      assert(sntp_inits == 1);
      struct timeval tv = bootsync_valid_tv();
      int calls_before = settimeofday_calls;
      int pcf_before = pcf_sets;
      sntp_sync_time(&tv); /* idle manual session: applies */
      assert(settimeofday_calls == calls_before + 1);
      assert(pcf_sets == pcf_before + 1);
      logging_active = true; /* recording starts (Start acknowledged) */
      calls_before = settimeofday_calls;
      pcf_before = pcf_sets;
      sntp_sync_time(&tv); /* automatic response mid-recording */
      assert(settimeofday_calls == calls_before); /* dropped: clock held */
      assert(pcf_sets == pcf_before); /* dropped: no RTC mirror either */
      logging_active = false; /* session closed */
      sntp_sync_time(&tv);
      assert(settimeofday_calls == calls_before + 1); /* applies again */
      assert(pcf_sets == pcf_before + 1);
      puts("PASS review: manual-session SNTP never moves the clock mid-recording.");
      return 0;
    }
    if (!strcmp(argv[1], "manual-sntp-pending")) {
      /* Gap-1 repair: the pending Start interval (tap admitted, file not
       * open, logging still false) holds the SNTP application point
       * through the real admission entry — not through a preset logging
       * flag. Failure cleanup releases; the success order (active flag
       * first, then release) keeps the guard owned across the transition;
       * idle synchronization recovers after. */
      manual_session_up();
      struct timeval tv = bootsync_valid_tv();
      assert(!app_wifi_rec_clock_guarded());
      assert(app_wifi_rec_clock_begin() == true); /* real admission entry */
      assert(app_wifi_rec_clock_guarded() == true);
      assert(!logging_active); /* file not open yet */
      int calls_before = settimeofday_calls, pcf_before = pcf_sets;
      sntp_sync_time(&tv); /* pending: must drop */
      assert(settimeofday_calls == calls_before);
      assert(pcf_sets == pcf_before);
      /* failure cleanup releases; idle synchronization recovers */
      app_wifi_rec_clock_hold_clear();
      assert(!app_wifi_rec_clock_guarded());
      sntp_sync_time(&tv);
      assert(settimeofday_calls == calls_before + 1);
      assert(pcf_sets == pcf_before + 1);
      /* success settlement keeps the guard owned across the transition */
      assert(app_wifi_rec_clock_begin() == true);
      logging_active = true; /* poll order: flag first */
      app_wifi_rec_clock_hold_clear();
      assert(app_wifi_rec_clock_guarded() == true); /* via logging_active */
      sntp_sync_time(&tv);
      assert(settimeofday_calls == calls_before + 1);
      logging_active = false;
      assert(!app_wifi_rec_clock_guarded());
      sntp_sync_time(&tv);
      assert(settimeofday_calls == calls_before + 2);
      puts("PASS review: pending Start holds the clock; failure/success settle cleanly; idle recovers.");
      return 0;
    }
    if (!strcmp(argv[1], "manual-sntp-interleave")) {
      /* Gap-2 repair: a Start forced between the guard read and the clock
       * application must produce zero clock steps. The SNTP thread blocks
       * in the counting stub while holding the guard mutex; admission must
       * refuse promptly (never block the UI) and the in-flight application
       * — admitted while idle — completes exactly once. Reverse order
       * (admitted Start first) drops the response. */
      manual_session_up();
      struct timeval tv = bootsync_valid_tv();
      int calls_before = settimeofday_calls;
      sotd_gate_armed = true; sotd_entered = false;
      pthread_t th;
      assert(pthread_create(&th, NULL, sntp_apply_thread, &tv) == 0);
      assert(sotd_wait_entered()); /* SNTP inside the apply window */
      assert(app_wifi_rec_clock_begin() == false); /* refused, nonblocking */
      assert(settimeofday_calls == calls_before + 1); /* in flight only */
      sotd_release();
      assert(pthread_join(th, NULL) == 0);
      assert(settimeofday_calls == calls_before + 1); /* idle: exactly one */
      /* Reverse: an admitted Start holds; the late response drops. */
      assert(app_wifi_rec_clock_begin() == true);
      sntp_sync_time(&tv);
      assert(settimeofday_calls == calls_before + 1);
      app_wifi_rec_clock_hold_clear();
      puts("PASS review: forced admission inside the apply window refused with zero steps; held Start drops.");
      return 0;
    }
    return 2;
  }
  /* ---- Stage 2 boot-sync scenarios (one process each) ---- */
  if (argc == 2) {
    if (!strcmp(argv[1], "bootsync-no-creds")) {
      /* No saved credentials: the radio never powers on, no window. */
      wifi_state = 0;
      assert(app_wifi_init() == ESP_OK);
      for (int i = 0; i < 6; i++) {
        virtual_us += 10000000;
        app_wifi_monitor();
      }
      assert(wifi_started == 0 && web_started == 0 && mdns_started == 0);
      assert(!app_wifi_is_enabled() && !app_wifi_bootsync_active());
      assert(app_wifi_get_owner() == APP_WIFI_OWNER_OFF);
      assert(!strcmp(app_wifi_get_sta_status_str(), "off"));
      puts("PASS bootsync: no saved credentials, radio stays OFF, no window.");
      return 0;
    }
    if (!strcmp(argv[1], "bootsync-success")) {
      /* Saved creds: station-only window, SNTP sync finishes early with the
       * radio OFF, well before the 30 s deadline. */
      bootsync_preset_creds();
      bootsync_to_first_attempt();
      wifi_event_sta_connected_t associated = {0};
      dispatch(WIFI_EVENT, WIFI_EVENT_STA_CONNECTED, &associated);
      ip_event_got_ip_t got = {0};
      dispatch(IP_EVENT, IP_EVENT_STA_GOT_IP, &got);
      assert(sntp_inits == 1 && web_started == 0 && mdns_started == 0);
      assert(app_wifi_is_sta_connected());
      int pcf_before = pcf_sets;
      struct timeval tv = bootsync_valid_tv();
      sntp_sync_time(&tv); /* production application point: applies + notifies */
      assert(settimeofday_calls == 1); /* clock change attempted exactly once */
      assert(last_settimeofday_tv.tv_sec == tv.tv_sec); /* attempted value is the response */
      assert(pcf_sets == pcf_before + 1); /* notification ran: allowed path */
      app_wifi_monitor(); /* early finish, no shutdown from the callback */
      assert(wifi_stopped == 1 && sntp_stops == 1);
      assert(!app_wifi_is_enabled() && !app_wifi_bootsync_active());
      assert(app_wifi_get_owner() == APP_WIFI_OWNER_OFF);
      assert(wifi_state == 0); /* manual toggle untouched */
      assert(!strcmp(app_wifi_get_sta_status_str(), "off"));
      assert(virtual_us < 30000000);
      virtual_us += 60000000; /* past the old deadline: stays OFF, no retry */
      for (int i = 0; i < 3; i++)
        app_wifi_monitor();
      assert(wifi_started == 1 && wifi_connects == 1 && sntp_inits == 1);
      puts("PASS bootsync: trusted sync finishes early, radio OFF, no retry.");
      return 0;
    }
    if (!strcmp(argv[1], "bootsync-timeout")) {
      /* Saved creds but silence: single attempt, deadline ends the window. */
      bootsync_preset_creds();
      bootsync_to_first_attempt();
      virtual_us += 28000000; /* t=29 s: still active */
      app_wifi_monitor();
      assert(app_wifi_bootsync_active() && wifi_stopped == 0);
      virtual_us += 2000000; /* t=31 s: deadline fires */
      app_wifi_monitor();
      assert(wifi_stopped == 1 && !app_wifi_is_enabled());
      assert(app_wifi_get_owner() == APP_WIFI_OWNER_OFF);
      assert(wifi_connects == 1); /* single attempt, no retry in-window */
      assert(web_started == 0 && mdns_started == 0);
      virtual_us += 60000000;
      app_wifi_monitor();
      assert(wifi_started == 1); /* no retry later in the same boot */
      puts("PASS bootsync: 30 s deadline ends a silent window, radio OFF.");
      return 0;
    }
    if (!strcmp(argv[1], "bootsync-no-internet")) {
      /* STA + DHCP work but no SNTP response: deadline ends the window and
       * the owned SNTP client is stopped with the radio. */
      bootsync_preset_creds();
      bootsync_to_first_attempt();
      wifi_event_sta_connected_t associated = {0};
      dispatch(WIFI_EVENT, WIFI_EVENT_STA_CONNECTED, &associated);
      ip_event_got_ip_t got = {0};
      dispatch(IP_EVENT, IP_EVENT_STA_GOT_IP, &got);
      assert(sntp_inits == 1);
      virtual_us += 31000000; /* past deadline, no sync arrived */
      app_wifi_monitor();
      assert(wifi_stopped == 1 && sntp_stops == 1);
      assert(!app_wifi_is_enabled());
      assert(web_started == 0 && mdns_started == 0);
      puts("PASS bootsync: no SNTP response still ends with radio OFF.");
      return 0;
    }
    if (!strcmp(argv[1], "bootsync-sta-fail")) {
      /* Saved creds, immediate STA failure: window ends at once, no retry. */
      bootsync_preset_creds();
      bootsync_to_first_attempt();
      wifi_event_sta_disconnected_t disc = {0};
      disc.reason = 204;
      dispatch(WIFI_EVENT, WIFI_EVENT_STA_DISCONNECTED, &disc);
      app_wifi_monitor();
      assert(wifi_stopped == 1 && !app_wifi_is_enabled());
      assert(wifi_connects == 1); /* failed once, never retried */
      assert(web_started == 0 && mdns_started == 0);
      virtual_us += 60000000;
      app_wifi_monitor();
      assert(wifi_started == 1);
      puts("PASS bootsync: STA failure ends the window immediately, no retry.");
      return 0;
    }
    if (!strcmp(argv[1], "bootsync-manual-on")) {
      /* Manual ON mid-window takes ownership: AP+STA/web, deadline gone. */
      bootsync_preset_creds();
      bootsync_to_first_attempt();
      wifi_state = 1;
      app_wifi_monitor(); /* takeover in the same tick */
      assert(app_wifi_get_owner() == APP_WIFI_OWNER_MANUAL_ON);
      assert(wifi_mode == WIFI_MODE_APSTA);
      assert(web_started == 1 && mdns_started == 1);
      wifi_event_sta_connected_t associated = {0};
      dispatch(WIFI_EVENT, WIFI_EVENT_STA_CONNECTED, &associated);
      ip_event_got_ip_t got = {0};
      dispatch(IP_EVENT, IP_EVENT_STA_GOT_IP, &got);
      assert(app_wifi_is_sta_connected() && sntp_inits == 1);
      int connects_before = wifi_connects;
      dispatch(WIFI_EVENT, WIFI_EVENT_STA_START, NULL); /* stale readiness */
      assert(wifi_connects == connects_before);
      virtual_us += 61000000; /* past the old boot deadline + digest */
      app_wifi_monitor();
      assert(wifi_stopped == 0 && app_wifi_is_enabled());
      assert(app_wifi_get_owner() == APP_WIFI_OWNER_MANUAL_ON);
      assert(app_wifi_is_sta_connected());
      puts("PASS bootsync: manual ON takes over; old deadline never fires.");
      return 0;
    }
    if (!strcmp(argv[1], "bootsync-manual-on-at-deadline")) {
      /* Manual ON in the very tick the deadline expires: manual still wins. */
      bootsync_preset_creds();
      bootsync_to_first_attempt();
      virtual_us += 31000000; /* deadline already expired, monitor not run */
      wifi_state = 1;
      app_wifi_monitor();
      assert(app_wifi_get_owner() == APP_WIFI_OWNER_MANUAL_ON);
      assert(wifi_stopped == 0 && app_wifi_is_enabled());
      assert(wifi_mode == WIFI_MODE_APSTA && web_started == 1);
      puts("PASS bootsync: manual ON at the deadline wins over shutdown.");
      return 0;
    }
    if (!strcmp(argv[1], "bootsync-manual-off")) {
      /* ON then OFF: normal manual shutdown, stays OFF past the deadline. */
      bootsync_preset_creds();
      bootsync_to_first_attempt();
      wifi_state = 1;
      app_wifi_monitor();
      assert(app_wifi_is_enabled());
      wifi_state = 0;
      app_wifi_monitor();
      assert(wifi_stopped == 1 && !app_wifi_is_enabled());
      virtual_us += 61000000;
      app_wifi_monitor();
      assert(wifi_started == 1); /* boot window consumed, no restart */
      assert(!strcmp(app_wifi_get_sta_status_str(), "off"));
      puts("PASS bootsync: manual OFF after takeover stays OFF.");
      return 0;
    }
    if (!strcmp(argv[1], "bootsync-recording")) {
      /* Recording starts mid-window: the automatic adjustment is cancelled
       * before the session begins, and a late SNTP response is dropped at
       * the SDK time-application point (no clock change, no notification). */
      bootsync_preset_creds();
      bootsync_to_first_attempt();
      wifi_event_sta_connected_t associated = {0};
      dispatch(WIFI_EVENT, WIFI_EVENT_STA_CONNECTED, &associated);
      ip_event_got_ip_t got = {0};
      dispatch(IP_EVENT, IP_EVENT_STA_GOT_IP, &got);
      assert(sntp_inits == 1);
      int pcf_before = pcf_sets;
      app_wifi_bootsync_cancel_for_recording(); /* head of start_logging */
      assert(sntp_stops == 1); /* client halted: nothing more can arrive */
      struct timeval tv = bootsync_valid_tv();
      sntp_sync_time(&tv); /* late response at the application point */
      assert(settimeofday_calls == 0); /* dropped: no clock change attempted */
      assert(pcf_sets == pcf_before); /* dropped: no notify, no RTC mirror */
      app_wifi_monitor();
      assert(wifi_stopped == 1 && !app_wifi_is_enabled());
      assert(app_wifi_get_owner() == APP_WIFI_OWNER_OFF);
      /* Late events after cancellation: nothing restarts. */
      dispatch(WIFI_EVENT, WIFI_EVENT_STA_START, NULL);
      dispatch(IP_EVENT, IP_EVENT_STA_GOT_IP, &got);
      sntp_sync_time(&tv);
      for (int i = 0; i < 3; i++)
        app_wifi_monitor();
      assert(wifi_started == 1 && sntp_inits == 1 && pcf_sets == pcf_before);
      assert(!strcmp(app_wifi_get_sta_status_str(), "off"));
      puts("PASS bootsync: recording cancels sync; late response dropped at the application point.");
      return 0;
    }
    if (!strcmp(argv[1], "bootsync-cancel-during-startup")) {
      /* Cancellation landing inside SNTP startup must win: the stop path
       * engages (auto flag already claimed) and startup must not re-enable
       * time application, so a later response cannot move the clock. */
      bootsync_preset_creds();
      bootsync_to_first_attempt();
      wifi_event_sta_connected_t associated = {0};
      dispatch(WIFI_EVENT, WIFI_EVENT_STA_CONNECTED, &associated);
      cancel_inside_sntp_init = true; /* recording starts mid-init */
      ip_event_got_ip_t got = {0};
      dispatch(IP_EVENT, IP_EVENT_STA_GOT_IP, &got);
      assert(sntp_inits == 1);
      assert(sntp_stops == 1); /* stop engaged inside startup */
      int pcf_before = pcf_sets;
      int calls_before = settimeofday_calls;
      struct timeval tv = bootsync_valid_tv();
      sntp_sync_time(&tv); /* later response at the application point */
      assert(settimeofday_calls == calls_before); /* never re-enabled */
      assert(pcf_sets == pcf_before);
      app_wifi_monitor();
      assert(wifi_stopped == 1 && !app_wifi_is_enabled());
      assert(app_wifi_get_owner() == APP_WIFI_OWNER_OFF);
      puts("PASS bootsync: cancellation during startup stays cancelled; later response dropped.");
      return 0;
    }
    if (!strcmp(argv[1], "bootsync-apply-past-deadline")) {
      /* The 30 s deadline binds the application point, not just the
       * monitor: a response arriving at 30.1 s applies nothing even though
       * no monitor tick has run yet to finish the window. */
      bootsync_preset_creds();
      bootsync_to_first_attempt();
      wifi_event_sta_connected_t associated = {0};
      dispatch(WIFI_EVENT, WIFI_EVENT_STA_CONNECTED, &associated);
      ip_event_got_ip_t got = {0};
      dispatch(IP_EVENT, IP_EVENT_STA_GOT_IP, &got);
      assert(sntp_inits == 1);
      virtual_us += 30100000; /* 1.1 s past the 30 s deadline, no tick yet */
      int pcf_before = pcf_sets;
      int calls_before = settimeofday_calls;
      struct timeval tv = bootsync_valid_tv();
      sntp_sync_time(&tv);
      assert(settimeofday_calls == calls_before); /* deadline enforced */
      assert(pcf_sets == pcf_before);
      app_wifi_monitor(); /* timeout finish */
      assert(wifi_stopped == 1 && sntp_stops == 1);
      assert(!app_wifi_is_enabled());
      puts("PASS bootsync: past-deadline response dropped at the application point.");
      return 0;
    }
    if (!strcmp(argv[1], "bootsync-sntp-pending")) {
      /* Boot-owner mirror of manual-sntp-pending: the pending Start
       * interval (tap admitted, file not open, logging still false) holds
       * the boot-owned SNTP application point through the real admission
       * entry — not through a preset logging flag. Failure cleanup
       * releases; the success order (active flag first, then release)
       * keeps the guard owned across the transition; idle synchronization
       * recovers after. Pre-fix the pending response applied once (RED:
       * the boot branch never took the guard mutex). */
      bootsync_preset_creds();
      bootsync_to_first_attempt();
      wifi_event_sta_connected_t associated = {0};
      dispatch(WIFI_EVENT, WIFI_EVENT_STA_CONNECTED, &associated);
      ip_event_got_ip_t got = {0};
      dispatch(IP_EVENT, IP_EVENT_STA_GOT_IP, &got);
      assert(sntp_inits == 1);
      assert(app_wifi_get_owner() == APP_WIFI_OWNER_BOOT_SYNC);
      struct timeval tv = bootsync_valid_tv();
      int calls_before = settimeofday_calls, pcf_before = pcf_sets;
      sntp_sync_time(&tv); /* idle boot window: applies + notifies */
      assert(settimeofday_calls == calls_before + 1);
      assert(pcf_sets == pcf_before + 1);
      assert(!app_wifi_rec_clock_guarded());
      assert(app_wifi_rec_clock_begin() == true); /* real admission entry */
      assert(app_wifi_rec_clock_guarded() == true);
      assert(!logging_active); /* file not open yet */
      calls_before = settimeofday_calls;
      pcf_before = pcf_sets;
      sntp_sync_time(&tv); /* pending: must drop */
      assert(settimeofday_calls == calls_before);
      assert(pcf_sets == pcf_before);
      /* Failure cleanup releases; idle synchronization recovers. */
      app_wifi_rec_clock_hold_clear();
      assert(!app_wifi_rec_clock_guarded());
      sntp_sync_time(&tv);
      assert(settimeofday_calls == calls_before + 1);
      assert(pcf_sets == pcf_before + 1);
      /* Success settlement keeps the guard owned across the transition. */
      assert(app_wifi_rec_clock_begin() == true);
      logging_active = true; /* poll order: flag first */
      app_wifi_rec_clock_hold_clear();
      assert(app_wifi_rec_clock_guarded() == true); /* via logging_active */
      sntp_sync_time(&tv);
      assert(settimeofday_calls == calls_before + 1);
      logging_active = false;
      assert(!app_wifi_rec_clock_guarded());
      sntp_sync_time(&tv);
      assert(settimeofday_calls == calls_before + 2);
      puts("PASS review: pending Start holds the boot-owned clock; failure/success settle cleanly; idle recovers.");
      return 0;
    }
    if (!strcmp(argv[1], "bootsync-sntp-interleave")) {
      /* Boot-owner mirror of manual-sntp-interleave: a Start forced while
       * a boot-owned application is blocked inside settimeofday (the pinned
       * SDK schedules stop through tcpip_callback and never joins an
       * already-running callback) must be refused promptly — never block
       * the UI — and the in-flight application, admitted while idle,
       * completes exactly once. Reverse order (admitted Start first)
       * drops the late response. Pre-fix begin() returned true while the
       * boot application was still in flight (RED). */
      bootsync_preset_creds();
      bootsync_to_first_attempt();
      wifi_event_sta_connected_t associated = {0};
      dispatch(WIFI_EVENT, WIFI_EVENT_STA_CONNECTED, &associated);
      ip_event_got_ip_t got = {0};
      dispatch(IP_EVENT, IP_EVENT_STA_GOT_IP, &got);
      assert(sntp_inits == 1);
      assert(app_wifi_get_owner() == APP_WIFI_OWNER_BOOT_SYNC);
      struct timeval tv = bootsync_valid_tv();
      int calls_before = settimeofday_calls;
      sotd_gate_armed = true; sotd_entered = false;
      pthread_t th;
      assert(pthread_create(&th, NULL, sntp_apply_thread, &tv) == 0);
      assert(sotd_wait_entered()); /* SNTP inside the apply window */
      assert(app_wifi_rec_clock_begin() == false); /* refused, nonblocking */
      assert(settimeofday_calls == calls_before + 1); /* in flight only */
      sotd_release();
      assert(pthread_join(th, NULL) == 0);
      assert(settimeofday_calls == calls_before + 1); /* idle: exactly one */
      /* Reverse: an admitted Start holds; the late response drops. */
      assert(app_wifi_rec_clock_begin() == true);
      sntp_sync_time(&tv);
      assert(settimeofday_calls == calls_before + 1);
      app_wifi_rec_clock_hold_clear();
      puts("PASS review: forced admission inside the boot-owned apply window refused with zero steps; held Start drops.");
      return 0;
    }
    if (!strcmp(argv[1], "bootsync-before-window")) {
      /* An accepted Start is pending before the first monitor call: the
       * file is not open/acknowledged yet, so logging_active stays false. */
      bootsync_preset_creds();
      wifi_state = 0;
      assert(app_wifi_init() == ESP_OK);
      assert(!logging_active);
      app_wifi_bootsync_cancel_for_recording();
      for (int i = 0; i < 6; ++i) {
        virtual_us += 10000000;
        app_wifi_monitor();
      }
      assert(wifi_started == 0 && sntp_inits == 0);
      assert(!app_wifi_bootsync_active());
      /* A later explicit manual ON still owns normal AP+STA behavior. */
      wifi_state = 1;
      app_wifi_monitor();
      assert(app_wifi_is_enabled());
      assert(app_wifi_get_owner() == APP_WIFI_OWNER_MANUAL_ON);
      puts("PASS bootsync: pending Start consumes a not-yet-started boot window.");
      return 0;
    }
    if (!strcmp(argv[1], "bootsync-recording-skip")) {
      /* Recording already running at boot: no window at all. */
      bootsync_preset_creds();
      logging_active = true;
      wifi_state = 0;
      assert(app_wifi_init() == ESP_OK);
      for (int i = 0; i < 6; i++) {
        virtual_us += 10000000;
        app_wifi_monitor();
      }
      assert(wifi_started == 0 && !app_wifi_bootsync_active());
      puts("PASS bootsync: active recording skips the automatic window.");
      return 0;
    }
    if (!strcmp(argv[1], "bootsync-repeat")) {
      /* After the window ends, the button owns the radio normally across
       * repeated mode cycles with no duplicate services or restarts. */
      bootsync_preset_creds();
      bootsync_to_first_attempt();
      virtual_us += 31000000;
      app_wifi_monitor(); /* timeout finish */
      assert(wifi_stopped == 1);
      wifi_state = 1;
      app_wifi_monitor(); /* manual ON */
      assert(app_wifi_is_enabled() && web_started == 1 && mdns_started == 1);
      assert(wifi_mode == WIFI_MODE_APSTA && wifi_started == 2);
      wifi_state = 0;
      app_wifi_monitor(); /* manual OFF */
      assert(wifi_stopped == 2 && !app_wifi_is_enabled());
      virtual_us += 61000000; /* digests, deadlines: nothing moves */
      for (int i = 0; i < 3; i++)
        app_wifi_monitor();
      assert(wifi_started == 2 && web_started == 1 && wifi_stopped == 2);
      assert(sntp_inits == 0); /* no stray SNTP client from the window */
      puts("PASS bootsync: post-window manual cycles are clean, no duplicates.");
      return 0;
    }
    if (!strcmp(argv[1], "bootsync-late-events")) {
      /* Delayed boot callbacks after the window ended: ignored, stay OFF.
       * (The direct override call is covered in bootsync-recording; here no
       * boot-owned SNTP session exists, so only event dispatch is exercised.) */
      bootsync_preset_creds();
      bootsync_to_first_attempt();
      virtual_us += 31000000;
      app_wifi_monitor(); /* timeout finish */
      assert(wifi_stopped == 1);
      wifi_event_sta_disconnected_t disc = {0};
      dispatch(WIFI_EVENT, WIFI_EVENT_STA_DISCONNECTED, &disc);
      dispatch(WIFI_EVENT, WIFI_EVENT_STA_START, NULL);
      ip_event_got_ip_t got = {0};
      dispatch(IP_EVENT, IP_EVENT_STA_GOT_IP, &got);
      for (int i = 0; i < 3; i++)
        app_wifi_monitor();
      assert(wifi_started == 1 && wifi_connects == 1 && sntp_inits == 0);
      assert(!app_wifi_is_enabled() && !app_wifi_bootsync_active());
      assert(!strcmp(app_wifi_get_sta_status_str(), "off"));
      puts("PASS bootsync: late boot callbacks after the window stay inert.");
      return 0;
    }
    if (!strcmp(argv[1], "bootsync-disconnect-during")) {
      /* Explicit Disconnect mid-window = manual OFF: end it, stay OFF. */
      bootsync_preset_creds();
      bootsync_to_first_attempt();
      assert(app_wifi_disconnect() == ESP_OK);
      app_wifi_monitor();
      assert(wifi_stopped == 1 && !app_wifi_is_enabled());
      assert(app_wifi_get_owner() == APP_WIFI_OWNER_OFF);
      virtual_us += 61000000;
      app_wifi_monitor();
      assert(wifi_started == 1);
      puts("PASS bootsync: Disconnect mid-window ends it, stays OFF.");
      return 0;
    }
    if (!strcmp(argv[1], "bootsync-mode-fail")) {
      /* Station-mode failure: no radio, no AP, window consumed for this boot. */
      bootsync_preset_creds();
      wifi_state = 0;
      assert(app_wifi_init() == ESP_OK);
      set_mode_failures = 1; /* fail only the window's station-mode switch */
      app_wifi_monitor();
      assert(wifi_started == 0 && !app_wifi_is_enabled());
      assert(app_wifi_get_owner() == APP_WIFI_OWNER_OFF);
      virtual_us += 61000000;
      for (int i = 0; i < 3; i++)
        app_wifi_monitor();
      assert(wifi_started == 0 && wifi_connects == 0);
      puts("PASS bootsync: station-mode failure skips the window, no AP.");
      return 0;
    }
    if (!strcmp(argv[1], "bootsync-forget-during")) {
      /* Forget mid-window withdraws the network: end it, stay OFF. */
      bootsync_preset_creds();
      bootsync_to_first_attempt();
      assert(app_wifi_forget() == ESP_OK);
      assert(!app_wifi_is_sta_configured());
      app_wifi_monitor();
      assert(wifi_stopped == 1 && !app_wifi_is_enabled());
      virtual_us += 61000000;
      app_wifi_monitor();
      assert(wifi_started == 1 && wifi_connects == 1);
      puts("PASS bootsync: Forget mid-window ends it, stays OFF.");
      return 0;
    }
    return 2;
  }
  /* 1. Fresh boot defaults OFF: no radio, no server, no mDNS. */
  wifi_state = 0;
  assert(app_wifi_init() == ESP_OK);
  for (int i = 0; i < 5; i++)
    app_wifi_monitor();
  assert(wifi_started == 0 && web_started == 0 && mdns_started == 0);
  assert(!app_wifi_is_enabled());
  puts("PASS 1: boot defaults OFF, monitor never powers the radio.");

  /* 2. Explicit ON powers everything exactly once, survives re-polling. */
  wifi_state = 1;
  app_wifi_monitor();
  assert(wifi_started == 1 && web_started == 1 && mdns_started == 1);
  assert(app_wifi_is_enabled());
  /* DHCP lease was configured before server start and verifies live. */
  assert(dhcps_set_calls == 1 && dhcps_lease_units == 5);
  assert(app_wifi_get_dhcp_lease_s() == 300);
  for (int i = 0; i < 5; i++)
    app_wifi_monitor();
  assert(wifi_started == 1 && web_started == 1 && mdns_started == 1);
  puts("PASS 2: requested ON powers radio+HTTP+mDNS once, stays on (DHCP lease 300 s).");

  /* 3. Screen lock/backlight/inactivity/menu paths never touch Wi-Fi state
   * or power: they are display-only by design (verified in main.c and
   * lock_screen.c). Reconciliation keeps requested ON across 60 s digest. */
  virtual_us += 61 * 1000 * 1000;
  app_wifi_monitor(); /* digest runs, no transitions */
  assert(wifi_started == 1 && wifi_stopped == 0 && app_wifi_is_enabled());
  assert(!strcmp(app_wifi_get_sta_status_str(), "disconnected"));
  puts("PASS 3: requested ON persists across digest cycles (no display coupling).");

  /* 4. STA failure storm must not disable the AP: failures exhaust the
   * bounded budget over the 1/2/4/8/16 s backoff, radio and AP stay up,
   * status reports failed. Bare events never fire a connect (no storm). */
  assert(app_wifi_connect("ExampleNet", "pw") == ESP_OK);
  wifi_event_sta_disconnected_t disc = {0};
  disc.reason = 204; /* handshake-timeout */
  for (int i = 0; i < 6; i++)
    dispatch(WIFI_EVENT, WIFI_EVENT_STA_DISCONNECTED, &disc);
  assert(wifi_connects == 1); /* first armed, 5 echoes ignored: no storm */
  assert(!strcmp(app_wifi_get_sta_status_str(), "connecting"));
  static const int kDelays4[] = {1, 2, 4, 8, 16};
  for (int i = 0; i < 5; i++) {
    virtual_us += (int64_t)kDelays4[i] * 1000000;
    app_wifi_monitor(); /* owned fire */
    assert(wifi_connects == 2 + i);
    dispatch(WIFI_EVENT, WIFI_EVENT_STA_DISCONNECTED, &disc);
  }
  assert(!strcmp(app_wifi_get_sta_status_str(), "failed"));
  assert(wifi_stopped == 0 && app_wifi_is_enabled());
  assert(wifi_connects == 6); /* 1 manual + 5 bounded retries */
  puts("PASS 4: STA failure storm keeps AP/radio up, reports failed.");

  /* 5. Explicit OFF stops everything; delayed callbacks never restart it. */
  reset_counts();
  wifi_state = 0;
  app_wifi_monitor();
  assert(wifi_stopped == 1 && web_stops == 1 && mdns_stopped == 1);
  assert(!app_wifi_is_enabled());
  assert(!strcmp(app_wifi_get_sta_status_str(), "off"));
  /* Delayed STA_DISCONNECTED / GOT_IP / STA_START after OFF: */
  dispatch(WIFI_EVENT, WIFI_EVENT_STA_DISCONNECTED, &disc);
  ip_event_got_ip_t got = {0};
  dispatch(IP_EVENT, IP_EVENT_STA_GOT_IP, &got);
  dispatch(WIFI_EVENT, WIFI_EVENT_STA_START, NULL);
  for (int i = 0; i < 3; i++)
    app_wifi_monitor();
  assert(wifi_started == 0 && web_started == 0 && mdns_started == 0);
  assert(!app_wifi_is_enabled());
  assert(!strcmp(app_wifi_get_sta_status_str(), "off"));
  assert(!app_wifi_is_sta_connected() && sntp_inits == 0);
  puts("PASS 5: explicit OFF stays off despite delayed STA/GOT_IP/START events.");

  /* 6. Re-enable restores a full retry budget (no silent single-shot). */
  reset_counts();
  wifi_state = 1;
  app_wifi_monitor();
  assert(wifi_started == 1);
  dispatch(WIFI_EVENT, WIFI_EVENT_STA_START, NULL); /* readiness: arm only */
  assert(wifi_connects == 0);
  virtual_us += 1000000;
  app_wifi_monitor();
  assert(wifi_connects == 1); /* single owned first attempt */
  static const int kDelays6[] = {1, 2, 4, 8, 16};
  for (int i = 0; i < 5; i++) {
    dispatch(WIFI_EVENT, WIFI_EVENT_STA_DISCONNECTED, &disc);
    virtual_us += (int64_t)kDelays6[i] * 1000000;
    app_wifi_monitor();
    assert(wifi_connects == 2 + i);
  }
  dispatch(WIFI_EVENT, WIFI_EVENT_STA_DISCONNECTED, &disc);
  assert(wifi_connects == 6); /* 1 first attempt + 5 bounded retries */
  assert(!strcmp(app_wifi_get_sta_status_str(), "failed"));
  assert(wifi_stopped == 0); /* AP still up */
  puts("PASS 6: re-enable restores the retry budget; exhaustion still safe.");

  /* 7. AP association traffic never changes power or STA config. */
  reset_counts();
  wifi_event_ap_staconnected_t join = {{0xAA, 0xBB, 0xCC, 0x01, 0x02, 0x03}, 1};
  wifi_event_ap_stadisconnected_t leave = {{0xAA, 0xBB, 0xCC, 0x01, 0x02, 0x03}, 1};
  wifi_event_ap_probe_req_rx_t probe = {-45, {0xAA, 0xBB, 0xCC, 0x01, 0x02, 0x03}};
  int ap_connects_before = wifi_connects;
  const char *ap_status_before = app_wifi_get_sta_status_str();
  dispatch(WIFI_EVENT, WIFI_EVENT_AP_STACONNECTED, &join);
  dispatch(WIFI_EVENT, WIFI_EVENT_AP_STADISCONNECTED, &leave);
  dispatch(WIFI_EVENT, WIFI_EVENT_AP_PROBEREQRECVED, &probe);
  dispatch(WIFI_EVENT, WIFI_EVENT_AP_PROBEREQRECVED, &probe); /* bursts ok */
  assert(wifi_connects == ap_connects_before); /* probes never arm STA */
  assert(!strcmp(app_wifi_get_sta_status_str(), ap_status_before));
  ap_list_num = 2;
  virtual_us += 61 * 1000 * 1000;
  app_wifi_monitor();
  assert(wifi_started == 0 && wifi_stopped == 0 && app_wifi_is_enabled());
  puts("PASS 7: phone join/leave/probes leave power and config untouched.");

  /* 8. Forget clears configuration (STA stops trying); radio follows requests. */
  assert(app_wifi_forget() == ESP_OK);
  assert(!app_wifi_is_sta_configured());
  assert(!nvs_has("wifi", "valid"));
  assert(!strcmp(app_wifi_get_sta_status_str(), "disconnected"));
  dispatch(WIFI_EVENT, WIFI_EVENT_STA_START, NULL); /* no configured network */
  assert(wifi_connects == 0);
  puts("PASS 8: forget clears STA config and NVS; no phantom reconnect.");

  /* 9. GOT_IP path saves credentials then connects services once. */
  assert(app_wifi_connect("ExampleNet", "pw2") == ESP_OK);
  wifi_event_sta_connected_t associated = {0};
  dispatch(WIFI_EVENT, WIFI_EVENT_STA_CONNECTED, &associated);
  dispatch(IP_EVENT, IP_EVENT_STA_GOT_IP, &got);
  app_wifi_monitor(); /* monitor persists credentials on next tick */
  assert(app_wifi_is_sta_connected());
  assert(sntp_inits == 1);
  assert(nvs_has("wifi", "valid"));
  puts("PASS 9: GOT_IP connects services and persists credentials.");

  /* 10. Intentional STA disconnect never triggers a retry; AP stays up. */
  reset_counts();
  assert(app_wifi_disconnect() == ESP_OK);
  assert(!strcmp(app_wifi_get_sta_status_str(), "disconnected"));
  dispatch(WIFI_EVENT, WIFI_EVENT_STA_DISCONNECTED, &disc);
  assert(wifi_connects == 0);
  assert(!strcmp(app_wifi_get_sta_status_str(), "disconnected"));
  assert(wifi_stopped == 0 && app_wifi_is_enabled());
  puts("PASS 10: intentional disconnect parks STA, no retry, AP stays up.");

  /* 11. Rapid OFF/ON: a stale disconnect during the gap never kills the new
   * session, and the fresh retry budget still applies afterwards. */
  reset_counts();
  wifi_state = 0;
  app_wifi_monitor(); /* explicit OFF */
  assert(!app_wifi_is_enabled());
  dispatch(WIFI_EVENT, WIFI_EVENT_STA_DISCONNECTED, &disc); /* stale echo */
  wifi_state = 1;
  app_wifi_monitor(); /* explicit ON restores a full budget */
  assert(app_wifi_is_enabled());
  assert(app_wifi_connect("ExampleNet", "pw3") == ESP_OK);
  int connects_before = wifi_connects;
  dispatch(WIFI_EVENT, WIFI_EVENT_STA_DISCONNECTED, &disc);
  assert(wifi_connects == connects_before); /* armed, not stormed */
  assert(!strcmp(app_wifi_get_sta_status_str(), "connecting"));
  virtual_us += 1000000;
  app_wifi_monitor();
  assert(wifi_connects == connects_before + 1); /* one live retry, not wedged */
  puts("PASS 11: rapid OFF/ON keeps the new session retryable.");

  /* 12. A scan requested just before OFF never replays after the next ON. */
  reset_counts();
  wifi_state = 1;
  for (int i = 0; i < 2; i++)
    app_wifi_monitor();
  app_wifi_request_scan();
  wifi_state = 0;
  app_wifi_monitor(); /* OFF drops the pending scan */
  wifi_state = 1;
  app_wifi_monitor(); /* ON must not replay it */
  assert(wifi_scans == 0);
  puts("PASS 12: pending scan is dropped across explicit OFF.");

  printf("PASS: Wi-Fi requested-vs-actual lifecycle (OFF default, ON persists,\n"
         "STA failure keeps AP, OFF survives delayed events, no ON persistence).\n");
  return 0;
}
