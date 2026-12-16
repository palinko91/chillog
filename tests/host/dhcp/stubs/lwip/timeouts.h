#pragma once
/* Mechanical timeout stub: virtual-time list. The harness fires the
 * registered coarse-timer callback once per simulated second, exactly
 * matching the pinned dhcps_tmr 1-second tick semantics. */
#include "lwip/arch.h"
#include <stdlib.h>

typedef void (*sys_timeout_handler)(void *arg);

struct test_timeout {
  unsigned long long due_ms;
  sys_timeout_handler fn;
  void *arg;
  struct test_timeout *next;
};

extern struct test_timeout *test_timeouts;
extern unsigned long long test_now_ms;

static inline void sys_timeout(unsigned long msecs, sys_timeout_handler fn,
                               void *arg) {
  struct test_timeout *t =
      (struct test_timeout *)calloc(1, sizeof(*t));
  if (!t)
    return;
  t->due_ms = test_now_ms + msecs;
  t->fn = fn;
  t->arg = arg;
  t->next = test_timeouts;
  test_timeouts = t;
}

static inline void sys_untimeout(sys_timeout_handler fn, void *arg) {
  struct test_timeout **pp = &test_timeouts;
  while (*pp) {
    if ((*pp)->fn == fn && (*pp)->arg == arg) {
      struct test_timeout *dead = *pp;
      *pp = dead->next;
      free(dead);
      return;
    }
    pp = &(*pp)->next;
  }
}
