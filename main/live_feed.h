/* Browser LIVE follow feed (WF28).
 *
 * Single bounded owner of the active recording's rolling samples and
 * session identity, shared by the TFT chart path and the website without
 * LVGL/EEZ access. The sensor task appends through chart_manager_add_point;
 * the chart view and the HTTP snapshot both read from here.
 *
 * This header is intentionally LVGL/EEZ/FS-free (libc only) so the HTTP
 * handler can include it without dragging the display stack into the
 * web server TU or its host fixture.
 *
 * Locking: one private FreeRTOS mutex, held only across bounded
 * copies/scans (never across FS, LVGL, EEZ or network sends). Producers
 * (sensor task, recorder poll) and readers (HTTP task) never block each
 * other beyond a memcpy. Lock order with the chart mutex is always
 * chart->feed (add/show paths); the feed never takes the chart lock, so
 * no inversion is possible. The recorder poll runs under the LVGL lock
 * and only takes the feed mutex (LVGL->feed), consistent with that order.
 *
 * Mutex lifecycle (explicit, never blind): live_feed_reset() creates it
 * (boot, single-threaded). The chart paths may also create it, but only
 * while holding the chart mutex (serialized, no race). The poll and HTTP
 * paths never create — they require boot init and fail safe without it.
 * Every accessor verifies acquisition success before touching shared
 * state: void calls return without effect, value calls return their
 * failure value (begin false, copies 0/false). Creation is attempted
 * only by reset/ensure, never on the data path.
 *
 * Session identity: generation bumps on every admitted Start (never
 * reused, never reset except at boot/reset); the HTTP cursor pairs
 * (gen, seq) so a new recording can never mix points with the previous
 * session. The Stopped session keeps its final (or temp, when incomplete)
 * identity for the one-time handover, then goes quiet.
 */

#ifndef CHILLOG_LIVE_FEED_H
#define CHILLOG_LIVE_FEED_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Rolling window budget: mirrors the TFT 500-point rolling view. */
#define LIVE_FEED_POINTS 500

/* One live sample. Timestamps are recorded wall-clock strings;
 * alerts ride as bools (the TFT keeps its own "1"/"" string form). */
typedef struct {
  char timestamp[32];
  float temperature;
  float humidity;
  bool temp_alert;
  bool humid_alert;
} live_feed_point_t;

/* Coherent snapshot: session metadata plus a bounded oldest-first window.
 * seq_end - seq_start == point_count always; seq_end is also the session
 * sample total (the ring resets on every admitted Start). */
typedef struct {
  bool active;
  uint32_t generation;
  char identity[128];
  char start[20];
  char end[20];
  bool complete;
  bool temp_en, humid_en;
  float temp_upper, temp_lower, humid_upper, humid_lower;
  uint32_t seq_start, seq_end;
  int point_count;
  live_feed_point_t points[LIVE_FEED_POINTS];
} live_feed_window_t;

/* Generation counter (monotonic; 0 means no session yet). Lock-free read
 * for seqlock-style staleness checks; writers hold the feed mutex. */
uint32_t live_feed_generation(void);

/* Append one valid sample (sensor task, via chart_manager_add_point).
 * Samples before any admitted session still advance the ring but are
 * never served (active stays false until live_feed_begin). */
void live_feed_append(float temp, float hum, const char *timestamp,
                      bool temp_alert, bool humid_alert);

/* Admit a session: bump generation, reset ring/seq, store identity, start
 * stamp and the recording's captured limits. Rejects NULL identity/start.
 * A second begin for a new recording replaces the previous session. */
bool live_feed_begin(const char *identity, const char *start_stamp,
                     bool temp_en, float temp_upper, float temp_lower,
                     bool humid_en, float humid_upper, float humid_lower);

/* End the active session (Stop, or write failure with complete=false).
 * Keeps the final (or temp, when partial) identity, end stamp and
 * completion flag for the one-time handover. Safe to call when idle. */
void live_feed_end(const char *identity_or_null, const char *end_stamp_or_null,
                   bool complete);

/* Meta-only read for availability probing (no points copied). */
typedef struct {
  bool active;
  uint32_t generation;
  char identity[128];
  char start[20];
  char end[20];
  bool complete;
  bool temp_en, humid_en;
  float temp_upper, temp_lower, humid_upper, humid_lower;
} live_feed_status_t;

bool live_feed_status_copy(live_feed_status_t *out);

/* Coherent bounded window for one HTTP poll. With with_points, copies the
 * whole rolling ring (oldest first, at most LIVE_FEED_POINTS) under the
 * feed mutex; callers must not hold other locks. The HTTP handler streams
 * only the cursor range from this snapshot. Returns false only on bad
 * arguments or a never-started feed. */
bool live_feed_window_copy(live_feed_window_t *out, bool with_points);

/* Oldest-first raw copy of the rolling ring for the TFT live view
 * (chart_manager_show_live owns the conversion to chart rows). When the
 * ring holds more than cap, the newest cap points are copied, still in
 * oldest-first order. Returns the copied count. Lock order: caller holds
 * the chart lock. */
int live_feed_copy_points(live_feed_point_t *dst, int cap);

/* Boot/test-only full reset: creates the mutex and zeroes generation,
 * activity, meta and points. Production calls this once from
 * chart_manager_init (single-threaded); without it every other call
 * fails safe. If creation fails there is nothing to synchronize with,
 * so the reset cannot run either — all later calls keep failing safe. */
void live_feed_reset(void);

/* Create the feed mutex if missing. Call ONLY at boot (single-threaded,
 * via live_feed_reset) or while holding the chart mutex — never from the
 * poll or HTTP paths, where concurrent creation could build two mutexes.
 * Lets chart-owned paths work without a separate boot call (host visual
 * harness); the poll/HTTP paths stay on explicit boot init. */
void live_feed_ensure(void);

/* Discard buffered points and the seq counter while keeping
 * generation/identity/meta/active. The session Start path owns this:
 * chart_manager_clear calls it so a Start never inherits pre-session
 * appends; live_feed_begin (right after) re-arms the session. */
void live_feed_discard_points(void);

#ifdef __cplusplus
}
#endif

#endif /* CHILLOG_LIVE_FEED_H */
