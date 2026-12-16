#pragma once
//
// Checked, catalog-specific PSRAM ownership for the final EEZ catalog data
// (WF21 review findings A/B/D/E).
//
// The generated EEZ `makeArrayRef`/`makeStringRef` path cannot survive an
// allocation failure: a failed array returns a non-array Value whose
// `getArray()` computes through a null pointer (finding A), and
// `ObjectAllocator::allocate` placement-constructs before any null check
// (finding B). Generated files stay untouched, so the catalog builder here
// constructs the identical EEZ structures (`ArrayValueRef`, `StringRef`,
// string payloads) in explicitly owned PSRAM instead of calling those APIs.
//
// Ownership and compatibility:
// - Every block comes from `catalog_psram_alloc` (checked, nullable) and is
//   verified BEFORE any placement construction.
// - Reference counts start at 1 with `VALUE_OPTIONS_REF`, exactly like the
//   generated builders, so `Value::operator=`, `freeRef`, `~ArrayValueRef`
//   and `~StringRef` release everything through the standard EEZ paths.
//   `eez::free` (lv_free -> free) pairs with `heap_caps_malloc`, so no
//   allocator/deallocator mismatch.
// - Any allocation failure releases the partial replacement and returns a
//   null Value; the caller keeps the previous catalog (finding: retain old).
// - No exceptions (firmware builds `-fno-exceptions`) and no abort: all
//   failures are recoverable errors.

#include <stddef.h>
#include <stdint.h>

#include "ui/eez-flow.h"

// (C++-only header: eez::Value cannot cross C linkage.)

// Build an EEZ string-ref array from `count` borrowed C strings. The caller
// guarantees `names` (and every entry) stays alive for the duration of the
// call; payloads are copied into owned PSRAM. `count == 0` is a caller bug
// and returns null (callers install the "No logs" fallback first).
// Returns a null (non-array) Value on ANY allocation failure after freeing
// all partial state. Never aborts.
eez::Value catalog_build_array(const char *const *names, size_t count);

// Releases a fully built array WITHOUT eez::free (PSRAM-only teardown).
// Used when a post-build integrity check fails: the replacement is valid
// but installing it (refcount release of the old array) or destroying the
// local handle (same release path) would walk a suspect heap. All blocks
// were allocated with catalog_psram_alloc, so catalog_psram_free pairs
// them. After the call the handle is neutralized to a null Value.
void catalog_abandon_array(eez::Value *list);

/* Stale-retry flags live in app_resources.h (shared C linkage). */
