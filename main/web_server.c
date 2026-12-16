#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "web_server.h"
#include "live_feed.h"
#include "app_storage.h"
#include "app_storage_status.h"
#include "app_format.h"
#include "app_wifi.h"
#include "storage_logic.h"
#include "ui/vars.h"
#include "max17048.h"
#include "json_string.h"
#include "dirent.h"
#include <math.h>
#include "esp_heap_caps.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_spiffs.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_vfs.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "pcf8563.h"
#include <fcntl.h>
#include <stdlib.h>
#include <sys/param.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>
#include <errno.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>

static const char *TAG = "WEB_SERVER";
static httpd_handle_t server = NULL;

#define STORAGE_BASE_PATH "/storage"
#define SCRATCH_BUFSIZE 8192

/* Forward declarations */
static esp_err_t api_wifi_status_handler(httpd_req_t *req);
static esp_err_t api_unit_handler(httpd_req_t *req);
static esp_err_t api_unit_set_handler(httpd_req_t *req);
static esp_err_t api_wifi_scan_handler(httpd_req_t *req);
static esp_err_t api_wifi_connect_handler(httpd_req_t *req);
static esp_err_t api_wifi_disconnect_handler(httpd_req_t *req);
static esp_err_t api_wifi_forget_handler(httpd_req_t *req);
static esp_err_t api_list_logs_handler(httpd_req_t *req);
static esp_err_t api_live_handler(httpd_req_t *req);
static esp_err_t api_set_time_handler(httpd_req_t *req);
static esp_err_t clock_page_handler(httpd_req_t *req);
static esp_err_t api_health_handler(httpd_req_t *req);
static esp_err_t api_storage_handler(httpd_req_t *req);
static esp_err_t api_format_status_handler(httpd_req_t *req);
static esp_err_t api_format_request_handler(httpd_req_t *req);
static esp_err_t api_format_cancel_handler(httpd_req_t *req);
static esp_err_t api_format_confirm_handler(httpd_req_t *req);

static bool json_get_string(const char *json, const char *key, char *out,
                            size_t out_len) {
  return chillog_json_object_string(json, key, out, out_len);
}

/* Request-authority policy. Unknown authorities must neither read device
 * state/CSV nor invoke mutations. Three documented layers:
 *
 * 1. Host gate (every state/CSV read AND every mutation): the request
 *    Host must be a live serving identity — the AP IP, the current STA IP,
 *    or chillog.local (mDNS) — on the supported port (80, absent or
 *    explicit), compared case-insensitively. No home-network addresses are
 *    hardcoded: the AP/STA values are read from the Wi-Fi layer per
 *    request. Browsers always send Host; curl-style clients send the
 *    address they connected to, so documented non-browser use keeps
 *    working. An absent, malformed or truncated Host is refused.
 *    Static-asset shells (root page, web assets) and the clock shell carry
 *    no device state and stay ungated so a first-visit browser can load the
 *    UI; every state or CSV read (API state surfaces, log downloads)
 *    is gated.
 * 2. Browser-origin gate (mutations with an Origin header): the origin
 *    must be the complete supported serving origin — scheme http (the
 *    device serves HTTP only), host equal to the verified request Host,
 *    port 80 (absent or explicit). Absent Origin means a non-browser
 *    client and is allowed (the Host gate above already verified where it
 *    connected). The literal "null" is rejected. No CORS is enabled:
 *    cross-origin browser writes are refused, not negotiated.
 * 3. Media-type gate (mutations with a Content-Type header): the value
 *    must parse as the exact case-insensitive media-type essence
 *    application/json with valid optional parameters (token "=" (token /
 *    quoted-string)); substring matching is not used, so deceptive types
 *    such as text/plain with an application/json note or
 *    application/json-malicious are refused, as are malformed or
 *    truncated values. Absent Content-Type is allowed (non-browser
 *    clients send none); HTML forms can only forge urlencoded/multipart/
 *    text-plain submissions, which are rejected. The shared frontend sends
 *    application/json on every POST.
 *
 * The format token stays a replay/freshness guard (single arm, TTL,
 * generation binding); it is additionally unpredictable (esp_random),
 * but protection never relies on its secrecy.
 */
#define CHILLOG_ORIGIN_MAX 128
#define CHILLOG_HOST_MAX 128
#define CHILLOG_CTYPE_MAX 96

static int chillog_ascii_tolower(int c) {
  return (c >= 'A' && c <= 'Z') ? c + ('a' - 'A') : c;
}

static bool chillog_host_equals(const char *a, const char *b) {
  while (*a && *b) {
    if (chillog_ascii_tolower((unsigned char)*a) !=
        chillog_ascii_tolower((unsigned char)*b))
      return false;
    a++;
    b++;
  }
  return *a == *b;
}

// HTTP optional whitespace (space/tab) span helpers for header parsing.
static const char *chillog_skip_ows(const char *p, const char *end) {
  while (p < end && (*p == ' ' || *p == '\t'))
    p++;
  return p;
}

static const char *chillog_rtrim_ows(const char *start, const char *end) {
  while (end > start && (end[-1] == ' ' || end[-1] == '\t'))
    end--;
  return end;
}

// Split "host" or "host:port" into its bare host plus numeric port
// (80 when absent). Rejects empty hosts, userinfo/path characters, extra
// colons (no bare IPv6: the serving identities are IPv4/reg-name), and
// empty/non-numeric/out-of-range ports.
static bool chillog_parse_host_port(const char *s, char *host_out,
                                    size_t host_cap, unsigned *port_out) {
  if (!s || !*s || !host_out || host_cap == 0 || !port_out)
    return false;
  const char *colon = strchr(s, ':');
  if (colon && strchr(colon + 1, ':'))
    return false;
  const char *host_end = colon ? colon : s + strlen(s);
  if (host_end == s)
    return false;
  for (const char *p = s; p < host_end; p++) {
    unsigned char c = (unsigned char)*p;
    if (c <= 32 || c == 127 || c == '/' || c == '@' || c == '?' || c == '#')
      return false;
  }
  size_t hlen = (size_t)(host_end - s);
  if (hlen + 1 > host_cap)
    return false;
  memcpy(host_out, s, hlen);
  host_out[hlen] = '\0';
  unsigned port = 80;
  if (colon) {
    const char *ps = colon + 1;
    if (!*ps)
      return false;
    port = 0;
    for (const char *p = ps; *p; p++) {
      if (*p < '0' || *p > '9')
        return false;
      port = port * 10 + (unsigned)(*p - '0');
      if (port > 65535)
        return false;
    }
    if (port == 0)
      return false;
  }
  *port_out = port;
  return true;
}

// True when the bare host is a live serving identity: chillog.local
// (mDNS), the AP IP, or the current STA IP. No home-network addresses are
// hardcoded here — the AP/STA values come from the Wi-Fi layer per call.
static bool chillog_serving_identity(const char *host) {
  if (!host || !*host)
    return false;
  if (chillog_host_equals(host, "chillog.local"))
    return true;
  const char *ap = app_wifi_get_ap_ip();
  if (ap && *ap && chillog_host_equals(host, ap))
    return true;
  char sta[32];
  if (app_wifi_get_sta_ip(sta, sizeof(sta)) == ESP_OK && sta[0] &&
      chillog_host_equals(host, sta))
    return true;
  return false;
}

// Verify the request Host is a live serving identity on the supported
// port (80, absent or explicit). Optionally reports the bare host.
static bool chillog_verified_host(httpd_req_t *req, char *bare,
                                  size_t bare_cap) {
  char host[CHILLOG_HOST_MAX];
  if (httpd_req_get_hdr_value_str(req, "Host", host, sizeof(host)) != ESP_OK)
    return false; // absent or truncated: unverifiable
  char tmp[CHILLOG_HOST_MAX];
  unsigned port = 0;
  if (!chillog_parse_host_port(host, tmp, sizeof(tmp), &port) || port != 80)
    return false;
  if (!chillog_serving_identity(tmp))
    return false;
  if (bare && bare_cap) {
    size_t n = strlen(tmp);
    if (n + 1 > bare_cap)
      return false;
    memcpy(bare, tmp, n + 1);
  }
  return true;
}

// Validate a present browser Origin as the complete supported serving
// origin against the already-verified request Host: scheme http
// (case-insensitive; the device serves HTTP only), host equal to the
// request Host, port 80 (absent or explicit). Rejects https, foreign or
// mismatched hosts, other ports, userinfo, paths, and malformed or
// truncated values. Absent Origin means a non-browser client and is
// allowed (the Host gate already verified where it connected).
static bool chillog_origin_allowed(httpd_req_t *req, const char *req_bare) {
  char origin[CHILLOG_ORIGIN_MAX];
  esp_err_t org =
      httpd_req_get_hdr_value_str(req, "Origin", origin, sizeof(origin));
  if (org == ESP_ERR_NOT_FOUND)
    return true;
  if (org != ESP_OK)
    return false;
  if (!strcmp(origin, "null"))
    return false;
  const char *sep = strstr(origin, "://");
  if (!sep)
    return false;
  if ((size_t)(sep - origin) != 4)
    return false;
  static const char http[] = "http";
  for (size_t i = 0; i < 4; i++)
    if (chillog_ascii_tolower((unsigned char)origin[i]) != http[i])
      return false;
  const char *auth = sep + 3;
  if (*auth == '\0' || strchr(auth, '/'))
    return false; // empty authority or smuggled path/query
  char ohost[CHILLOG_HOST_MAX];
  unsigned oport = 0;
  if (!chillog_parse_host_port(auth, ohost, sizeof(ohost), &oport) ||
      oport != 80)
    return false;
  return chillog_host_equals(ohost, req_bare);
}

static bool chillog_is_tchar(unsigned char c) {
  if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
      (c >= '0' && c <= '9'))
    return true;
  switch (c) {
    case '!':
    case '#':
    case '$':
    case '%':
    case '&':
    case '\'':
    case '*':
    case '+':
    case '-':
    case '.':
    case '^':
    case '_':
    case '`':
    case '|':
    case '~':
      return true;
    default:
      return false;
  }
}

// Validate one media-type parameter: token "=" (token / quoted-string)
// with optional surrounding whitespace. Empty or malformed parameters fail.
static bool chillog_valid_ctype_param(const char *start, const char *end) {
  const char *p = chillog_skip_ows(start, end);
  const char *ns = p;
  while (p < end && chillog_is_tchar((unsigned char)*p))
    p++;
  if (p == ns)
    return false;
  p = chillog_skip_ows(p, end);
  if (p >= end || *p != '=')
    return false;
  p++;
  p = chillog_skip_ows(p, end);
  if (p >= end)
    return false;
  if (*p == '"') {
    p++;
    while (p < end && *p != '"') {
      if (*p == '\\') {
        p++;
        if (p >= end)
          return false;
        p++;
      } else if ((unsigned char)*p < 32 || (unsigned char)*p == 127) {
        return false;
      } else {
        p++;
      }
    }
    if (p >= end || *p != '"')
      return false;
    p++;
  } else {
    const char *vs = p;
    while (p < end && chillog_is_tchar((unsigned char)*p))
      p++;
    if (p == vs)
      return false;
  }
  return chillog_skip_ows(p, end) == end;
}

// Find the next parameter boundary: a ';' outside any quoted-string,
// honoring backslash escapes. Bounded by end; never reads past it. An
// unterminated quote simply yields end — the parameter validator then
// rejects the value as malformed.
static const char *chillog_next_ctype_param_end(const char *p,
                                                const char *end) {
  bool in_quotes = false;
  while (p < end) {
    char c = *p;
    if (in_quotes && c == '\\') {
      p++; // skip the backslash
      if (p < end)
        p++; // skip the escaped character
      continue;
    }
    if (c == '"') {
      in_quotes = !in_quotes;
    } else if (c == ';' && !in_quotes) {
      return p;
    }
    p++;
  }
  return end;
}

// True when the value parses as the exact case-insensitive media-type
// essence application/json with valid optional parameters — never a
// substring probe, so text/plain bearing an application/json note and
// application/json-malicious both fail.
static bool chillog_content_type_is_json(const char *ct) {
  if (!ct || !*ct)
    return false;
  const char *end = ct + strlen(ct);
  const char *semi = strchr(ct, ';');
  const char *es = chillog_skip_ows(ct, semi ? semi : end);
  const char *ee = chillog_rtrim_ows(es, semi ? semi : end);
  static const char json[] = "application/json";
  if ((size_t)(ee - es) != sizeof(json) - 1)
    return false;
  for (size_t i = 0; i < sizeof(json) - 1; i++)
    if (chillog_ascii_tolower((unsigned char)es[i]) != json[i])
      return false;
  for (const char *p = semi; p && p < end; ) {
    const char *ns = p + 1;
    const char *ne = chillog_next_ctype_param_end(ns, end);
    if (!chillog_valid_ctype_param(ns, ne))
      return false;
    p = (ne < end) ? ne : end;
  }
  return true;
}

static bool chillog_read_allowed(httpd_req_t *req) {
  return chillog_verified_host(req, NULL, 0);
}

static bool mutating_request_allowed(httpd_req_t *req) {
  // Layer 1: unknown/absent/malformed Host never mutates.
  char bare[CHILLOG_HOST_MAX];
  if (!chillog_verified_host(req, bare, sizeof(bare)))
    return false;
  // Layer 2: a present browser Origin must be the complete serving origin.
  if (!chillog_origin_allowed(req, bare))
    return false;
  // Layer 3: a present Content-Type must be exact application/json media.
  char ctype[CHILLOG_CTYPE_MAX];
  esp_err_t ct =
      httpd_req_get_hdr_value_str(req, "Content-Type", ctype, sizeof(ctype));
  if (ct == ESP_ERR_NOT_FOUND)
    return true; // non-browser client: no forged browser type possible
  if (ct != ESP_OK)
    return false; // truncated/unreadable type is unverifiable: refuse
  return chillog_content_type_is_json(ctype);
}

/* Strict boolean read for the display-unit write path: only an exact JSON
 * true/false literal for the key is accepted. Missing keys, strings,
 * numbers, null and trailing garbage all fail closed. */
static bool json_get_bool(const char *json, const char *key, bool *out) {
  if (!json || !key || !out) {
    return false;
  }
  char quoted[64];
  int n = snprintf(quoted, sizeof(quoted), "\"%s\"", key);
  if (n <= 0 || (size_t)n >= sizeof(quoted)) {
    return false;
  }
  const char *p = strstr(json, quoted);
  if (!p) {
    return false;
  }
  p += n;
  while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') {
    p++;
  }
  if (*p != ':') {
    return false;
  }
  p++;
  while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') {
    p++;
  }
  bool value;
  if (strncmp(p, "true", 4) == 0) {
    value = true;
    p += 4;
  } else if (strncmp(p, "false", 5) == 0) {
    value = false;
    p += 5;
  } else {
    return false;
  }
  while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') {
    p++;
  }
  if (*p != ',' && *p != '}' && *p != '\0') {
    return false;
  }
  *out = value;
  return true;
}

static bool json_get_uint(const char *json, const char *key, uint32_t *out) {
  if (!json || !key || !out)
    return false;
  char quoted[64];
  int n = snprintf(quoted, sizeof(quoted), "\"%s\"", key);
  if (n <= 0 || (size_t)n >= sizeof(quoted))
    return false;
  const char *q = strstr(json, quoted);
  if (!q)
    return false;
  q += n;
  while (*q == ' ' || *q == '\t' || *q == '\n' || *q == '\r')
    q++;
  if (*q != ':')
    return false;
  q++;
  while (*q == ' ' || *q == '\t' || *q == '\n' || *q == '\r')
    q++;
  if (*q < '0' || *q > '9')
    return false;
  unsigned long v = 0;
  const char *r = q;
  while (*r >= '0' && *r <= '9') {
    v = v * 10 + (unsigned long)(*r - '0');
    if (v > 0xFFFFFFFFUL)
      return false;
    r++;
  }
  while (*r == ' ' || *r == '\t' || *r == '\n' || *r == '\r')
    r++;
  if (*r != ',' && *r != '}' && *r != '\0')
    return false;
  *out = (uint32_t)v;
  return true;
}

static esp_err_t download_get_handler(httpd_req_t *req) {
  ESP_LOGI(TAG, "GET request: %s", req->uri);
  char filepath[600];
  // NOTE: "/" and "/web/*" are served from the application image by
  // web_asset_handler (registered first); only /logs/* and other paths
  // fall through to SPIFFS here.
  {
    if (strstr(req->uri, "..")) {
      httpd_resp_send_404(req);
      return ESP_FAIL;
    }
    if (strncmp(req->uri, "/logs/", 6) == 0) {
      // CSV reads expose recorded sessions: unknown authorities are
      // refused here, before any filename decoding or storage access.
      if (!chillog_read_allowed(req))
        return httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "Forbidden");
      char name[256];
      const char *encoded = req->uri + 6;
      size_t length = strcspn(encoded, "?"), out = 0;
      for (size_t i = 0; i < length; i++) {
        unsigned char c = (unsigned char)encoded[i];
        if (c == '%') {
          if (i + 2 >= length || chillog_json_hex(encoded[i+1]) < 0 ||
              chillog_json_hex(encoded[i+2]) < 0)
            return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid filename");
          c = (unsigned char)((chillog_json_hex(encoded[i+1]) << 4) |
                               chillog_json_hex(encoded[i+2]));
          i += 2;
        }
        if (c < 32 || c == '/' || c == '\\' || out + 1 >= sizeof(name))
          return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid filename");
        name[out++] = (char)c;
      }
      name[out] = '\0';
      if (!out || !strcmp(name, ".") || !strcmp(name, ".."))
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid filename");
      // List identities (bare = internal flash, "sd:" = SD card) resolve
      // through the shared abstraction; paths outside the Chillog
      // directories (including ".." smuggled past the raw-URI check) fail.
      if (chillog_store_resolve(name, filepath, sizeof(filepath)) != 0)
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid filename");
      httpd_resp_set_type(req, "text/csv; charset=utf-8");
      httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    } else {
      snprintf(filepath, sizeof(filepath), "%s%s", STORAGE_BASE_PATH, req->uri);
      if (strstr(req->uri, ".html") || strstr(req->uri, ".js")) {
        httpd_resp_set_hdr(req, "Cache-Control", "no-store");
      }
    }
  }

  bool is_sd = !strncmp(filepath, CHILLOG_STORE_SD_MOUNT,
                      strlen(CHILLOG_STORE_SD_MOUNT));
  bool held = false;
  if (is_sd) {
    if (!app_format_reader_enter()) {
      return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR,
                                 "SD busy");
    }
    held = true;
  }
  FILE *fd = fopen(filepath, "r");
  if (!fd) {
    ESP_LOGE(TAG, "Failed to open file: %s", filepath);
    if (held)
      app_format_reader_exit();
    httpd_resp_send_404(req);
    return ESP_FAIL;
  }

  char *chunk =
      heap_caps_malloc(SCRATCH_BUFSIZE, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!chunk) {
    fclose(fd);
    if (held)
      app_format_reader_exit();
    ESP_LOGE(TAG, "Failed to allocate memory for chunk in PSRAM!");
    return ESP_ERR_NO_MEM;
  }

  size_t chunksize;
  do {
    chunksize = fread(chunk, 1, SCRATCH_BUFSIZE, fd);
    if (chunksize > 0) {
      if (httpd_resp_send_chunk(req, chunk, chunksize) != ESP_OK) {
        fclose(fd);
        if (held)
          app_format_reader_exit();
        free(chunk);
        ESP_LOGE(TAG, "File sending failed!");
        return ESP_FAIL;
      }
    }
  } while (chunksize != 0);

  bool read_failed = ferror(fd) != 0;
  fclose(fd);
  if (held)
    app_format_reader_exit();
  free(chunk);
  if (read_failed) return ESP_FAIL;
  httpd_resp_send_chunk(req, NULL, 0);
  return ESP_OK;
}

static const httpd_uri_t file_download = {
    .uri = "/*", .method = HTTP_GET, .handler = download_get_handler};

static const httpd_uri_t api_list = {
    .uri = "/api/list", .method = HTTP_GET, .handler = api_list_logs_handler};
// WF28: the trailing "?*" keeps the cursor query string routable: an exact
// "/api/live" template would 404 "/api/live?gen=N" under the wildcard
// matcher (verified in esp_http_server/src/httpd_uri.c). A non-query
// suffix on the same stem carries no cursor, so the parser answers the
// full window; no sibling /api/live* route exists to collide with.
static const httpd_uri_t api_live = {
    .uri = "/api/live?*", .method = HTTP_GET, .handler = api_live_handler};
static const httpd_uri_t api_health = {
    .uri = "/api/health", .method = HTTP_GET, .handler = api_health_handler};
static const httpd_uri_t api_storage = {.uri = "/api/storage",
                                        .method = HTTP_GET,
                                        .handler = api_storage_handler};
static const httpd_uri_t api_format = {.uri = "/api/format",
                                       .method = HTTP_GET,
                                       .handler = api_format_status_handler};
static const httpd_uri_t api_format_request = {.uri = "/api/format/request",
                                               .method = HTTP_POST,
                                               .handler =
                                                   api_format_request_handler};
static const httpd_uri_t api_format_cancel = {.uri = "/api/format/cancel",
                                              .method = HTTP_POST,
                                              .handler =
                                                  api_format_cancel_handler};
static const httpd_uri_t api_format_confirm = {.uri = "/api/format/confirm",
                                               .method = HTTP_POST,
                                               .handler =
                                                   api_format_confirm_handler};
static const httpd_uri_t api_wifi_status = {.uri = "/api/wifi/status",
                                            .method = HTTP_GET,
                                            .handler = api_wifi_status_handler};
static const httpd_uri_t api_wifi_scan = {.uri = "/api/wifi/scan",
                                          .method = HTTP_GET,
                                          .handler = api_wifi_scan_handler};
static const httpd_uri_t api_wifi_connect = {.uri = "/api/wifi/connect",
                                             .method = HTTP_POST,
                                             .handler =
                                                 api_wifi_connect_handler};
static const httpd_uri_t api_wifi_disconnect = {
    .uri = "/api/wifi/disconnect",
    .method = HTTP_POST,
    .handler = api_wifi_disconnect_handler};
static const httpd_uri_t api_wifi_forget = {.uri = "/api/wifi/forget",
                                            .method = HTTP_POST,
                                            .handler = api_wifi_forget_handler};
static const httpd_uri_t api_set_time = {
    .uri = "/api/time", .method = HTTP_POST, .handler = api_set_time_handler};
// Read-only display setting: the recorded CSV unit is always Celsius;
// browsers convert for display when the device measures in Fahrenheit.
// The POST twin below writes the same display variable the TFT switch owns.
static const httpd_uri_t api_unit = {
    .uri = "/api/unit", .method = HTTP_GET, .handler = api_unit_handler};
static const httpd_uri_t api_unit_set = {
    .uri = "/api/unit", .method = HTTP_POST, .handler = api_unit_set_handler};
// Served from application flash: no SPIFFS/web-asset provisioning is needed.
static const httpd_uri_t clock_page = {
    .uri = "/clock", .method = HTTP_GET, .handler = clock_page_handler};

static esp_err_t api_wifi_status_handler(httpd_req_t *req) {
  if (!chillog_read_allowed(req))
    return httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "Forbidden");
  char ssid[33] = {0};
  char ip[16] = {0};
  app_wifi_get_sta_ssid(ssid, sizeof(ssid));
  app_wifi_get_sta_ip(ip, sizeof(ip));

  char quoted_ssid[6 * 32 + 3];
  if (!chillog_json_quote(quoted_ssid, sizeof(quoted_ssid), ssid))
    return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Invalid SSID");
  char json[512];
  snprintf(json, sizeof(json),
           "{\"ap_enabled\":%s,\"ap_ssid\":\"%s\",\"ap_ip\":\"%s\","
           "\"sta_configured\":%s,\"sta_connected\":%s,\"sta_status\":\"%s\","
           "\"sta_ssid\":%s,\"sta_ip\":\"%s\",\"rssi\":%d}",
           app_wifi_is_enabled() ? "true" : "false",
           app_wifi_get_ap_ssid(), app_wifi_get_ap_ip(),
           app_wifi_is_sta_configured() ? "true" : "false",
           app_wifi_is_sta_connected() ? "true" : "false",
           app_wifi_get_sta_status_str(), quoted_ssid, ip, app_wifi_get_rssi());

  httpd_resp_set_type(req, "application/json");
  httpd_resp_set_hdr(req, "Cache-Control", "no-store");
  return httpd_resp_send(req, json, HTTPD_RESP_USE_STRLEN);
}

static esp_err_t api_wifi_scan_handler(httpd_req_t *req) {
  if (!chillog_read_allowed(req))
    return httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "Forbidden");
  char json_buf[2048];
  if (strstr(req->uri, "start=1")) {
    app_wifi_request_scan();
  }
  app_wifi_get_scan_json(json_buf, sizeof(json_buf));
  httpd_resp_set_type(req, "application/json");
  httpd_resp_set_hdr(req, "Cache-Control", "no-store");
  return httpd_resp_send(req, json_buf, HTTPD_RESP_USE_STRLEN);
}

static esp_err_t api_wifi_connect_handler(httpd_req_t *req) {
  if (!mutating_request_allowed(req))
    return httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "Forbidden");
  // Accommodate escaped 32-byte SSIDs and 64-byte passwords, reserve NUL,
  // and collect the entire body rather than treating a TCP fragment as JSON.
  char buf[768];
  if (req->content_len <= 0 || req->content_len >= sizeof(buf))
    return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid Wi-Fi payload");
  size_t got = 0;
  while (got < req->content_len) {
    int ret = httpd_req_recv(req, buf + got, req->content_len - got);
    if (ret <= 0) return ESP_FAIL;
    got += (size_t)ret;
  }
  buf[got] = '\0';

  char ssid[33] = {0}, password[65] = {0};
  if (!json_get_string(buf, "ssid", ssid, sizeof(ssid)) || !ssid[0]) {
    httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Missing SSID");
    return ESP_OK;
  }
  // An omitted password remains valid for open networks. A present field
  // that cannot fit must be rejected, not silently replaced or truncated.
  if (chillog_json_object_field(buf, "password", password, sizeof(password)) < 0)
    return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid password field");

  ESP_LOGI(TAG, "WiFi Connect requested for SSID: %s", ssid);
  esp_err_t err = app_wifi_connect(ssid, password);
  memset(password, 0, sizeof(password));
  httpd_resp_set_type(req, "application/json");
  if (err != ESP_OK)
    return httpd_resp_send(req, "{\"success\":false,\"error\":\"connect_failed\"}",
                           HTTPD_RESP_USE_STRLEN);
  // The HTTP task must remain available to AP clients during STA retries.
  // Additive pending flag: the UI polls the existing status endpoint and
  // only announces Connected after the driver actually obtains an IP.
  httpd_resp_set_status(req, "202 Accepted");
  return httpd_resp_send(req, "{\"success\":true,\"pending\":true}", HTTPD_RESP_USE_STRLEN);
}

static esp_err_t api_wifi_disconnect_handler(httpd_req_t *req) {
  if (!mutating_request_allowed(req))
    return httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "Forbidden");
  app_wifi_disconnect();

  httpd_resp_set_type(req, "application/json");
  return httpd_resp_send(req, "{\"success\":true}", HTTPD_RESP_USE_STRLEN);
}

static esp_err_t api_wifi_forget_handler(httpd_req_t *req) {
  if (!mutating_request_allowed(req))
    return httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "Forbidden");
  app_wifi_forget();

  httpd_resp_set_type(req, "application/json");
  return httpd_resp_send(req, "{\"success\":true}", HTTPD_RESP_USE_STRLEN);
}

/* Emit one quoted list identity into the streamed JSON array. */
static esp_err_t api_list_emit(httpd_req_t *req, char *chunk, size_t *used,
                               bool *first, const char *identity, DIR **open_dirs,
                               size_t ndirs) {
  char quoted[6 * 128 + 4];
  size_t prefix = *first ? 0 : 1;
  if (prefix)
    quoted[0] = ',';
  if (!chillog_json_quote(quoted + prefix, sizeof(quoted) - prefix, identity)) {
    for (size_t i = 0; i < ndirs; i++)
      if (open_dirs[i])
        closedir(open_dirs[i]);
    return ESP_FAIL;
  }
  size_t len = strlen(quoted);
  if (*used + len > 512 && *used) {
    if (httpd_resp_send_chunk(req, chunk, *used) != ESP_OK) {
      for (size_t i = 0; i < ndirs; i++)
        if (open_dirs[i])
          closedir(open_dirs[i]);
      return ESP_FAIL;
    }
    *used = 0;
  }
  if (len > 512) {
    if (httpd_resp_send_chunk(req, quoted, len) != ESP_OK) {
      for (size_t i = 0; i < ndirs; i++)
        if (open_dirs[i])
          closedir(open_dirs[i]);
      return ESP_FAIL;
    }
  } else {
    memcpy(chunk + *used, quoted, len);
    *used += len;
  }
  *first = false;
  return ESP_OK;
}

static esp_err_t api_list_logs_handler(httpd_req_t *req) {
  if (!chillog_read_allowed(req))
    return httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "Forbidden");
  /* Both Chillog stores stream one JSON string array. Internal entries are
   * bare ("name.csv", backward compatible); SD entries are qualified
   * ("sd:name.csv") so identical basenames cannot collide. Unrelated SD
   * card contents are never listed. */
  /* SD directory scan holds a format-drain lease across the whole open
   * handle lifetime (opendir through closedir, including the interleaved
   * chunked sends): a format confirmed mid-scan waits or times out instead
   * of unmounting beneath the listing. */
  bool sd_list_held = false;
  DIR *dirs[2] = {opendir(CHILLOG_STORE_INTERNAL_DIR), NULL};
  /* A BUSY transition racing the pre-check loses the lease below, and
   * the SD side is then skipped truthfully. */
  if (app_storage_sd_ready() && !app_format_is_busy()) {
    if (app_format_reader_enter())
      sd_list_held = true;
  }
  if (sd_list_held)
    dirs[1] = opendir(CHILLOG_STORE_SD_DIR);
  if (!dirs[0] && !dirs[1]) {
    if (sd_list_held)
      app_format_reader_exit();
    return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR,
                              "Recording list unavailable");
  }
  // Stream a valid JSON array: a large inventory must not walk beyond a
  // fixed 1024-byte stack buffer or silently truncate the recording list.
  httpd_resp_set_type(req, "application/json");
  httpd_resp_set_hdr(req, "Cache-Control", "no-store");
  char chunk[512];
  size_t used = 1;
  chunk[0] = '[';
  bool first = true;
  for (int d = 0; d < 2; d++) {
    struct dirent *entry;
    while (dirs[d] && (entry = readdir(dirs[d])) != NULL) {
      if (!strstr(entry->d_name, ".csv"))
        continue;
      char identity[128];
      if (d == 1) {
        if (chillog_store_format(identity, sizeof(identity),
                                 CHILLOG_STORE_SD, entry->d_name) != 0)
          continue;
      } else {
        // Internal names respect the SPIFFS object budget; longer ones
        // cannot exist on the partition — skip defensively, never truncate
        // into a colliding identity.
        if (strlen(entry->d_name) + 1 > sizeof(identity))
          continue;
        memcpy(identity, entry->d_name, strlen(entry->d_name) + 1);
      }
      if (api_list_emit(req, chunk, &used, &first, identity, dirs, 2) != ESP_OK) {
        if (sd_list_held)
          app_format_reader_exit();
        return ESP_FAIL;
      }
    }
    if (dirs[d])
      closedir(dirs[d]);
    dirs[d] = NULL;
  }
  if (sd_list_held)
    app_format_reader_exit();
  if (used == sizeof(chunk)) {
    if (httpd_resp_send_chunk(req, chunk, used) != ESP_OK) return ESP_FAIL;
    used = 0;
  }
  chunk[used++] = ']';
  if (httpd_resp_send_chunk(req, chunk, used) != ESP_OK) return ESP_FAIL;
  return httpd_resp_send_chunk(req, NULL, 0);
}

/* WF28 browser LIVE follow: GET /api/live?gen=N&since=M.
 *
 * Contract: gen/since pair the HTTP cursor with the feed session. Both
 * params are optional (default 0); unknown keys are ignored, malformed
 * known values are a 400. The response carries the coherent session meta
 * (identity/start/end/complete + the recording's captured limits) and the
 * seq range of the returned window; `reset` tells the browser to replace
 * its buffer instead of appending (generation change, unknown future, or
 * the cursor rolled out of the 500-point window). A never-started feed
 * answers active:false with an empty window (no allocation, no scan).
 * Numbers that are not finite serialize as JSON null; every device string
 * is quoted; the growing CSV is never re-downloaded or reparsed and no
 * storage scan runs here. Chunked send, Cache-Control: no-store, same
 * Host gate as the other read APIs. Locks are never held across sends:
 * the handler works from one heap snapshot (PSRAM, freed on every path).
 */
static bool live_parse_u32(const char *s, size_t n, uint32_t *out) {
  if (!s || !out || n == 0 || n > 10)
    return false;
  uint64_t v = 0;
  for (size_t i = 0; i < n; i++) {
    if (s[i] < '0' || s[i] > '9')
      return false;
    v = v * 10u + (uint64_t)(s[i] - '0');
    if (v > 4294967295ULL)
      return false;
  }
  *out = (uint32_t)v;
  return true;
}

static bool live_parse_cursor(const char *uri, uint32_t *gen, uint32_t *since) {
  *gen = 0;
  *since = 0;
  if (!uri)
    return false;
  const char *q = strchr(uri, '?');
  if (!q)
    return true;
  q++;
  if (*q == '\0')
    return true;
  bool have_gen = false, have_since = false;
  while (*q) {
    const char *amp = strchr(q, '&');
    size_t seg = amp ? (size_t)(amp - q) : strlen(q);
    const char *eq = memchr(q, '=', seg);
    size_t key_n = eq ? (size_t)(eq - q) : seg;
    if (key_n == 3 && !memcmp(q, "gen", 3)) {
      uint32_t v;
      if (!eq || !live_parse_u32(eq + 1, seg - key_n - 1, &v) || have_gen)
        return false;
      *gen = v;
      have_gen = true;
    } else if (key_n == 5 && !memcmp(q, "since", 5)) {
      uint32_t v;
      if (!eq || !live_parse_u32(eq + 1, seg - key_n - 1, &v) || have_since)
        return false;
      *since = v;
      have_since = true;
    }
    // Unknown keys are ignored (forward-compatible); unknown segments
    // without '=' are skipped the same way.
    if (!amp)
      break;
    q = amp + 1;
  }
  return true;
}

// Chunked-send append: flush a full 512-byte staging buffer first; a
// single piece larger than the buffer bypasses it, like api_list_emit.
static esp_err_t live_emit(httpd_req_t *req, char *chunk, size_t *used,
                           const char *s, size_t len) {
  if (*used + len > 512 && *used) {
    if (httpd_resp_send_chunk(req, chunk, *used) != ESP_OK)
      return ESP_FAIL;
    *used = 0;
  }
  if (len > 512) {
    if (httpd_resp_send_chunk(req, s, len) != ESP_OK)
      return ESP_FAIL;
  } else {
    memcpy(chunk + *used, s, len);
    *used += len;
  }
  return ESP_OK;
}

static esp_err_t live_emit_cstr(httpd_req_t *req, char *chunk, size_t *used,
                                const char *s) {
  return live_emit(req, chunk, used, s, strlen(s));
}

static esp_err_t api_live_handler(httpd_req_t *req) {
  if (!chillog_read_allowed(req))
    return httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "Forbidden");
  uint32_t req_gen = 0, req_since = 0;
  if (!live_parse_cursor(req->uri, &req_gen, &req_since))
    return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Bad live cursor");
  httpd_resp_set_type(req, "application/json");
  httpd_resp_set_hdr(req, "Cache-Control", "no-store");
  char chunk[512];
  size_t used = 0;
  // One coherent snapshot under the feed mutex; everything below streams
  // from it, so a concurrent Start/Stop/append can never mix sessions or
  // tear a point mid-response. PSRAM heap: the 500-point window (~25 KB)
  // must not live on the httpd task stack. Heap exhaustion answers 500
  // (same precedent as the list handler); the browser backs off and
  // retries on any failure status.
  live_feed_window_t *snap = heap_caps_malloc(sizeof(*snap),
                                              MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!snap)
    return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR,
                               "Live snapshot unavailable");
  // Zeroed baseline: a never-started or unsynchronized feed answers the
  // empty inactive window (no garbage strings, no invalid bools).
  memset(snap, 0, sizeof(*snap));
  bool have = live_feed_window_copy(snap, true);
  // Cursor range against the snapshot (never against live state): points
  // with seq in (since, seq_end]; reset replaces instead of appending.
  bool reset = !have || req_gen != snap->generation ||
               req_since > snap->seq_end || req_since < snap->seq_start;
  uint32_t lo = reset ? snap->seq_start
                      : (req_since > snap->seq_start ? req_since : snap->seq_start);
  char num[32];
  char quoted[6 * 128 + 4];
  if (live_emit_cstr(req, chunk, &used, "{\"active\":") != ESP_OK ||
      live_emit_cstr(req, chunk, &used,
                     snap->active ? "true" : "false") != ESP_OK ||
      live_emit_cstr(req, chunk, &used, ",\"generation\":") != ESP_OK)
    goto live_fail;
  snprintf(num, sizeof(num), "%u", (unsigned)(have ? snap->generation : 0));
  if (live_emit_cstr(req, chunk, &used, num) != ESP_OK)
    goto live_fail;
  if (!chillog_json_quote(quoted, sizeof(quoted), snap->identity) ||
      live_emit_cstr(req, chunk, &used, ",\"identity\":") != ESP_OK ||
      live_emit(req, chunk, &used, quoted, strlen(quoted)) != ESP_OK)
    goto live_fail;
  if (!chillog_json_quote(quoted, sizeof(quoted), snap->start) ||
      live_emit_cstr(req, chunk, &used, ",\"start\":") != ESP_OK ||
      live_emit(req, chunk, &used, quoted, strlen(quoted)) != ESP_OK)
    goto live_fail;
  if (!chillog_json_quote(quoted, sizeof(quoted), snap->end) ||
      live_emit_cstr(req, chunk, &used, ",\"end\":") != ESP_OK ||
      live_emit(req, chunk, &used, quoted, strlen(quoted)) != ESP_OK)
    goto live_fail;
  if (live_emit_cstr(req, chunk, &used, ",\"complete\":") != ESP_OK ||
      live_emit_cstr(req, chunk, &used,
                     snap->complete ? "true" : "false") != ESP_OK ||
      live_emit_cstr(req, chunk, &used, ",\"temp_en\":") != ESP_OK ||
      live_emit_cstr(req, chunk, &used,
                     snap->temp_en ? "true" : "false") != ESP_OK)
    goto live_fail;
  if (live_emit_cstr(req, chunk, &used, ",\"temp_upper\":") != ESP_OK)
    goto live_fail;
  if (!snap->temp_en || !isfinite(snap->temp_upper)) {
    if (live_emit_cstr(req, chunk, &used, "null") != ESP_OK)
      goto live_fail;
  } else {
    snprintf(num, sizeof(num), "%.9g", (double)snap->temp_upper);
    if (live_emit_cstr(req, chunk, &used, num) != ESP_OK)
      goto live_fail;
  }
  if (live_emit_cstr(req, chunk, &used, ",\"temp_lower\":") != ESP_OK)
    goto live_fail;
  if (!snap->temp_en || !isfinite(snap->temp_lower)) {
    if (live_emit_cstr(req, chunk, &used, "null") != ESP_OK)
      goto live_fail;
  } else {
    snprintf(num, sizeof(num), "%.9g", (double)snap->temp_lower);
    if (live_emit_cstr(req, chunk, &used, num) != ESP_OK)
      goto live_fail;
  }
  if (live_emit_cstr(req, chunk, &used, ",\"humid_en\":") != ESP_OK ||
      live_emit_cstr(req, chunk, &used,
                     snap->humid_en ? "true" : "false") != ESP_OK ||
      live_emit_cstr(req, chunk, &used, ",\"humid_upper\":") != ESP_OK)
    goto live_fail;
  if (!snap->humid_en || !isfinite(snap->humid_upper)) {
    if (live_emit_cstr(req, chunk, &used, "null") != ESP_OK)
      goto live_fail;
  } else {
    snprintf(num, sizeof(num), "%.9g", (double)snap->humid_upper);
    if (live_emit_cstr(req, chunk, &used, num) != ESP_OK)
      goto live_fail;
  }
  if (live_emit_cstr(req, chunk, &used, ",\"humid_lower\":") != ESP_OK)
    goto live_fail;
  if (!snap->humid_en || !isfinite(snap->humid_lower)) {
    if (live_emit_cstr(req, chunk, &used, "null") != ESP_OK)
      goto live_fail;
  } else {
    snprintf(num, sizeof(num), "%.9g", (double)snap->humid_lower);
    if (live_emit_cstr(req, chunk, &used, num) != ESP_OK)
      goto live_fail;
  }
  snprintf(num, sizeof(num), ",\"seq_start\":%u", (unsigned)snap->seq_start);
  if (live_emit_cstr(req, chunk, &used, num) != ESP_OK)
    goto live_fail;
  snprintf(num, sizeof(num), ",\"seq_end\":%u", (unsigned)snap->seq_end);
  if (live_emit_cstr(req, chunk, &used, num) != ESP_OK)
    goto live_fail;
  if (live_emit_cstr(req, chunk, &used, ",\"reset\":") != ESP_OK ||
      live_emit_cstr(req, chunk, &used,
                     reset ? "true" : "false") != ESP_OK ||
      live_emit_cstr(req, chunk, &used, ",\"points\":[") != ESP_OK)
    goto live_fail;
  bool first = true;
  for (uint32_t s = lo; s < snap->seq_end; s++) {
    uint32_t idx = s - snap->seq_start;
    if ((int)idx >= snap->point_count)
      break;  // defensive: seq range and count came from one snapshot
    const live_feed_point_t *p = &snap->points[idx];
    if (!chillog_json_quote(quoted, sizeof(quoted), p->timestamp))
      goto live_fail;
    if (live_emit_cstr(req, chunk, &used, first ? "{\"seq\":" : ",{\"seq\":") != ESP_OK)
      goto live_fail;
    first = false;
    // Absolute seq of points[idx] is seq_start + idx + 1: the loop emits
    // exactly the samples with seq in (since, seq_end].
    snprintf(num, sizeof(num), "%u", (unsigned)(s + 1));
    if (live_emit_cstr(req, chunk, &used, num) != ESP_OK ||
        live_emit_cstr(req, chunk, &used, ",\"t\":") != ESP_OK ||
        live_emit(req, chunk, &used, quoted, strlen(quoted)) != ESP_OK ||
        live_emit_cstr(req, chunk, &used, ",\"temp\":") != ESP_OK)
      goto live_fail;
    if (!isfinite(p->temperature)) {
      if (live_emit_cstr(req, chunk, &used, "null") != ESP_OK)
        goto live_fail;
    } else {
      snprintf(num, sizeof(num), "%.2f", (double)p->temperature);
      if (live_emit_cstr(req, chunk, &used, num) != ESP_OK)
        goto live_fail;
    }
    if (live_emit_cstr(req, chunk, &used, ",\"hum\":") != ESP_OK)
      goto live_fail;
    if (!isfinite(p->humidity)) {
      if (live_emit_cstr(req, chunk, &used, "null") != ESP_OK)
        goto live_fail;
    } else {
      snprintf(num, sizeof(num), "%.2f", (double)p->humidity);
      if (live_emit_cstr(req, chunk, &used, num) != ESP_OK)
        goto live_fail;
    }
    if (live_emit_cstr(req, chunk, &used, ",\"ta\":") != ESP_OK ||
        live_emit_cstr(req, chunk, &used,
                       p->temp_alert ? "true" : "false") != ESP_OK ||
        live_emit_cstr(req, chunk, &used, ",\"hb\":") != ESP_OK ||
        live_emit_cstr(req, chunk, &used,
                       p->humid_alert ? "true" : "false") != ESP_OK ||
        live_emit_cstr(req, chunk, &used, "}") != ESP_OK)
      goto live_fail;
  }
  heap_caps_free(snap);
  if (live_emit_cstr(req, chunk, &used, "]}") != ESP_OK)
    return ESP_FAIL;
  if (httpd_resp_send_chunk(req, chunk, used) != ESP_OK)
    return ESP_FAIL;
  return httpd_resp_send_chunk(req, NULL, 0);
live_fail:
  heap_caps_free(snap);
  return ESP_FAIL;
}

static esp_err_t api_unit_handler(httpd_req_t *req) {
  if (!chillog_read_allowed(req))
    return httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "Forbidden");
  const char *body = get_var_temperature_unit_measurement_is_celsius()
      ? "{\"temp_unit_celsius\":true}" : "{\"temp_unit_celsius\":false}";
  httpd_resp_set_type(req, "application/json");
  httpd_resp_set_hdr(req, "Cache-Control", "no-store");
  return httpd_resp_send(req, body, HTTPD_RESP_USE_STRLEN);
}

/* Display-unit write path shared by the website Settings toggle. The HTTP
 * task only writes the existing EEZ display variable (a plain bool); the
 * LVGL tick syncs the TFT switch from that variable and the chart, lock
 * and legend paths re-read its getter on every render, so no LVGL calls
 * happen off the LVGL thread. RAM-scoped like the TFT switch itself: the
 * device resets to Celsius on reboot (existing persistence policy). */
static esp_err_t api_unit_set_handler(httpd_req_t *req) {
  if (!mutating_request_allowed(req))
    return httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "Forbidden");
  char buf[64];
  if (req->content_len <= 0 || req->content_len >= (int)sizeof(buf)) {
    httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid unit payload");
    return ESP_OK;
  }
  size_t got = 0;
  while (got < (size_t)req->content_len) {
    int ret = httpd_req_recv(req, buf + got, req->content_len - (int)got);
    if (ret <= 0) return ESP_FAIL;
    got += (size_t)ret;
  }
  buf[got] = '\0';
  bool celsius;
  if (!json_get_bool(buf, "temp_unit_celsius", &celsius)) {
    httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid unit payload");
    return ESP_OK;
  }
  set_var_temperature_unit_measurement_is_celsius(celsius);
  ESP_LOGI(TAG, "Display unit set from browser: %s", celsius ? "C" : "F");
  const char *body = celsius ? "{\"temp_unit_celsius\":true}"
                             : "{\"temp_unit_celsius\":false}";
  httpd_resp_set_type(req, "application/json");
  httpd_resp_set_hdr(req, "Cache-Control", "no-store");
  return httpd_resp_send(req, body, HTTPD_RESP_USE_STRLEN);
}

static esp_err_t api_storage_handler(httpd_req_t *req) {
  if (!chillog_read_allowed(req))
    return httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "Forbidden");
  /* Cached snapshot only: no mount, scan or capacity query here. */
  chillog_storage_snapshot_t snap;
  if (!app_storage_status_copy(&snap)) {
    return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR,
                               "Storage status busy");
  }
  char fsq[24] = "";
  if (snap.fs_name[0]) {
    /* JSON-safe: FS names are fixed ASCII (FAT32/exFAT). */
    snprintf(fsq, sizeof(fsq), "%s", snap.fs_name);
  }
  const char *dest =
      (snap.dest_store == CHILLOG_STORE_SD) ? "sd"
      : (snap.dest_store == CHILLOG_STORE_INTERNAL) ? "internal"
                                                   : "none";
  char json[512];
  int n = snprintf(json, sizeof(json),
                   "{\"sd_state\":\"%s\",\"fs\":\"%s\","
                   "\"sd_valid\":%s,\"sd_total\":%llu,\"sd_used\":%llu,"
                   "\"sd_free\":%llu,\"sd_pct\":%d,"
                   "\"int_valid\":%s,\"int_total\":%llu,\"int_used\":%llu,"
                   "\"int_free\":%llu,\"int_pct\":%d,\"dest\":\"%s\","
                   "\"generation\":%lu}",
                   chillog_sd_state_str(snap.sd_state), fsq,
                   snap.sd_valid ? "true" : "false",
                   (unsigned long long)snap.sd_total,
                   (unsigned long long)snap.sd_used,
                   (unsigned long long)snap.sd_free, snap.sd_pct,
                   snap.int_valid ? "true" : "false",
                   (unsigned long long)snap.int_total,
                   (unsigned long long)snap.int_used,
                   (unsigned long long)snap.int_free, snap.int_pct, dest,
                   (unsigned long)snap.generation);
  if (n <= 0 || (size_t)n >= sizeof(json))
    return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR,
                               "Storage status encoding failed");
  httpd_resp_set_type(req, "application/json");
  httpd_resp_set_hdr(req, "Cache-Control", "no-store");
  return httpd_resp_send(req, json, HTTPD_RESP_USE_STRLEN);
}

static esp_err_t api_format_status_handler(httpd_req_t *req) {
  if (!chillog_read_allowed(req))
    return httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "Forbidden");
  /* Read-only: never arms, confirms or formats. */
  chillog_format_state_t st = app_format_state();
  char msg[160];
  uint32_t gen = 0;
  app_format_status(msg, sizeof(msg), &gen);
  const char *state =
      (st == CHILLOG_FORMAT_ARMED) ? "armed"
      : (st == CHILLOG_FORMAT_BUSY) ? "busy"
      : (st == CHILLOG_FORMAT_DONE) ? "done"
      : (st == CHILLOG_FORMAT_ERROR) ? "error"
                                     : "idle";
  char quoted[6 * 160 + 4];
  if (!chillog_json_quote(quoted, sizeof(quoted), msg))
    return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR,
                               "Format status encoding failed");
  char json[512];
  int n = snprintf(json, sizeof(json),
                   "{\"state\":\"%s\",\"status\":%s,\"generation\":%lu,\"confirm\":\"%s\"}",
                   state, quoted, (unsigned long)gen,
                   CHILLOG_FORMAT_CONFIRM_TEXT);
  if (n <= 0 || (size_t)n >= sizeof(json))
    return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR,
                               "Format status encoding failed");
  httpd_resp_set_type(req, "application/json");
  httpd_resp_set_hdr(req, "Cache-Control", "no-store");
  return httpd_resp_send(req, json, HTTPD_RESP_USE_STRLEN);
}

static esp_err_t api_format_request_handler(httpd_req_t *req) {
  if (!mutating_request_allowed(req))
    return httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "Forbidden");
  /* Deliberate POST only; draining the body keeps keep-alive framing exact. */
  char discard[64];
  size_t left = (req->content_len > 0) ? (size_t)req->content_len : 0;
  while (left > 0) {
    int r = httpd_req_recv(req, discard, left > sizeof(discard) ? sizeof(discard) : left);
    if (r <= 0)
      return ESP_FAIL;
    left -= (size_t)r;
  }
  uint32_t token = 0, gen = 0;
  if (!app_format_request(&token, &gen)) {
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_send(req, "{\"ok\":false,\"error\":\"refused\"}",
                           HTTPD_RESP_USE_STRLEN);
  }
  char json[512];
  int n = snprintf(json, sizeof(json),
                   "{\"ok\":true,\"token\":%lu,\"generation\":%lu,\"confirm\":\"%s\"}",
                   (unsigned long)token, (unsigned long)gen,
                   CHILLOG_FORMAT_CONFIRM_TEXT);
  if (n <= 0 || (size_t)n >= sizeof(json))
    return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR,
                               "Format request encoding failed");
  httpd_resp_set_type(req, "application/json");
  httpd_resp_set_hdr(req, "Cache-Control", "no-store");
  return httpd_resp_send(req, json, HTTPD_RESP_USE_STRLEN);
}

static esp_err_t api_format_cancel_handler(httpd_req_t *req) {
  if (!mutating_request_allowed(req))
    return httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "Forbidden");
  char discard[64];
  size_t left = (req->content_len > 0) ? (size_t)req->content_len : 0;
  while (left > 0) {
    int r = httpd_req_recv(req, discard, left > sizeof(discard) ? sizeof(discard) : left);
    if (r <= 0)
      return ESP_FAIL;
    left -= (size_t)r;
  }
  app_format_cancel();
  httpd_resp_set_type(req, "application/json");
  httpd_resp_set_hdr(req, "Cache-Control", "no-store");
  return httpd_resp_send(req, "{\"ok\":true}", HTTPD_RESP_USE_STRLEN);
}

static esp_err_t api_format_confirm_handler(httpd_req_t *req) {
  if (!mutating_request_allowed(req))
    return httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "Forbidden");
  /* A replayed confirmation without a fresh arm is rejected (token + gen). */
  char buf[96];
  if (req->content_len <= 0 || req->content_len >= (int)sizeof(buf))
    return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid format payload");
  size_t got = 0;
  while (got < (size_t)req->content_len) {
    int r = httpd_req_recv(req, buf + got, req->content_len - (int)got);
    if (r <= 0)
      return ESP_FAIL;
    got += (size_t)r;
  }
  buf[got] = '\0';
  uint32_t token = 0, gen = 0;
  if (!json_get_uint(buf, "token", &token) ||
      !json_get_uint(buf, "generation", &gen)) {
    return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid format payload");
  }
  if (!app_format_confirm(token, gen)) {
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_send(req, "{\"ok\":false,\"error\":\"refused\"}",
                           HTTPD_RESP_USE_STRLEN);
  }
  httpd_resp_set_type(req, "application/json");
  httpd_resp_set_hdr(req, "Cache-Control", "no-store");
  return httpd_resp_send(req, "{\"ok\":true,\"pending\":true}",
                         HTTPD_RESP_USE_STRLEN);
}

static esp_err_t api_health_handler(httpd_req_t *req) {
  if (!chillog_read_allowed(req))
    return httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "Forbidden");
  // Battery (optional MAX17048): explicit validity alongside the values;
  // unavailable gauge reports nulls, never a fabricated 0 / 0 %.
  max17048_battery_t batt;
  bool batt_valid = max17048_get_battery(&batt) && batt.valid;
  char batt_pct[16] = "null";
  char batt_v[16] = "null";
  if (batt_valid) {
    int32_t pct = (int32_t)(batt.soc_pct + 0.5f);
    if (pct < 0)
      pct = 0;
    if (pct > 100)
      pct = 100;
    snprintf(batt_pct, sizeof(batt_pct), "%d", (int)pct);
    snprintf(batt_v, sizeof(batt_v), "%.3f", (double)batt.voltage_v);
  }
  char json[256];
  snprintf(json, sizeof(json),
           "{\"ok\":true,\"uptime_ms\":%lld,\"wifi_on\":%s,"
           "\"battery_valid\":%s,\"battery_pct\":%s,\"battery_v\":%s}",
           (long long)(esp_timer_get_time() / 1000),
           app_wifi_is_enabled() ? "true" : "false",
           batt_valid ? "true" : "false", batt_pct, batt_v);
  httpd_resp_set_type(req, "application/json");
  httpd_resp_set_hdr(req, "Cache-Control", "no-store");
  return httpd_resp_send(req, json, HTTPD_RESP_USE_STRLEN);
}

static esp_err_t api_set_time_handler(httpd_req_t *req) {
  if (!mutating_request_allowed(req))
    return httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "Forbidden");
  char buf[128];
  if (req->content_len <= 0 || req->content_len >= sizeof(buf)) {
    httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid time payload");
    return ESP_OK;
  }
  size_t got = 0;
  while (got < req->content_len) {
    int ret = httpd_req_recv(req, buf + got, req->content_len - got);
    if (ret <= 0) return ESP_FAIL;
    got += (size_t)ret;
  }
  buf[got] = '\0';

  char epoch_str[32] = {0};
  if (json_get_string(buf, "epoch", epoch_str, sizeof(epoch_str))) {
    char *end;
    errno = 0;
    long long epoch = strtoll(epoch_str, &end, 10);
    // Keep the existing string-epoch JSON API. Reject malformed/unsynced
    // dates; no fabricated default date is installed on an offline device.
    if (!epoch_str[0] || *end || errno || epoch < 978307200LL ||
        epoch >= 4102444800LL) {
      httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid epoch");
      return ESP_OK;
    }
    time_t now = (time_t)epoch;
    struct timeval tv = {.tv_sec = now, .tv_usec = 0};
    if (settimeofday(&tv, NULL) != 0) {
      httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Clock update failed");
      return ESP_OK;
    }
    // Same project timezone as the STA/SNTP path (single definition shared
    // with boot RTC sync), also for AP-only sync.
    pcf8563_init_timezone();
    ESP_LOGI(TAG, "System time set from browser: %lld", (long long)now);

    // Also update hardware RTC
    struct tm timeinfo;
    localtime_r(&now, &timeinfo);
    pcf8563_set_time(&timeinfo);

    httpd_resp_set_type(req, "application/json");
    return httpd_resp_send(req, "{\"success\":true}", HTTPD_RESP_USE_STRLEN);
  }

  httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Missing epoch");
  return ESP_OK;
}

static esp_err_t clock_page_handler(httpd_req_t *req);
// WF06 embedded Precision website (EMBED_FILES in main/CMakeLists.txt).
// Application flash updates these bytes; stale SPIFFS or browser copies can
// never shadow them because the embedded routes register before the
// SPIFFS catch-all below.
extern const uint8_t _binary_clock_html_start[];
extern const uint8_t _binary_clock_html_end[];

static esp_err_t clock_page_handler(httpd_req_t *req) {
  httpd_resp_set_type(req, "text/html; charset=utf-8");
  httpd_resp_set_hdr(req, "Cache-Control", "no-store");
  return httpd_resp_send(req, (const char *)_binary_clock_html_start,
                         (ssize_t)(_binary_clock_html_end -
                                   _binary_clock_html_start));
}

struct web_asset {
  const char *uri;
  const char *mime;
  const uint8_t *start;
  const uint8_t *end;
};

extern const uint8_t _binary_index_html_start[];
extern const uint8_t _binary_index_html_end[];
extern const uint8_t _binary_settings_html_start[];
extern const uint8_t _binary_settings_html_end[];
extern const uint8_t _binary_app_css_start[];
extern const uint8_t _binary_app_css_end[];
extern const uint8_t _binary_app_js_start[];
extern const uint8_t _binary_app_js_end[];
extern const uint8_t _binary_chart_js_start[];
extern const uint8_t _binary_chart_js_end[];

static const struct web_asset s_web_assets[] = {
    {"/", "text/html; charset=utf-8", _binary_index_html_start,
     _binary_index_html_end},
    {"/web/index.html", "text/html; charset=utf-8", _binary_index_html_start,
     _binary_index_html_end},
    {"/web/wifi.html", "text/html; charset=utf-8", _binary_settings_html_start,
     _binary_settings_html_end},
    {"/web/settings.html", "text/html; charset=utf-8",
     _binary_settings_html_start, _binary_settings_html_end},
    {"/web/app.css", "text/css; charset=utf-8", _binary_app_css_start,
     _binary_app_css_end},
    {"/web/app.js", "application/javascript; charset=utf-8",
     _binary_app_js_start, _binary_app_js_end},
    {"/web/chart.js", "application/javascript; charset=utf-8",
     _binary_chart_js_start, _binary_chart_js_end},
};

static esp_err_t web_asset_handler(httpd_req_t *req) {
  size_t path_len = strcspn(req->uri, "?");
  for (unsigned i = 0; i < sizeof(s_web_assets) / sizeof(s_web_assets[0]);
       i++) {
    const struct web_asset *a = &s_web_assets[i];
    if (strlen(a->uri) == path_len &&
        strncmp(req->uri, a->uri, path_len) == 0) {
      httpd_resp_set_type(req, a->mime);
      // Never serve a stale copy: pages and libraries are versioned with
      // the application image, not cached by the phone browser.
      httpd_resp_set_hdr(req, "Cache-Control", "no-store");
      return httpd_resp_send(req, (const char *)a->start,
                             (ssize_t)(a->end - a->start));
    }
  }
  httpd_resp_send_404(req);
  return ESP_FAIL;
}

static const httpd_uri_t web_root = {
    .uri = "/", .method = HTTP_GET, .handler = web_asset_handler};
static const httpd_uri_t web_files = {
    .uri = "/web/*", .method = HTTP_GET, .handler = web_asset_handler};

httpd_handle_t start_webserver(void) {
  if (server) return server;
  httpd_config_t config = HTTPD_DEFAULT_CONFIG();
  config.stack_size = 6144; // 6KB is enough since chunk is in PSRAM
  config.uri_match_fn = httpd_uri_match_wildcard;
  config.lru_purge_enable = true;
  // 21 slots: storage + 4 format endpoints + 11 API/clock/health + live +
  // 2 website + catch-all, with headroom for future API routes. Embedded
  // website routes register before the SPIFFS catch-all so app bytes always
  // win over stale storage copies.
  config.max_uri_handlers = 21;

  ESP_LOGI(TAG, "Starting HTTP (internal free=%lu largest=%lu)",
           (unsigned long)esp_get_free_internal_heap_size(),
           (unsigned long)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));

  esp_err_t err = httpd_start(&server, &config);
  if (err == ESP_OK) {
    // Configured asset inventory; an actual HTTP fetch is still required
    // to prove that these bytes reached a client.
    for (unsigned i = 0; i < sizeof(s_web_assets) / sizeof(s_web_assets[0]);
         i++) {
      const struct web_asset *a = &s_web_assets[i];
      ESP_LOGI(TAG, "web asset: %s (%s, %u bytes)", a->uri, a->mime,
               (unsigned)(a->end - a->start));
    }
    static const httpd_uri_t *const routes[] = {
      &api_health, &api_list, &api_live, &api_wifi_status, &api_wifi_scan,
      &api_wifi_connect, &api_wifi_disconnect, &api_wifi_forget,
      &api_set_time, &api_unit, &api_unit_set, &api_storage, &api_format,
      &api_format_request, &api_format_cancel, &api_format_confirm,
      &clock_page, &web_root, &web_files, &file_download
    };
    for (unsigned i = 0; i < sizeof(routes) / sizeof(routes[0]); i++) {
      err = httpd_register_uri_handler(server, routes[i]);
      if (err != ESP_OK) {
        ESP_LOGE(TAG, "Route %s failed: %s; rolling back HTTP startup",
                 routes[i]->uri, esp_err_to_name(err));
        httpd_stop(server);
        server = NULL;
        return NULL;
      }
    }
    return server;
  }

  ESP_LOGE(TAG, "httpd_start failed: 0x%x (%s)", err, esp_err_to_name(err));
  return NULL;
}

void stop_webserver(void) {
  if (server) {
    httpd_stop(server);
    server = NULL;
  }
}
