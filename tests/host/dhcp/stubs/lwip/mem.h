#pragma once
/* Mechanical mem stub with EXACT live/peak accounting: the sizes reported
 * here are the real allocation footprint of the pinned lease list, used as
 * the capacity-sizing proof for the retained-lease count. */
#include "lwip/arch.h"
#include <stdlib.h>

extern unsigned long test_mem_current;
extern unsigned long test_mem_peak;

static inline void test_mem_add(unsigned long n) {
  test_mem_current += n;
  if (test_mem_current > test_mem_peak)
    test_mem_peak = test_mem_current;
}
static inline void test_mem_sub(unsigned long n) {
  if (n > test_mem_current)
    test_mem_current = 0;
  else
    test_mem_current -= n;
}

static inline void *mem_calloc(unsigned long count, unsigned long size) {
  unsigned long total = count * size;
  unsigned long *hdr =
      (unsigned long *)malloc(sizeof(*hdr) + (size_t)total);
  if (!hdr)
    return NULL;
  *hdr = total;
  test_mem_add(sizeof(*hdr) + total);
  unsigned char *body = (unsigned char *)(hdr + 1);
  for (unsigned long i = 0; i < total; i++)
    body[i] = 0;
  return (void *)body;
}

static inline void mem_free(void *p) {
  if (!p)
    return;
  unsigned long *hdr = (unsigned long *)p - 1;
  test_mem_sub(sizeof(*hdr) + *hdr);
  free(hdr);
}
