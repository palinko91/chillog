/* Minimal FatFs OS glue for the WF18-exFAT host tests (single-threaded).
 * Mirrors the shape of the SDK linux port; malloc-backed, no-op locks. */
#include "ff.h"

#include <stdlib.h>

void *ff_memalloc(UINT msize) { return malloc(msize); }
void ff_memfree(void *mblock) { free(mblock); }

static int *Mutex[FF_VOLUMES + 1];

int ff_mutex_create(int vol) {
  if (vol < 0 || vol > FF_VOLUMES) return 0;
  Mutex[vol] = NULL;
  return 1;
}
void ff_mutex_delete(int vol) { (void)vol; }
int ff_mutex_take(int vol) {
  (void)vol;
  return 1;
}
void ff_mutex_give(int vol) { (void)vol; }

/* Fixed FAT timestamp (2026-01-02 03:04:05): FF_FS_NORTC=0 needs this. */
DWORD get_fattime(void) {
  return ((unsigned long)(2026 - 1980) << 25) | ((unsigned long)1 << 21) |
         ((unsigned long)2 << 16) | ((unsigned long)3 << 11) |
         ((unsigned long)4 << 5) | ((unsigned long)(5 / 2));
}
