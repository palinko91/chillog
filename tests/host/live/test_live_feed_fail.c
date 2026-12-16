/* WF28 feed allocation-failure units: with mutex creation forced to NULL
 * the feed must fail safe — no crash, no shared-state access, explicit
 * failure values, generation stays 0. Production main/live_feed.c, no
 * LVGL/FS. ASan/UBSan in run.sh. */
#include "live_feed.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

int main(void) {
  /* Reset cannot initialize: no-op, nothing to synchronize with. */
  live_feed_reset();
  assert(live_feed_generation() == 0);
  /* Begin must not report an admitted session. */
  assert(!live_feed_begin("s.csv", "2026-10-28 12:00:00", true, 25.0f, 18.0f,
                          true, 70.0f, 30.0f));
  assert(live_feed_generation() == 0);
  /* Appends drop silently; end/discard are no-ops; no crash. */
  live_feed_append(21.0f, 55.0f, "2026-10-28 12:00:00", false, false);
  live_feed_end("s.csv", "2026-10-28 12:00:01", true);
  live_feed_discard_points();
  assert(live_feed_generation() == 0);
  /* All readers report failure, never half-filled state. */
  live_feed_status_t st;
  memset(&st, 0xA5, sizeof(st));
  assert(!live_feed_status_copy(&st));
  assert(!live_feed_status_copy(NULL));
  live_feed_window_t w;
  assert(!live_feed_window_copy(&w, true));
  assert(!live_feed_window_copy(NULL, true));
  live_feed_point_t p[2];
  assert(live_feed_copy_points(p, 2) == 0);
  assert(live_feed_copy_points(NULL, 2) == 0);
  /* Recorder/CSV behavior is untouched by feed failure: begin simply
   * refuses, the session file path is unaffected (poll keeps recording). */
  puts("PASS: WF28 feed fails safe without a mutex.");
  return 0;
}
