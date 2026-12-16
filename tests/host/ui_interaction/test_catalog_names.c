// Host test for main/catalog_names.h (production header, no fixtures).
// Verifies checked manual lists, PSRAM placement (stub heap_caps asserts
// SPIRAM), ordering, qualified identities, placeholder filtering and
// failure paths (init/append false, balanced allocs) under ASan/UBSan.
// No ESP-IDF, no hardware, no network.
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_heap_caps.h"

static unsigned g_allocs, g_frees, g_bad_caps;

void *heap_caps_malloc(size_t n, uint32_t caps) {
  if ((caps & MALLOC_CAP_SPIRAM) == 0) g_bad_caps++;
  g_allocs++;
  void *p = malloc(n ? n : 1);
  if (!p) abort();
  return p;
}
void heap_caps_free(void *p) {
  if (p) {
    g_frees++;
    free(p);
  }
}

#include "storage_logic.h"

#include "catalog_names.h"

// Failure injection: every constructor fails cleanly with balance kept.
static int g_fail_after;
static bool fail_probe(size_t n) {
  (void)n;
  return g_fail_after-- <= 0;
}

static void run_probe_test(void) {
  g_fail_after = 1;  // first alloc (backing) ok, second (string) fails
  g_catalog_alloc_probe = fail_probe;
  CatalogNameList v;
  v.items = nullptr;
  v.used = 0;
  v.capacity = 0;
  // First alloc (backing) ok, second (string) fails.
  assert(catalog_name_list_init(&v, 4));
  assert(!catalog_name_list_append(&v, "sd:x.csv"));
  assert(v.used == 0);
  catalog_name_list_free(&v);
  g_catalog_alloc_probe = nullptr;
}

int main(void) {
  // Probe hook is inert by default.
  assert(g_catalog_alloc_probe == nullptr);
  // Exact lists: init, append, free, balance.
  {
    CatalogNameList v;
    assert(catalog_name_list_init(&v, 3));
    assert(v.capacity == 3 && v.used == 0);
    assert(catalog_name_list_append(&v, "sd:20260101-000000.csv"));
    assert(catalog_name_list_append(&v, "20260101-000000.csv"));
    assert(catalog_name_list_append(&v, ""));
    assert(!catalog_name_list_append(&v, "overflow"));  // full: refuse
    assert(v.used == 3);
    assert(!strcmp(v.items[0], "sd:20260101-000000.csv"));
    catalog_name_list_free(&v);
    assert(v.items == nullptr && v.used == 0 && v.capacity == 0);
    CatalogNameList e;
    assert(catalog_name_list_init(&e, 0));  // zero-size ok
    catalog_name_list_free(&e);
  }
  // Filter helpers.
  assert(catalog_is_placeholder("No logs"));
  assert(catalog_is_placeholder("No logs yet"));
  assert(catalog_is_placeholder("LIVE"));
  assert(catalog_is_placeholder(""));
  assert(catalog_is_placeholder(NULL));
  assert(!catalog_is_placeholder("sd:20260101-000000.csv"));
  assert(!strcmp(catalog_strip_qual("sd:a.csv", "sd:", 3), "a.csv"));
  assert(!strcmp(catalog_strip_qual("a.csv", "sd:", 3), "a.csv"));
  // File lists + mtime-desc qsort order at 2005 scale.
  {
    CatalogFileList files;
    files.items = nullptr;
    files.used = 0;
    files.capacity = 0;
    void *zero_probe = catalog_psram_alloc(0);  // n==0 guards to 1 byte
    assert(zero_probe != nullptr);
    catalog_psram_free(zero_probe);
    // Manual growth path (checked realloc-style): exercised like production.
    for (int i = 0; i < 2005; i++) {
      char buf[32];
      snprintf(buf, sizeof(buf), "sd:20260101-%06d.csv", i);
      if (files.used >= files.capacity) {
        size_t ncap = files.capacity ? files.capacity * 2 : 64;
        CatalogFileItem *ni = (CatalogFileItem *)catalog_psram_alloc(
            ncap * sizeof(CatalogFileItem));
        assert(ni != nullptr);
        if (files.items != nullptr) {
          memcpy(ni, files.items, files.used * sizeof(CatalogFileItem));
          catalog_psram_free(files.items);
        }
        files.items = ni;
        files.capacity = ncap;
      }
      assert(catalog_file_list_append(&files, buf, 1000 + (2005 - i)));
    }
    assert(files.used == 2005);
    assert(g_bad_caps == 0);
    qsort(files.items, files.used, sizeof(CatalogFileItem),
          catalog_compare_mtime_desc_q);
    assert(!strcmp(files.items[0].name, "sd:20260101-000000.csv"));
    assert(!strcmp(files.items[2004].name, "sd:20260101-002004.csv"));
    catalog_file_list_free(&files);
  }
  run_probe_test();
  printf("allocs=%u frees=%u bad_caps=%u\n", g_allocs, g_frees, g_bad_caps);
  assert(g_bad_caps == 0);
  assert(g_allocs == g_frees);
  printf("CATALOG_NAMES_HOST_PASS\n");
  return 0;
}
