#pragma once

// Handwritten native presentation owner for the existing EEZ widget tree.
// Generated screens/Flow remain the behavior source; this layer owns their
// visual layout, section panels and theme selection. Four threshold edits use
// a native draft/Save/Cancel transaction to preserve decimal input.
// Preference writes remain deferred outside the LVGL critical section.

#include "lvgl.h"
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
  THEME_DARK = 0,
  THEME_LIGHT = 1,
} theme_id_t;

// Read the saved preference (NVS `chillog_ui`/`theme`). No LVGL use.
// Unknown/missing value -> THEME_DARK. Call once after nvs_flash_init().
void theme_manager_init(void);

// Currently active theme (RAM copy, already validated).
theme_id_t theme_manager_get(void);

// Request a theme change from a UI event (call with the LVGL lock held, e.g.
// from a button callback in the LVGL task). Applies immediately when different
// and defers the NVS write; persistence happens in theme_manager_poll_save().
void theme_manager_request(theme_id_t id);

// Perform a deferred NVS write if a change is pending. Call from a non-LVGL
// context (app_main loop). Never touches widgets.
void theme_manager_poll_save(void);

// (Re)apply the active palette + spec layout anchors to every existing
// widget. Idempotent: creates the Appearance panel once, overwrites styles on
// repeat calls, never adds timers/callbacks/widgets per call. LVGL lock held.
void theme_apply_all(void);

// Token getters for handwritten chart/lock code. Always the active palette.
lv_color_t theme_bg(void);
lv_color_t theme_panel(void);
lv_color_t theme_rail(void);
lv_color_t theme_text(void);
lv_color_t theme_muted(void);
lv_color_t theme_line(void);
lv_color_t theme_accent(void);
lv_color_t theme_accent_text(void);
lv_color_t theme_temp(void);
lv_color_t theme_humid(void);
lv_color_t theme_warn(void);
lv_color_t theme_surface(void);

// WF06 Clear-hold progress card (owned by main/clear_hold.c).
void theme_clear_card_show(void);
void theme_clear_card_hide(void);
bool theme_clear_card_visible(void);
void theme_clear_card_progress(int32_t elapsed_ms);
void theme_clear_card_result(const char *msg, bool warn);
// Platform hook implemented in main.c. UI-lock only; temporary awake
// ownership never changes the saved Always On preference or unlocks a lock.
void app_format_keep_display_awake(bool active);
// Full-screen formatting/result shield, owned by the native UI.
bool theme_format_progress_visible(void);
// Fast per-tick presentation sync (LVGL lock held, after the Flow tick).
// Updates only changed widgets: Start/Stop label + mark, honest battery
// state, empty-state hint and cached recording period. No storage IO here.
void theme_sync_dynamic(void);

#ifdef __cplusplus
}
#endif
