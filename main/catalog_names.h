#pragma once
//
// Catalog name-list ownership (WF21 repair, review-hardened).
//
// The 2005-entry card drove the internal-heap low-water mark to 16 bytes:
// update_log_files_list built three overlapping internal std::string copies
// while EEZ built its own internal array + 2005 string refs on top.
// Everything here that scales with catalog size lives in explicitly owned,
// checked PSRAM (manual exact-size lists; every allocation is a nullable
// catalog_psram_alloc with a recoverable error path). The final EEZ array,
// reference objects and string payloads are built by catalog_publish.* in
// PSRAM as well; generated EEZ files are untouched. No std:: containers,
// no exceptions paths (firmware builds -fno-exceptions), no abort.

#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <ctime>

#include "esp_heap_caps.h"

typedef bool (*catalog_alloc_probe_fn_t)(size_t n);
inline catalog_alloc_probe_fn_t g_catalog_alloc_probe = nullptr;

// Checked PSRAM allocation used by ALL catalog-sized storage (manual lists,
// filename payloads, EEZ reference objects and string buffers). Nullable:
// every caller must handle null as a recoverable error. No exceptions,
// no abort (finding D).
static inline void *catalog_psram_alloc(size_t n) {
  if (g_catalog_alloc_probe && g_catalog_alloc_probe(n)) return nullptr;
  return heap_caps_malloc(n == 0 ? 1 : n,
                          MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
}
static inline void catalog_psram_free(void *p) { heap_caps_free(p); }
inline void catalog_set_alloc_probe(catalog_alloc_probe_fn_t probe) {
  g_catalog_alloc_probe = probe;
}

// Manual exact-size lists (finding D): every allocation is an explicit
// checked catalog_psram_alloc. Nothing here grows, reserves, or throws;
// -fno-exceptions termination paths cannot trigger. Callers know exact
// upper bounds (readdir counts, EEZ arraySize, +1 for LIVE), so no growth
// is ever needed.

// PSRAM-owned C strings, exactly `capacity` slots, `used` filled.
struct CatalogNameList {
  char **items;
  size_t used;
  size_t capacity;
};

static inline bool catalog_name_list_init(CatalogNameList *l, size_t cap) {
  l->items = nullptr;
  l->used = 0;
  l->capacity = 0;
  if (cap == 0) return true;
  l->items = (char **)catalog_psram_alloc(cap * sizeof(char *));
  if (l->items == nullptr) return false;
  l->capacity = cap;
  return true;
}

// Appends a copy; false when full or on allocation failure. No growth.
static inline bool catalog_name_list_append(CatalogNameList *l,
                                            const char *s) {
  if (l->used >= l->capacity) return false;
  const char *src = (s != nullptr) ? s : "";
  const size_t n = strlen(src) + 1;
  char *copy = (char *)catalog_psram_alloc(n);
  if (copy == nullptr) return false;
  memcpy(copy, src, n);
  l->items[l->used++] = copy;
  return true;
}

static inline void catalog_name_list_free(CatalogNameList *l) {
  if (l->items != nullptr) {
    for (size_t i = 0; i < l->used; ++i) catalog_psram_free(l->items[i]);
    catalog_psram_free(l->items);
    l->items = nullptr;
  }
  l->used = 0;
  l->capacity = 0;
}

struct CatalogFileItem {
  char *name;  // owned PSRAM
  time_t mtime;
};

struct CatalogFileList {
  CatalogFileItem *items;
  size_t used;
  size_t capacity;
};

static inline bool catalog_file_list_init(CatalogFileList *l, size_t cap) {
  l->items = nullptr;
  l->used = 0;
  l->capacity = 0;
  if (cap == 0) return true;
  l->items =
      (CatalogFileItem *)catalog_psram_alloc(cap * sizeof(CatalogFileItem));
  if (l->items == nullptr) return false;
  l->capacity = cap;
  return true;
}

// Appends (name copy + mtime); false when full or on allocation failure.
static inline bool catalog_file_list_append(CatalogFileList *l,
                                            const char *name, time_t mtime) {
  if (l->used >= l->capacity) return false;
  const char *src = (name != nullptr) ? name : "";
  const size_t n = strlen(src) + 1;
  char *copy = (char *)catalog_psram_alloc(n);
  if (copy == nullptr) return false;
  memcpy(copy, src, n);
  l->items[l->used].name = copy;
  l->items[l->used].mtime = mtime;
  l->used++;
  return true;
}

static inline void catalog_file_list_free(CatalogFileList *l) {
  if (l->items != nullptr) {
    for (size_t i = 0; i < l->used; ++i) catalog_psram_free(l->items[i].name);
    catalog_psram_free(l->items);
    l->items = nullptr;
  }
  l->used = 0;
  l->capacity = 0;
}

// Newest recording first; identical to the previous ordering.
static inline bool catalog_compare_mtime_desc(const CatalogFileItem &a,
                                              const CatalogFileItem &b) {
  return a.mtime > b.mtime;
}

// qsort-compatible form (qsort allocates nothing; used for the scan order).
static inline int catalog_compare_mtime_desc_q(const void *pa,
                                               const void *pb) {
  const time_t a = ((const CatalogFileItem *)pa)->mtime;
  const time_t b = ((const CatalogFileItem *)pb)->mtime;
  if (a == b) return 0;
  return (a > b) ? -1 : 1;
}

// Sentinel/empty identities are never published as selectable entries.
static inline bool catalog_is_placeholder(const char *name) {
  return !name || !name[0] || !std::strcmp(name, "No logs") ||
         !std::strcmp(name, "No logs yet") || !std::strcmp(name, "LIVE");
}

// Basename view of a list identity (period state tracks basenames; SD list
// identities carry the "sd:" qualifier).
static inline const char *catalog_strip_qual(const char *identity,
                                             const char *qual, size_t qlen) {
  if (identity && qual && qlen && !std::strncmp(identity, qual, qlen))
    return identity + qlen;
  return identity ? identity : "";
}

// Uniqueness is structural, not searched (replaces the previous O(n^2)
// scan and its hash-set successor, both removed with the throwing
// containers). Within one store, readdir yields unique basenames; across
// stores, SD identities carry the "sd:" qualifier while internal names are
// bare, so the two sides can never collide. Cache paths start from an
// already-unique published list and the recording transitions below preserve
// uniqueness (erase-then-insert, single LIVE prepend with LIVE excluded
// from cached reads). Placeholders are filtered, never deduplicated.
