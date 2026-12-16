#pragma once
/* Host stub: heap capability allocator maps to the host heap. Placement is
 * not modeled; tests that assert requested caps provide their own
 * heap_caps_malloc (see test_catalog_names.c). */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
#define MALLOC_CAP_8BIT (1u << 2)
#define MALLOC_CAP_DMA (1u << 3)
#define MALLOC_CAP_SPIRAM (1u << 10)
#define MALLOC_CAP_INTERNAL (1u << 11)
typedef void (*esp_alloc_failed_hook_t)(size_t, uint32_t, const char *);
#ifdef __cplusplus
extern "C" {
#endif
void *heap_caps_malloc(size_t size, uint32_t caps);
void heap_caps_free(void *ptr);
size_t heap_caps_get_free_size(uint32_t caps);
size_t heap_caps_get_minimum_free_size(uint32_t caps);
size_t heap_caps_get_largest_free_block(uint32_t caps);
esp_err_t heap_caps_register_failed_alloc_callback(esp_alloc_failed_hook_t cb);
bool heap_caps_check_integrity_all(bool print_errors);
#ifdef __cplusplus
}
#endif
