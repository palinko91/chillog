#pragma once
/* Host default: lean diagnostics (no per-stage heap walks/UART). The real
 * app_resources.c reads CONFIG_CHILLOG_DIAG_FULL_HEAP from the generated
 * target sdkconfig.h; on host the macro stays undefined (lean). */
#undef CONFIG_CHILLOG_DIAG_FULL_HEAP
