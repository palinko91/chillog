/* See storage_logic.h for the shared-storage policy. */

#include "storage_logic.h"

#include <string.h>

#define CHILLOG_STORE_CSV_SUFFIX ".csv"

static int base_valid_for(chillog_store_t store, const char *base) {
  size_t max_base;
  if (!base || !*base)
    return 0;
  if (store == CHILLOG_STORE_INTERNAL)
    max_base = CHILLOG_STORE_INTERNAL_BASE_MAX;
  else if (store == CHILLOG_STORE_SD)
    max_base = CHILLOG_STORE_SD_BASE_MAX;
  else
    return 0;
  /* No path separators, no parent-directory escape, CSV sessions only. */
  if (strchr(base, '/') != NULL)
    return 0;
  if (strstr(base, "..") != NULL)
    return 0;
  size_t n = strlen(base);
  size_t suf = strlen(CHILLOG_STORE_CSV_SUFFIX);
  if (n <= suf || n > max_base)
    return 0;
  if (strcmp(base + n - suf, CHILLOG_STORE_CSV_SUFFIX) != 0)
    return 0;
  return 1;
}

int chillog_store_parse(const char *identity, chillog_store_t *store_out,
                        const char **base_out) {
  if (!identity || !*identity || !store_out || !base_out)
    return -1;
  size_t qlen = strlen(CHILLOG_STORE_SD_QUAL);
  if (strncmp(identity, CHILLOG_STORE_SD_QUAL, qlen) == 0) {
    const char *base = identity + qlen;
    if (!base_valid_for(CHILLOG_STORE_SD, base))
      return -1;
    *store_out = CHILLOG_STORE_SD;
    *base_out = base;
    return 0;
  }
  /* A bare identity is always internal (backward compatible). A stray "sd"
   * prefix without the colon separator is not a qualifier. */
  if (!base_valid_for(CHILLOG_STORE_INTERNAL, identity))
    return -1;
  *store_out = CHILLOG_STORE_INTERNAL;
  *base_out = identity;
  return 0;
}

int chillog_store_format(char *out, size_t out_n, chillog_store_t store,
                         const char *base) {
  const char *prefix;
  if (!out || out_n == 0)
    return -1;
  if (store == CHILLOG_STORE_SD)
    prefix = CHILLOG_STORE_SD_QUAL;
  else if (store == CHILLOG_STORE_INTERNAL)
    prefix = "";
  else
    return -1;
  if (!base_valid_for(store, base))
    return -1;
  size_t need = strlen(prefix) + strlen(base) + 1;
  if (need > out_n)
    return -1;
  memcpy(out, prefix, strlen(prefix));
  memcpy(out + strlen(prefix), base, strlen(base) + 1);
  return 0;
}

int chillog_store_resolve(const char *identity, char *out, size_t out_n) {
  chillog_store_t store = CHILLOG_STORE_NONE;
  const char *base = NULL;
  const char *dir;
  size_t need;
  if (!out || out_n == 0)
    return -1;
  if (chillog_store_parse(identity, &store, &base) != 0)
    return -1;
  dir = chillog_store_dir(store);
  if (!dir)
    return -1;
  need = strlen(dir) + 1 + strlen(base) + 1;
  if (need > out_n)
    return -1;
  memcpy(out, dir, strlen(dir));
  out[strlen(dir)] = '/';
  memcpy(out + strlen(dir) + 1, base, strlen(base) + 1);
  return 0;
}

int chillog_store_qualify(const char *full_path, char *out, size_t out_n) {
  size_t int_len, sd_len;
  if (!full_path || !out || out_n == 0)
    return -1;
  int_len = strlen(CHILLOG_STORE_INTERNAL_DIR);
  sd_len = strlen(CHILLOG_STORE_SD_DIR);
  if (strncmp(full_path, CHILLOG_STORE_INTERNAL_DIR, int_len) == 0 &&
      full_path[int_len] == '/') {
    const char *base = full_path + int_len + 1;
    if (!base_valid_for(CHILLOG_STORE_INTERNAL, base))
      return -1;
    if (strlen(base) + 1 > out_n)
      return -1;
    memcpy(out, base, strlen(base) + 1);
    return 0;
  }
  if (strncmp(full_path, CHILLOG_STORE_SD_DIR, sd_len) == 0 &&
      full_path[sd_len] == '/') {
    char qual[CHILLOG_STORE_SD_BASE_MAX + 8];
    const char *base = full_path + sd_len + 1;
    if (chillog_store_format(qual, sizeof(qual), CHILLOG_STORE_SD, base) != 0)
      return -1;
    if (strlen(qual) + 1 > out_n)
      return -1;
    memcpy(out, qual, strlen(qual) + 1);
    return 0;
  }
  return -1;
}

void chillog_store_identity_or_basename(const char *full_path, char *out,
                                        size_t out_n) {
  if (!out || out_n == 0)
    return;
  out[0] = '\0';
  if (!full_path || !full_path[0])
    return;
  if (chillog_store_qualify(full_path, out, out_n) == 0)
    return;
  // Foreign path: bare basename, deliberately bounded (memcpy, never a
  // %s into a smaller buffer, so -Wformat-truncation stays quiet).
  const char *base = strrchr(full_path, '/');
  base = base ? base + 1 : full_path;
  size_t n = strlen(base);
  if (n + 1 > out_n)
    n = out_n - 1;
  memcpy(out, base, n);
  out[n] = '\0';
}

const char *chillog_store_dir(chillog_store_t store) {
  if (store == CHILLOG_STORE_INTERNAL)
    return CHILLOG_STORE_INTERNAL_DIR;
  if (store == CHILLOG_STORE_SD)
    return CHILLOG_STORE_SD_DIR;
  return NULL;
}

int chillog_store_full_pct(uint64_t used_bytes, uint64_t total_bytes) {
  if (total_bytes == 0 || used_bytes > total_bytes)
    return -1;
  return (int)((used_bytes * 100ULL) / total_bytes);
}

chillog_store_t chillog_store_pick(int sd_ready, uint64_t sd_free_bytes,
                                   int internal_ready,
                                   uint64_t internal_free_bytes) {
  if (sd_ready && sd_free_bytes >= CHILLOG_STORE_MIN_FREE_BYTES)
    return CHILLOG_STORE_SD;
  if (internal_ready &&
      internal_free_bytes >= CHILLOG_STORE_MIN_FREE_BYTES)
    return CHILLOG_STORE_INTERNAL;
  return CHILLOG_STORE_NONE;
}
