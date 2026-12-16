/* See log_session.h for the session-file naming policy. */

#include "log_session.h"

#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

static bool name_has_separator(const char *s) {
  return s && strchr(s, '/') != NULL;
}

/* SPIFFS object-name budget for a candidate basename (no directory part):
 * strlen("/logs/") + strlen(base) + 1 (NUL) must fit in
 * LOG_SESSION_SPIFFS_OBJ_NAME_LEN. True when the candidate fits. */
static bool spiffs_name_fits(const char *base) {
  if (!base) {
    return false;
  }
  size_t need = (size_t)LOG_SESSION_SPIFFS_DIR_LEN + strlen(base) + 1;
  return need <= (size_t)LOG_SESSION_SPIFFS_OBJ_NAME_LEN;
}

/* Probe one candidate: 0 + *free_sel set when the name is genuinely free,
 * -1 when the name is taken (caller tries the next suffix) or when the
 * probe itself is unreliable (non-ENOENT errno: only a true not-found
 * result may establish "free"). */
static int probe_candidate(const char *candidate, bool *free_sel) {
  struct stat st;
  if (stat(candidate, &st) == 0) {
    *free_sel = false;
    return 0;
  }
  if (errno == ENOENT) {
    *free_sel = true;
    return 0;
  }
  return -1;
}

int log_session_unique_path(const char *dir, const char *start,
                            const char *end, char *out, size_t out_len) {
  if (!dir || !*dir || !start || !*start || !end || !*end || !out ||
      out_len == 0) {
    return -1;
  }
  if (name_has_separator(start) || name_has_separator(end)) {
    return -1;
  }

  for (int attempt = 0; attempt <= LOG_SESSION_MAX_SUFFIX; attempt++) {
    char base[128];
    int m;
    if (attempt == 0) {
      m = snprintf(base, sizeof(base), "%s-%s.csv", start, end);
    } else {
      /* First collision becomes _2, then _3, ... */
      m = snprintf(base, sizeof(base), "%s-%s_%d.csv", start, end,
                   attempt + 1);
    }
    if (m < 0 || (size_t)m >= sizeof(base)) {
      out[0] = '\0';
      return -1; /* would truncate: refuse rather than guess */
    }
    /* An overlong candidate can never be created or renamed on SPIFFS;
     * refusing beats returning a name whose use must fail. Longer
     * suffixes only grow, so the whole rest of the chain is refused. */
    if (!spiffs_name_fits(base)) {
      out[0] = '\0';
      return -1;
    }
    int n = snprintf(out, out_len, "%s/%s", dir, base);
    if (n < 0 || (size_t)n >= out_len) {
      out[0] = '\0';
      return -1; /* would truncate: refuse rather than guess */
    }
    bool free_sel = false;
    if (probe_candidate(out, &free_sel) != 0) {
      out[0] = '\0';
      return -1; /* unreliable probe: never mistake it for "free" */
    }
    if (free_sel) {
      return 0; /* free name found */
    }
  }
  out[0] = '\0';
  return -1; /* every candidate taken; caller must report, never overwrite */
}

int log_session_unique_stem_path(const char *dir, const char *stem,
                                 int is_temp, char *out, size_t out_len) {
  if (!dir || !*dir || !stem || !*stem || !out || out_len == 0) {
    return -1;
  }
  /* A trailing '-' would alias the temp namespace ("<stem>-.csv"
   * ambiguity), so it is rejected; interior dashes (as in the
   * "YYYYMMDD-HHMMSS" start form) are fine. */
  if (name_has_separator(stem) || stem[strlen(stem) - 1] == '-') {
    return -1;
  }

  for (int attempt = 0; attempt <= LOG_SESSION_MAX_SUFFIX; attempt++) {
    char base[128];
    int m;
    if (attempt == 0) {
      m = is_temp ? snprintf(base, sizeof(base), "%s-.csv", stem)
                  : snprintf(base, sizeof(base), "%s.csv", stem);
    } else {
      /* First collision becomes _2, then _3, ... (temp keeps its mark). */
      m = is_temp ? snprintf(base, sizeof(base), "%s_%d-.csv", stem,
                             attempt + 1)
                  : snprintf(base, sizeof(base), "%s_%d.csv", stem,
                             attempt + 1);
    }
    if (m < 0 || (size_t)m >= sizeof(base)) {
      out[0] = '\0';
      return -1; /* would truncate: refuse rather than guess */
    }
    /* Compact stems keep every candidate through _100 inside the SPIFFS
     * budget; the check still runs so a longer future stem fails here,
     * loudly, instead of failing at rename time on the device. */
    if (!spiffs_name_fits(base)) {
      out[0] = '\0';
      return -1;
    }
    int n = snprintf(out, out_len, "%s/%s", dir, base);
    if (n < 0 || (size_t)n >= out_len) {
      out[0] = '\0';
      return -1; /* would truncate: refuse rather than guess */
    }
    bool free_sel = false;
    if (probe_candidate(out, &free_sel) != 0) {
      out[0] = '\0';
      return -1; /* unreliable probe: never mistake it for "free" */
    }
    if (free_sel) {
      return 0; /* free name found */
    }
  }
  out[0] = '\0';
  return -1; /* every candidate taken; caller must report, never overwrite */
}
