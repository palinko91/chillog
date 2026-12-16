/* WF18 host tests for the shared storage logic (production
 * main/storage_logic.c, libc only, disposable /tmp fixtures only).
 *
 * Covers: qualified-identity parse/format/resolve/qualify (incl. traversal
 * and budget rejection), per-store capacity math (incl. >4 GB 64-bit
 * safety and unknown/overfull totals), destination pick matrix, duplicate
 * basenames across stores, and scoped deletion directory selection.
 * No ESP-IDF, no hardware, no network.
 */
#include "storage_logic.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static int failures = 0;
#define CHECK(cond)                                                            \
  do {                                                                         \
    if (!(cond)) {                                                             \
      printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                   \
      failures++;                                                              \
    }                                                                          \
  } while (0)

int main(void) {
  chillog_store_t store;
  const char *base;
  char out[256];

  /* Internal budget mirrors the 32-byte SPIFFS object budget:
   * "/logs/" (6) + 25 + NUL = 32. */
  CHECK(CHILLOG_STORE_INTERNAL_BASE_MAX == 25);
  CHECK(strlen("/logs/") + CHILLOG_STORE_INTERNAL_BASE_MAX + 1 == 32);

  /* Parse: bare names are internal (backward compatible). */
  CHECK(chillog_store_parse("20261029-080000.csv", &store, &base) == 0);
  CHECK(store == CHILLOG_STORE_INTERNAL && !strcmp(base, "20261029-080000.csv"));
  CHECK(chillog_store_parse("ID_001234.csv", &store, &base) == 0);
  CHECK(store == CHILLOG_STORE_INTERNAL);
  CHECK(chillog_store_parse("2026.10.26-2026.10.26.csv", &store, &base) == 0);
  CHECK(store == CHILLOG_STORE_INTERNAL);

  /* Parse: qualified names are SD. */
  CHECK(chillog_store_parse("sd:20261029-080000.csv", &store, &base) == 0);
  CHECK(store == CHILLOG_STORE_SD && !strcmp(base, "20261029-080000.csv"));

  /* Parse rejections: traversal, separators, suffix, budget, empties. */
  CHECK(chillog_store_parse("sd:../evil.csv", &store, &base) != 0);
  CHECK(chillog_store_parse("../evil.csv", &store, &base) != 0);
  CHECK(chillog_store_parse("sd:a/b.csv", &store, &base) != 0);
  CHECK(chillog_store_parse("a/b.csv", &store, &base) != 0);
  CHECK(chillog_store_parse("sd:noext", &store, &base) != 0);
  CHECK(chillog_store_parse("noext", &store, &base) != 0);
  CHECK(chillog_store_parse("sd:.csv", &store, &base) != 0);
  CHECK(chillog_store_parse("sd:", &store, &base) != 0);
  CHECK(chillog_store_parse("", &store, &base) != 0);
  CHECK(chillog_store_parse(NULL, &store, &base) != 0);
  CHECK(chillog_store_parse("sd:ok.csv", NULL, &base) != 0);
  CHECK(chillog_store_parse("sd:ok.csv", &store, NULL) != 0);
  /* "sd" without the colon is not a qualifier. */
  CHECK(chillog_store_parse("sdfoo.csv", &store, &base) == 0);
  CHECK(store == CHILLOG_STORE_INTERNAL);
  /* Over-budget basenames rejected per store. */
  {
    char big[80];
    memset(big, 'a', 22);
    memcpy(big + 22, ".csv", 5); /* 26 chars > internal 25 */
    CHECK(chillog_store_parse(big, &store, &base) != 0);
    CHECK(chillog_store_parse("sd:x.csv", &store, &base) == 0);
    memset(big, 'b', 64);
    memcpy(big + 64, ".csv", 5); /* 68 chars > SD 64 */
    big[69] = '\0';
    char qid[96] = "sd:";
    memcpy(qid + 3, big, 70);
    CHECK(chillog_store_parse(qid, &store, &base) != 0);
  }

  /* Format + resolve round-trips. */
  CHECK(chillog_store_format(out, sizeof(out), CHILLOG_STORE_INTERNAL,
                             "a.csv") == 0 && !strcmp(out, "a.csv"));
  CHECK(chillog_store_format(out, sizeof(out), CHILLOG_STORE_SD, "a.csv") == 0 &&
        !strcmp(out, "sd:a.csv"));
  CHECK(chillog_store_format(out, sizeof(out), CHILLOG_STORE_NONE, "a.csv") != 0);
  CHECK(chillog_store_format(out, sizeof(out), CHILLOG_STORE_SD, "a/b.csv") != 0);
  CHECK(chillog_store_format(out, 4, CHILLOG_STORE_SD, "a.csv") != 0);
  CHECK(chillog_store_resolve("a.csv", out, sizeof(out)) == 0 &&
        !strcmp(out, "/storage/logs/a.csv"));
  CHECK(chillog_store_resolve("sd:a.csv", out, sizeof(out)) == 0 &&
        !strcmp(out, "/sdcard/chillog/a.csv"));
  CHECK(chillog_store_resolve("sd:../a.csv", out, sizeof(out)) != 0);
  CHECK(chillog_store_resolve("a.csv", out, 4) != 0);

  /* Qualify maps full paths back to identities; foreign paths fail. */
  CHECK(chillog_store_qualify("/storage/logs/a.csv", out, sizeof(out)) == 0 &&
        !strcmp(out, "a.csv"));
  CHECK(chillog_store_qualify("/sdcard/chillog/a.csv", out, sizeof(out)) == 0 &&
        !strcmp(out, "sd:a.csv"));
  CHECK(chillog_store_qualify("/sdcard/other/a.csv", out, sizeof(out)) != 0);
  CHECK(chillog_store_qualify("/storage/a.csv", out, sizeof(out)) != 0);
  CHECK(chillog_store_qualify("/storage/logs/sub/a.csv", out, sizeof(out)) != 0);
  CHECK(chillog_store_qualify(NULL, out, sizeof(out)) != 0);
  /* WF28 best-effort identity: qualify wins, else bare basename (bounded),
   * NULL/empty yields "". */
  chillog_store_identity_or_basename("/storage/logs/a.csv", out, sizeof(out));
  CHECK(!strcmp(out, "a.csv"));
  chillog_store_identity_or_basename("/sdcard/chillog/a.csv", out, sizeof(out));
  CHECK(!strcmp(out, "sd:a.csv"));
  chillog_store_identity_or_basename("/tmp/host/a.csv", out, sizeof(out));
  CHECK(!strcmp(out, "a.csv"));
  chillog_store_identity_or_basename("bare.csv", out, sizeof(out));
  CHECK(!strcmp(out, "bare.csv"));
  chillog_store_identity_or_basename(NULL, out, sizeof(out));
  CHECK(!strcmp(out, ""));
  chillog_store_identity_or_basename("", out, sizeof(out));
  CHECK(!strcmp(out, ""));
  {
    char tiny[8];
    chillog_store_identity_or_basename("/tmp/host/very-long-name.csv", tiny,
                                       sizeof(tiny));
    CHECK(!strcmp(tiny, "very-lo"));
  }

  /* Duplicate basenames: distinct qualified identities, distinct paths. */
  {
    char qi[64], qs[64], pi[128], ps[128];
    CHECK(chillog_store_format(qi, sizeof(qi), CHILLOG_STORE_INTERNAL,
                               "dup.csv") == 0);
    CHECK(chillog_store_format(qs, sizeof(qs), CHILLOG_STORE_SD, "dup.csv") == 0);
    CHECK(strcmp(qi, qs) != 0);
    CHECK(chillog_store_resolve(qi, pi, sizeof(pi)) == 0);
    CHECK(chillog_store_resolve(qs, ps, sizeof(ps)) == 0);
    CHECK(strcmp(pi, ps) != 0);
  }

  /* Capacity math: exact, truncation-safe, unknown/overfull safe. */
  CHECK(chillog_store_full_pct(271u * 1024, 1875u * 1024) == 14);
  CHECK(chillog_store_full_pct(0, 100) == 0);
  CHECK(chillog_store_full_pct(100, 100) == 100);
  CHECK(chillog_store_full_pct(0, 0) == -1);
  CHECK(chillog_store_full_pct(101, 100) == -1);
  /* 29 GB used of 32 GB: needs 64-bit arithmetic (32-bit overflows). */
  CHECK(chillog_store_full_pct(31138512896ULL, 34171936768ULL) == 91);

  /* Destination pick matrix. */
  CHECK(chillog_store_pick(1, 1u << 30, 1, 1u << 20) == CHILLOG_STORE_SD);
  CHECK(chillog_store_pick(0, 0, 1, 1u << 20) == CHILLOG_STORE_INTERNAL);
  CHECK(chillog_store_pick(1, 100, 1, 1u << 20) == CHILLOG_STORE_INTERNAL);
  CHECK(chillog_store_pick(0, 0, 0, 0) == CHILLOG_STORE_NONE);
  CHECK(chillog_store_pick(1, 100, 1, 100) == CHILLOG_STORE_NONE);
  CHECK(chillog_store_pick(1, CHILLOG_STORE_MIN_FREE_BYTES, 0, 0) ==
        CHILLOG_STORE_SD);
  CHECK(chillog_store_dir(CHILLOG_STORE_SD) != NULL);
  CHECK(chillog_store_dir(CHILLOG_STORE_INTERNAL) != NULL);
  CHECK(chillog_store_dir(CHILLOG_STORE_NONE) == NULL);

  if (failures == 0)
    printf("ALL WF18 STORAGE-LOGIC GATES PASS.\n");
  return failures != 0;
}
