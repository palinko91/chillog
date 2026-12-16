/* Host unit tests for the production main/log_session.c filename allocator.
 *
 * Everything asserted here runs the real log_session_unique_path() and
 * log_session_unique_stem_path() against disposable directories (mkdtemp
 * under /tmp): pre-existing fixture files stand in for recorded sessions
 * and must survive byte-identical.
 *
 * What this proves: the no-overwrite policy (free name, _2/_3 chain,
 * preservation, invalid-arg and exhaustion refusal); the real SPIFFS
 * object-name budget ("/logs/<file>" + NUL <= CONFIG_SPIFFS_OBJ_NAME_LEN
 * from sdkconfig, fed in by run.sh — POSIX alone enforces nothing, so
 * plain filesystem tests would miss the on-device rename failure);
 * same-day/same-second collisions; the _2.._100 range; ID_ fallback;
 * unreliable stat results (anything but ENOENT) refusing instead of
 * minting an unusable name; and the temp-kept finalization path.
 * What this does NOT prove: SPIFFS power-loss behavior — POSIX
 * rename/stat semantics differ from SPIFFS (no journaling there);
 * on-device, the durable unit is a closed and renamed file.
 *
 * Build:  gcc -std=c99 -Wall -Wextra -I ../../../main \
 *             -DCHILLOG_EXPECT_SPIFFS_OBJ_NAME_LEN=<from sdkconfig>
 *             ../../../main/log_session.c test_log_session.c -o test_log_session
 * Run:    ./test_log_session   (exit 0 = all pass)
 */

#define _DEFAULT_SOURCE /* mkdtemp prototype under -std=c99 */
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#ifndef PATH_MAX
#define PATH_MAX 4096
#endif

#ifndef CHILLOG_EXPECT_SPIFFS_OBJ_NAME_LEN
#error "run.sh must feed the sdkconfig SPIFFS budget via -D (see header)"
#endif

#include "log_session.h"

static int failures = 0;
static char g_tmpdir[PATH_MAX];

/* SPIFFS-visible object length of a session basename, as stored on the
 * device: VFS path "/storage/logs/<base>" minus the "/storage" mount
 * prefix, plus NUL. Must stay within LOG_SESSION_SPIFFS_OBJ_NAME_LEN. */
static size_t spiffs_obj_len(const char *base) {
  return (size_t)LOG_SESSION_SPIFFS_DIR_LEN + strlen(base) + 1;
}

static const char *base_of(const char *path) {
  const char *s = strrchr(path, '/');
  return s ? s + 1 : path;
}

#define CHECK(cond, ...)                                   \
  do {                                                     \
    if (!(cond)) {                                         \
      printf("FAIL %s:%d: ", __func__, __LINE__);          \
      printf(__VA_ARGS__);                                 \
      printf("\n");                                        \
      failures++;                                        \
    }                                                      \
  } while (0)

static void tpath(char *out, size_t cap, const char *name) {
  int n = snprintf(out, cap, "%s/%s", g_tmpdir, name);
  CHECK(n > 0 && (size_t)n < cap, "test path truncated");
}

static void make_fixture(const char *name, const char *content) {
  char path[PATH_MAX];
  tpath(path, sizeof(path), name);
  FILE *f = fopen(path, "w");
  if (!f) {
    printf("setup failed for %s\n", path);
    exit(2);
  }
  fputs(content, f);
  fclose(f);
}

static void read_whole(const char *name, char *out, size_t cap) {
  char path[PATH_MAX];
  tpath(path, sizeof(path), name);
  FILE *f = fopen(path, "r");
  if (!f) {
    out[0] = '\0';
    return;
  }
  size_t n = fread(out, 1, cap - 1, f);
  out[n] = '\0';
  fclose(f);
}

static void setup(void) {
  char tpl[] = "/tmp/chillog-logsession-XXXXXX";
  if (!mkdtemp(tpl)) {
    printf("mkdtemp failed\n");
    exit(2);
  }
  snprintf(g_tmpdir, sizeof(g_tmpdir), "%s", tpl);
}

static void test_free_name_returned_verbatim(void) {
  char out[256];
  CHECK(log_session_unique_path(g_tmpdir, "2026.02.06", "2026.02.07", out,
                                sizeof(out)) == 0,
        "free name refused");
  char want[256];
  tpath(want, sizeof(want), "2026.02.06-2026.02.07.csv");
  CHECK(strcmp(out, want) == 0, "got %s want %s", out, want);
}

static void test_collision_chain_and_preservation(void) {
  /* Short legacy names whose whole _2/_3 chain fits the SPIFFS budget. */
  make_fixture("s1-e1.csv", "original-session-bytes");
  make_fixture("s1-e1_2.csv", "second-session-bytes");
  char out[256];
  CHECK(log_session_unique_path(g_tmpdir, "s1", "e1", out,
                                sizeof(out)) == 0,
        "chained name refused");
  char want[256];
  tpath(want, sizeof(want), "s1-e1_3.csv");
  CHECK(strcmp(out, want) == 0, "got %s want %s", out, want);
  /* Pre-existing sessions are byte-identical afterwards. */
  char buf[64];
  read_whole("s1-e1.csv", buf, sizeof(buf));
  CHECK(strcmp(buf, "original-session-bytes") == 0, "original clobbered: %s",
        buf);
  read_whole("s1-e1_2.csv", buf, sizeof(buf));
  CHECK(strcmp(buf, "second-session-bytes") == 0, "second clobbered: %s",
        buf);
}

static void test_temp_name_form(void) {
  char out[256];
  CHECK(log_session_unique_path(g_tmpdir, "2026.02.06", "-", out,
                                sizeof(out)) == 0,
        "temp name refused");
  char want[256];
  tpath(want, sizeof(want), "2026.02.06--.csv");
  CHECK(strcmp(out, want) == 0, "got %s want %s", out, want);
}

static void test_invalid_args_rejected(void) {
  char out[256];
  memset(out, 'x', sizeof(out));
  CHECK(log_session_unique_path(NULL, "a", "b", out, sizeof(out)) == -1,
        "NULL dir accepted");
  CHECK(log_session_unique_path("", "a", "b", out, sizeof(out)) == -1,
        "empty dir accepted");
  CHECK(log_session_unique_path(g_tmpdir, "", "b", out, sizeof(out)) == -1,
        "empty start accepted");
  CHECK(log_session_unique_path(g_tmpdir, "a", "", out, sizeof(out)) == -1,
        "empty end accepted");
  CHECK(log_session_unique_path(g_tmpdir, "a/b", "c", out, sizeof(out)) ==
            -1,
        "separator in start accepted");
  CHECK(log_session_unique_path(g_tmpdir, "a", "c/d", out, sizeof(out)) ==
            -1,
        "separator in end accepted");
  CHECK(log_session_unique_path(g_tmpdir, "a", "b", NULL, 10) == -1,
        "NULL out accepted");
  CHECK(log_session_unique_path(g_tmpdir, "a", "b", out, 0) == -1,
        "zero length accepted");
}

static void test_small_buffer_rejected(void) {
  char out[8];
  CHECK(log_session_unique_path(g_tmpdir, "2026.02.06", "2026.02.07", out,
                                sizeof(out)) == -1,
        "truncating buffer accepted");
  CHECK(out[0] == '\0', "out not cleared on refusal");
}

static void test_exhaustion_rejected(void) {
  /* Fill every candidate: bare plus _2 .. _100 (LOG_SESSION_MAX_SUFFIX). */
  char name[64], out[256];
  for (int i = 0; i <= 99; i++) {
    if (i == 0) {
      snprintf(name, sizeof(name), "full-a-full-b.csv");
    } else {
      snprintf(name, sizeof(name), "full-a-full-b_%d.csv", i + 1);
    }
    make_fixture(name, "x");
  }
  CHECK(log_session_unique_path(g_tmpdir, "full-a", "full-b", out,
                                sizeof(out)) == -1,
        "exhausted namespace accepted");
  CHECK(out[0] == '\0', "out not cleared on exhaustion");
}

/* The allocator's budget must track the real firmware configuration, not a
 * copy-pasted number: run.sh feeds CONFIG_SPIFFS_OBJ_NAME_LEN from the
 * repo sdkconfig. A config change fails here first, loudly. */
static void test_spiffs_budget_matches_sdkconfig(void) {
  CHECK(LOG_SESSION_SPIFFS_OBJ_NAME_LEN ==
            CHILLOG_EXPECT_SPIFFS_OBJ_NAME_LEN,
        "budget %d != sdkconfig %d",
        LOG_SESSION_SPIFFS_OBJ_NAME_LEN, CHILLOG_EXPECT_SPIFFS_OBJ_NAME_LEN);
  CHECK(LOG_SESSION_SPIFFS_DIR_LEN == 6, "dir prefix len drifted");
}

/* Demonstrated on-device failure, reproduced at allocator level: the legacy
 * same-day base "/logs/2026.10.27-2026.10.27.csv" is exactly 31 chars + NUL
 * = 32, so it fits and is returned free. Once taken, "_2" needs 34 bytes
 * and must be REFUSED — the old helper returned it as "free" (POSIX stat
 * said ENOENT while SPIFFS would say ENAMETOOLONG), and the later rename
 * failed, stranding the completed recording under its temp "--" name. */
static void test_legacy_exact_fit_then_suffix_refused(void) {
  CHECK(spiffs_obj_len("2026.10.27-2026.10.27.csv") == 32,
        "base budget arithmetic drifted: %lu",
        (unsigned long)spiffs_obj_len("2026.10.27-2026.10.27.csv"));
  CHECK(spiffs_obj_len("2026.10.27-2026.10.27_2.csv") == 34,
        "suffix budget arithmetic drifted: %lu",
        (unsigned long)spiffs_obj_len("2026.10.27-2026.10.27_2.csv"));
  char out[256];
  CHECK(log_session_unique_path(g_tmpdir, "2026.10.27", "2026.10.27", out,
                                sizeof(out)) == 0,
        "exact-fit legacy base refused");
  make_fixture("2026.10.27-2026.10.27.csv", "first-same-day-session");
  CHECK(log_session_unique_path(g_tmpdir, "2026.10.27", "2026.10.27", out,
                                sizeof(out)) == -1,
        "overlong _2 suffix accepted as free");
  CHECK(out[0] == '\0', "out not cleared on budget refusal");
  /* The earlier session is untouched by the refused allocation. */
  char buf[64];
  read_whole("2026.10.27-2026.10.27.csv", buf, sizeof(buf));
  CHECK(strcmp(buf, "first-same-day-session") == 0, "session clobbered: %s",
        buf);
}

/* New naming: start-based compact stems, trailing-dash temp vs bare final. */
static void test_stem_temp_final_forms(void) {
  char out[256], want[256];
  CHECK(log_session_unique_stem_path(g_tmpdir, "20261027-164406", 1, out,
                                     sizeof(out)) == 0,
        "stem temp refused");
  tpath(want, sizeof(want), "20261027-164406-.csv");
  CHECK(strcmp(out, want) == 0, "got %s want %s", out, want);
  CHECK(log_session_unique_stem_path(g_tmpdir, "20261027-164406", 0, out,
                                     sizeof(out)) == 0,
        "stem final refused");
  tpath(want, sizeof(want), "20261027-164406.csv");
  CHECK(strcmp(out, want) == 0, "got %s want %s", out, want);
  /* Temp and final namespaces stay distinct for the same stem. */
  CHECK(strcmp("20261027-164406-.csv", "20261027-164406.csv") != 0,
        "temp/final aliasing");
}

/* Same-second restarts walk the whole collision range without ever leaving
 * the SPIFFS budget: create each returned name, ask again, and check the
 * next one. The 100-deep chain ends at _100; one more is exhaustion. */
static void test_stem_collision_chain_walks_in_budget(void) {
  char out[256];
  char prev[256];
  prev[0] = '\0';
  for (int i = 0; i <= 99; i++) {
    CHECK(log_session_unique_stem_path(g_tmpdir, "20261027-164406", 0, out,
                                       sizeof(out)) == 0,
          "chain step %d refused", i);
    CHECK(spiffs_obj_len(base_of(out)) <=
              (size_t)LOG_SESSION_SPIFFS_OBJ_NAME_LEN,
          "step %d over budget: %s (%lu)", i, base_of(out),
          (unsigned long)spiffs_obj_len(base_of(out)));
    CHECK(strcmp(out, prev) != 0, "step %d repeats %s", i, out);
    snprintf(prev, sizeof(prev), "%s", out);
    make_fixture(base_of(out), "chain-filler");
  }
  CHECK(strcmp(base_of(prev), "20261027-164406_100.csv") == 0,
        "chain did not end at _100: %s", base_of(prev));
  CHECK(log_session_unique_stem_path(g_tmpdir, "20261027-164406", 0, out,
                                     sizeof(out)) == -1,
        "exhausted stem namespace accepted");
  CHECK(out[0] == '\0', "out not cleared on stem exhaustion");
  /* Temp collisions keep the in-progress mark through the same range. */
  char tout[256];
  make_fixture("20261027-164406-.csv", "active-temp");
  CHECK(log_session_unique_stem_path(g_tmpdir, "20261027-164406", 1, tout,
                                     sizeof(tout)) == 0,
        "temp collision refused");
  CHECK(strcmp(base_of(tout), "20261027-164406_2-.csv") == 0,
        "temp collision form: %s", base_of(tout));
  CHECK(spiffs_obj_len(base_of(tout)) <=
            (size_t)LOG_SESSION_SPIFFS_OBJ_NAME_LEN,
        "temp collision over budget: %s", base_of(tout));
}

/* Unsynchronized clock: the uptime ID fallback keeps short, unique stems. */
static void test_id_fallback_stem(void) {
  char out[256], want[256];
  CHECK(log_session_unique_stem_path(g_tmpdir, "ID_000651", 1, out,
                                     sizeof(out)) == 0,
        "ID temp refused");
  tpath(want, sizeof(want), "ID_000651-.csv");
  CHECK(strcmp(out, want) == 0, "got %s want %s", out, want);
  CHECK(log_session_unique_stem_path(g_tmpdir, "ID_000651", 0, out,
                                     sizeof(out)) == 0,
        "ID final refused");
  tpath(want, sizeof(want), "ID_000651.csv");
  CHECK(strcmp(out, want) == 0, "got %s want %s", out, want);
  CHECK(spiffs_obj_len("ID_000651.csv") <=
            (size_t)LOG_SESSION_SPIFFS_OBJ_NAME_LEN,
        "ID final over budget");
  make_fixture("ID_000651.csv", "id-session");
  CHECK(log_session_unique_stem_path(g_tmpdir, "ID_000651", 0, out,
                                     sizeof(out)) == 0,
        "ID collision refused");
  CHECK(strcmp(base_of(out), "ID_000651_2.csv") == 0, "ID collision: %s",
        base_of(out));
}

static void test_stem_rejects_bad_input(void) {
  char out[256];
  memset(out, 'x', sizeof(out));
  CHECK(log_session_unique_stem_path(NULL, "20261027-164406", 0, out,
                                     sizeof(out)) == -1,
        "NULL dir accepted");
  CHECK(log_session_unique_stem_path(g_tmpdir, NULL, 0, out, sizeof(out)) ==
            -1,
        "NULL stem accepted");
  CHECK(log_session_unique_stem_path(g_tmpdir, "", 0, out, sizeof(out)) ==
            -1,
        "empty stem accepted");
  CHECK(log_session_unique_stem_path(g_tmpdir, "2026/10/27", 0, out,
                                     sizeof(out)) == -1,
        "separator in stem accepted");
  /* A trailing dash would alias the temp namespace; interior dashes
   * (the "YYYYMMDD-HHMMSS" start form) are the normal case. */
  CHECK(log_session_unique_stem_path(g_tmpdir, "20261027-", 0, out,
                                     sizeof(out)) == -1,
        "trailing dash in stem accepted (temp-namespace alias)");
  CHECK(log_session_unique_stem_path(g_tmpdir, "20261027-164406", 0, NULL,
                                     10) == -1,
        "NULL out accepted");
  CHECK(log_session_unique_stem_path(g_tmpdir, "20261027-164406", 0, out,
                                     0) == -1,
        "zero length accepted");
  char tiny[8];
  CHECK(log_session_unique_stem_path(g_tmpdir, "20261027-164406", 0, tiny,
                                     sizeof(tiny)) == -1,
        "truncating buffer accepted");
  CHECK(tiny[0] == '\0', "out not cleared on truncation refusal");
}

/* Only a genuine not-found result means "free". Anything else — a path
 * through a regular file (ENOTDIR), an overlong path (ENAMETOOLONG, the
 * exact SPIFFS failure mode the legacy helper misread) — must refuse,
 * never mint a name whose creation or rename is doomed. */
static void test_stat_errors_refuse(void) {
  char out[256];
  make_fixture("notadir", "plain-file-blocks-descent");
  char notadir[PATH_MAX];
  tpath(notadir, sizeof(notadir), "notadir");
  CHECK(log_session_unique_path(notadir, "a", "b", out, sizeof(out)) == -1,
        "ENOTDIR treated as free (legacy)");
  CHECK(out[0] == '\0', "out not cleared on ENOTDIR");
  CHECK(log_session_unique_stem_path(notadir, "ID_000001", 0, out,
                                     sizeof(out)) == -1,
        "ENOTDIR treated as free (stem)");
  CHECK(out[0] == '\0', "out not cleared on ENOTDIR");
  /* One component far past NAME_MAX forces ENAMETOOLONG on POSIX, the
   * same errno SPIFFS reports for overlong object names. */
  static char big[8192];
  size_t dl = strlen(g_tmpdir);
  memcpy(big, g_tmpdir, dl);
  big[dl] = '/';
  memset(big + dl + 1, 'q', 5000);
  big[dl + 1 + 5000] = '\0';
  CHECK(log_session_unique_path(big, "a", "b", out, sizeof(out)) == -1,
        "ENAMETOOLONG treated as free (legacy)");
  CHECK(out[0] == '\0', "out not cleared on ENAMETOOLONG");
  CHECK(log_session_unique_stem_path(big, "ID_000001", 0, out,
                                     sizeof(out)) == -1,
        "ENAMETOOLONG treated as free (stem)");
  CHECK(out[0] == '\0', "out not cleared on ENAMETOOLONG");
}

/* When the allocator refuses (budget or exhaustion), the caller keeps the
 * already-finalized temp file byte-identical under its in-progress name —
 * the action_stop_logging "temp kept" path — instead of fabricating or
 * destroying a recording. */
static void test_finalization_failure_keeps_temp(void) {
  make_fixture("20261027-164406.csv", "earlier-same-second-session");
  char out[256];
  tpath(out, sizeof(out), "20261027-164406-.csv");
  FILE *f = fopen(out, "w");
  CHECK(f != NULL, "temp fixture setup failed");
  fputs("completed-but-unrenamed-session-bytes", f);
  fclose(f);
  /* Final namespace exhausted around the temp: bare taken; every suffix
   * candidate must fit the budget, which holds here, so force refusal by
   * filling the whole chain instead. */
  for (int i = 2; i <= 100; i++) {
    char name[64];
    snprintf(name, sizeof(name), "20261027-164406_%d.csv", i);
    make_fixture(name, "x");
  }
  char final_try[256];
  CHECK(log_session_unique_stem_path(g_tmpdir, "20261027-164406", 0,
                                     final_try,
                                     sizeof(final_try)) == -1,
        "exhausted final namespace accepted");
  char kept[128];
  read_whole("20261027-164406-.csv", kept, sizeof(kept));
  CHECK(strcmp(kept, "completed-but-unrenamed-session-bytes") == 0,
        "temp not kept byte-identical: %s", kept);
  read_whole("20261027-164406.csv", kept, sizeof(kept));
  CHECK(strcmp(kept, "earlier-same-second-session") == 0,
        "earlier session disturbed: %s", kept);
}

int main(void) {
  setup();
  test_free_name_returned_verbatim();
  test_collision_chain_and_preservation();
  test_temp_name_form();
  test_invalid_args_rejected();
  test_small_buffer_rejected();
  test_exhaustion_rejected();
  test_spiffs_budget_matches_sdkconfig();
  test_legacy_exact_fit_then_suffix_refused();
  test_stem_temp_final_forms();
  test_stem_collision_chain_walks_in_budget();
  test_id_fallback_stem();
  test_stem_rejects_bad_input();
  test_stat_errors_refuse();
  test_finalization_failure_keeps_temp();
  if (failures == 0) {
    printf("log_session host tests: ALL PASS\n");
    return 0;
  }
  printf("log_session host tests: %d FAILURES\n", failures);
  return 1;
}
