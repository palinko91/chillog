#pragma once
#include <stdbool.h>
#include <stdint.h>
static inline int64_t esp_timer_get_time(void) { return 0; }
#include <stdint.h>
typedef void *esp_timer_handle_t;
typedef enum { ESP_TIMER_TASK = 0 } esp_timer_dispatch_t;
typedef struct {
  void (*callback)(void *);
  void *arg;
  esp_timer_dispatch_t dispatch_method;
  const char *name;
  bool skip_unhandled_events;
} esp_timer_create_args_t;
static inline int esp_timer_create(const esp_timer_create_args_t *a, esp_timer_handle_t *b) {*b=(void *)1;return 0;}
static inline int esp_timer_stop(esp_timer_handle_t a) {return 0;}
static inline int esp_timer_start_once(esp_timer_handle_t a, uint64_t b) {return 0;}
static inline int esp_timer_start_periodic(esp_timer_handle_t a, uint64_t b) {return 0;}
#ifndef ESP_ERROR_CHECK
#define ESP_ERROR_CHECK(x) do { int __e = (x); (void)__e; } while (0)
#endif
