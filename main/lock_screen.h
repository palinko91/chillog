#pragma once

#include "esp_err.h"
#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

void lock_screen_show(void);
// Update a visible overlay under the LVGL lock (also called by its 500 ms timer).
void lock_screen_refresh(void);
void lock_screen_handle_event(lv_event_t *e);

// Implemented in main.c
void app_unlock_screen(void);
void app_reset_wake_flag(void);
void display_set_power(bool on);

#ifdef __cplusplus
}
#endif
