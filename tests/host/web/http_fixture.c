/* Host transport/driver fixtures around the unmodified production server TU.
 * This exercises registration and handler execution, not ESP-IDF TCP or RF. */
#include "http_fixture.h"
#include "app_wifi.h"
#include "max17048.h"
#include "live_feed.h"
#include "web_server.h"
#include "json_string.h"
#include <strings.h>
#include <time.h>

static httpd_config_t config;
static const httpd_uri_t *routes[32];
static unsigned route_count, registrations, starts, stops, fail_registration;
static unsigned delay_calls, connect_calls, directory_pos, directory_count;
static bool fail_start;
static bool fail_directory;
/* WF18: SD presence for the storage tests. Off by default so every
 * pre-SD case behaves exactly as before (SD dir never opened). */
static bool fixture_sd_ready;
static unsigned sd_pos;
/* Fixture definition (the ESP mount TU is never compiled on host). */
bool app_storage_sd_ready(void) { return fixture_sd_ready; }
/* MAX17048 snapshot fixture: invalid by default (health reports nulls);
 * the health-battery case flips it to a valid 87.5 % / 3.920 V reading. */
static bool fixture_batt_valid;
bool max17048_get_battery(max17048_battery_t *out) {
  if (!out) return false;
  memset(out, 0, sizeof(*out));
  out->valid = fixture_batt_valid;
  out->voltage_v = 3.920f;
  out->soc_pct = 87.5f;
  out->sample_seq = 1;
  return true;
}
/* WF19 format owner fixture: idle, never busy, request always arms. */
#include "app_format.h"
static uint32_t fixture_fmt_token = 0;
bool app_format_request(uint32_t *tok, uint32_t *gen) {
  if (fixture_sd_ready) { fixture_fmt_token++; if(tok) *tok=fixture_fmt_token; if(gen) *gen=7; return true; }
  return false;
}
void app_format_cancel(void) {}
bool app_format_confirm(uint32_t tok, uint32_t gen) {
  /* Mirror the production binding: current token, nonzero, and the
   * request-time generation. The HTTP-level tests drive forged origins
   * and guessed values against this same contract. */
  return fixture_sd_ready && tok == fixture_fmt_token && tok != 0 && gen == 7;
}
chillog_format_state_t app_format_state(void) { return CHILLOG_FORMAT_IDLE; }
void app_format_status(char *out, size_t n, uint32_t *gen) {
  if (out && n) snprintf(out, n, "%s", "");
  if (gen) *gen = 7;
}
bool app_format_reader_enter(void) { return true; }
void app_format_reader_exit(void) {}
bool app_format_is_busy(void) { return false; }
/* WF19: cached snapshot for /api/storage (deterministic fixture). */
#include "app_storage_status.h"
bool app_storage_status_copy(chillog_storage_snapshot_t *out) {
  if (!out) return false;
  memset(out, 0, sizeof(*out));
  out->sd_state = fixture_sd_ready ? CHILLOG_SD_AVAILABLE : CHILLOG_SD_ABSENT;
  if (fixture_sd_ready) {
    snprintf(out->fs_name, sizeof(out->fs_name), "%s", "FAT32");
    out->sd_valid = true;
    out->sd_total = 30525952ULL * 1024ULL;
    out->sd_used = 192ULL * 1024ULL;
    out->sd_free = out->sd_total - out->sd_used;
    out->sd_pct = 0;
  } else {
    out->fs_name[0] = '\0';
    out->sd_pct = -1;
  }
  out->int_valid = true;
  out->int_total = 1875ULL * 1024ULL;
  out->int_used = 273ULL * 1024ULL;
  out->int_free = out->int_total - out->int_used;
  out->int_pct = 14;
  out->dest_store = fixture_sd_ready ? CHILLOG_STORE_SD : CHILLOG_STORE_INTERNAL;
  out->generation = 7;
  return true;
}
const char *chillog_sd_state_str(chillog_sd_state_t s) {
  switch (s) {
  case CHILLOG_SD_AVAILABLE: return "available";
  case CHILLOG_SD_ABSENT: return "absent";
  case CHILLOG_SD_BUSY: return "busy";
  default: return "unavailable";
  }
}
static bool fixture_celsius = true;
static char connected_ssid[33], connected_pass[65];
static char response[700000], mime[80], cache[80];
static size_t response_len;
static int status;

const char *esp_err_to_name(esp_err_t e) { (void)e; return "fixture error"; }
unsigned esp_get_free_internal_heap_size(void) { return 100000; }
int64_t esp_timer_get_time(void) { return 1234000; }
void *heap_caps_malloc(size_t n, unsigned caps) { (void)caps; return malloc(n); }
void heap_caps_free(void *p) { free(p); }
size_t heap_caps_get_largest_free_block(unsigned caps) { (void)caps; return 90000; }
void vTaskDelay(unsigned ms) { (void)ms; delay_calls++; }
SemaphoreHandle_t xSemaphoreCreateMutex(void) { return (SemaphoreHandle_t)1; }
int xSemaphoreTake(SemaphoreHandle_t h, unsigned t) {
  (void)t;
  return h ? 1 : 0;
}
int xSemaphoreGive(SemaphoreHandle_t h) { return h ? 1 : 0; }
int fixture_settimeofday(const struct timeval *tv, const struct timezone *tz) {
  (void)tv; (void)tz; return 0; /* Never change the host clock. */
}
esp_err_t pcf8563_set_time(const struct tm *t) { (void)t; return ESP_FAIL; }
void pcf8563_init_timezone(void) {}

esp_err_t httpd_start(httpd_handle_t *out, const httpd_config_t *c) {
  starts++; if (fail_start) return ESP_FAIL;
  config = *c; *out = (void *)1; route_count = registrations = 0; return ESP_OK;
}
esp_err_t httpd_stop(httpd_handle_t h) {
  assert(h); stops++; route_count = 0; return ESP_OK;
}
/* Only literal, trailing-* and trailing-?* patterns used by this
 * application's table. The fixture strips the query before matching (like
 * the route tests), so "?*" behaves as the bare stem here; production
 * passes the full URI and the SDK matcher keeps "?..." routable. */
bool httpd_uri_match_wildcard(const char *pattern, const char *path, size_t n) {
  size_t p = strlen(pattern);
  if (p >= 2 && pattern[p-2] == '?' && pattern[p-1] == '*')
    return n >= p-2 && !strncmp(pattern, path, p-2);
  if (p && pattern[p-1] == '*') return n >= p-1 && !strncmp(pattern,path,p-1);
  return p == n && !strncmp(pattern,path,n);
}
esp_err_t httpd_register_uri_handler(httpd_handle_t h, const httpd_uri_t *u) {
  assert(h); registrations++;
  if (registrations == fail_registration) return ESP_FAIL;
  if (route_count >= config.max_uri_handlers) return ESP_FAIL;
  routes[route_count++] = u; return ESP_OK;
}
esp_err_t httpd_resp_set_type(httpd_req_t *r, const char *s) {
  (void)r; snprintf(mime,sizeof(mime),"%s",s); return ESP_OK;
}
esp_err_t httpd_resp_set_hdr(httpd_req_t *r, const char *key, const char *s) {
  (void)r; if (!strcmp(key,"Cache-Control")) snprintf(cache,sizeof(cache),"%s",s);
  return ESP_OK;
}
esp_err_t httpd_resp_set_status(httpd_req_t *r, const char *s) {
  (void)r; status=atoi(s); return ESP_OK;
}
esp_err_t httpd_resp_send_chunk(httpd_req_t *r, const char *s, ssize_t n) {
  (void)r; if (n < 0) n=(ssize_t)strlen(s);
  assert(response_len+(size_t)n < sizeof(response));
  if (n) memcpy(response+response_len,s,(size_t)n);
  response_len+=(size_t)n; response[response_len]=0; return ESP_OK;
}
esp_err_t httpd_resp_send(httpd_req_t *r, const char *s, ssize_t n) {
  return httpd_resp_send_chunk(r,s,n);
}
esp_err_t httpd_resp_send_err(httpd_req_t *r, int code, const char *s) {
  status=code; return httpd_resp_send(r,s,HTTPD_RESP_USE_STRLEN);
}
esp_err_t httpd_resp_send_404(httpd_req_t *r) { return httpd_resp_send_err(r,404,"Not found"); }
/* Header lookup mirroring the SDK contract used by production: absent ->
 * ESP_ERR_NOT_FOUND, truncated copy -> ESP_ERR_HTTPD_RESULT_TRUNC,
 * otherwise ESP_OK. Field match is case-insensitive. */
esp_err_t httpd_req_get_hdr_value_str(httpd_req_t *r, const char *field,
                                      char *val, size_t val_size) {
  const char *src = NULL;
  if (!r || !field || !val || val_size == 0) return ESP_ERR_INVALID_ARG;
  if (!strcasecmp(field, "Origin")) src = r->origin;
  else if (!strcasecmp(field, "Host")) src = r->host;
  else if (!strcasecmp(field, "Content-Type")) src = r->ctype;
  else return ESP_ERR_NOT_FOUND;
  if (!src) return ESP_ERR_NOT_FOUND;
  size_t n = strlen(src);
  if (n + 1 > val_size) {
    if (val_size) { memcpy(val, src, val_size - 1); val[val_size - 1] = 0; }
    return ESP_ERR_HTTPD_RESULT_TRUNC;
  }
  memcpy(val, src, n + 1);
  return ESP_OK;
}
int httpd_req_recv(httpd_req_t *r, char *out, size_t n) {
  if (r->got >= r->content_len) return 0;
  if (n > r->piece) n=r->piece;
  if (n > r->content_len-r->got) n=r->content_len-r->got;
  memcpy(out,r->body+r->got,n); r->got+=n; return (int)n;
}

bool app_wifi_is_enabled(void) { return true; }
bool app_wifi_is_sta_connected(void) { return false; }
bool app_wifi_is_sta_configured(void) { return true; }
const char *app_wifi_get_sta_status_str(void) { return "connecting"; }
const char *app_wifi_get_ap_ssid(void) { return "*Chillog*"; }
const char *app_wifi_get_ap_ip(void) { return "192.168.4.1"; }
esp_err_t app_wifi_get_sta_ssid(char *out,size_t n) {
  snprintf(out,n,"Cafe\"Lab\\office"); return ESP_OK;
}
/* Fixture STA identity for the authority tests: empty (disconnected) by
 * default like the device out of the box; the authority case sets a
 * connected address and clears it afterward. Production reads the live
 * value per request — no home-network addresses are hardcoded there. */
static char fixture_sta_ip[32] = {0};
void fixture_set_sta_ip(const char *ip) {
  if (!ip)
    ip = "";
  snprintf(fixture_sta_ip, sizeof(fixture_sta_ip), "%s", ip);
}
esp_err_t app_wifi_get_sta_ip(char *out,size_t n) {
  if (out && n)
    snprintf(out, n, "%s", fixture_sta_ip);
  return ESP_OK;
}
int8_t app_wifi_get_rssi(void) { return -127; }
void app_wifi_request_scan(void) {}
void app_wifi_get_scan_json(char *out,size_t n) { snprintf(out,n,"[]"); }
esp_err_t app_wifi_connect(const char *ssid,const char *pass) {
  connect_calls++;snprintf(connected_ssid,sizeof(connected_ssid),"%s",ssid);
  snprintf(connected_pass,sizeof(connected_pass),"%s",pass);return ESP_OK;
}
esp_err_t app_wifi_disconnect(void) { return ESP_OK; }
esp_err_t app_wifi_forget(void) { return ESP_OK; }
bool get_var_temperature_unit_measurement_is_celsius(void) { return fixture_celsius; }
void set_var_temperature_unit_measurement_is_celsius(bool value) { fixture_celsius = value; }

DIR *fixture_opendir(const char *p) {
  if (!strcmp(p, "/sdcard/chillog")) {
    assert(fixture_sd_ready);
    sd_pos = 0;
    return fail_directory ? NULL : (DIR *)2;
  }
  assert(!strcmp(p, "/storage/logs"));
  directory_pos = 0;
  return fail_directory ? NULL : (DIR *)1;
}
struct dirent *fixture_readdir(DIR *d) {
  static struct dirent e;
  assert(d);
  if (d == (DIR *)2) {
    /* SD Chillog dir: one unique file plus a basename that also exists
     * internally, proving qualification (no collision, no retarget). */
    if (sd_pos == 0) {
      sd_pos++;
      snprintf(e.d_name, sizeof(e.d_name), "sdonly.csv");
      return &e;
    }
    if (sd_pos == 1) {
      sd_pos++;
      snprintf(e.d_name, sizeof(e.d_name), "dup.csv");
      return &e;
    }
    return NULL;
  }
  if (directory_pos >= directory_count)
    return NULL;
  snprintf(e.d_name, sizeof(e.d_name), "recording-%03u-with-a-long-name.csv",
           directory_pos++);
  if (directory_pos == 1)
    snprintf(e.d_name, sizeof(e.d_name), "recording-000-\"quoted\\name.csv");
  return &e;
}
int fixture_closedir(DIR *d) {
  assert(d);
  return 0;
}
FILE *fixture_fopen(const char *path, const char *mode) {
  assert(!strcmp(mode, "r"));
  if (!strcmp(path, "/sdcard/chillog/sdonly.csv") ||
      !strcmp(path, "/sdcard/chillog/dup.csv") ||
      !strcmp(path, "/storage/logs/demo.csv") ||
      !strcmp(path, "/storage/logs/a b.csv")) {
    FILE *f = tmpfile();
    assert(f);
    fputs("timestamp,temp,humidity,temp_alert,humid_alert\n2026-10-26 "
          "15:40:19,23.6,50,,\n",
          f);
    rewind(f);
    return f;
  }
  return NULL;
}

static void request(int method,const char *uri,const char *body,size_t piece) {
  status=200;response_len=0;response[0]=mime[0]=cache[0]=0;
  /* Headerless helper looks like a documented non-browser client (curl):
   * no Origin/Content-Type, but the Host of the identity it connected to
   * (browsers always send Host too, so this stays representative). */
  httpd_req_t req={.uri=uri,.body=body,.content_len=body?strlen(body):0,.piece=piece,
                   .origin=NULL,.host="192.168.4.1",.ctype=NULL};
  size_t n=strcspn(uri,"?");
  for(unsigned i=0;i<route_count;i++)
    if(routes[i]->method==method&&config.uri_match_fn(routes[i]->uri,uri,n)) {
      esp_err_t result=routes[i]->handler(&req);
      assert(result==ESP_OK||status>=400);return;
    }
  assert(!"Missing registered route");
}

/* Header-carrying request for the mutating-API policy tests: NULL means
 * the header is absent (non-browser client). */
static void request_h(int method,const char *uri,const char *body,size_t piece,
                      const char *origin,const char *host,const char *ctype) {
  status=200;response_len=0;response[0]=mime[0]=cache[0]=0;
  httpd_req_t req={.uri=uri,.body=body,.content_len=body?strlen(body):0,.piece=piece,
                   .origin=origin,.host=host,.ctype=ctype};
  size_t n=strcspn(uri,"?");
  for(unsigned i=0;i<route_count;i++)
    if(routes[i]->method==method&&config.uri_match_fn(routes[i]->uri,uri,n)) {
      esp_err_t result=routes[i]->handler(&req);
      assert(result==ESP_OK||status>=400);return;
    }
  assert(!"Missing registered route");
}

int main(int argc,char **argv) {
  assert(argc>=2);const char *which=argv[1];
  if(!strcmp(which,"json")) {
    char decoded[64],quoted[256],object[300];
    assert(chillog_json_object_string("{\"ssid\":\"caf\\u00e9\\ud83d\\ude80\"}","ssid",decoded,sizeof(decoded)));
    assert(!strcmp(decoded,"caf\xc3\xa9\xf0\x9f\x9a\x80"));
    const char *bad[]={"{\"ssid\":\"\\u0000\"}","{\"ssid\":\"\\uD800\"}",
      "{\"ssid\":\"\\uDC00\"}","{\"ssid\":\"x\",}","{\"ssid\":\"x\",\"ssid\":\"y\"}",
      "{\"ssid\":\"x\"}garbage","{\"ssid\":\"\\u12\"}","{\"ssid\":\"\\q\"}"};
    for(unsigned i=0;i<sizeof(bad)/sizeof(bad[0]);i++)
      assert(!chillog_json_object_string(bad[i],"ssid",decoded,sizeof(decoded)));
    assert(chillog_json_object_field("{\"ssid\":\"ExampleNet\"}","password",decoded,sizeof(decoded))==0);
    unsigned seed=17;
    for(unsigned sample=0;sample<10000;sample++) {
      char raw[24];
      for(unsigned i=0;i<sizeof(raw)-1;i++) {
        seed=seed*1664525u+1013904223u;raw[i]=(char)(1+(seed%126));
      }
      raw[sizeof(raw)-1]=0;
      assert(chillog_json_quote(quoted,sizeof(quoted),raw));
      snprintf(object,sizeof(object),"{\"ssid\":%s}",quoted);
      assert(chillog_json_object_string(object,"ssid",decoded,sizeof(decoded))&&!strcmp(decoded,raw));
      /* Arbitrary truncated/malformed inputs must remain within bounds. */
      raw[seed%(sizeof(raw)-1)]=0;
      (void)chillog_json_object_string(raw,"ssid",decoded,(seed%sizeof(decoded))+1);
    }
    puts("PASS bounded JSON: escapes/Unicode/duplicates/limits + 10000 round-trip/fuzz inputs.");
    return 0;
  }
  if(!strcmp(which,"registration")) {
    fail_registration=9;
    assert(start_webserver()==NULL);
    assert(stops==1&&route_count==0);
    fail_registration=0;assert(start_webserver());
    request(HTTP_GET,"/",NULL,1);assert(status==200&&strstr(response,"Chillog recordings"));
  } else if(!strcmp(which,"start-failure")) {
    fail_start=true;assert(!start_webserver());
    fail_start=false;assert(start_webserver());
  } else {
    assert(start_webserver());
    if(!strcmp(which,"routes")) {
      const char *urls[]={"/","/web/index.html","/web/wifi.html","/web/settings.html","/clock",
                          "/web/app.js","/web/app.css","/web/chart.js"};
      for(unsigned i=0;i<sizeof(urls)/sizeof(urls[0]);i++) {
        request(HTTP_GET,urls[i],NULL,1);assert(status==200&&response_len>1000);
        assert(!strcmp(cache,"no-store"));
        if(i<5)assert(!strcmp(mime,"text/html; charset=utf-8"));
        if(i==6)assert(!strcmp(mime,"text/css; charset=utf-8"));
        if(i==5||i==7)assert(!strcmp(mime,"application/javascript; charset=utf-8"));
      }
      request(HTTP_GET,"/web/app.js?check=1",NULL,1);assert(strstr(response,"var Chillog"));
      request(HTTP_GET,"/web/missing.js",NULL,1);assert(status==404);
      request(HTTP_GET,"/logs/demo.csv",NULL,1);assert(status==200&&strstr(response,"23.6,50"));
      request(HTTP_GET,"/logs/a%20b.csv?download=1",NULL,1);
      assert(status==200&&strstr(response,"23.6,50")&&!strcmp(mime,"text/csv; charset=utf-8"));
      request(HTTP_GET,"/logs/%2e%2e%2fprivate.csv",NULL,1);assert(status==400);
      request(HTTP_GET,"/logs/%00.csv",NULL,1);assert(status==400);
      request(HTTP_GET,"/logs/%ZZ.csv",NULL,1);assert(status==400);
    } else if(!strcmp(which,"sd-stores")) {
      /* SD absent: no qualified identities leak into the list. */
      fixture_sd_ready=false;directory_count=1;
      request(HTTP_GET,"/api/list",NULL,1);assert(status==200&&!strstr(response,"sd:"));
      /* SD present: both stores stream one string array; SD entries are
       * qualified so identical basenames cannot collide. */
      fixture_sd_ready=true;
      request(HTTP_GET,"/api/list",NULL,1);
      assert(status==200&&strstr(response,"\"sd:sdonly.csv\"")&&strstr(response,"\"sd:dup.csv\""));
      assert(strstr(response,"recording-000"));
      /* Qualified download serves the SD file; the bare name does NOT
       * retarget to SD content (sdonly.csv exists only on the card). */
      request(HTTP_GET,"/logs/sd%3Asdonly.csv",NULL,1);
      assert(status==200&&strstr(response,"23.6,50")&&!strcmp(mime,"text/csv; charset=utf-8"));
      assert(!strcmp(cache,"no-store"));
      request(HTTP_GET,"/logs/sdonly.csv",NULL,1);assert(status==404);
      request(HTTP_GET,"/logs/sd%3Adup.csv",NULL,1);assert(status==200&&strstr(response,"23.6,50"));
      /* Invalid identities fail closed: empty and encoded traversal fail
       * via the resolver (400); raw ".." trips the earlier URI guard
       * (404); an unknown "usb:" qualifier is just an internal basename
       * (no SD mapping) and 404s as absent. */
      request(HTTP_GET,"/logs/sd:",NULL,1);assert(status==400);
      request(HTTP_GET,"/logs/sd%3A%2E%2E%2Fx.csv",NULL,1);assert(status==400);
      request(HTTP_GET,"/logs/sd:../x.csv",NULL,1);assert(status==404);
      request(HTTP_GET,"/logs/usb:x.csv",NULL,1);assert(status==404);
      fixture_sd_ready=false;
    } else if(!strcmp(which,"connect")||!strcmp(which,"fragmented")) {
      request(HTTP_POST,"/api/wifi/connect","{\"ssid\":\"ExampleNet\",\"password\":\"fixture\"}",
              !strcmp(which,"fragmented")?1:1024);
      assert(connect_calls==1);
      assert(delay_calls==0); /* no 15-second HTTP-task blockade */
      assert(status==202&&strstr(response,"\"pending\":true"));
      request(HTTP_GET,"/",NULL,1);assert(status==200);
    } else if(!strcmp(which,"credentials")) {
      request(HTTP_POST,"/api/wifi/connect","{\"ssid\":\"Cafe\\\"Lab\",\"password\":\"a\\\\b\"}",1024);
      assert(connect_calls==1&&!strcmp(connected_ssid,"Cafe\"Lab")&&!strcmp(connected_pass,"a\\b"));
    } else if(!strcmp(which,"body-full")) {
      char full[257];memset(full,'x',256);full[256]=0;
      request(HTTP_POST,"/api/wifi/connect",full,256);
      assert(status==400&&connect_calls==0);
    } else if(!strcmp(which,"body-bounds")) {
      char large[769];memset(large,'x',768);large[768]=0;
      request(HTTP_POST,"/api/wifi/connect",large,768);assert(status==400&&connect_calls==0);
      request(HTTP_POST,"/api/wifi/connect","{\"ssid\":\"123456789012345678901234567890123\",\"password\":\"x\"}",1);
      assert(status==400&&connect_calls==0);
    } else if(!strcmp(which,"large-list")) {
      directory_count=100;
      request(HTTP_GET,"/api/list",NULL,1);
      assert(status==200&&response[0]=='['&&response[response_len-1]==']');
      assert(strstr(response,"recording-099-with-a-long-name.csv"));
      assert(response_len>1024);
    } else if(!strcmp(which,"list-error")) {
      request(HTTP_GET,"/api/list",NULL,1);assert(status==200&&!strcmp(response,"[]"));
      fail_directory=true;
      request(HTTP_GET,"/api/list",NULL,1);assert(status==500);
    } else if(!strcmp(which,"status")) {
      request(HTTP_GET,"/api/wifi/status",NULL,1);
      assert(strstr(response,"Cafe\\\"Lab\\\\office"));
    } else if(!strcmp(which,"unit")) {
      fixture_celsius = true;
      request(HTTP_GET,"/api/unit",NULL,1);
      assert(status==200&&!strcmp(response,"{\"temp_unit_celsius\":true}"));
      assert(!strcmp(mime,"application/json"));
      assert(!strcmp(cache,"no-store"));
      fixture_celsius = false;
      request(HTTP_GET,"/api/unit",NULL,1);
      assert(status==200&&!strcmp(response,"{\"temp_unit_celsius\":false}"));
      /* Write path, both directions with readback: device/web consistency. */
      fixture_celsius = true;
      request(HTTP_POST,"/api/unit","{\"temp_unit_celsius\":false}",1);
      assert(status==200&&!strcmp(response,"{\"temp_unit_celsius\":false}"));
      assert(!strcmp(mime,"application/json"));
      assert(!strcmp(cache,"no-store"));
      assert(fixture_celsius==false);
      request(HTTP_GET,"/api/unit",NULL,1);
      assert(status==200&&!strcmp(response,"{\"temp_unit_celsius\":false}"));
      request(HTTP_POST,"/api/unit","{\"temp_unit_celsius\":true}",7);
      assert(status==200&&!strcmp(response,"{\"temp_unit_celsius\":true}"));
      assert(fixture_celsius==true);
      request(HTTP_GET,"/api/unit",NULL,1);
      assert(status==200&&!strcmp(response,"{\"temp_unit_celsius\":true}"));
      /* Malformed payloads fail closed and never touch the device var. */
      fixture_celsius = true;
      const char *bad[] = {"", "{\"temp_unit_celsius\":1}",
        "{\"temp_unit_celsius\":\"true\"}", "{\"temp_unit_celsius\":null}",
        "{\"temp_unit_celsius\":}", "{\"other\":true}",
        "{\"temp_unit_celsius\":truex}", "{\"temp_unit_celsius\":TRUE}"};
      for(unsigned i=0;i<sizeof(bad)/sizeof(bad[0]);i++) {
        request(HTTP_POST,"/api/unit",bad[i],3);
        assert(status==400);
        assert(fixture_celsius==true);
      }
      /* Oversized body is rejected before parsing. */
      char big[80]; memset(big,'{',sizeof(big)-1); big[sizeof(big)-1]=0;
      request(HTTP_POST,"/api/unit",big,sizeof(big)-1);
      assert(status==400);
      assert(fixture_celsius==true);
    } else if(!strcmp(which,"health")) {
      request(HTTP_GET,"/api/health",NULL,1);
      assert(status==200&&strstr(response,"\"ok\":true")&&strstr(response,"\"uptime_ms\":1234"));
      assert(!strcmp(cache,"no-store"));
      assert(strstr(response,"\"battery_valid\":false")&&strstr(response,"\"battery_pct\":null")&&strstr(response,"\"battery_v\":null"));
    } else if(!strcmp(which,"health-battery")) {
      fixture_batt_valid=true;
      request(HTTP_GET,"/api/health",NULL,1);
      assert(status==200);
      assert(strstr(response,"\"battery_valid\":true")&&strstr(response,"\"battery_pct\":88")&&strstr(response,"\"battery_v\":3.920"));
    } else if(!strcmp(which,"format-guard")) {
      /* Mutating-API write policy on the production format endpoints.
       * The fixture STA identity stands in for a connected station, so the
       * STA-IP alias below is a live serving identity like on the device. */
      fixture_set_sta_ip("192.0.2.30");
      fixture_sd_ready = true;
      const char *AJ = "application/json";
      /* 1. Forged browser-simple submission (foreign origin + text/plain):
       * 403 with zero side effects — no arm is consumed. */
      request_h(HTTP_POST,"/api/format/request","",1,
                "http://untrusted.example","192.168.4.1","text/plain");
      assert(status==403);
      /* 2. Legitimate same-origin browser request arms. The first token
       * proves the forged attempt consumed nothing. */
      request_h(HTTP_POST,"/api/format/request","",1,
                "http://192.168.4.1","192.168.4.1",AJ);
      assert(status==200&&strstr(response,"\"ok\":true"));
      unsigned tok=0, gen=0;
      assert(sscanf(response,"{\"ok\":true,\"token\":%u,\"generation\":%u",&tok,&gen)==2);
      assert(tok==1&&gen==7);
      /* 3. Forged confirm with the CORRECT token still 403s: the origin
       * gate holds, not token secrecy. */
      char cbody[64];
      snprintf(cbody,sizeof(cbody),"{\"token\":%u,\"generation\":%u}",tok,gen);
      request_h(HTTP_POST,"/api/format/confirm",cbody,1,
                "http://untrusted.example","192.168.4.1",AJ);
      assert(status==403&&!strstr(response,"pending"));
      /* 4. Legitimate confirm proceeds. */
      request_h(HTTP_POST,"/api/format/confirm",cbody,1,
                "http://192.168.4.1","192.168.4.1",AJ);
      assert(status==200&&strstr(response,"\"pending\":true"));
      /* 5. null origin is never legitimate. */
      request_h(HTTP_POST,"/api/format/cancel","",1,"null","192.168.4.1",AJ);
      assert(status==403);
      /* 6. Origin/Host mismatch (incl. DNS-rebinding shape) refused. */
      request_h(HTTP_POST,"/api/format/request","",1,
                "http://192.168.4.1","192.0.2.30",AJ);
      assert(status==403);
      /* 7. Browser-simple content types refused even same-origin. */
      request_h(HTTP_POST,"/api/format/request","",1,
                "http://192.168.4.1","192.168.4.1",
                "application/x-www-form-urlencoded");
      assert(status==403);
      /* 8. Serving identities pass: chillog.local and STA-IP, plus :80
       * normalization and parameters on the content type. */
      request_h(HTTP_POST,"/api/format/cancel","",1,
                "http://chillog.local","chillog.local",AJ);
      assert(status==200&&strstr(response,"\"ok\":true"));
      request_h(HTTP_POST,"/api/format/request","",1,
                "http://192.0.2.30","192.0.2.30:80",
                "Application/JSON; charset=utf-8");
      assert(status==200&&strstr(response,"\"ok\":true"));
      /* 9. Missing headers stay allowed (documented non-browser policy):
       * curl-style clients without Origin/Content-Type keep working. */
      request(HTTP_POST,"/api/format/request","",1);
      assert(status==200&&strstr(response,"\"ok\":true"));
      /* 10. Other mutating endpoints share the gate: forged wifi
       * disconnect, unit write and clock set 403 with no side effects. */
      fixture_celsius = true;
      request_h(HTTP_POST,"/api/wifi/disconnect","",1,
                "http://untrusted.example","192.168.4.1","text/plain");
      assert(status==403);
      request_h(HTTP_POST,"/api/unit","{\"temp_unit_celsius\":false}",1,
                "http://untrusted.example","192.168.4.1",AJ);
      assert(status==403&&fixture_celsius==true);
      request_h(HTTP_POST,"/api/time","{\"epoch\":\"1798761600\"}",1,
                "http://untrusted.example","192.168.4.1",AJ);
      assert(status==403);
      fixture_sd_ready=false;
    } else if(!strcmp(which,"authority")) {
      /* Request-authority policy (server-side proof only — this binary
       * exercises the real handlers under header fixtures, not a
       * live-browser exploit): unknown authorities must neither read
       * device state/CSV nor invoke mutations. The fixture STA identity
       * below stands in for a connected station address. */
      fixture_set_sta_ip("192.0.2.30");
      fixture_sd_ready = true;
      const char *AJ = "application/json";
      /* 1. Matching-untrusted Origin+Host: self-consistent yet unknown —
       * no mutation, no state read, and no token consumed. */
      request_h(HTTP_POST,"/api/format/request","",1,
                "http://untrusted.example","untrusted.example",AJ);
      assert(status==403);
      request_h(HTTP_GET,"/api/wifi/status",NULL,1,
                "http://untrusted.example","untrusted.example",NULL);
      assert(status==403);
      request_h(HTTP_GET,"/logs/demo.csv",NULL,1,NULL,"untrusted.example",NULL);
      assert(status==403);
      /* The next legitimate request still arms token 1: nothing consumed. */
      request_h(HTTP_POST,"/api/format/request","",1,
                "http://192.168.4.1","192.168.4.1",AJ);
      assert(status==200&&strstr(response,"\"ok\":true"));
      unsigned tok0=0, gen0=0;
      assert(sscanf(response,"{\"ok\":true,\"token\":%u,\"generation\":%u",&tok0,&gen0)==2);
      assert(tok0==1&&gen0==7);
      /* 2. Unknown-Host reads: every state/CSV surface refuses. */
      request_h(HTTP_GET,"/api/wifi/status",NULL,1,NULL,"untrusted.example",NULL);
      assert(status==403);
      request_h(HTTP_GET,"/api/wifi/scan",NULL,1,NULL,"untrusted.example",NULL);
      assert(status==403);
      request_h(HTTP_GET,"/api/list",NULL,1,NULL,"untrusted.example",NULL);
      assert(status==403);
      request_h(HTTP_GET,"/api/storage",NULL,1,NULL,"untrusted.example",NULL);
      assert(status==403);
      request_h(HTTP_GET,"/api/format",NULL,1,NULL,"untrusted.example",NULL);
      assert(status==403);
      request_h(HTTP_GET,"/api/unit",NULL,1,NULL,"untrusted.example",NULL);
      assert(status==403);
      request_h(HTTP_GET,"/api/health",NULL,1,NULL,"untrusted.example",NULL);
      assert(status==403);
      request_h(HTTP_GET,"/logs/sd%3Asdonly.csv",NULL,1,NULL,"untrusted.example",NULL);
      assert(status==403);
      /* Absent Host is refused too (browsers always send it). */
      request_h(HTTP_GET,"/api/wifi/status",NULL,1,NULL,NULL,NULL);
      assert(status==403);
      request_h(HTTP_POST,"/api/format/request","",1,NULL,NULL,AJ);
      assert(status==403);
      /* 3. Scheme mismatches: the device serves HTTP only. */
      request_h(HTTP_POST,"/api/format/request","",1,
                "https://192.168.4.1","192.168.4.1",AJ);
      assert(status==403);
      request_h(HTTP_POST,"/api/unit","{\"temp_unit_celsius\":false}",1,
                "ftp://192.168.4.1","192.168.4.1",AJ);
      assert(status==403&&fixture_celsius==true);
      /* 4. Port mismatches: only 80 (absent or explicit) is supported. */
      request_h(HTTP_POST,"/api/format/request","",1,
                "http://192.168.4.1:8080","192.168.4.1:8080",AJ);
      assert(status==403);
      request_h(HTTP_POST,"/api/format/request","",1,
                "http://192.168.4.1:80","192.168.4.1:8080",AJ);
      assert(status==403);
      request_h(HTTP_POST,"/api/format/request","",1,
                "http://192.168.4.1","192.168.4.1:8080",AJ);
      assert(status==403);
      /* Origin/Host cross-mismatch refused. */
      request_h(HTTP_POST,"/api/format/request","",1,
                "http://192.168.4.1","192.0.2.30",AJ);
      assert(status==403);
      /* 5. Deceptive media types refused even same-origin. */
      request_h(HTTP_POST,"/api/format/request","",1,
                "http://192.168.4.1","192.168.4.1","text/plain; note=application/json");
      assert(status==403);
      request_h(HTTP_POST,"/api/format/request","",1,
                "http://192.168.4.1","192.168.4.1","application/json-malicious");
      assert(status==403);
      request_h(HTTP_POST,"/api/format/request","",1,
                "http://192.168.4.1","192.168.4.1","application/jsonx");
      assert(status==403);
      request_h(HTTP_POST,"/api/format/request","",1,
                "http://192.168.4.1","192.168.4.1","application/json;");
      assert(status==403);
      request_h(HTTP_POST,"/api/format/request","",1,
                "http://192.168.4.1","192.168.4.1","application/json; charset");
      assert(status==403);
      request_h(HTTP_POST,"/api/format/request","",1,
                "http://192.168.4.1","192.168.4.1","application/json; =utf-8");
      assert(status==403);
      /* 6. Legitimate aliases and JSON parameters pass. */
      request_h(HTTP_POST,"/api/format/request","",1,
                "http://192.0.2.30","192.0.2.30",AJ);
      assert(status==200&&strstr(response,"\"ok\":true"));
      request_h(HTTP_GET,"/api/wifi/status",NULL,1,NULL,"192.0.2.30",NULL);
      assert(status==200&&strstr(response,"sta_status"));
      request_h(HTTP_GET,"/logs/demo.csv",NULL,1,NULL,"192.0.2.30",NULL);
      assert(status==200&&strstr(response,"23.6,50"));
      request_h(HTTP_POST,"/api/format/cancel","",1,
                "http://chillog.local","chillog.local",AJ);
      assert(status==200&&strstr(response,"\"ok\":true"));
      request_h(HTTP_GET,"/api/list",NULL,1,NULL,"CHILLOG.LOCAL",NULL);
      assert(status==200);
      request_h(HTTP_POST,"/api/format/request","",1,
                "http://192.168.4.1:80","192.168.4.1:80","Application/JSON; charset=utf-8");
      assert(status==200&&strstr(response,"\"ok\":true"));
      request_h(HTTP_POST,"/api/format/request","",1,
                "HTTP://192.168.4.1","192.168.4.1","application/json;charset=UTF-8");
      assert(status==200&&strstr(response,"\"ok\":true"));
      request_h(HTTP_POST,"/api/format/request","",1,
                "http://chillog.local:80","Chillog.Local",
                "application/json; charset=\"utf-8\"");
      assert(status==200&&strstr(response,"\"ok\":true"));
      /* 7. Malformed headers refused. */
      request_h(HTTP_POST,"/api/format/request","",1,
                "192.168.4.1","192.168.4.1",AJ);
      assert(status==403);
      request_h(HTTP_POST,"/api/format/request","",1,
                "http://","192.168.4.1",AJ);
      assert(status==403);
      request_h(HTTP_POST,"/api/format/request","",1,
                "http://192.168.4.1/evil","192.168.4.1",AJ);
      assert(status==403);
      request_h(HTTP_POST,"/api/format/request","",1,
                "http://192.168.4.1","192.168.4.1:abc",AJ);
      assert(status==403);
      request_h(HTTP_POST,"/api/format/request","",1,
                "http://192.168.4.1","192.168.4.1:",AJ);
      assert(status==403);
      request_h(HTTP_POST,"/api/format/request","",1,
                "http://192.168.4.1","",AJ);
      assert(status==403);
      { /* Over-long headers truncate like the SDK: unverifiable, refused. */
        char big_origin[200], big_host[200], big_ct[120];
        memset(big_origin,'a',sizeof(big_origin)-1); big_origin[sizeof(big_origin)-1]=0;
        memcpy(big_origin,"http://",7);
        memset(big_host,'b',sizeof(big_host)-1); big_host[sizeof(big_host)-1]=0;
        memset(big_ct,'c',sizeof(big_ct)-1); big_ct[sizeof(big_ct)-1]=0;
        request_h(HTTP_POST,"/api/format/request","",1,
                  big_origin,"192.168.4.1",AJ);
        assert(status==403);
        request_h(HTTP_POST,"/api/format/request","",1,
                  "http://192.168.4.1",big_host,AJ);
        assert(status==403);
        request_h(HTTP_POST,"/api/format/request","",1,
                  "http://192.168.4.1","192.168.4.1",big_ct);
        assert(status==403);
      }
      /* 8. Documented non-browser clients keep working (Host of the
       * identity they connected to; Origin/Content-Type absent). */
      request_h(HTTP_POST,"/api/format/request","",1,NULL,"192.168.4.1",NULL);
      assert(status==200&&strstr(response,"\"ok\":true"));
      request(HTTP_POST,"/api/format/request","",1);
      assert(status==200&&strstr(response,"\"ok\":true"));
      /* Static shells carry no state and stay reachable without headers. */
      request(HTTP_GET,"/",NULL,1);
      assert(status==200&&strstr(response,"Chillog recordings"));
      request(HTTP_GET,"/clock",NULL,1);
      assert(status==200);
      fixture_set_sta_ip("");
      fixture_sd_ready=false;
    } else if(!strcmp(which,"authority-quotes")) {
      /* Quoted-string parameter boundaries (server-side proof only):
       * semicolons inside quoted values — including escaped quotes and
       * backslashes — must not split parameters. Unclosed quotes and
       * malformed parameters still fail; deception and forgery still 403.
       * Fixture SD is ready so legitimate requests arm normally. */
      fixture_sd_ready = true;
      const char *AJ = "application/json";
      const char *ORG = "http://192.168.4.1";
      const char *HOST = "192.168.4.1";
      /* 1. Quoted semicolon: valid parameter syntax, must pass. */
      request_h(HTTP_POST,"/api/format/request","",1, ORG, HOST,
                "application/json; note=\"a;b\"");
      assert(status==200&&strstr(response,"\"ok\":true"));
      /* 2. Escaped quotes/backslashes plus multiple parameters. */
      request_h(HTTP_POST,"/api/format/request","",1, ORG, HOST,
                "application/json; note=\"a\\\"b\\\\c\"; charset=utf-8");
      assert(status==200&&strstr(response,"\"ok\":true"));
      request_h(HTTP_POST,"/api/format/request","",1, ORG, HOST,
                "application/json; a=\"1;2\"; b=\"x\\\"y\"; c=z");
      assert(status==200&&strstr(response,"\"ok\":true"));
      request_h(HTTP_POST,"/api/format/request","",1, ORG, HOST,
                "Application/JSON; NOTE=\"X;Y\"");
      assert(status==200&&strstr(response,"\"ok\":true"));
      /* 3. Unclosed quotes and malformed parameters still fail. */
      request_h(HTTP_POST,"/api/format/request","",1, ORG, HOST,
                "application/json; note=\"abc");
      assert(status==403);
      request_h(HTTP_POST,"/api/format/request","",1, ORG, HOST,
                "application/json; note=\"abc\\\"");
      assert(status==403);
      request_h(HTTP_POST,"/api/format/request","",1, ORG, HOST,
                "application/json; charset=");
      assert(status==403);
      request_h(HTTP_POST,"/api/format/request","",1, ORG, HOST,
                "application/json; \"stray\"; charset=utf-8");
      assert(status==403);
      /* 4. Deception and forgery stay rejected with quoted parameters. */
      request_h(HTTP_POST,"/api/format/request","",1, ORG, HOST,
                "text/plain; note=\"application/json\"");
      assert(status==403);
      request_h(HTTP_POST,"/api/format/request","",1, ORG, HOST,
                "application/json-malicious; note=\"a;b\"");
      assert(status==403);
      request_h(HTTP_POST,"/api/format/request","",1,
                "http://untrusted.example", HOST,
                "application/json; note=\"a;b\"");
      assert(status==403);
      request_h(HTTP_POST,"/api/format/request","",1, ORG,
                "untrusted.example", "application/json; note=\"a;b\"");
      assert(status==403);
      fixture_sd_ready=false;
    } else if(!strcmp(which,"live")) {
      live_feed_reset(); /* boot init: mutex + zeroed session */
      /* Real /api/live handler + real feed: session lifecycle, cursor
       * deltas, rollover reset, stale rejection, escaping, authority. */
      char ts[32];
      /* 1. Never-started feed: inactive, generation 0, empty window. */
      request(HTTP_GET,"/api/live",NULL,1);
      assert(status==200&&strstr(response,"\"active\":false"));
      assert(strstr(response,"\"generation\":0")&&strstr(response,"\"points\":[]"));
      assert(!strcmp(mime,"application/json")&&!strcmp(cache,"no-store"));
      /* 2. Admit a session with captured limits; three recorded samples. */
      assert(live_feed_begin("20261028-120000-.csv","2026-10-28 12:00:00",
                             true,25.0f,18.0f,true,70.0f,30.0f));
      for(unsigned i=0;i<3;i++) {
        snprintf(ts,sizeof(ts),"2026-10-28 12:00:%02u",i);
        live_feed_append(21.0f+(float)i,55.0f,ts,i==2,false);
      }
      /* 3. Bare cursor: full window + reset (cursor predates the session). */
      request(HTTP_GET,"/api/live",NULL,1);
      assert(status==200&&strstr(response,"\"active\":true"));
      assert(strstr(response,"\"generation\":1"));
      assert(strstr(response,"\"identity\":\"20261028-120000-.csv\""));
      assert(strstr(response,"\"start\":\"2026-10-28 12:00:00\""));
      assert(strstr(response,"\"temp_upper\":25")&&strstr(response,"\"humid_lower\":30"));
      assert(strstr(response,"\"seq_start\":0,\"seq_end\":3,\"reset\":true"));
      assert(strstr(response,"{\"seq\":1,\"t\":\"2026-10-28 12:00:00\",\"temp\":21.00,\"hum\":55.00,\"ta\":false,\"hb\":false}"));
      assert(strstr(response,"{\"seq\":3,\"t\":\"2026-10-28 12:00:02\",\"temp\":23.00,\"hum\":55.00,\"ta\":true,\"hb\":false}"));
      assert(!strcmp(cache,"no-store"));
      /* 4. Caught-up cursor: empty delta, no reset. */
      request(HTTP_GET,"/api/live?gen=1&since=3",NULL,1);
      assert(status==200&&strstr(response,"\"reset\":false")&&strstr(response,"\"points\":[]"));
      /* 5. Two more samples: delta carries exactly seq 4..5. */
      for(unsigned i=3;i<5;i++) {
        snprintf(ts,sizeof(ts),"2026-10-28 12:00:%02u",i);
        live_feed_append(21.0f+(float)i,55.0f,ts,false,false);
      }
      request(HTTP_GET,"/api/live?gen=1&since=3",NULL,1);
      assert(status==200&&strstr(response,"\"reset\":false"));
      assert(strstr(response,"{\"seq\":4,")&&strstr(response,"{\"seq\":5,"));
      assert(!strstr(response,"{\"seq\":3,"));
      /* 6. Rollover past 500: stale cursor forces a full-window replace. */
      for(unsigned i=5;i<505;i++) {
        snprintf(ts,sizeof(ts),"2026-10-28 12:%02u:%02u",(i/60)%60,i%60);
        live_feed_append(20.0f,50.0f,ts,false,false);
      }
      request(HTTP_GET,"/api/live?gen=1&since=3",NULL,1);
      assert(status==200&&strstr(response,"\"seq_start\":5,\"seq_end\":505,\"reset\":true"));
      assert(strstr(response,"{\"seq\":505,")&&!strstr(response,"{\"seq\":5,"));
      /* 7. Unknown-future cursor: reset, never an empty lie. */
      request(HTTP_GET,"/api/live?gen=1&since=9999",NULL,1);
      assert(status==200&&strstr(response,"\"reset\":true")&&strstr(response,"{\"seq\":505,"));
      /* 8. Unknown keys are ignored; wrong-generation cursors reset. */
      request(HTTP_GET,"/api/live?foo=bar&gen=1&since=505",NULL,1);
      assert(status==200&&strstr(response,"\"reset\":false")&&strstr(response,"\"points\":[]"));
      request(HTTP_GET,"/api/live?gen=7&since=0",NULL,1);
      assert(status==200&&strstr(response,"\"reset\":true"));
      /* 9. Authority: unknown Host refuses the live read like any state. */
      request_h(HTTP_GET,"/api/live?gen=1&since=505",NULL,1,NULL,"untrusted.example",NULL);
      assert(status==403);
      request_h(HTTP_GET,"/api/live",NULL,1,NULL,NULL,NULL);
      assert(status==403);
    } else if(!strcmp(which,"live-400")) {
      live_feed_reset(); /* boot init: mutex + zeroed session */
      /* Malformed cursors fail closed with 400 and never touch the feed. */
      assert(live_feed_begin("s.csv","2026-10-28 12:00:00",false,0,0,false,0,0));
      live_feed_append(21.0f,55.0f,"2026-10-28 12:00:00",false,false);
      const char *bad[]={"/api/live?gen=","/api/live?gen=abc",
        "/api/live?gen=-1","/api/live?gen=4294967296",
        "/api/live?gen=12345678901","/api/live?since=",
        "/api/live?since=1.5","/api/live?since=0x10",
        "/api/live?gen=1&gen=1","/api/live?since=0&since=0",
        "/api/live?gen","/api/live?gen=1&since"};
      for(unsigned i=0;i<sizeof(bad)/sizeof(bad[0]);i++) {
        request(HTTP_GET,bad[i],NULL,1);
        assert(status==400);
      }
      /* Valid edge forms still pass: empty query, bare '?', zero cursor,
       * max uint32, unknown keys with and without '='. */
      request(HTTP_GET,"/api/live",NULL,1);assert(status==200);
      request(HTTP_GET,"/api/live?",NULL,1);assert(status==200);
      request(HTTP_GET,"/api/live?gen=4294967295&since=4294967295",NULL,1);
      assert(status==200&&strstr(response,"\"reset\":true"));
      request(HTTP_GET,"/api/live?gen=1&since=1&future=2",NULL,1);
      assert(status==200&&strstr(response,"\"reset\":false"));
      request(HTTP_GET,"/api/live?gen=1&since=1&flag",NULL,1);
      assert(status==200&&strstr(response,"\"reset\":false"));
    } else if(!strcmp(which,"live-handover")) {
      live_feed_reset(); /* boot init: mutex + zeroed session */
      /* Stop handover: the ended session keeps its final (or kept temp)
       * identity + end stamp + completion flag; a new session replaces. */
      char ts[32];
      assert(live_feed_begin("20261028-130000-.csv","2026-10-28 13:00:00",
                             true,25.0f,18.0f,false,0,0));
      for(unsigned i=0;i<2;i++) {
        snprintf(ts,sizeof(ts),"2026-10-28 13:00:%02u",i);
        live_feed_append(22.0f+(float)i,52.0f,ts,false,false);
      }
      live_feed_end("20261028-130000.csv","2026-10-28 13:05:00",true);
      request(HTTP_GET,"/api/live?gen=1&since=0",NULL,1);
      assert(status==200&&strstr(response,"\"active\":false"));
      assert(strstr(response,"\"complete\":true"));
      assert(strstr(response,"\"identity\":\"20261028-130000.csv\""));
      assert(strstr(response,"\"end\":\"2026-10-28 13:05:00\""));
      assert(strstr(response,"\"humid_en\":false")&&strstr(response,"\"humid_upper\":null"));
      assert(strstr(response,"{\"seq\":2,"));
      /* Missing samples stay servable for the one-time handover. */
      request(HTTP_GET,"/api/live?gen=1&since=2",NULL,1);
      assert(status==200&&strstr(response,"\"points\":[]"));
      /* A new Start replaces everything: new generation, empty cursor. */
      assert(live_feed_begin("20261028-140000-.csv","2026-10-28 14:00:00",
                             false,0,0,false,0,0));
      request(HTTP_GET,"/api/live?gen=1&since=2",NULL,1);
      assert(status==200&&strstr(response,"\"generation\":2"));
      assert(strstr(response,"\"reset\":true")&&strstr(response,"\"points\":[]"));
      assert(strstr(response,"\"temp_en\":false")&&strstr(response,"\"temp_upper\":null"));
      /* Non-finite samples and hostile identities serialize honestly. */
      live_feed_append(1.0f/0.0f,0.0f/0.0f,"2026-10-28 14:00:00",true,true);
      live_feed_end("we\"ird\\id.csv","2026-10-28 14:01:00",false);
      request(HTTP_GET,"/api/live?gen=2&since=0",NULL,1);
      assert(status==200&&strstr(response,"\"identity\":\"we\\\"ird\\\\id.csv\""));
      assert(strstr(response,"\"complete\":false"));
      assert(strstr(response,"\"temp\":null,\"hum\":null"));
    } else return 2;
  }
  if(argc==3) { FILE *f=fopen(argv[2],"wb");assert(f);fwrite(response,1,response_len,f);fclose(f); }
  stop_webserver();assert(stops>=1);
  printf("PASS production HTTP handlers: %s\n",which);return 0;
}
