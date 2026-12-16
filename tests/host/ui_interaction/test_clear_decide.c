/* WF06 Clear-hold boundary unit test: the pure decision function, no LVGL.
 * Compile: gcc -std=c11 -Wall -Wextra -Werror -I<repo>/main test_clear_decide.c
 */
#include "clear_hold.h"
#include <assert.h>
#include <stdio.h>

int main(void) {
  assert(clear_hold_decide(-1) == CLEAR_HOLD_NONE);
  assert(clear_hold_decide(0) == CLEAR_HOLD_NONE);
  assert(clear_hold_decide(2999) == CLEAR_HOLD_NONE);
  assert(clear_hold_decide(3000) == CLEAR_HOLD_CURRENT);
  assert(clear_hold_decide(9999) == CLEAR_HOLD_CURRENT);
  assert(clear_hold_decide(10000) == CLEAR_HOLD_ALL);
  assert(clear_hold_decide(60000) == CLEAR_HOLD_ALL);
  assert(clear_hold_decide(2147483647) == CLEAR_HOLD_ALL);
  puts("PASS: Clear-hold decision boundaries 2999/3000/9999/10000.");
  return 0;
}
