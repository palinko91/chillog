/* Host-test stub of main/ui/vars.h: only the EEZ battery percentage
 * setter used by the production monitor is modelled. The test binary
 * implements it and captures every published value, proving that a
 * successful poll publishes the clamped percent and a failed poll
 * publishes nothing (never a fabricated 0 %). */
#ifndef HOST_STUB_VARS_H
#define HOST_STUB_VARS_H

#include <stdint.h>

void set_var_battery_percentage(int32_t value);

#endif
