// Checked, catalog-specific PSRAM ownership for the final EEZ catalog data.
//
// Review findings addressed (generated EEZ files untouched):
//  A. A failed makeArrayRef returns a non-array Value whose getArray()
//     computes through a null pointer. This builder never calls
//     makeArrayRef and never calls getArray on an untrusted Value: the
//     array block is allocated and verified here, and only installed
//     Values are ever published.
//  B. ObjectAllocator::allocate placement-constructs before any null check.
//     Every block below is null-checked BEFORE placement construction.
//  D. No abort, no exceptions: every allocation failure releases partial
//     state and returns a null Value (recoverable error).
//  E. EEZ reference objects and string payloads live in explicitly owned
//     PSRAM (catalog_psram_alloc), not in whatever the default allocator
//     happens to pick. Verified by construction, not by a host model.
//
// Lifetime: reference counts start at 1 with VALUE_OPTIONS_REF, mirroring
// the generated builders, so Value::operator=, freeRef, ~ArrayValueRef and
// ~StringRef release everything through the standard EEZ paths. eez::free
// (lv_free -> free) pairs with heap_caps_malloc, so destruction is
// allocator-compatible.

#include "catalog_publish.h"

#include <cstddef>
#include <cstdint>
#include <cstring>

#include "catalog_names.h"

namespace {
// A slot is either vacant (never constructed) or holds a live Value whose
// StringRef has refCounter == 1. Destroying slots [0, done) releases exactly
// the completed StringRefs; the block itself holds nothing else.
void destroy_slots(eez::Value *values, size_t done) {
  for (size_t i = 0; i < done; ++i) values[i].~Value();
}
}  // namespace

eez::Value catalog_build_array(const char *const *names, size_t count) {
  eez::Value null_value;  // UNDEFINED: isArray() == false.
  if (names == nullptr || count == 0) return null_value;

  const size_t block =
      sizeof(eez::ArrayValueRef) + (count - 1) * sizeof(eez::Value);
  void *mem = catalog_psram_alloc(block);
  if (mem == nullptr) return null_value;

  // Verified non-null BEFORE placement construction (finding B).
  eez::ArrayValueRef *ref = new (mem) eez::ArrayValueRef();
  ref->refCounter = 1;
  ref->arrayValue.arraySize = (uint32_t)count;
  ref->arrayValue.arrayType = eez::VALUE_TYPE_STRING;

  size_t done = 0;
  for (; done < count; ++done) {
    const char *src = names[done] ? names[done] : "";
    const size_t len = strlen(src);
    void *sobj = catalog_psram_alloc(sizeof(eez::StringRef));
    if (sobj == nullptr) break;
    // Verified non-null BEFORE placement construction (finding B).
    eez::StringRef *sr = new (sobj) eez::StringRef();
    sr->refCounter = 1;
    sr->str = nullptr;
    void *sbuf = catalog_psram_alloc(len + 1);
    if (sbuf == nullptr) {
      sr->~StringRef();
      catalog_psram_free(sobj);
      break;
    }
    memcpy(sbuf, src, len + 1);
    sr->str = (char *)sbuf;
    // values[0] was already default-constructed as the inline member of the
    // placement-newed ArrayValueRef; construct the remaining slots in place,
    // then fill fields directly (equivalent to the generated builder's
    // assignment, without a temporary and without touching the global
    // refcount protocol).
    eez::Value *slot = &ref->arrayValue.values[done];
    if (done > 0) new (slot) eez::Value();
    slot->type = eez::VALUE_TYPE_STRING_REF;
    slot->options = VALUE_OPTIONS_REF;
    slot->refValue = sr;
  }
  if (done != count) {
    // Partial replacement: release exactly the completed slots, then the
    // block. The header itself owns nothing else, so its destructor (which
    // would re-destroy elements) is deliberately not run.
    destroy_slots(ref->arrayValue.values, done);
    catalog_psram_free(mem);
    return null_value;
  }

  eez::Value list;
  list.type = eez::VALUE_TYPE_ARRAY_REF;
  list.options = VALUE_OPTIONS_REF;
  list.refValue = ref;
  return list;
}

namespace {
bool s_catalog_stale = false;
int64_t s_retry_next_us = 0;
int s_retry_tries = 0;
}  // namespace

extern "C" {
void catalog_note_explicit_trigger(void) {
  // Fresh explicit user/boot/deletion trigger: full retry budget.
  // (Deliberately NOT called by the tick retry path, so failed retries
  // cannot replenish their own budget — previously they reset it forever.)
  s_retry_tries = 0;
  s_retry_next_us = 0;
}

void catalog_note_publish_result(bool ok) {
  s_catalog_stale = !ok;
  if (ok) {
    s_retry_tries = 0;
    s_retry_next_us = 0;
  }
  /* NOTE: on failure the budget is intentionally left untouched. */
}

bool catalog_retry_armed(void) { return s_catalog_stale; }

bool catalog_retry_tick_due(int64_t now_us) {
  if (!s_catalog_stale || now_us < s_retry_next_us || s_retry_tries >= 3)
    return false;
  s_retry_next_us = now_us + 1000000;
  s_retry_tries++;
  return true;
}
}  // extern "C"

// PSRAM-only teardown of a fully built replacement (no eez::free walks).
// Mirrors the builder layout exactly; safe on a suspect heap because every
// block address comes from our own PSRAM allocation.
void catalog_abandon_array(eez::Value *list) {
  if (list == nullptr || !list->isArray()) return;
  eez::ArrayValueRef *ref =
      reinterpret_cast<eez::ArrayValueRef *>(list->refValue);
  if (ref == nullptr || ref->refCounter != 1) {
    // Not exclusively ours (should not happen straight out of the builder);
    // refuse to touch it rather than risk a foreign owner.
    return;
  }
  for (uint32_t i = 0; i < ref->arrayValue.arraySize; ++i) {
    eez::StringRef *sr = reinterpret_cast<eez::StringRef *>(
        ref->arrayValue.values[i].refValue);
    if (sr != nullptr) {
      catalog_psram_free(sr->str);
      catalog_psram_free(sr);
    }
    ref->arrayValue.values[i].refValue = nullptr;
    ref->arrayValue.values[i].type = eez::VALUE_TYPE_UNDEFINED;
    ref->arrayValue.values[i].options = 0;
  }
  catalog_psram_free(ref);
  new (list) eez::Value();  // neutralize handle without eez::free
}
