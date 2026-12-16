/* See live_feed.h for the ownership contract. */

#include "live_feed.h"

#include <stdio.h>
#include <string.h>

#include "esp_attr.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

/* PSRAM-resident rolling ring: one bounded 500-point block, the same budget
 * as the TFT rolling view. No per-point allocation, no unbounded growth. */
static EXT_RAM_BSS_ATTR live_feed_point_t s_ring[LIVE_FEED_POINTS];
static uint32_t s_count = 0;   /* valid points in s_ring (<= LIVE_FEED_POINTS) */
static uint32_t s_seq = 0;     /* total samples this session (monotonic) */
static uint32_t s_generation = 0;
static bool s_active = false;
static char s_identity[128];
static char s_start[20];
static char s_end[20];
static bool s_complete = false;
static bool s_temp_en = false, s_humid_en = false;
static float s_temp_upper = 0.0f, s_temp_lower = 0.0f;
static float s_humid_upper = 0.0f, s_humid_lower = 0.0f;

static SemaphoreHandle_t s_mux = NULL;

/* Take with explicit failure: no mutex (never initialized or creation
 * failed) or a refused take means the caller must not touch shared
 * state. Callers return their failure value; nothing is retried here. */
static bool feed_take(void) {
  if (!s_mux)
    return false;
  return xSemaphoreTake(s_mux, portMAX_DELAY) == pdTRUE;
}

static void feed_give(void) { xSemaphoreGive(s_mux); }

void live_feed_ensure(void) {
  if (!s_mux)
    s_mux = xSemaphoreCreateMutex();
}

uint32_t live_feed_generation(void) { return s_generation; }

void live_feed_append(float temp, float hum, const char *timestamp,
                      bool temp_alert, bool humid_alert) {
  if (!feed_take())
    return; /* unsynchronized: drop the sample, never tear the ring */
  if (s_count >= LIVE_FEED_POINTS) {
    memmove(&s_ring[0], &s_ring[1],
            sizeof(s_ring[0]) * (LIVE_FEED_POINTS - 1));
    s_count = LIVE_FEED_POINTS - 1;
  }
  live_feed_point_t *p = &s_ring[s_count++];
  if (timestamp) {
    strncpy(p->timestamp, timestamp, sizeof(p->timestamp) - 1);
    p->timestamp[sizeof(p->timestamp) - 1] = '\0';
  } else {
    p->timestamp[0] = '\0';
  }
  p->temperature = temp;
  p->humidity = hum;
  p->temp_alert = temp_alert;
  p->humid_alert = humid_alert;
  s_seq++;
  feed_give();
}

bool live_feed_begin(const char *identity, const char *start_stamp,
                     bool temp_en, float temp_upper, float temp_lower,
                     bool humid_en, float humid_upper, float humid_lower) {
  if (!identity || !identity[0] || !start_stamp)
    return false;
  if (!feed_take())
    return false; /* never report an admitted session unsynchronized */
  if (s_generation == UINT32_MAX)
    s_generation = 1;
  else
    s_generation++;
  s_count = 0;
  s_seq = 0;
  s_active = true;
  s_complete = false;
  s_end[0] = '\0';
  snprintf(s_identity, sizeof(s_identity), "%s", identity);
  snprintf(s_start, sizeof(s_start), "%s", start_stamp);
  s_temp_en = temp_en;
  s_temp_upper = temp_upper;
  s_temp_lower = temp_lower;
  s_humid_en = humid_en;
  s_humid_upper = humid_upper;
  s_humid_lower = humid_lower;
  feed_give();
  return true;
}

void live_feed_end(const char *identity_or_null, const char *end_stamp_or_null,
                   bool complete) {
  if (!feed_take())
    return;
  if (identity_or_null && identity_or_null[0])
    snprintf(s_identity, sizeof(s_identity), "%s", identity_or_null);
  if (end_stamp_or_null)
    snprintf(s_end, sizeof(s_end), "%s", end_stamp_or_null);
  s_complete = complete;
  s_active = false;
  feed_give();
}

bool live_feed_status_copy(live_feed_status_t *out) {
  if (!out)
    return false;
  if (!feed_take())
    return false;
  out->active = s_active;
  out->generation = s_generation;
  memcpy(out->identity, s_identity, sizeof(out->identity));
  memcpy(out->start, s_start, sizeof(out->start));
  memcpy(out->end, s_end, sizeof(out->end));
  out->complete = s_complete;
  out->temp_en = s_temp_en;
  out->humid_en = s_humid_en;
  out->temp_upper = s_temp_upper;
  out->temp_lower = s_temp_lower;
  out->humid_upper = s_humid_upper;
  out->humid_lower = s_humid_lower;
  feed_give();
  return true;
}

bool live_feed_window_copy(live_feed_window_t *out, bool with_points) {
  if (!out)
    return false;
  if (!feed_take())
    return false;
  out->active = s_active;
  out->generation = s_generation;
  memcpy(out->identity, s_identity, sizeof(out->identity));
  memcpy(out->start, s_start, sizeof(out->start));
  memcpy(out->end, s_end, sizeof(out->end));
  out->complete = s_complete;
  out->temp_en = s_temp_en;
  out->humid_en = s_humid_en;
  out->temp_upper = s_temp_upper;
  out->temp_lower = s_temp_lower;
  out->humid_upper = s_humid_upper;
  out->humid_lower = s_humid_lower;
  out->seq_end = s_seq;
  out->point_count = (int)s_count;
  out->seq_start = (s_seq >= s_count) ? s_seq - s_count : 0;
  if (with_points && s_count > 0)
    memcpy(out->points, s_ring, sizeof(out->points[0]) * s_count);
  feed_give();
  return s_generation != 0;
}

int live_feed_copy_points(live_feed_point_t *dst, int cap) {
  if (!dst || cap <= 0)
    return 0;
  if (!feed_take())
    return 0;
  int n = (int)s_count;
  if (n > cap)
    n = cap;
  for (int i = 0; i < n; i++)
    dst[i] = s_ring[s_count - (uint32_t)n + (uint32_t)i];
  feed_give();
  return n;
}

void live_feed_reset(void) {
  /* Boot/test explicit init (single-threaded). On creation failure there
   * is nothing to synchronize with: leave state untouched so later calls
   * keep failing safe instead of running unsynchronized. */
  live_feed_ensure();
  if (!feed_take())
    return;
  s_count = 0;
  s_seq = 0;
  s_generation = 0;
  s_active = false;
  s_identity[0] = '\0';
  s_start[0] = '\0';
  s_end[0] = '\0';
  s_complete = false;
  s_temp_en = s_humid_en = false;
  s_temp_upper = s_temp_lower = 0.0f;
  s_humid_upper = s_humid_lower = 0.0f;
  feed_give();
}

void live_feed_discard_points(void) {
  if (!feed_take())
    return;
  s_count = 0;
  s_seq = 0;
  feed_give();
}
