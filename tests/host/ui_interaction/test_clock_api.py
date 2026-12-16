"""Compile the actual two API helpers with HTTP/clock fixtures, not an SDK.

No host clock is changed. Fragmented request reads, limits and responses are
tested. Full HTTP registration, Wi-Fi, RTC and ESP-IDF build remain target gates.
"""
from pathlib import Path
import argparse, subprocess, tempfile, json, re

p=argparse.ArgumentParser()
p.add_argument('--repo', type=Path, required=False,
               default=Path(__file__).resolve().parent.parents[2])
args=p.parse_args()
source=(args.repo/'main/web_server.c').read_text()
json_helper=source[source.index('static bool json_get_string('):
                   source.index('static esp_err_t download_get_handler(')]
api=source[source.index('static esp_err_t api_set_time_handler(httpd_req_t *req) {'):
           source.index('static esp_err_t clock_page_handler(httpd_req_t *req) {')]
prefix=r'''
#define _GNU_SOURCE
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <sys/time.h>
#include <errno.h>
#include "json_string.h"
typedef int esp_err_t;
typedef struct {size_t content_len, got, piece; const char *body;
 const char *origin, *host, *ctype;} httpd_req_t;
#define ESP_OK 0
#define ESP_FAIL -1
#define HTTPD_RESP_USE_STRLEN -1
#define HTTPD_400_BAD_REQUEST 400
#define HTTPD_403_FORBIDDEN 403
#define HTTPD_500_INTERNAL_SERVER_ERROR 500
#define ESP_ERR_NOT_FOUND 0x105
#define ESP_ERR_HTTPD_RESULT_TRUNC 0x106
#define ESP_LOGI(...) ((void)0)
static int status, sets, rtc_calls, fail_clock;
static time_t epoch_seen;
static char response[128];
#include <strings.h>
static int httpd_req_get_hdr_value_str(httpd_req_t *r,const char *f,char *v,size_t n){
 const char *s=NULL;
 if(!strcasecmp(f,"Origin"))s=r->origin;
 else if(!strcasecmp(f,"Host"))s=r->host;
 else if(!strcasecmp(f,"Content-Type"))s=r->ctype;
 else return ESP_ERR_NOT_FOUND;
 if(!s)return ESP_ERR_NOT_FOUND;
 size_t len=strlen(s);
 if(len+1>n){if(n){memcpy(v,s,n-1);v[n-1]=0;}return ESP_ERR_HTTPD_RESULT_TRUNC;}
 memcpy(v,s,len+1);return ESP_OK;
}
static int httpd_req_recv(httpd_req_t *r,char *b,size_t n){
 if(r->got>=r->content_len)return 0;
 if(n>r->piece)n=r->piece;
 memcpy(b,r->body+r->got,n);r->got+=n;return (int)n;
}
static int httpd_resp_send_err(httpd_req_t *r,int s,const char *msg){status=s;return 0;}
static int httpd_resp_set_type(httpd_req_t *r,const char *type){return 0;}
static int httpd_resp_send(httpd_req_t *r,const char *body,int size){snprintf(response,sizeof(response),"%s",body);return 0;}
static int fake_settimeofday(const struct timeval *tv,const void *tz){
 if(fail_clock)return -1;
 sets++;epoch_seen=tv->tv_sec;return 0;
}
/* Live serving identities for the sliced authority policy: the AP IP is
 * always served; the STA IP is empty (disconnected) in this fixture, so
 * only AP-IP and chillog.local origins pass here — STA coverage lives in
 * the HTTP transport tests. */
static const char *app_wifi_get_ap_ip(void){return "192.168.4.1";}
static int app_wifi_get_sta_ip(char *o,size_t n){if(o&&n)o[0]=0;return ESP_OK;}
static int pcf8563_set_time(struct tm *t){rtc_calls++;return -1;}
static int tz_inits;
void pcf8563_init_timezone(void){tz_inits++;}
#define settimeofday fake_settimeofday
'''
tests=r'''
static void run(const char *body,size_t chunk,int expected){
 status=200;response[0]=0;sets=rtc_calls=tz_inits=0;
 /* Documented non-browser client: no Origin/Content-Type, but the Host of
  * the identity it connected to (browsers always send Host too). */
 httpd_req_t r={.content_len=strlen(body),.piece=chunk,.body=body,.host="192.168.4.1"};
 api_set_time_handler(&r);assert(status==expected);
 if(expected==200){assert(sets==1);assert(rtc_calls==1);assert(tz_inits==1);assert(strstr(response,"true"));assert(r.got==r.content_len);}
 else {assert(sets==0);assert(tz_inits==0);}
}
static void run_h(const char *body,size_t chunk,int expected,
 const char *origin,const char *host,const char *ctype){
 status=200;response[0]=0;sets=rtc_calls=tz_inits=0;
 httpd_req_t r={.content_len=strlen(body),.piece=chunk,.body=body,
  .origin=origin,.host=host,.ctype=ctype};
 api_set_time_handler(&r);assert(status==expected);
 if(expected==200){assert(sets==1);assert(rtc_calls==1);assert(tz_inits==1);}
 else {assert(sets==0);assert(tz_inits==0);}
}
int main(void){
 run("{\"epoch\":\"1793014200\"}",1,200);
 assert(epoch_seen==1793014200);
 run("{\"epoch\":\"978307200\"}",128,200);
 run("{\"epoch\":\"4102444799\"}",3,200);
 run("{\"epoch\":\"0\"}",128,400);
 run("{\"epoch\":\"-1\"}",128,400);
 run("{\"epoch\":\"978307199\"}",128,400);
 run("{\"epoch\":\"4102444800\"}",128,400);
 run("{\"epoch\":\"1793014200garbage\"}",128,400);
 run("{\"epoch\":\"99999999999999999999999999\"}",128,400);
 run("{\"epoch\":1793014200}",128,400);
 run("{\"epoch\":\"\"}",128,400);
 run("{}",128,400);run("",128,400);
 char big[129];memset(big,'x',128);big[128]=0;run(big,128,400);
 fail_clock=1;run("{\"epoch\":\"1793014200\"}",128,500);
 /* Mutating-API policy on the clock endpoint: forged browser-simple
  * submissions 403 with the host clock untouched; legitimate same-origin
  * (AP-IP, mDNS) and Host-only non-browser clients pass. */
 fail_clock=0;
 run_h("{\"epoch\":\"1793014200\"}",128,403,
  "http://untrusted.example","192.168.4.1","text/plain");
 run_h("{\"epoch\":\"1793014200\"}",128,403,
  "http://untrusted.example","192.168.4.1","application/json");
 run_h("{\"epoch\":\"1793014200\"}",128,403,
  "null","192.168.4.1","application/json");
 run_h("{\"epoch\":\"1793014200\"}",128,200,
  "http://192.168.4.1","192.168.4.1","application/json");
 run_h("{\"epoch\":\"1793014200\"}",128,200,
  "http://chillog.local","chillog.local","application/json");
 puts("PASS: actual clock API helpers; fragmented reads, bounds, invalid epochs, failed clock, absent RTC. Host clock untouched.");
}
'''
with tempfile.TemporaryDirectory(prefix='chillog-clock-test-') as d:
    root=Path(d); path=root/'test.c';path.write_text(prefix+json_helper+api+tests)
    subprocess.run(['gcc','-std=c11','-O1','-g','-fsanitize=address,undefined',
                    '-fno-omit-frame-pointer','-I'+str(args.repo/'main'),
                    str(path),'-o',str(root/'test')],check=True)
    import os
    env=dict(os.environ,ASAN_OPTIONS='detect_leaks=0')
    subprocess.run([str(root/'test')],check=True,env=env)
print('Target /clock route and browser round-trip still require device verification.')
