#pragma once
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/time.h>
#include <dirent.h>

typedef int esp_err_t;
typedef void *httpd_handle_t;
#define ESP_OK 0
#define ESP_FAIL -1
#define ESP_ERR_NO_MEM 0x101
#define ESP_ERR_INVALID_ARG 0x102
#define ESP_ERR_INVALID_STATE 0x103
#define ESP_ERR_NOT_FOUND 0x105
#define ESP_ERR_HTTPD_RESULT_TRUNC 0x106
#define HTTPD_RESP_USE_STRLEN -1
#define HTTPD_400_BAD_REQUEST 400
#define HTTPD_403_FORBIDDEN 403
#define HTTPD_500_INTERNAL_SERVER_ERROR 500
#define HTTP_GET 0
#define HTTP_POST 1
#define MALLOC_CAP_SPIRAM 1
#define MALLOC_CAP_8BIT 2
#define MALLOC_CAP_INTERNAL 4
#define EXT_RAM_BSS_ATTR
#define pdMS_TO_TICKS(ms) (ms)
#define ESP_LOGI(tag, ...) ((void)(tag))
#define ESP_LOGW(tag, ...) ((void)(tag))
#define ESP_LOGE(tag, ...) ((void)(tag))

typedef struct httpd_req {
  const char *uri;
  size_t content_len;
  const char *body;
  size_t got, piece;
  /* Request headers under test (NULL = absent). Production reads these
   * through httpd_req_get_hdr_value_str for the mutating-API policy. */
  const char *origin;
  const char *host;
  const char *ctype;
} httpd_req_t;
typedef struct {
  const char *uri;
  int method;
  esp_err_t (*handler)(httpd_req_t *);
} httpd_uri_t;
typedef struct {
  unsigned stack_size, max_uri_handlers;
  bool lru_purge_enable;
  bool (*uri_match_fn)(const char *, const char *, size_t);
} httpd_config_t;
#define HTTPD_DEFAULT_CONFIG() { .stack_size=4096, .max_uri_handlers=8 }

esp_err_t httpd_start(httpd_handle_t *, const httpd_config_t *);
esp_err_t httpd_stop(httpd_handle_t);
esp_err_t httpd_register_uri_handler(httpd_handle_t, const httpd_uri_t *);
bool httpd_uri_match_wildcard(const char *, const char *, size_t);
esp_err_t httpd_resp_set_type(httpd_req_t *, const char *);
esp_err_t httpd_resp_set_hdr(httpd_req_t *, const char *, const char *);
esp_err_t httpd_resp_set_status(httpd_req_t *, const char *);
esp_err_t httpd_resp_send(httpd_req_t *, const char *, ssize_t);
esp_err_t httpd_resp_send_chunk(httpd_req_t *, const char *, ssize_t);
esp_err_t httpd_resp_send_err(httpd_req_t *, int, const char *);
esp_err_t httpd_resp_send_404(httpd_req_t *);
esp_err_t httpd_req_get_hdr_value_str(httpd_req_t *, const char *, char *, size_t);
int httpd_req_recv(httpd_req_t *, char *, size_t);
const char *esp_err_to_name(esp_err_t);
void *heap_caps_malloc(size_t, unsigned);
void heap_caps_free(void *);
size_t heap_caps_get_largest_free_block(unsigned);
unsigned esp_get_free_internal_heap_size(void);
int64_t esp_timer_get_time(void);
void vTaskDelay(unsigned);
/* WF28 single-threaded fixture mutex: the HTTP cases never race the feed
 * (concurrent append/read is proven in tests/host/live with real threads),
 * so take/give always succeed without a pthread dependency here. */
typedef void *SemaphoreHandle_t;
#define pdTRUE 1
#define pdFALSE 0
#define portMAX_DELAY 0xFFFFFFFFu
SemaphoreHandle_t xSemaphoreCreateMutex(void);
int xSemaphoreTake(SemaphoreHandle_t, unsigned);
int xSemaphoreGive(SemaphoreHandle_t);
DIR *fixture_opendir(const char *);
struct dirent *fixture_readdir(DIR *);
int fixture_closedir(DIR *);
FILE *fixture_fopen(const char *, const char *);
