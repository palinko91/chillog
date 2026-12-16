#define _POSIX_C_SOURCE 200809L
#include "log_period.h"
#include <ctype.h>
#include <string.h>

typedef struct {
  char start[20], end[20], first[20], last[20];
  bool has_start, has_end, active;
} period_t;
static period_t s_selected, s_active;
static char s_selected_name[256], s_active_name[256];
static bool s_have_selection;

bool log_period_valid_stamp(const char *s) {
  if (!s || strlen(s) != 19) return false;
  for (int i = 0; i < 19; ++i) {
    char sep = i == 4 || i == 7 ? '-' : i == 10 ? ' ' :
               i == 13 || i == 16 ? ':' : 0;
    if (sep ? s[i] != sep : !isdigit((unsigned char)s[i])) return false;
  }
  int y, m, d, h, n, sec;
  if (sscanf(s, "%4d-%2d-%2d %2d:%2d:%2d", &y, &m, &d, &h, &n, &sec) != 6 ||
      y <= 2000 || m < 1 || m > 12 || d < 1 || h > 23 || n > 59 || sec > 59)
    return false;
  static const int days[] = {31,28,31,30,31,30,31,31,30,31,30,31};
  int max = days[m - 1] + (m == 2 && y % 4 == 0 && (y % 100 || y % 400 == 0));
  return d <= max;
}
void log_period_wall_time(time_t now, char out[20]) {
  struct tm t;
  out[0] = '\0';
  if (localtime_r(&now, &t) && t.tm_year > 100) {
    if (!strftime(out, 20, "%Y-%m-%d %H:%M:%S", &t) ||
        !log_period_valid_stamp(out)) out[0] = '\0';
  }
}
int log_period_write(FILE *f, bool ending, const char *stamp) {
  if (!f) return -1;
  return fprintf(f, "# chillog.%s=%s\n", ending ? "end" : "start",
                 log_period_valid_stamp(stamp) ? stamp : "unknown") < 0 ? -1 : 0;
}
static const char *base_name(const char *path) {
  const char *s = path ? strrchr(path, '/') : NULL;
  return s ? s + 1 : path ? path : "";
}
static void set_stamp(char out[20], const char *s) {
  snprintf(out, 20, "%s", log_period_valid_stamp(s) ? s : "");
}
void log_period_clear_selection(void) {
  memset(&s_selected, 0, sizeof(s_selected));
  s_selected_name[0] = '\0';
  s_have_selection = false;
}
void log_period_begin(const char *path, const char *stamp) {
  memset(&s_active, 0, sizeof(s_active));
  set_stamp(s_active.start, stamp);
  s_active.has_start = s_active.active = true;
  snprintf(s_active_name, sizeof(s_active_name), "%s", base_name(path));
  snprintf(s_selected_name, sizeof(s_selected_name), "%s", s_active_name);
  s_selected = s_active;
  s_have_selection = true;
}
static void sync_active(void) {
  if (s_have_selection && !strcmp(s_selected_name, s_active_name))
    s_selected = s_active;
}
bool log_period_select_active(void) {
  if (!s_active_name[0]) return false;
  snprintf(s_selected_name, sizeof(s_selected_name), "%s", s_active_name);
  s_selected = s_active;
  s_have_selection = true;
  return true;
}
void log_period_sample(const char *stamp) {
  if (!s_active.active) return;
  if (log_period_valid_stamp(stamp)) {
    if (!s_active.first[0]) set_stamp(s_active.first, stamp);
    set_stamp(s_active.last, stamp);
  }
  sync_active();
}
void log_period_finish(const char *stamp, bool complete) {
  if (!s_active.active) return;
  set_stamp(s_active.end, complete ? stamp : NULL);
  s_active.has_end = complete;
  s_active.active = false;
  sync_active();
}
/* WF13: snapshot parsing is byte-identical to the selection path below.
 * Helpers take the snapshot type so the worker never touches globals. */
static void snap_parse_line(log_period_snapshot_t *p, char *line) {
  line[strcspn(line, "\r\n")] = '\0';
  if (!strncmp(line, "# chillog.start=", 16)) {
    p->has_start = true; set_stamp(p->start, line + 16);
  } else if (!strncmp(line, "# chillog.end=", 14)) {
    p->has_end = true; set_stamp(p->end, line + 14);
  } else if (strlen(line) >= 20 && line[19] == ',') {
    char stamp[20]; memcpy(stamp, line, 19); stamp[19] = '\0';
    if (log_period_valid_stamp(stamp)) {
      if (!p->first[0]) set_stamp(p->first, stamp);
      set_stamp(p->last, stamp);
    }
  }
}
static void snap_scan_chunk(log_period_snapshot_t *p, char *buf, bool skip_first) {
  char *line = buf;
  if (skip_first) {
    char *nl = strchr(line, '\n');
    if (!nl) return;
    line = nl + 1;
  }
  while (*line) {
    char *nl = strchr(line, '\n');
    if (!nl) break; /* A truncated footer/record never proves a completed end. */
    *nl = '\0';
    snap_parse_line(p, line);
    line = nl + 1;
  }
}
bool log_period_read_snapshot(FILE *f, log_period_snapshot_t *out) {
  if (!f || !out) return false;
  long saved = ftell(f);
  if (saved < 0) return false;
  memset(out, 0, sizeof(*out));
  char buf[2049];
  if (!fseek(f, 0, SEEK_END)) {
    long size = ftell(f);
    if (size >= 0 && !fseek(f, 0, SEEK_SET)) {
      size_t n = fread(buf, 1, 2048, f); buf[n] = '\0';
      snap_scan_chunk(out, buf, false);
      if (size > 2048 && !fseek(f, size - 2048, SEEK_SET)) {
        char first[20]; memcpy(first, out->first, sizeof(first));
        n = fread(buf, 1, 2048, f); buf[n] = '\0';
        snap_scan_chunk(out, buf, true);
        memcpy(out->first, first, sizeof(first));
      }
    }
  }
  clearerr(f);
  if (fseek(f, saved, SEEK_SET)) return false;
  return true;
}
void log_period_apply_snapshot(const log_period_snapshot_t *snap,
                               const char *filename) {
  /* UI-lock only: publishes a worker snapshot. Preserves the exact
   * Start/End, Data/to, unsynchronized-ID_ and active-recording semantics
   * of log_period_select (active name match mirrors live state). */
  log_period_clear_selection();
  if (!snap || !filename) return;
  memcpy(s_selected.start, snap->start, sizeof(s_selected.start));
  memcpy(s_selected.end, snap->end, sizeof(s_selected.end));
  memcpy(s_selected.first, snap->first, sizeof(s_selected.first));
  memcpy(s_selected.last, snap->last, sizeof(s_selected.last));
  s_selected.has_start = snap->has_start;
  s_selected.has_end = snap->has_end;
  s_selected.active = false;
  s_have_selection = true;
  snprintf(s_selected_name, sizeof(s_selected_name), "%s", base_name(filename));
  if (s_active.active && !strcmp(s_selected_name, s_active_name))
    s_selected = s_active;
}
void log_period_select(FILE *f, const char *filename) {
  /* Synchronous path (boot/legacy load_csv): identical bytes via the shared
   * snapshot helpers, then the same active override. No behavior change. */
  log_period_clear_selection();
  if (!f || !filename) return;
  log_period_snapshot_t snap;
  memset(&snap, 0, sizeof(snap));
  if (!log_period_read_snapshot(f, &snap)) {
    log_period_clear_selection();
    return;
  }
  log_period_apply_snapshot(&snap, filename);
}
void log_period_format(char *out, size_t n) {
  if (!out || !n) return;
  if (!s_have_selection) { snprintf(out, n, "No recording selected"); return; }
  const period_t *p = &s_selected;
  if (p->has_start) {
    const char *end = p->active ? "Recording..." : p->has_end ?
        (p->end[0] ? p->end : "Time not set") : "Not recorded";
    snprintf(out, n, "Start  %s\nEnd   %s", p->start[0] ? p->start : "Time not set", end);
  } else if (p->first[0] && p->last[0]) {
    /* Historical files have sample times, not exact button-event times. */
    snprintf(out, n, "Data  %s\nto     %s", p->first, p->last);
  } else {
    snprintf(out, n, "Time not set\nSync: chillog.local/clock");
  }
}
/* WF15 live/history ownership: read-only identity accessors. Callers hold
 * the LVGL lock (UI task) or run before the sensor task starts; the worker
 * never calls these (recording state stays out of the scan path). */
bool log_period_is_active(void) { return s_active.active; }
void log_period_active_name(char *out, size_t n) {
  if (!out || !n) return;
  snprintf(out, n, "%s", s_active_name);
}
void log_period_selected_name(char *out, size_t n) {
  if (!out || !n) return;
  snprintf(out, n, "%s", s_have_selection ? s_selected_name : "");
}
void log_period_active_renamed(const char *new_path) {
  /* Stop-time temp-to-final transition: the active identity follows the
   * rename; a selection tracking the active temp file follows it too, so a
   * history selection stays exactly where the user left it. */
  if (!new_path || !new_path[0]) return;
  const char *final_name = base_name(new_path);
  bool tracked = s_have_selection && !strcmp(s_selected_name, s_active_name);
  snprintf(s_active_name, sizeof(s_active_name), "%s", final_name);
  if (tracked) {
    snprintf(s_selected_name, sizeof(s_selected_name), "%s", final_name);
    sync_active();
  }
}
