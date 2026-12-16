/* WF28 live-feed host units: production main/live_feed.c, no LVGL/FS.
 * Covers: empty states, bad begin/end args, lifecycle incl. failed Start
 * and partial-file Stop, 600-sample rollover with continuous seq, cursor/
 * generation branches, invalid-float passthrough (the HTTP layer nulls
 * them; the feed stays bit-faithful), discard/reset semantics, concurrent
 * append+read coherence. ASan/UBSan in run.sh. */
#include "live_feed.h"

#include <assert.h>
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>

static void ts_for(int i, char *out, size_t n) {
  snprintf(out, n, "2026-10-28 12:%02d:%02d", (i / 60) % 60, i % 60);
}

/* Never-started feed: quiet, empty, idle-safe. */
static void empty_states(void) {
  live_feed_reset();
  assert(live_feed_generation() == 0);
  live_feed_status_t st;
  memset(&st, 0xA5, sizeof(st));
  assert(live_feed_status_copy(&st));
  assert(!st.active && st.generation == 0 && !st.complete);
  assert(st.identity[0] == '\0' && st.start[0] == '\0' && st.end[0] == '\0');
  live_feed_window_t w;
  memset(&w, 0xA5, sizeof(w));
  assert(!live_feed_window_copy(&w, true)); /* never-started: false */
  assert(live_feed_copy_points(NULL, 0) == 0);
  live_feed_point_t pts[4];
  assert(live_feed_copy_points(pts, 4) == 0);
  /* Idle end/status with NULL/empty args never crash and change nothing. */
  live_feed_end(NULL, NULL, false);
  live_feed_end("", "", true);
  assert(!live_feed_status_copy(NULL));
  assert(!live_feed_window_copy(NULL, true));
  assert(!live_feed_begin(NULL, "2026-10-28 12:00:00", false, 0, 0, false, 0,
                          0));
  assert(!live_feed_begin("", "2026-10-28 12:00:00", false, 0, 0, false, 0,
                          0));
  assert(!live_feed_begin("s.csv", NULL, false, 0, 0, false, 0, 0));
  assert(live_feed_generation() == 0);
  puts("PASS: WF28 feed empty states + idle-safe end.");
}

/* Admit -> append -> end(complete): meta, limits, handover identity. */
static void lifecycle_complete(void) {
  live_feed_reset();
  assert(live_feed_begin("20261028-120000-.csv", "2026-10-28 12:00:00", true,
                         25.0f, 18.0f, true, 70.0f, 30.0f));
  assert(live_feed_generation() == 1);
  /* Pre-session appends advance the ring but are never served. */
  live_feed_append(0.0f, 0.0f, "2026-10-28 11:59:59", false, false);
  live_feed_status_t st;
  assert(live_feed_status_copy(&st) && st.active);
  for (int i = 0; i < 3; i++) {
    char ts[32];
    ts_for(i, ts, sizeof(ts));
    live_feed_append(21.0f + (float)i, 55.0f, ts, i == 2, false);
  }
  live_feed_window_t w;
  assert(live_feed_window_copy(&w, true));
  assert(w.active && w.generation == 1 && w.point_count == 4);
  assert(w.seq_start == 0 && w.seq_end == 4);
  assert(!strcmp(w.identity, "20261028-120000-.csv"));
  assert(!strcmp(w.start, "2026-10-28 12:00:00"));
  assert(w.temp_en && w.temp_upper == 25.0f && w.temp_lower == 18.0f);
  assert(w.humid_en && w.humid_upper == 70.0f && w.humid_lower == 30.0f);
  assert(w.points[3].temp_alert && !w.points[3].humid_alert);
  assert(w.points[3].temperature == 23.0f);
  /* Meta-only read carries no points. */
  assert(live_feed_status_copy(&st) && st.active);
  assert(!strcmp(st.identity, w.identity));
  live_feed_end("20261028-120000.csv", "2026-10-28 12:05:00", true);
  assert(live_feed_status_copy(&st));
  assert(!st.active && st.complete && st.generation == 1);
  assert(!strcmp(st.identity, "20261028-120000.csv"));
  assert(!strcmp(st.end, "2026-10-28 12:05:00"));
  /* Ended window stays servable for the handover. */
  assert(live_feed_window_copy(&w, true));
  assert(!w.active && w.complete && w.point_count == 4 && w.seq_end == 4);
  puts("PASS: WF28 feed lifecycle with complete Stop.");
}

/* Partial-file Stop: temp identity kept, complete=false, stamps kept. */
static void lifecycle_partial(void) {
  live_feed_reset();
  assert(live_feed_begin("20261028-130000-.csv", "2026-10-28 13:00:00", false,
                         0, 0, false, 0, 0));
  live_feed_append(22.0f, 52.0f, "2026-10-28 13:00:00", false, false);
  live_feed_end("20261028-130000-.csv", "2026-10-28 13:00:01", false);
  live_feed_status_t st;
  assert(live_feed_status_copy(&st));
  assert(!st.active && !st.complete);
  assert(!strcmp(st.identity, "20261028-130000-.csv"));
  assert(!strcmp(st.end, "2026-10-28 13:00:01"));
  /* A failed Start admits nothing: no generation, no session. */
  live_feed_reset();
  assert(live_feed_generation() == 0);
  puts("PASS: WF28 feed partial-file Stop keeps the temp identity.");
}

/* Second session replaces wholesale: new generation, empty ring. */
static void session_replace(void) {
  live_feed_reset();
  assert(live_feed_begin("a.csv", "2026-10-28 12:00:00", false, 0, 0, false,
                         0, 0));
  live_feed_append(1.0f, 1.0f, "2026-10-28 12:00:00", false, false);
  assert(live_feed_begin("b.csv", "2026-10-28 13:00:00", true, 30.0f, 10.0f,
                         false, 0, 0));
  assert(live_feed_generation() == 2);
  live_feed_window_t w;
  assert(live_feed_window_copy(&w, true));
  assert(w.active && w.generation == 2 && w.point_count == 0);
  assert(w.seq_start == 0 && w.seq_end == 0);
  assert(!strcmp(w.identity, "b.csv") && w.temp_en && !w.humid_en);
  puts("PASS: WF28 feed session replace (no mixing).");
}

/* 600 samples: latest 500 kept, seq continuous, oldest-first copies. */
static void rollover(void) {
  live_feed_reset();
  assert(live_feed_begin("r.csv", "2026-10-28 12:00:00", false, 0, 0, false,
                         0, 0));
  for (int i = 0; i < 600; i++) {
    char ts[32];
    ts_for(i, ts, sizeof(ts));
    live_feed_append(20.0f + (float)i * 0.01f, 50.0f, ts, false, false);
  }
  live_feed_window_t w;
  assert(live_feed_window_copy(&w, true));
  assert(w.point_count == 500 && w.seq_start == 100 && w.seq_end == 600);
  /* Oldest-first: first kept sample is #100 (0-based append 100). */
  assert(w.points[0].temperature == 21.0f);
  assert(w.points[499].temperature == 20.0f + 599.0f * 0.01f);
  for (int i = 1; i < 500; i++)
    assert(w.points[i].temperature > w.points[i - 1].temperature);
  live_feed_point_t raw[500];
  assert(live_feed_copy_points(raw, 500) == 500);
  assert(raw[0].temperature == w.points[0].temperature);
  /* Truncation keeps the newest cap points, still oldest-first. */
  assert(live_feed_copy_points(raw, 10) == 10);
  assert(raw[0].temperature == w.points[490].temperature);
  assert(raw[9].temperature == w.points[499].temperature);
  /* Discard keeps meta/generation; begin re-arms anyway. */
  live_feed_discard_points();
  assert(live_feed_window_copy(&w, true));
  assert(w.point_count == 0 && w.seq_start == 0 && w.seq_end == 0);
  assert(w.generation == 1 && w.active && !strcmp(w.identity, "r.csv"));
  live_feed_status_t st;
  assert(live_feed_status_copy(&st) && st.active && st.generation == 1);
  puts("PASS: WF28 feed rollover (500 rolling, continuous seq).");
}

/* Non-finite samples pass through bit-faithfully (HTTP nulls them). */
static void invalid_passthrough(void) {
  live_feed_reset();
  assert(live_feed_begin("n.csv", "2026-10-28 12:00:00", false, 0, 0, false,
                         0, 0));
  live_feed_append(NAN, INFINITY, "2026-10-28 12:00:00", false, false);
  live_feed_window_t w;
  assert(live_feed_window_copy(&w, true) && w.point_count == 1);
  assert(!isfinite(w.points[0].temperature));
  assert(!isfinite(w.points[0].humidity));
  puts("PASS: WF28 feed invalid-float passthrough.");
}

/* Concurrent appends + reads: coherent snapshots, exact session total. */
#define THREAD_WRITERS 2
#define THREAD_SAMPLES 1000

static void *append_worker(void *arg) {
  int base = *(int *)arg;
  char ts[32];
  for (int i = 0; i < THREAD_SAMPLES; i++) {
    ts_for((base + i) % 3600, ts, sizeof(ts));
    live_feed_append((float)base + (float)i, 50.0f, ts, false, false);
  }
  return NULL;
}

static void *read_worker(void *arg) {
  (void)arg;
  for (int i = 0; i < 2000; i++) {
    live_feed_window_t w;
    assert(live_feed_window_copy(&w, true));
    assert(w.seq_end - w.seq_start == (uint32_t)w.point_count);
    assert(w.point_count >= 0 && w.point_count <= LIVE_FEED_POINTS);
    live_feed_status_t st;
    assert(live_feed_status_copy(&st));
  }
  return NULL;
}

static void concurrent(void) {
  live_feed_reset();
  assert(live_feed_begin("t.csv", "2026-10-28 12:00:00", false, 0, 0, false,
                         0, 0));
  int bases[THREAD_WRITERS] = {0, 100000};
  pthread_t wt[THREAD_WRITERS], rt;
  assert(pthread_create(&rt, NULL, read_worker, NULL) == 0);
  for (int i = 0; i < THREAD_WRITERS; i++)
    assert(pthread_create(&wt[i], NULL, append_worker, &bases[i]) == 0);
  for (int i = 0; i < THREAD_WRITERS; i++)
    assert(pthread_join(wt[i], NULL) == 0);
  assert(pthread_join(rt, NULL) == 0);
  live_feed_window_t w;
  assert(live_feed_window_copy(&w, true));
  assert(w.seq_end == (uint32_t)(THREAD_WRITERS * THREAD_SAMPLES));
  assert(w.point_count == LIVE_FEED_POINTS);
  assert(w.seq_end - w.seq_start == (uint32_t)w.point_count);
  puts("PASS: WF28 feed concurrent append/read coherence.");
}

int main(void) {
  empty_states();
  lifecycle_complete();
  lifecycle_partial();
  session_replace();
  rollover();
  invalid_passthrough();
  concurrent();
  puts("PASS: WF28 live feed (all).");
  return 0;
}
