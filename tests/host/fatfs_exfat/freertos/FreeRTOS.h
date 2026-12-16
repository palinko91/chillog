/* Host-test shim: satisfies the unconditional freertos includes at the end
 * of the project ffconf.h. The host port (ffsystem_host.c) uses no-op
 * locks, so no FreeRTOS types are needed. NOT firmware code. */
#pragma once
