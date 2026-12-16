// Host demonstration of the two reviewed EEZ defects (finding A and B),
// using the REAL generated eez-flow.cpp (untouched). Each demo runs in its
// own process (see test_catalog_eez.py); a sanitizer abort OR a bypassed
// guard both prove the defect. Exit 0 with a BYPASS marker means the guard
// failed open without crashing; nonzero exit means the sanitizer caught it.
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ui/eez-flow.h"

// Controlled lv_malloc/lv_free via link-time wrap (see test_catalog_eez.py
// --wrap flags): plain host heap with an injectable failure for demo B.
// Forward everything else to the real LVGL allocator.
static int g_fail_next_lv_malloc = 0;
static unsigned long g_lv_allocs, g_lv_frees;

extern "C" void *__real_lv_malloc(size_t size);
extern "C" void __real_lv_free(void *p);

extern "C" void *__wrap_lv_malloc(size_t size) {
  g_lv_allocs++;
  if (g_fail_next_lv_malloc > 0) {
    g_fail_next_lv_malloc--;
    return nullptr;
  }
  void *p = __real_lv_malloc(size ? size : 1);
  if (!p) abort();
  return p;
}

extern "C" void __wrap_lv_free(void *p) {
  if (p) {
    g_lv_frees++;
    __real_lv_free(p);
  }
}

// eez-flow.o references the generated native-var table (never used here).
native_var_t native_vars[1] = {{NATIVE_VAR_TYPE_NONE, nullptr, nullptr}};

// Finding A: a failed makeArrayRef returns a non-array Value whose
// getArray() computes through a null pointer (the old install guard
// `if (!array)` cannot catch it).
static int demo_array_null(void) {
  eez::Value bad(0, eez::VALUE_TYPE_NULL);  // exactly what failed makeArrayRef returns
  if (bad.isArray()) {
    printf("A-UNEXPECTED-ISARRAY\n");
    return 2;
  }
  // The old code path called getArray() here and tested the result.
  eez::ArrayValue *array = bad.getArray();
  if (array == nullptr) {
    printf("A-GUARDED-NULL\n");
    return 0;  // guard held (not the observed behavior, but safe)
  }
  printf("A-NONNULL-GARBAGE array=%p\n", (void *)array);
  return 0;  // guard bypassed: old code would proceed into UB
}

// Finding B: ObjectAllocator<StringRef>::allocate placement-constructs
// before any null check. Force the sizeof(StringRef) allocation to fail.
static int demo_placement_null(void) {
  g_fail_next_lv_malloc = 1;
  // Must crash (null placement new + member init) or be caught by ASan/UBSan.
  eez::Value v = eez::Value::makeStringRef("sd:20260101-000000.csv", -1, 0x12345678);
  // Reaching here means placement new on null did not fault (unexpected).
  g_fail_next_lv_malloc = 0;
  printf("B-NO-CRASH isString=%d\n", (int)v.isString());
  return 0;
}

int main(int argc, char **argv) {
  if (argc == 2 && !strcmp(argv[1], "A")) return demo_array_null();
  if (argc == 2 && !strcmp(argv[1], "B")) return demo_placement_null();
  printf("usage: demo_before [A|B]\n");
  return 2;
}
