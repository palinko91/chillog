#pragma once
#include <stdbool.h>
#include <sys/time.h>
#define SNTP_OPMODE_POLL 1
bool esp_sntp_enabled(void);
void esp_sntp_setoperatingmode(int mode);
void esp_sntp_setservername(unsigned idx, const char *name);
void esp_sntp_set_time_sync_notification_cb(void (*cb)(struct timeval *tv));
void esp_sntp_init(void);
void esp_sntp_stop(void);
