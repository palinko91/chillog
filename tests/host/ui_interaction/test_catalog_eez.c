// Host proof for the review-hardened catalog builder (finding A/B/D/E fix):
// real EEZ Values, real catalog_build_array, hook-injected failures at all
// four allocation sites, replacement with externally retained Values,
// Start/Stop shapes, and stale-flag/tick-budget mechanics. Exit 0 = all pass.
// ASan/UBSan clean is required (run with sanitize flags).
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_heap_caps.h"

// Controlled heaps: catalog_psram_* goes through the heap_caps stubs
// (SPIRAM required, counted); EEZ-internal releases go through lv_free
// (counted separately). Full cleanup demands every allocated block freed
// exactly once through either path.
static unsigned long g_hc_alloc, g_hc_free, g_lv_alloc, g_lv_free;

void *heap_caps_malloc(size_t n, uint32_t caps) {
  assert((caps & MALLOC_CAP_SPIRAM) != 0);
  g_hc_alloc++;
  void *p = malloc(n ? n : 1);
  if (!p) abort();
  return p;
}
void heap_caps_free(void *p) {
  if (p) {
    g_hc_free++;
    free(p);
  }
}

extern "C" void *__real_lv_malloc(size_t size);
extern "C" void __real_lv_free(void *p);

// eez::free (lv_free) releases catalog blocks allocated via heap_caps stub;
// both ride the host heap and are counted separately for the exact-once
// invariant below. Link-time wrapped (see test_catalog_eez.py).
extern "C" void *__wrap_lv_malloc(size_t size) {
  g_lv_alloc++;
  void *p = __real_lv_malloc(size ? size : 1);
  if (!p) abort();
  return p;
}

extern "C" void __wrap_lv_free(void *p) {
  if (p) {
    g_lv_free++;
    __real_lv_free(p);
  }
}

// eez-flow.o references the generated native-var table (never used here).

#include "storage_logic.h"

#include "catalog_names.h"
#include "catalog_publish.h"
#include "app_resources.h"  // stale-retry flag declarations (shared C linkage)

// eez-flow.o references the generated native-var table (never used here).
native_var_t native_vars[1] = {{NATIVE_VAR_TYPE_NONE, nullptr, nullptr}};

static int g_fail_after = -1;  // <0: no injection
static bool fail_probe(size_t n) {
  (void)n;
  if (g_fail_after < 0) return false;
  return g_fail_after-- == 0;
}

static void balance_snapshot(unsigned long *a, unsigned long *f) {
  *a = g_hc_alloc;
  *f = g_hc_free + g_lv_free;
}

// Build `count` names: LIVE first, then sd:NNN / bare NN alternation.
static void make_names(char ***out, size_t count) {
  char **names = (char **)malloc(count * sizeof(char *));
  assert(names != nullptr);
  for (size_t i = 0; i < count; i++) {
    char buf[48];
    if (i == 0)
      snprintf(buf, sizeof(buf), "LIVE");
    else if ((i % 2) == 0)
      snprintf(buf, sizeof(buf), "sd:20260101-%06d.csv", (int)(i - 1));
    else
      snprintf(buf, sizeof(buf), "20260101-%06d.csv", (int)(i - 1));
    names[i] = (char *)malloc(strlen(buf) + 1);
    assert(names[i] != nullptr);
    strcpy(names[i], buf);
  }
  *out = names;
}

static void free_names(char **names, size_t count) {
  for (size_t i = 0; i < count; i++) free(names[i]);
  free(names);
}

// Mimics setGlobalVariable's refcount assignment (same operator= path)
// without needing Flow assets.
int main(void) {
  // 0. Defensive: empty input yields a null (non-array) Value, never a
  // partially built one.
  {
    eez::Value empty = catalog_build_array(nullptr, 0);
    assert(!empty.isArray());
  }

  // 1. Real 2005-entry publication: exact content, order, identities.
  char **names = nullptr;
  make_names(&names, 2005);
  {
    eez::Value list = catalog_build_array((const char *const *)names, 2005);
    assert(list.isArray());
    eez::ArrayValue *array = list.getArray();
    assert(array != nullptr && array->arraySize == 2005);
    for (uint32_t i = 0; i < 2005; i++) {
      const char *s = array->values[i].getString();
      assert(s != nullptr && !strcmp(s, names[i]));
    }
    // LIVE first, qualified SD kept, bare internal kept.
    assert(!strcmp(array->values[0].getString(), "LIVE"));
    assert(!strcmp(array->values[1].getString(), "20260101-000000.csv"));
    assert(!strcmp(array->values[2].getString(), "sd:20260101-000001.csv"));
  }
  // 2-5. Inject at each of the four allocation sites; the old catalog
  // (held externally) must be untouched and partial state fully released.
  {
    eez::Value before = catalog_build_array((const char *const *)names, 7);
    assert(before.isArray());
    unsigned long a0, f0;
    balance_snapshot(&a0, &f0);
    // Site 1: array block (first builder alloc).
    g_fail_after = 0;
    g_catalog_alloc_probe = fail_probe;
    eez::Value f1 = catalog_build_array((const char *const *)names, 2005);
    assert(!f1.isArray());
    // Site 2: StringRef object (second builder alloc).
    g_fail_after = 1;
    eez::Value f2 = catalog_build_array((const char *const *)names, 2005);
    assert(!f2.isArray());
    // Site 3: string payload buffer (third builder alloc).
    g_fail_after = 2;
    eez::Value f3 = catalog_build_array((const char *const *)names, 2005);
    assert(!f3.isArray());
    // Site 4: container (publish-list) backing while assembling input.
    g_fail_after = 0;
    CatalogNameList tmp;
    tmp.items = nullptr;
    tmp.used = 0;
    tmp.capacity = 0;
    assert(!catalog_name_list_init(&tmp, 2005));
    catalog_name_list_free(&tmp);
    g_catalog_alloc_probe = nullptr;
    g_fail_after = -1;
    unsigned long a1, f1b;
    balance_snapshot(&a1, &f1b);
    assert(a1 - a0 == f1b - f0);  // zero net change
    // Old catalog untouched by all four failures.
    assert(before.isArray() && before.getArray()->arraySize == 7);
    assert(!strcmp(before.getArray()->values[3].getString(), names[3]));
  }
  // 6. Mid-build failure (1000th alloc): partial cleanup is exact.
  {
    unsigned long a0, f0;
    balance_snapshot(&a0, &f0);
    g_fail_after = 1000;
    g_catalog_alloc_probe = fail_probe;
    eez::Value f = catalog_build_array((const char *const *)names, 2005);
    assert(!f.isArray());
    g_catalog_alloc_probe = nullptr;
    g_fail_after = -1;
    unsigned long a1, f1;
    balance_snapshot(&a1, &f1);
    assert(a1 - a0 == f1 - f0);  // partial build fully released
  }
  // 7. Replacement with externally retained Values (holder mimics the
  // global slot; copies mimic UI readers holding references).
  {
    eez::Value holder = catalog_build_array((const char *const *)names, 2005);
    assert(holder.isArray());
    eez::Value retained = holder;  // rc 2: global + external reader
    eez::Value small = catalog_build_array((const char *const *)names, 5);
    assert(small.isArray());
    holder = small;  // old drops to rc 1 (retained keeps it alive, not freed)
    assert(retained.isArray() && retained.getArray()->arraySize == 2005);
    assert(!strcmp(retained.getArray()->values[2004].getString(),
                   names[2004]));
    assert(holder.isArray() && holder.getArray()->arraySize == 5);
    eez::Value retained2 = holder;
    eez::Value tiny = catalog_build_array((const char *const *)names, 2);
    holder = tiny;
    assert(retained2.getArray()->arraySize == 5);  // second generation kept
    retained = eez::Value();                       // release 2005-entry array
    retained2 = eez::Value();                      // release 5-entry array
    holder = eez::Value();                         // release 2-entry array
    assert(!holder.isArray() && !retained.isArray() && !retained2.isArray());
  }
  free_names(names, 2005);
  names = nullptr;
  // Host-driver `names` used plain malloc/free (not counted). Every
  // catalog block was allocated via catalog_psram_alloc and freed exactly
  // once, either explicitly (catalog_psram_free) or through the EEZ
  // destructor path (eez::free -> test lv_free). Nothing else in this
  // binary allocates, so the pools must reconcile exactly.
  {
    unsigned long ha = g_hc_alloc, hf = g_hc_free;
    unsigned long la = g_lv_alloc, lf = g_lv_free;
    printf("hc_alloc=%lu hc_free=%lu lv_alloc=%lu lv_free=%lu\n", ha, hf, la,
           lf);
    assert(la == 0);        // builder never touches eez::alloc
    assert(ha == hf + lf);  // every PSRAM block freed exactly once
  }

  // 8. Stale-flag + tick-budget mechanics (pure logic, no globals needed).
  {
    assert(!catalog_retry_armed());
    assert(!catalog_retry_tick_due(1000000));
    catalog_note_publish_result(false);
    assert(catalog_retry_armed());
    assert(catalog_retry_tick_due(1000000));   // first attempt allowed
    assert(!catalog_retry_tick_due(1000001));  // throttled: 1 Hz
    assert(catalog_retry_tick_due(2500000));   // second attempt
    assert(catalog_retry_tick_due(3600000));   // third attempt
    assert(!catalog_retry_tick_due(5000000));  // cap reached
    catalog_note_publish_result(true);         // success disarms
    assert(!catalog_retry_armed());
    assert(!catalog_retry_tick_due(6000000));
    catalog_note_publish_result(false);  // failure re-arms with fresh budget
    assert(catalog_retry_armed());
    assert(catalog_retry_tick_due(7000000));
    catalog_note_publish_result(true);
    assert(!catalog_retry_armed());
  }

  printf("CATALOG_EEZ_HOST_PASS\n");
  return 0;
}
