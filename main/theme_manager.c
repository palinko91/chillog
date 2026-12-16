// WF05 Precision UI — native presentation layer (visual repair).
//
// Owns ALL visual styling + spec geometry for the existing EEZ widget tree.
// Existing action/navigation Flow stays intact. The four threshold editors
// deliberately use a native transactional buffer: binding a partial decimal
// directly to a float destroys the trailing decimal point on the next tick.
// Generated screens and EEZ source remain unchanged; actions.cpp is handwritten.
//
// Rules honored here: no per-frame allocation (all widgets created once),
// no styles/callbacks/timers accumulated per toggle, no business side
// effects (never calls delete/start/stop actions), recording/chart/storage/
// Wi-Fi/clock behavior unchanged.

#include "theme_manager.h"
#include "app_storage_status.h"
#include "app_format.h"
#include "clear_hold.h"
#include "ui_lucide/lucide_icons.h"
#include "chart_manager.h"
#include "max17048.h"
#include "app_flow_glue.h"
#include "recorder.h"
#include "lock_screen.h"
#include "log_period.h"
#include "esp_log.h"
#include "nvs_flash.h"
#include "ui/screens.h"
#include "ui/vars.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>

static const char *TAG = "THEME";

#define NVS_NS "chillog_ui"
#define NVS_KEY_THEME "theme"

// palette.json v1.0, Dark then Light.
typedef struct {
  uint32_t background, panel, rail, text, muted, line, accent, accent_text,
      temperature, humidity, warning, control_surface;
} palette_raw_t;

static const palette_raw_t s_palettes[2] = {
    // Dark
    {0x101820, 0x16232E, 0x0C131B, 0xEDF5FA, 0xA4B7C5, 0x293B49, 0x82E4C4,
     0x102C26, 0xFF9D83, 0x6CC9F1, 0xEDBF75, 0x1D2D3A},
    // Light
    {0xEDF2F4, 0xFFFFFF, 0xE1E9ED, 0x132C3A, 0x536B7A, 0xCBD8DF, 0x087B68,
     0xFFFFFF, 0xBA4D39, 0x007D9F, 0x976405, 0xE8EFF3},
};

static theme_id_t s_theme = THEME_DARK;
static bool s_save_pending = false;

// Once-created native handles (never recreated, never leaked).
static lv_obj_t *s_appearance_dark_btn = NULL;
static lv_obj_t *s_appearance_light_btn = NULL;
static lv_obj_t *s_legend_temp_box = NULL;
static lv_obj_t *s_legend_temp_text = NULL;
static lv_obj_t *s_legend_humid_box = NULL;
static lv_obj_t *s_legend_humid_text = NULL;
static lv_obj_t *s_legend_limit_line = NULL;
static lv_obj_t *s_legend_limit_text = NULL;
// WF06 Clear-hold progress card (same 384x64 plot slot as the notice cards).
static lv_obj_t *s_clear_card = NULL;
static lv_obj_t *s_clear_state = NULL;
static lv_obj_t *s_clear_bar = NULL;
static lv_obj_t *s_clear_elapsed = NULL;
static lv_obj_t *s_clear_mark = NULL;
static lv_obj_t *s_clear_mark3 = NULL;
static lv_obj_t *s_clear_end10 = NULL;
static void create_clear_card_once(void);
static lv_obj_t *s_empty_hint = NULL;
static lv_obj_t *s_batt_na = NULL; // honest "n/a" (shown while gauge invalid/absent)
static lv_obj_t *s_date_native = NULL; // readable date (generated keeps full ID)
static lv_obj_t *s_date_caption = NULL; // fixed-width Start/End column
static lv_obj_t *s_ax_hum_top = NULL;
static lv_obj_t *s_ax_hum_bot = NULL;
static lv_obj_t *s_ax_temp_top = NULL;
static lv_obj_t *s_ax_temp_bot = NULL;
static lv_obj_t *s_rec_mark = NULL; // Play/Stop symbol inside the original action button
static lv_obj_t *s_wifi_off_slash = NULL; // red OFF stroke, child of obj5
// Per-toggle sync cache (avoids redundant style writes every 20 ms).
static bool s_sync_init = false;
static bool s_last_empty_visible = false;
static char s_last_empty_text[40] = "";

static inline lv_color_t tok(uint32_t v) { return lv_color_hex(v); }
static inline const palette_raw_t *pal(void) { return &s_palettes[s_theme]; }

lv_color_t theme_bg(void) { return tok(pal()->background); }
lv_color_t theme_panel(void) { return tok(pal()->panel); }
lv_color_t theme_rail(void) { return tok(pal()->rail); }
lv_color_t theme_text(void) { return tok(pal()->text); }
lv_color_t theme_muted(void) { return tok(pal()->muted); }
lv_color_t theme_line(void) { return tok(pal()->line); }
lv_color_t theme_accent(void) { return tok(pal()->accent); }
lv_color_t theme_accent_text(void) { return tok(pal()->accent_text); }
lv_color_t theme_temp(void) { return tok(pal()->temperature); }
lv_color_t theme_humid(void) { return tok(pal()->humidity); }
lv_color_t theme_warn(void) { return tok(pal()->warning); }
lv_color_t theme_surface(void) { return tok(pal()->control_surface); }

theme_id_t theme_manager_get(void) { return s_theme; }

void theme_manager_init(void) {
  uint8_t v = 0xFF;
  nvs_handle_t h;
  if (nvs_open(NVS_NS, NVS_READONLY, &h) == ESP_OK) {
    if (nvs_get_u8(h, NVS_KEY_THEME, &v) != ESP_OK) {
      v = 0xFF; // missing key -> default below
    }
    nvs_close(h);
  } else {
    ESP_LOGI(TAG, "No saved theme (fresh NVS); default Dark");
  }
  if (v == THEME_LIGHT) {
    s_theme = THEME_LIGHT;
  } else {
    if (v != THEME_DARK && v != 0xFF) {
      ESP_LOGW(TAG, "Unknown saved theme %u; using Dark", v);
    }
    s_theme = THEME_DARK;
  }
  ESP_LOGI(TAG, "Active theme: %s", s_theme == THEME_LIGHT ? "Light" : "Dark");
}

void theme_manager_poll_save(void) {
  if (!s_save_pending) {
    return;
  }
  s_save_pending = false;
  nvs_handle_t h;
  if (nvs_open(NVS_NS, NVS_READWRITE, &h) != ESP_OK) {
    ESP_LOGE(TAG, "NVS open failed; theme choice kept in RAM only");
    return;
  }
  esp_err_t r = nvs_set_u8(h, NVS_KEY_THEME, (uint8_t)s_theme);
  if (r == ESP_OK) {
    r = nvs_commit(h);
  }
  nvs_close(h);
  if (r != ESP_OK) {
    ESP_LOGE(TAG, "Theme persist failed (%s); RAM value kept",
             esp_err_to_name(r));
  } else {
    ESP_LOGI(TAG, "Theme saved: %s", s_theme == THEME_LIGHT ? "Light" : "Dark");
  }
}

// Presentation geometry is absolute only after resetting the inherited
// alignment. lv_obj_set_pos alone DOES NOT clear EEZ's LV_ALIGN_CENTER.
static void place(lv_obj_t *o, int x, int y, int w, int h) {
  if (!o) return;
  lv_obj_set_style_align(o, LV_ALIGN_TOP_LEFT, 0);
  lv_obj_set_style_translate_x(o, 0, 0);
  lv_obj_set_style_translate_y(o, 0, 0);
  lv_obj_set_pos(o, x, y);
  lv_obj_set_size(o, w, h);
}

static void flat(lv_obj_t *o) {
  if (!o) return;
  lv_obj_set_layout(o, LV_LAYOUT_NONE);
  lv_obj_set_style_pad_all(o, 0, 0);
  lv_obj_set_style_border_width(o, 0, 0);
  lv_obj_set_style_radius(o, 0, 0);
  lv_obj_set_style_shadow_width(o, 0, 0);
  lv_obj_set_scrollable(o, false);
  lv_obj_set_scrollbar_mode(o, LV_SCROLLBAR_MODE_OFF);
  lv_obj_scroll_to(o, 0, 0, LV_ANIM_OFF);
}

static void text(lv_obj_t *o, const lv_font_t *font, lv_color_t color) {
  if (!o) return;
  lv_obj_set_style_text_font(o, font, 0);
  lv_obj_set_style_text_color(o, color, 0);
  lv_obj_set_style_text_letter_space(o, 0, 0);
  lv_obj_set_style_text_line_space(o, 0, 0);
}

static void passive(lv_obj_t *o) {
  lv_obj_set_clickable(o, false);
  lv_obj_set_scrollable(o, false);
  lv_obj_set_click_focusable(o, false);
}

// Balance the visible gaps between complete swatch+caption groups. Measure
// the actual captions after assigning text/font, including on the first boot.
// Run only when applying a theme or changing the temperature unit.
static void layout_legend(void) {
  if (!s_legend_temp_text || !s_legend_limit_text) return;
  lv_obj_t *swatches[] = {s_legend_temp_box, s_legend_humid_box, s_legend_limit_line};
  lv_obj_t *captions[] = {s_legend_temp_text, s_legend_humid_text, s_legend_limit_text};
  const int sw_w[] = {13, 13, 20};
  int group_w[3], total = 0;
  for (int i = 0; i < 3; i++) {
    lv_point_t size;
    lv_text_get_size(&size, lv_label_get_text(captions[i]),
                     &lv_font_montserrat_12, 0, 0, 1000, LV_TEXT_FLAG_NONE);
    group_w[i] = sw_w[i] + 6 + size.x;
    total += group_w[i];
  }
  const int left = 12, width = 408;
  int used = 0;
  for (int i = 0; i < 3; i++) {
    // Four equal spaces, rounded independently to avoid accumulated drift.
    int x = left + used + ((width - total) * (i + 1) + 2) / 4;
    place(swatches[i], x, i == 2 ? 48 : 49, sw_w[i], i == 2 ? 3 : 2);
    place(captions[i], x + sw_w[i] + 6, 43, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    used += group_w[i];
  }
}

static void tint(lv_obj_t *img, lv_color_t color) {
  if (!img) return;
  lv_obj_set_style_image_recolor(img, color, 0);
  lv_obj_set_style_image_recolor_opa(img, LV_OPA_COVER, 0);
}

static lv_obj_t *button_label(lv_obj_t *btn) {
  if (!btn) return NULL;
  for (uint32_t i = 0; i < lv_obj_get_child_count(btn); ++i) {
    lv_obj_t *ch = lv_obj_get_child(btn, i);
    if (lv_obj_check_type(ch, &lv_label_class)) return ch;
  }
  return NULL;
}

// STATE_TRICKLE makes child icon/label states follow the parent. Assigning
// CHECKED/PRESSED styles to a child alone does not inherit its parent's state.
static void button_style(lv_obj_t *btn, int radius) {
  if (!btn) return;
  flat(btn);
  lv_obj_set_state_trickle(btn, true);
  lv_obj_set_style_bg_opa(btn, LV_OPA_COVER, 0);
  lv_obj_set_style_bg_color(btn, theme_surface(), 0);
  lv_obj_set_style_bg_color(btn, theme_accent(), LV_STATE_CHECKED);
  lv_obj_set_style_bg_color(btn, theme_accent(), LV_STATE_PRESSED);
  lv_obj_set_style_bg_color(btn, theme_surface(), LV_STATE_DISABLED);
  lv_obj_set_style_radius(btn, radius, 0);
  lv_obj_set_style_shadow_width(btn, 0, LV_STATE_PRESSED);
  lv_obj_set_style_outline_width(btn, 0, 0);
  lv_obj_set_style_opa(btn, LV_OPA_COVER, 0);
  // One controlled disabled treatment; do not compound default-theme opacity.
  lv_obj_set_style_opa(btn, LV_OPA_COVER, LV_STATE_DISABLED);
  lv_state_t state = lv_obj_get_state(btn);
  for (uint32_t i = 0; i < lv_obj_get_child_count(btn); ++i) {
    lv_obj_t *ch = lv_obj_get_child(btn, i);
    passive(ch);
    lv_obj_set_state(ch, LV_STATE_CHECKED, (state & LV_STATE_CHECKED) != 0);
    lv_obj_set_state(ch, LV_STATE_PRESSED, (state & LV_STATE_PRESSED) != 0);
    lv_obj_set_state(ch, LV_STATE_DISABLED, (state & LV_STATE_DISABLED) != 0);
    if (lv_obj_check_type(ch, &lv_label_class)) {
      lv_obj_set_style_text_color(ch, theme_text(), 0);
      lv_obj_set_style_text_color(ch, theme_accent_text(), LV_STATE_CHECKED);
      lv_obj_set_style_text_color(ch, theme_accent_text(), LV_STATE_PRESSED);
      lv_obj_set_style_text_color(ch, theme_muted(), LV_STATE_DISABLED);
    } else if (lv_obj_check_type(ch, &lv_image_class)) {
      tint(ch, theme_text());
      lv_obj_set_style_image_recolor(ch, theme_accent_text(), LV_STATE_CHECKED);
      lv_obj_set_style_image_recolor(ch, theme_accent_text(), LV_STATE_PRESSED);
      lv_obj_set_style_image_recolor(ch, theme_muted(), LV_STATE_DISABLED);
    }
  }
}

static lv_obj_t *s_rail_icons[3];
static lv_obj_t *s_nav_icons[2];
static lv_obj_t *s_menu_content;
static lv_obj_t *s_menu_title;
static lv_obj_t *s_appearance_title;
static lv_obj_t *s_clock_hint;
static lv_obj_t *s_back_icon;
static lv_obj_t *s_tab_track;
static lv_obj_t *s_tab_btns[4];
static lv_obj_t *s_panels[4];
static lv_obj_t *s_limit_headers[2];
static lv_obj_t *s_storage_card = NULL;
static lv_obj_t *s_storage_icon = NULL;
static lv_obj_t *s_storage_title = NULL;
static lv_obj_t *s_storage_badge = NULL;
static lv_obj_t *s_storage_status = NULL;
static lv_obj_t *s_storage_fs = NULL;
static lv_obj_t *s_storage_cap = NULL;
static lv_obj_t *s_storage_free = NULL;
static lv_obj_t *s_storage_pct = NULL;
static lv_obj_t *s_storage_bar = NULL;
static lv_obj_t *s_storage_dest = NULL;
static lv_obj_t *s_storage_note = NULL;
static lv_obj_t *s_storage_refresh = NULL;
static lv_obj_t *s_storage_format = NULL;
static lv_obj_t *s_storage_format_icon = NULL;
static lv_obj_t *s_format_layer = NULL;
static lv_obj_t *s_format_card = NULL;
static lv_obj_t *s_format_title = NULL;
static lv_obj_t *s_format_icon = NULL;
static lv_obj_t *s_format_text = NULL;
static lv_obj_t *s_format_hint = NULL;
static lv_obj_t *s_format_confirm = NULL;
static lv_obj_t *s_format_cancel = NULL;
/* One reusable top-layer progress/result shield; no per-tick objects. */
static lv_obj_t *s_format_progress, *s_progress_card, *s_progress_title;
static lv_obj_t *s_progress_status, *s_progress_track, *s_progress_fill;
static lv_obj_t *s_progress_elapsed, *s_progress_eta, *s_progress_hint, *s_progress_done;
static bool s_progress_visible;
static uint32_t s_progress_job;
static int s_progress_theme = -1;
static void format_progress_sync(void);

static uint32_t s_format_token = 0;
static uint32_t s_format_gen = 0;
static char s_storage_last[7][64];
static bool s_storage_init = false;
static int s_storage_style_key = -1;
static int s_storage_last_pct = -2;
static int s_menu_tab;
static const char *s_tab_names[] = {"Display", "Logging", "Limits", "Storage"};

// Original four fields keep their handles and generated display bindings.
// Only the unbound draft receives keystrokes; Save commits once, Cancel/Back
// discards it. The normal Menu Back callback is never invoked by editor Back.
static lv_obj_t *s_edit_field, *s_edit_hint, *s_edit_draft, *s_edit_error;
static lv_obj_t *s_edit_back;
// WF28 recording-limit read-only panel: while a session owns the limits,
// the editing form (headers, checkboxes, numeric fields, idle hint) hides
// beneath one wrapper and a purposeful read-only panel shows instead.
// Created once with the Limits panel; toggled/updated from the UI pass.
// No generated-file edits: handles and bindings move with the widgets,
// and the generated Flow tick keeps owning the children's own flags.
static lv_obj_t *s_limit_edit_wrap = NULL;
static bool s_limit_wrapped = false;
static lv_obj_t *s_limit_hint = NULL;
static lv_obj_t *s_limit_ro_wrap = NULL;
static lv_obj_t *s_limit_ro_row[2] = {NULL, NULL};
static lv_obj_t *s_limit_ro_name[2] = {NULL, NULL};
static lv_obj_t *s_limit_ro_range[2] = {NULL, NULL};
static lv_obj_t *s_limit_ro_status = NULL;
static lv_obj_t *s_limit_ro_icon = NULL;
static lv_obj_t *s_limit_ro_title = NULL;
static lv_obj_t *s_limit_ro_sub = NULL;
static bool s_limits_lock_last = false;
static bool s_limits_lock_have = false;
static int s_limit_ro_sel = -1;
static bool s_limit_ro_last_en[2] = {false, false};
static float s_limit_ro_last_lo[2] = {0.0f, 0.0f};
static float s_limit_ro_last_hi[2] = {0.0f, 0.0f};
static char s_limit_ro_last_title[48] = "";
static char s_limit_ro_last_sub[48] = "";
static void limit_ro_row_cb(lv_event_t *e);
static void limits_ro_refresh(bool force);
static int s_edit_index = -1;
static bool s_editor_finishing;

static const char *const s_numeric_map[] = {
  "7", "8", "9", LV_SYMBOL_BACKSPACE, "\n",
  "4", "5", "6", "Clear", "\n",
  "1", "2", "3", "Save", "\n",
  "+/-", "0", ".", "Cancel", ""
};
static const lv_buttonmatrix_ctrl_t s_numeric_ctrl[] = {
#define NUM_KEY (1 | LV_BUTTONMATRIX_CTRL_CLICK_TRIG | LV_BUTTONMATRIX_CTRL_NO_REPEAT)
  NUM_KEY,NUM_KEY,NUM_KEY,NUM_KEY, NUM_KEY,NUM_KEY,NUM_KEY,NUM_KEY,
  NUM_KEY,NUM_KEY,NUM_KEY,NUM_KEY | LV_BUTTONMATRIX_CTRL_CHECKED,
  NUM_KEY,NUM_KEY,NUM_KEY,NUM_KEY
#undef NUM_KEY
};

static void row_button(lv_obj_t *btn, lv_obj_t *img, lv_obj_t *lb,
                       const lv_font_t *font, int gap) {
  if (!btn || !lb) return;
  // Flex centers the icon+label as one measured unit in the zero-pad box.
  text(lb, font, theme_text());
  lv_label_set_long_mode(lb, LV_LABEL_LONG_CLIP);
  place(lb, 0, 0, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
  if (img) place(img, 0, 0, 16, 16);
  lv_obj_set_flex_flow(btn, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(btn, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER,
                        LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_column(btn, gap, 0);
}

static void rail_button(lv_obj_t *btn, int y, const char *caption,
                        lv_obj_t **img, const lv_image_dsc_t *src) {
  if (!btn) return;
  button_style(btn, 10);
  place(btn, 4, y, 40, 40);
  lv_obj_t *lb = button_label(btn);
  if (lb) {
    lv_label_set_text(lb, caption);
    text(lb, &lv_font_montserrat_12, theme_text());
    lv_obj_set_style_text_align(lb, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(lb, LV_LABEL_LONG_CLIP);
    place(lb, 0, 23, 40, 16);
  }
  if (img && src) {
    if (!*img) *img = lv_image_create(btn);
    lv_image_set_src(*img, src);
    place(*img, 11, 3, 18, 18);
    passive(*img);
  }
  button_style(btn, 10);
}

static void style_switch(lv_obj_t *o) {
  if (!o) return;
  lv_obj_set_style_bg_color(o, theme_line(), LV_PART_MAIN);
  lv_obj_set_style_bg_color(o, theme_accent(), LV_PART_INDICATOR);
  lv_obj_set_style_bg_color(o, theme_accent(),
                            LV_PART_INDICATOR | LV_STATE_CHECKED);
  lv_obj_set_style_bg_color(o, theme_text(), LV_PART_KNOB);
  lv_obj_set_style_bg_color(o, theme_text(), LV_PART_KNOB | LV_STATE_CHECKED);
  lv_obj_set_style_border_width(o, 0, LV_PART_MAIN);
  lv_obj_set_style_shadow_width(o, 0, LV_PART_MAIN);
}
static void style_slider(lv_obj_t *o) { style_switch(o); }

static void style_field(lv_obj_t *o) {
  if (!o) return;
  lv_obj_set_style_bg_color(o, theme_panel(), 0);
  lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
  lv_obj_set_style_text_color(o, theme_text(), 0);
  lv_obj_set_style_text_font(o, &lv_font_montserrat_14, 0);
  lv_obj_set_style_border_width(o, 1, 0);
  lv_obj_set_style_border_color(o, theme_line(), 0);
  lv_obj_set_style_border_color(o, theme_accent(), LV_STATE_FOCUSED);
  lv_obj_set_style_radius(o, 8, 0);
  lv_obj_set_style_pad_all(o, 8, 0);
  lv_obj_set_style_shadow_width(o, 0, 0);
}

static void style_checkbox(lv_obj_t *o) {
  if (!o) return;
  text(o, &lv_font_montserrat_14, theme_text());
  lv_obj_set_style_bg_color(o, theme_panel(), LV_PART_INDICATOR);
  lv_obj_set_style_border_color(o, theme_muted(), LV_PART_INDICATOR);
  lv_obj_set_style_border_width(o, 1, LV_PART_INDICATOR);
  lv_obj_set_style_bg_color(o, theme_accent(),
                            LV_PART_INDICATOR | LV_STATE_CHECKED);
  lv_obj_set_style_text_color(o, theme_accent_text(),
                              LV_PART_INDICATOR | LV_STATE_CHECKED);
}

static void show_menu_tab(int idx) {
  if (idx < 0 || idx > 3) return;
  s_menu_tab = idx;
  // Segmented control: the selected segment carries a soft surface tint
  // with accent text; inactive segments stay transparent with muted text.
  // Labels share one font and stay centered on the same baseline.
  for (int i = 0; i < 4; ++i) {
    if (s_panels[i]) lv_obj_set_hidden(s_panels[i], i != idx || s_edit_field);
    if (!s_tab_btns[i]) continue;
    button_style(s_tab_btns[i], 6);
    if (i == idx) {
      lv_obj_set_style_bg_color(s_tab_btns[i], theme_surface(), 0);
      lv_obj_set_style_bg_opa(s_tab_btns[i], LV_OPA_COVER, 0);
      text(button_label(s_tab_btns[i]), &lv_font_montserrat_14,
           theme_accent());
    } else {
      lv_obj_set_style_bg_opa(s_tab_btns[i], LV_OPA_TRANSP, 0);
      text(button_label(s_tab_btns[i]), &lv_font_montserrat_14,
           theme_muted());
    }
    lv_obj_center(button_label(s_tab_btns[i]));
  }
  if (s_tab_track) lv_obj_set_hidden(s_tab_track, s_edit_field != NULL);
}

static void tab_cb(lv_event_t *e) {
  if (lv_event_get_code(e) == LV_EVENT_RELEASED)
    show_menu_tab((int)(uintptr_t)lv_event_get_user_data(e));
}
static void appearance_cb(lv_event_t *e) {
  if (lv_event_get_code(e) == LV_EVENT_RELEASED)
    theme_manager_request((theme_id_t)(uintptr_t)lv_event_get_user_data(e));
}
static lv_obj_t *make_appearance(lv_obj_t *panel, const void *src,
                                  const char *caption, theme_id_t id) {
  lv_obj_t *btn = lv_button_create(panel);
  lv_obj_t *img = lv_image_create(btn);
  lv_image_set_src(img, src);
  passive(img);
  lv_obj_t *lb = lv_label_create(btn);
  lv_label_set_text(lb, caption);
  passive(lb);
  lv_obj_add_event_cb(btn, appearance_cb, LV_EVENT_RELEASED,
                      (void *)(uintptr_t)id);
  return btn;
}
static void appearance_style(lv_obj_t *btn, bool selected) {
  if (!btn) return;
  button_style(btn, 7);
  lv_obj_set_style_bg_color(btn, selected ? theme_accent() : theme_surface(), 0);
  lv_obj_t *img = lv_obj_get_child(btn, 0), *lb = lv_obj_get_child(btn, 1);
  row_button(btn, img, lb, &lv_font_montserrat_12, 6);
  lv_color_t c = selected ? theme_accent_text() : theme_text();
  text(lb, &lv_font_montserrat_12, c);
  tint(img, c);
}

static float threshold_value(int i) {
  return i == 0 ? get_var_temp_upper_threshold() : i == 1 ?
      get_var_temp_lower_threshold() : i == 2 ?
      get_var_humidity_upper_threshold() : get_var_humidity_lower_threshold();
}
static void threshold_assign(int i, float value) {
  if (i == 0) set_var_temp_upper_threshold(value);
  else if (i == 1) set_var_temp_lower_threshold(value);
  else if (i == 2) set_var_humidity_upper_threshold(value);
  else set_var_humidity_lower_threshold(value);
}
static void editor_error(const char *message) {
  lv_label_set_text(s_edit_error, message);
  lv_obj_set_style_border_color(s_edit_draft,
      message[0] ? theme_warn() : theme_accent(), 0);
}
static bool editor_commit(void) {
  char input[32];
  snprintf(input, sizeof(input), "%s", lv_textarea_get_text(s_edit_draft));
  // WF28: recheck on Save. The draft may predate the recording (editor
  // opened before Start); a locked Save explains and refuses instead of
  // applying later automatically.
  if (chillog_limits_locked()) {
    editor_error("Stop recording to change limits");
    return false;
  }
  int separators = 0;
  for (char *p = input; *p; ++p) {
    if (*p == ',' || *p == '.') { ++separators; *p = '.'; }
  }
  char *end;
  float value = strtof(input, &end);
  if (!input[0] || end == input || *end || separators > 1 || !isfinite(value)) {
    editor_error("Enter a number, for example 28.5"); return false;
  }
  bool temperature = s_edit_index < 2;
  if (value < (temperature ? -40.0f : 0.0f) ||
      value > (temperature ? 125.0f : 100.0f)) {
    editor_error(temperature ? "Temperature range: -40 to 125 °C" :
                              "Humidity range: 0 to 100 %");
    return false;
  }
  float other = threshold_value(s_edit_index ^ 1);
  if ((s_edit_index % 2 == 0 && value <= other) ||
      (s_edit_index % 2 == 1 && value >= other)) {
    editor_error("Upper limit must be greater than lower"); return false;
  }
  threshold_assign(s_edit_index, value);
  return true;
}
static void editor_finish(bool save) {
  if (!s_edit_field || s_editor_finishing) return;
  if (save && !editor_commit()) return;
  s_editor_finishing = true;
  lv_keyboard_set_textarea(objects.number_keyboard, NULL);
  lv_obj_set_hidden(objects.number_keyboard, true);
  lv_obj_set_hidden(s_edit_draft, true);
  lv_obj_set_hidden(s_edit_hint, true);
  lv_obj_set_hidden(s_edit_error, true);
  lv_obj_set_hidden(s_edit_back, true);
  s_edit_field = NULL;
  s_edit_index = -1;
  show_menu_tab(2);
  s_editor_finishing = false;
}
static void editor_back_cb(lv_event_t *e) {
  if (lv_event_get_code(e) == LV_EVENT_RELEASED) editor_finish(false);
}
static void editor_keyboard_cb(lv_event_t *e) {
  if (!s_edit_field) return;
  lv_event_code_t code = lv_event_get_code(e);
  if (code == LV_EVENT_READY) editor_finish(true);
  else if (code == LV_EVENT_CANCEL) editor_finish(false);
  else if (code == LV_EVENT_VALUE_CHANGED) {
    uint32_t id = lv_keyboard_get_selected_button(objects.number_keyboard);
    if (id == LV_BUTTONMATRIX_BUTTON_NONE) return;
    const char *key = lv_keyboard_get_button_text(objects.number_keyboard, id);
    if (!strcmp(key, "Save")) editor_finish(true);
    else if (!strcmp(key, "Cancel")) editor_finish(false);
    else if (!strcmp(key, "Clear")) lv_textarea_set_text(s_edit_draft, "");
  }
}
static void editor_draft_cb(lv_event_t *e) {
  if (lv_event_get_code(e) == LV_EVENT_VALUE_CHANGED && s_edit_error)
    editor_error("");
}
static void editor_field_cb(lv_event_t *e) {
  if (lv_event_get_code(e) != LV_EVENT_CLICKED || s_edit_field) return;
  // WF28: locked editors do not open at all (the DISABLED state already
  // blocks the tap; this covers any path that still delivers it).
  if (chillog_limits_locked()) return;
  s_edit_index = (int)(uintptr_t)lv_event_get_user_data(e);
  s_edit_field = lv_event_get_target_obj(e);
  static const char *const names[] = {"Temperature upper (°C)",
      "Temperature lower (°C)", "Humidity upper (%)", "Humidity lower (%)"};
  lv_label_set_text(s_edit_hint, names[s_edit_index]);
  char value[32];
  snprintf(value, sizeof(value), "%.9g", (double)threshold_value(s_edit_index));
  lv_textarea_set_text(s_edit_draft, value);
  lv_textarea_set_cursor_pos(s_edit_draft, LV_TEXTAREA_CURSOR_LAST);
  editor_error("");
  lv_keyboard_set_mode(objects.number_keyboard, LV_KEYBOARD_MODE_USER_1);
  lv_keyboard_set_textarea(objects.number_keyboard, s_edit_draft);
  lv_obj_set_hidden(objects.number_keyboard, false);
  lv_obj_set_hidden(s_edit_draft, false);
  lv_obj_set_hidden(s_edit_hint, false);
  lv_obj_set_hidden(s_edit_error, false);
  lv_obj_set_hidden(s_edit_back, false);
  show_menu_tab(2);
  lv_obj_move_foreground(s_edit_draft);
  lv_obj_move_foreground(s_edit_hint);
  lv_obj_move_foreground(s_edit_error);
  lv_obj_move_foreground(objects.number_keyboard);
  lv_obj_move_foreground(s_edit_back);
}

static void storage_refresh_cb(lv_event_t *e) {
  if (lv_event_get_code(e) != LV_EVENT_RELEASED)
    return;
  /* LVGL-safe: only request; the timer task does the re-read. */
  app_storage_status_request_refresh();
}

/* Local semantic danger roles: do not recolor unrelated accepted controls.
 * The solid fill keeps white text legible in both themes. */
static lv_color_t storage_danger(void) {
  return tok(s_theme == THEME_DARK ? 0xFFA7AD : 0xB83243);
}
static lv_color_t storage_danger_fill(void) { return tok(0xB83243); }

static void storage_action_style(lv_obj_t *btn, bool danger, bool solid,
                                 int width, lv_obj_t *icon) {
  button_style(btn, 9);
  lv_color_t fill = solid ? storage_danger_fill() : theme_panel();
  lv_color_t fg = danger ? (solid ? tok(0xFFFFFF) : storage_danger())
                         : theme_text();
  lv_color_t press = danger ? tok(0x9F2536) : theme_accent();
  lv_color_t press_fg = danger ? tok(0xFFFFFF) : theme_accent_text();
  lv_obj_set_style_bg_color(btn, fill, 0);
  lv_obj_set_style_bg_color(btn, fill, LV_STATE_CHECKED);
  lv_obj_set_style_bg_color(btn, press, LV_STATE_PRESSED);
  lv_obj_set_style_bg_color(btn, theme_surface(), LV_STATE_DISABLED);
  lv_obj_set_style_border_width(btn, 1, 0);
  lv_obj_set_style_border_color(btn, danger ? storage_danger() : theme_line(), 0);
  lv_obj_set_style_border_color(btn, danger ? storage_danger() : theme_accent(),
                                LV_STATE_FOCUSED);
  lv_obj_set_style_border_color(btn, press, LV_STATE_PRESSED);
  lv_obj_set_style_border_color(btn, theme_line(), LV_STATE_DISABLED);
  lv_obj_t *lb = button_label(btn);
  if (lb) {
    text(lb, &lv_font_montserrat_14, fg);
    lv_obj_set_style_text_color(lb, fg, LV_STATE_CHECKED);
    lv_obj_set_style_text_color(lb, press_fg, LV_STATE_PRESSED);
    lv_obj_set_style_text_color(lb, theme_muted(), LV_STATE_DISABLED);
    lv_point_t size;
    lv_text_get_size(&size, lv_label_get_text(lb), &lv_font_montserrat_14,
                     0, 0, width, LV_TEXT_FLAG_NONE);
    int group = size.x + (icon ? 26 : 0);
    place(lb, (width - group) / 2 + (icon ? 26 : 0),
          (44 - size.y) / 2, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    if (icon) place(icon, (width - group) / 2, 13, 18, 18);
  }
  if (icon) {
    tint(icon, fg);
    lv_obj_set_style_image_recolor(icon, fg, LV_STATE_CHECKED);
    lv_obj_set_style_image_recolor(icon, press_fg, LV_STATE_PRESSED);
    lv_obj_set_style_image_recolor(icon, theme_muted(), LV_STATE_DISABLED);
  }
}

static void format_hide(void) {
  if (s_format_layer) lv_obj_set_hidden(s_format_layer, true);
}

static void format_menu_unloaded_cb(lv_event_t *e) {
  if (lv_event_get_code(e) != LV_EVENT_SCREEN_UNLOADED ||
      !s_format_layer || lv_obj_is_hidden(s_format_layer)) return;
  /* Leaving the screen cannot leave an invisible TFT confirmation behind. */
  if (app_format_state() == CHILLOG_FORMAT_ARMED) app_format_cancel();
  format_hide();
}

static void format_open_cb(lv_event_t *e) {
  if (lv_event_get_code(e) != LV_EVENT_RELEASED)
    return;
  uint32_t tok = 0, gen = 0;
  if (!app_format_request(&tok, &gen))
    return;
  s_format_token = tok;
  s_format_gen = gen;
  if (s_format_layer) {
    lv_label_set_text(s_format_hint, "Internal recordings stay intact.");
    lv_obj_set_state(s_format_confirm, LV_STATE_DISABLED, false);
    lv_obj_move_foreground(s_format_layer);
    lv_obj_set_hidden(s_format_layer, false);
    if (lv_obj_get_group(s_format_cancel)) lv_group_focus_obj(s_format_cancel);
  }
}

static void format_cancel_cb(lv_event_t *e) {
  if (lv_event_get_code(e) != LV_EVENT_RELEASED)
    return;
  app_format_cancel();
  format_hide();
}

static void format_confirm_cb(lv_event_t *e) {
  if (lv_event_get_code(e) != LV_EVENT_RELEASED)
    return;
  /* Confirm validates token/generation/freshness; the worker formats. */
  if (app_format_confirm(s_format_token, s_format_gen)) {
    format_hide();
    format_progress_sync();
  } else {
    lv_label_set_text(s_format_hint, "Not confirmed. Cancel and try again.");
  }
}


bool theme_format_progress_visible(void) { return s_progress_visible; }

static void format_progress_done_cb(lv_event_t *e) {
  if (lv_event_get_code(e) != LV_EVENT_RELEASED ||
      app_format_state() == CHILLOG_FORMAT_BUSY) return;
  s_progress_visible = false;
  lv_obj_set_hidden(s_format_progress, true);
  app_format_keep_display_awake(false);
}

static lv_obj_t *progress_label(lv_obj_t *parent, const char *value) {
  lv_obj_t *label = lv_label_create(parent);
  lv_label_set_text(label, value);
  passive(label);
  return label;
}

static void create_format_progress_once(void) {
  if (s_format_progress) return;
  s_format_progress = lv_obj_create(lv_layer_top());
  lv_obj_remove_style_all(s_format_progress);
  lv_obj_set_scrollable(s_format_progress, false);
  lv_obj_set_clickable(s_format_progress, true);
  lv_obj_set_click_focusable(s_format_progress, false);
  place(s_format_progress, 0, 0, 480, 272);
  s_progress_card = lv_obj_create(s_format_progress);
  lv_obj_remove_style_all(s_progress_card);
  passive(s_progress_card);
  place(s_progress_card, 24, 24, 432, 224);
  s_progress_title = progress_label(s_progress_card, "Formatting SD card");
  place(s_progress_title, 24, 14, 384, 26);
  s_progress_status = progress_label(s_progress_card, "Preparing the SD card");
  lv_label_set_long_mode(s_progress_status, LV_LABEL_LONG_WRAP);
  place(s_progress_status, 24, 46, 384, 36);
  s_progress_track = lv_obj_create(s_progress_card);
  lv_obj_remove_style_all(s_progress_track);
  passive(s_progress_track);
  place(s_progress_track, 24, 90, 384, 6);
  s_progress_fill = lv_obj_create(s_progress_track);
  lv_obj_remove_style_all(s_progress_fill);
  passive(s_progress_fill);
  place(s_progress_fill, 0, 0, 96, 6);
  s_progress_elapsed = progress_label(s_progress_card, "Elapsed 00:00");
  place(s_progress_elapsed, 24, 104, 190, 22);
  s_progress_eta = progress_label(s_progress_card, "");
  place(s_progress_eta, 220, 104, 188, 22);
  s_progress_hint = progress_label(s_progress_card,
      "Keep the device powered on.\nDo not remove the SD card.");
  lv_label_set_long_mode(s_progress_hint, LV_LABEL_LONG_WRAP);
  place(s_progress_hint, 24, 132, 384, 36);
  s_progress_done = lv_button_create(s_progress_card);
  lv_obj_remove_style_all(s_progress_done);
  place(s_progress_done, 160, 156, 112, 44);
  progress_label(s_progress_done, "Done");
  lv_obj_add_event_cb(s_progress_done, format_progress_done_cb,
                      LV_EVENT_RELEASED, NULL);
  lv_obj_set_hidden(s_format_progress, true);
}

static void format_progress_sync(void) {
  chillog_format_progress_t p;
  if (!app_format_progress_copy(&p)) return; /* retain the existing shield */
  bool terminal = p.state == CHILLOG_FORMAT_DONE || p.state == CHILLOG_FORMAT_ERROR;
  if (p.job_id && p.job_id != s_progress_job &&
      (p.state == CHILLOG_FORMAT_BUSY || terminal)) {
    create_format_progress_once();
    s_progress_job = p.job_id;
    s_progress_visible = true;
    format_hide();
    lv_obj_set_hidden(s_format_progress, false);
    app_format_keep_display_awake(true);
  }
  if (!s_progress_visible) return;
  if (s_progress_theme != (int)s_theme) {
    lv_obj_set_style_bg_color(s_format_progress, theme_bg(), 0);
    lv_obj_set_style_bg_opa(s_format_progress, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(s_progress_card, theme_panel(), 0);
    lv_obj_set_style_bg_opa(s_progress_card, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_progress_card, 1, 0);
    lv_obj_set_style_border_color(s_progress_card, theme_line(), 0);
    lv_obj_set_style_radius(s_progress_card, 14, 0);
    text(s_progress_title, &lv_font_montserrat_18, theme_text());
    text(s_progress_status, &lv_font_montserrat_14, theme_muted());
    text(s_progress_elapsed, &lv_font_montserrat_14, theme_text());
    text(s_progress_eta, &lv_font_montserrat_14, theme_muted());
    text(s_progress_hint, &lv_font_montserrat_12, theme_muted());
    lv_obj_set_style_bg_color(s_progress_track, theme_surface(), 0);
    lv_obj_set_style_bg_opa(s_progress_track, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(s_progress_track, 3, 0);
    lv_obj_set_style_bg_color(s_progress_fill, theme_accent(), 0);
    lv_obj_set_style_bg_opa(s_progress_fill, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(s_progress_fill, 3, 0);
    storage_action_style(s_progress_done, false, false, 112, NULL);
    s_progress_theme = (int)s_theme;
  }
  bool busy = p.state == CHILLOG_FORMAT_BUSY;
  bool error = p.state == CHILLOG_FORMAT_ERROR;
  const char *title = busy ? "Formatting SD card" :
      error ? "Formatting needs attention" : "SD card ready";
  const char *status = p.status[0] ? p.status : "Operation finished.";
  if (busy) {
    switch (p.phase) {
    case CHILLOG_FORMAT_PREPARING: status = "Preparing the SD card"; break;
    case CHILLOG_FORMAT_FORMATTING:
      /* Truthful erase/construction split from explicit observations: the
       * erase label requires an observed discard entry (never zero writes);
       * construction requires writes or a finished discard; otherwise the
       * phase is honestly indeterminate ("Formatting..."). */
      if (p.erase_state == CHILLOG_FORMAT_ERASE_ACTIVE) status = "Erasing...";
      else if (p.written_sectors > 0 || p.erase_state == CHILLOG_FORMAT_ERASE_DONE_OK ||
               p.erase_state == CHILLOG_FORMAT_ERASE_DONE_FAIL) status = "Writing filesystem...";
      else status = "Formatting...";
      break;
    case CHILLOG_FORMAT_VERIFYING: status = "Checking the SD card"; break;
    case CHILLOG_FORMAT_FINISHING: status = "Refreshing storage and recordings"; break;
    }
  }
  if (strcmp(lv_label_get_text(s_progress_title), title)) lv_label_set_text(s_progress_title, title);
  if (strcmp(lv_label_get_text(s_progress_status), status)) lv_label_set_text(s_progress_status, status);
  lv_obj_set_style_text_color(s_progress_title, error ? theme_temp() : theme_text(), 0);
  uint64_t seconds = (uint64_t)(p.elapsed_us > 0 ? p.elapsed_us : 0) / 1000000;
  char elapsed[48];
  snprintf(elapsed, sizeof(elapsed), "Elapsed %02llu:%02u",
      (unsigned long long)(seconds / 60), (unsigned)(seconds % 60));
  if (strcmp(lv_label_get_text(s_progress_elapsed), elapsed)) lv_label_set_text(s_progress_elapsed, elapsed);
  /* Remaining-time estimate ONLY as a current-job construction throughput
   * (p.eta_valid). Plain wording, scope carried by the adjacent "Writing
   * filesystem..." status; hidden otherwise — unknown-duration erase is
   * honestly unknown. */
  char eta[48] = "";
  if (busy && p.eta_valid && p.eta_us > 0) {
    uint64_t left = (uint64_t)p.eta_us / 1000000;
    if (left < 60) {
      snprintf(eta, sizeof(eta), "About %llu second%s left",
               (unsigned long long)left, left == 1 ? "" : "s");
    } else if (left % 60 == 0) {
      snprintf(eta, sizeof(eta), "About %llu min left",
               (unsigned long long)(left / 60));
    } else {
      snprintf(eta, sizeof(eta), "About %llu min %llu s left",
               (unsigned long long)(left / 60), (unsigned long long)(left % 60));
    }
  }
  if (strcmp(lv_label_get_text(s_progress_eta), eta)) lv_label_set_text(s_progress_eta, eta);
  lv_obj_set_hidden(s_progress_hint, !busy);
  lv_obj_set_hidden(s_progress_done, busy);
  /* Triangle motion is an indeterminate indicator, NOT an estimate of
   * percent complete. Existing UI ticks drive it; no extra timer/allocator.
   * Once the formatter's own planned total is known and construction writes
   * exist outside an active erase, the bar fills genuinely
   * (completed vs planned) and the motion stops. Card capacity is never the
   * denominator: formatting writes metadata, not the card. */
  if (busy && !(p.phase == CHILLOG_FORMAT_FORMATTING &&
                p.erase_state != CHILLOG_FORMAT_ERASE_ACTIVE &&
                p.planned_sectors > 0 && p.written_sectors > 0)) {
    uint32_t step = (lv_tick_get() / 100) % 24;
    uint32_t x = (step <= 12 ? step : 24 - step) * 24;
    lv_obj_set_width(s_progress_fill, 96);
    if (lv_obj_get_x(s_progress_fill) != (int32_t)x) lv_obj_set_x(s_progress_fill, (int32_t)x);
  } else if (busy) {
    uint64_t frac = p.planned_sectors ? ((uint64_t)p.written_sectors * 384u) / p.planned_sectors : 0;
    if (frac > 384u) frac = 384u;
    lv_obj_set_x(s_progress_fill, 0);
    lv_obj_set_width(s_progress_fill, (int32_t)(frac ? frac : 1));
  } else {
    lv_obj_set_x(s_progress_fill, 0);
    lv_obj_set_width(s_progress_fill, error ? 0 : 384);
  }
  lv_obj_t *top = lv_layer_top();
  if (lv_obj_get_child(top, -1) != s_format_progress) lv_obj_move_foreground(s_format_progress);
}

static void create_menu_once(void) {
  if (s_menu_content || !objects.always_on_toggle) return;
  // Capture the generated content parent BEFORE reparenting its controls.
  s_menu_content = lv_obj_get_parent(objects.always_on_toggle);
  s_menu_title = lv_label_create(objects.menu);
  lv_label_set_text(s_menu_title, "Settings");
  s_tab_track = lv_obj_create(s_menu_content);
  for (int i = 0; i < 4; ++i) {
    s_tab_btns[i] = lv_button_create(s_tab_track);
    lv_obj_t *lb = lv_label_create(s_tab_btns[i]);
    lv_label_set_text(lb, s_tab_names[i]);
    passive(lb);
    lv_obj_add_event_cb(s_tab_btns[i], tab_cb, LV_EVENT_RELEASED,
                        (void *)(uintptr_t)i);
    s_panels[i] = lv_obj_create(s_menu_content);
  }
  lv_obj_t *display[] = {objects.obj7, objects.always_on_toggle, objects.obj8,
                         objects.screen_brightness_slider};
  for (unsigned i = 0; i < sizeof(display) / sizeof(display[0]); ++i)
    lv_obj_set_parent(display[i], s_panels[0]);
  lv_obj_set_parent(objects.logging_interval_container, s_panels[1]);
  lv_obj_set_parent(objects.temperature_unit_container, s_panels[1]);
  lv_obj_set_parent(objects.te_mp_humidity_threshold_container, s_panels[2]);
  // EEZ ticks own the four legacy arrow labels' HIDDEN flags. Keep those
  // handles/bindings intact under a hidden decoration parent, and use two
  // unbound native headers. A one-time hide of each arrow would be undone
  // by the next Flow tick when thresholds are enabled.
  lv_obj_t *legacy = lv_obj_create(objects.te_mp_humidity_threshold_container);
  lv_obj_set_hidden(legacy, true);
  lv_obj_t *arrows[] = {objects.obj18, objects.obj19, objects.obj20, objects.obj21};
  for (int i = 0; i < 4; ++i) lv_obj_set_parent(arrows[i], legacy);
  // WF28 read-only Limits panel: the editing form hides beneath one
  // wrapper while recording owns the limits; a purposeful read-only view
  // shows instead. Re-parenting generated widgets is the established
  // pattern (handles, callbacks, variables and Flow ticks move with
  // them); no generated-file edits.
  s_limit_edit_wrap = lv_obj_create(objects.te_mp_humidity_threshold_container);
  flat(s_limit_edit_wrap);
  lv_obj_set_style_bg_opa(s_limit_edit_wrap, LV_OPA_TRANSP, 0);
  place(s_limit_edit_wrap, 0, 0, 404, 160);
  s_limit_ro_wrap = lv_obj_create(objects.te_mp_humidity_threshold_container);
  flat(s_limit_ro_wrap);
  lv_obj_set_style_bg_opa(s_limit_ro_wrap, LV_OPA_TRANSP, 0);
  place(s_limit_ro_wrap, 0, 0, 404, 160);
  for (int i = 0; i < 2; ++i) {
    s_limit_ro_row[i] = lv_btn_create(s_limit_ro_wrap);
    flat(s_limit_ro_row[i]);
    lv_obj_set_style_bg_opa(s_limit_ro_row[i], LV_OPA_COVER, 0);
    lv_obj_set_style_radius(s_limit_ro_row[i], 10, 0);
    lv_obj_set_style_shadow_width(s_limit_ro_row[i], 0, 0);
    lv_obj_set_style_outline_width(s_limit_ro_row[i], 0, 0);
    lv_obj_add_event_cb(s_limit_ro_row[i], limit_ro_row_cb, LV_EVENT_CLICKED,
                        (void *)(uintptr_t)i);
    s_limit_ro_name[i] = lv_label_create(s_limit_ro_row[i]);
    passive(s_limit_ro_name[i]);
    lv_label_set_text(s_limit_ro_name[i], i ? "Humidity" : "Temperature");
    lv_label_set_long_mode(s_limit_ro_name[i], LV_LABEL_LONG_CLIP);
    s_limit_ro_range[i] = lv_label_create(s_limit_ro_row[i]);
    passive(s_limit_ro_range[i]);
    lv_label_set_text(s_limit_ro_range[i], "Off");
    lv_label_set_long_mode(s_limit_ro_range[i], LV_LABEL_LONG_CLIP);
    lv_obj_set_style_text_align(s_limit_ro_range[i], LV_TEXT_ALIGN_RIGHT, 0);
  }
  s_limit_ro_status = lv_obj_create(s_limit_ro_wrap);
  flat(s_limit_ro_status);
  passive(s_limit_ro_status);
  lv_obj_set_style_bg_opa(s_limit_ro_status, LV_OPA_COVER, 0);
  lv_obj_set_style_radius(s_limit_ro_status, 10, 0);
  s_limit_ro_icon = lv_image_create(s_limit_ro_status);
  lv_image_set_src(s_limit_ro_icon, &img_lc_lock_24);
  passive(s_limit_ro_icon);
  s_limit_ro_title = lv_label_create(s_limit_ro_status);
  lv_label_set_long_mode(s_limit_ro_title, LV_LABEL_LONG_CLIP);
  s_limit_ro_sub = lv_label_create(s_limit_ro_status);
  lv_label_set_long_mode(s_limit_ro_sub, LV_LABEL_LONG_CLIP);
  lv_obj_set_hidden(s_limit_ro_wrap, true);
  for (int i = 0; i < 2; ++i) {
    s_limit_headers[i] = lv_label_create(objects.te_mp_humidity_threshold_container);
    lv_label_set_text(s_limit_headers[i], i ? "Lower" : "Upper");
  }
  s_appearance_title = lv_label_create(s_panels[0]);
  lv_label_set_text(s_appearance_title, "Appearance");
  s_clock_hint = lv_label_create(s_panels[1]);
  lv_label_set_text(s_clock_hint, "Set time: chillog.local/clock");
  s_appearance_dark_btn = make_appearance(s_panels[0], &img_lc_moon_16,
                                         "Dark", THEME_DARK);
  s_appearance_light_btn = make_appearance(s_panels[0], &img_lc_sun_16,
                                          "Light", THEME_LIGHT);
  /* WF20: one information card and a separate, unambiguous action row.
   * Cached snapshots only; no new storage calls or per-frame widgets. */
  s_storage_card = lv_obj_create(s_panels[3]);
  s_storage_icon = lv_image_create(s_storage_card);
  lv_image_set_src(s_storage_icon, &img_lc_storage_24);
  s_storage_title = lv_label_create(s_storage_card);
  lv_label_set_text(s_storage_title, "SD card");
  s_storage_badge = lv_obj_create(s_storage_card);
  s_storage_status = lv_label_create(s_storage_badge);
  s_storage_fs = lv_label_create(s_storage_card);
  s_storage_cap = lv_label_create(s_storage_card);
  s_storage_free = lv_label_create(s_storage_card);
  s_storage_pct = lv_label_create(s_storage_card);
  s_storage_bar = lv_bar_create(s_storage_card);
  lv_bar_set_range(s_storage_bar, 0, 100);
  lv_label_set_text(s_storage_status, "Checking");
  lv_label_set_text(s_storage_fs, "Checking card...");
  lv_label_set_text(s_storage_cap, "-- used");
  lv_label_set_text(s_storage_free, "-- free");
  lv_label_set_text(s_storage_pct, "Space unknown");
  s_storage_dest = lv_label_create(s_panels[3]);
  lv_label_set_text(s_storage_dest, "New logs: checking...");
  s_storage_note = lv_label_create(s_panels[3]);
  lv_label_set_text(s_storage_note, "Power off to swap cards");
  s_storage_refresh = lv_button_create(s_panels[3]);
  lv_obj_remove_style_all(s_storage_refresh);
  {
    lv_obj_t *rl = lv_label_create(s_storage_refresh);
    lv_label_set_text(rl, "Refresh");
    passive(rl);
  }
  lv_obj_add_event_cb(s_storage_refresh, storage_refresh_cb,
                      LV_EVENT_RELEASED, NULL);
  s_storage_format = lv_button_create(s_panels[3]);
  lv_obj_remove_style_all(s_storage_format);
  s_storage_format_icon = lv_image_create(s_storage_format);
  lv_image_set_src(s_storage_format_icon, &img_lc_trash_18);
  passive(s_storage_format_icon);
  {
    lv_obj_t *fl = lv_label_create(s_storage_format);
    lv_label_set_text(fl, "Format SD card");
    passive(fl);
  }
  lv_obj_add_event_cb(s_storage_format, format_open_cb,
                      LV_EVENT_RELEASED, NULL);
  lv_obj_set_state(s_storage_format, LV_STATE_DISABLED, true);
  /* Full-screen input shield, not just a card over live settings controls.
   * No backdrop event handler: outside taps never confirm or dismiss. */
  s_format_layer = lv_obj_create(objects.menu);
  s_format_card = lv_obj_create(s_format_layer);
  s_format_title = lv_label_create(s_format_card);
  lv_label_set_text(s_format_title, "Format SD card?");
  s_format_icon = lv_image_create(s_format_card);
  lv_image_set_src(s_format_icon, &img_lc_warn_24);
  s_format_text = lv_label_create(s_format_card);
  lv_label_set_text(s_format_text, CHILLOG_FORMAT_CONFIRM_TEXT);
  lv_label_set_long_mode(s_format_text, LV_LABEL_LONG_WRAP);
  s_format_hint = lv_label_create(s_format_card);
  lv_label_set_text(s_format_hint, "Internal recordings stay intact.");
  s_format_confirm = lv_button_create(s_format_card);
  lv_obj_remove_style_all(s_format_confirm);
  {
    lv_obj_t *cl = lv_label_create(s_format_confirm);
    lv_label_set_text(cl, "Format SD card");
    passive(cl);
  }
  lv_obj_add_event_cb(s_format_confirm, format_confirm_cb,
                      LV_EVENT_RELEASED, NULL);
  s_format_cancel = lv_button_create(s_format_card);
  lv_obj_remove_style_all(s_format_cancel);
  {
    lv_obj_t *xl = lv_label_create(s_format_cancel);
    lv_label_set_text(xl, "Cancel");
    passive(xl);
  }
  lv_obj_add_event_cb(s_format_cancel, format_cancel_cb,
                      LV_EVENT_RELEASED, NULL);
  lv_obj_set_hidden(s_format_layer, true);
  lv_obj_add_event_cb(objects.menu, format_menu_unloaded_cb,
                      LV_EVENT_SCREEN_UNLOADED, NULL);
  s_edit_hint = lv_label_create(s_menu_content);
  lv_obj_set_hidden(s_edit_hint, true);
  s_edit_error = lv_label_create(s_menu_content);
  lv_obj_set_hidden(s_edit_error, true);
  s_edit_draft = lv_textarea_create(s_menu_content);
  lv_textarea_set_one_line(s_edit_draft, true);
  lv_textarea_set_accepted_chars(s_edit_draft, "0123456789.,-+");
  lv_textarea_set_max_length(s_edit_draft, 12);
  lv_obj_set_hidden(s_edit_draft, true);
  lv_obj_add_event_cb(s_edit_draft, editor_draft_cb, LV_EVENT_VALUE_CHANGED, NULL);
  s_edit_back = lv_button_create(objects.menu);
  lv_obj_t *edit_back_icon = lv_image_create(s_edit_back);
  lv_image_set_src(edit_back_icon, &img_lc_chev_left_16);
  passive(edit_back_icon);
  lv_obj_set_hidden(s_edit_back, true);
  lv_obj_add_event_cb(s_edit_back, editor_back_cb, LV_EVENT_RELEASED, NULL);
  lv_obj_t *fields[] = {objects.temp_upper_threshold_input,
      objects.temp_lower_threshold_input, objects.humidity_upper_threshold_input,
      objects.humidity_lower_threshold_input};
  for (int i = 0; i < 4; ++i) {
    // Base 0019661 has exactly one generated ALL callback on each field.
    // Replace that per-keystroke float assignment/keyboard wiring, once.
    // Generated tick display bindings and all other widgets remain intact.
    lv_obj_remove_event(fields[i], 0);
    lv_obj_add_event_cb(fields[i], editor_field_cb, LV_EVENT_CLICKED,
                        (void *)(uintptr_t)i);
  }
  lv_keyboard_set_map(objects.number_keyboard, LV_KEYBOARD_MODE_USER_1,
                       s_numeric_map, s_numeric_ctrl);
  lv_obj_add_event_cb(objects.number_keyboard, editor_keyboard_cb,
                      LV_EVENT_ALL, NULL);
  // New panels were created after the shared keyboard. Explicitly raise
  // the keyboard; creation order must not put panels on top of its keys.
  lv_obj_move_foreground(objects.number_keyboard);
  lv_obj_move_foreground(s_edit_hint);
}

static void keyboard_sync(void) {
  if (s_edit_field && lv_screen_active() != objects.menu) editor_finish(false);
}

// WF28 recording-limit read-only panel: while a session owns the limits,
// the editing form hides beneath one wrapper (the read-only view shows
// instead); on release the editors return exactly as the generated Flow
// tick left them. Runs on every UI pass (same acquisition as the
// Start/Stop processing); writes only on state/value change. An editor
// opened before Start stays open with its draft — Save rechecks and
// refuses while locked, so no draft is ever applied later automatically.
// A hidden parent hides children from both paint and input, so no
// generated tick can reveal the editors or make them interactive.
static void limit_ro_row_cb(lv_event_t *e) {
  if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
  int i = (int)(uintptr_t)lv_event_get_user_data(e);
  if (i < 0 || i > 1) return;
  s_limit_ro_sel = i;
  limits_ro_refresh(false);
}

// Thresholds are stored (and edited) in Celsius by long-standing
// convention; the read-only rows keep that unit.
static void limit_ro_format(int i, char *buf, size_t n) {
  bool en = i == 0 ? get_var_temp_threshold_enabled()
                   : get_var_humidity_threshold_enabled();
  if (!en) {
    snprintf(buf, n, "Off");
    return;
  }
  float lo = i == 0 ? get_var_temp_lower_threshold()
                    : get_var_humidity_lower_threshold();
  float hi = i == 0 ? get_var_temp_upper_threshold()
                    : get_var_humidity_upper_threshold();
  // "%.9g" trims integer values ("30", not "30.000000") while keeping
  // genuine decimals; ASCII + U+00B0 only (glyph-audited set).
  if (i == 0)
    snprintf(buf, n, "%.9g to %.9g °C", lo, hi);
  else
    snprintf(buf, n, "%.9g to %.9g %%", lo, hi);
}

static void limits_ro_refresh(bool force) {
  bool en[2] = {get_var_temp_threshold_enabled(),
                get_var_humidity_threshold_enabled()};
  float lo[2] = {get_var_temp_lower_threshold(),
                 get_var_humidity_lower_threshold()};
  float hi[2] = {get_var_temp_upper_threshold(),
                 get_var_humidity_upper_threshold()};
  char range[2][40];
  for (int i = 0; i < 2; i++) {
    bool changed = force || en[i] != s_limit_ro_last_en[i] ||
                   lo[i] != s_limit_ro_last_lo[i] ||
                   hi[i] != s_limit_ro_last_hi[i];
    limit_ro_format(i, range[i], sizeof(range[i]));
    if (changed && s_limit_ro_range[i]) {
      lv_label_set_text(s_limit_ro_range[i], range[i]);
      s_limit_ro_last_en[i] = en[i];
      s_limit_ro_last_lo[i] = lo[i];
      s_limit_ro_last_hi[i] = hi[i];
    }
  }
  char title[48], sub[48];
  if (s_limit_ro_sel == 0) {
    snprintf(title, sizeof(title), "Temperature limits are locked.");
    snprintf(sub, sizeof(sub), "Stop recording to edit.");
  } else if (s_limit_ro_sel == 1) {
    snprintf(title, sizeof(title), "Humidity limits are locked.");
    snprintf(sub, sizeof(sub), "Stop recording to edit.");
  } else if (!en[0] && !en[1]) {
    snprintf(title, sizeof(title), "No limits enabled");
    snprintf(sub, sizeof(sub), "Editable after recording stops.");
  } else {
    snprintf(title, sizeof(title), "Limits locked");
    snprintf(sub, sizeof(sub), "Editable after recording stops.");
  }
  if (force || strcmp(title, s_limit_ro_last_title) != 0) {
    if (s_limit_ro_title) lv_label_set_text(s_limit_ro_title, title);
    snprintf(s_limit_ro_last_title, sizeof(s_limit_ro_last_title), "%s", title);
  }
  if (force || strcmp(sub, s_limit_ro_last_sub) != 0) {
    if (s_limit_ro_sub) lv_label_set_text(s_limit_ro_sub, sub);
    snprintf(s_limit_ro_last_sub, sizeof(s_limit_ro_last_sub), "%s", sub);
  }
}

static void limits_lock_sync(void) {
  bool locked = chillog_limits_locked();
  if (!s_limits_lock_have || locked != s_limits_lock_last) {
    if (s_limit_edit_wrap) lv_obj_set_hidden(s_limit_edit_wrap, locked);
    if (s_limit_ro_wrap) lv_obj_set_hidden(s_limit_ro_wrap, !locked);
    if (locked) s_limit_ro_sel = -1;
    s_limits_lock_last = locked;
    s_limits_lock_have = true;
  }
  if (locked) limits_ro_refresh(false);
}

static void apply_menu_screen(void) {
  if (!objects.menu) return;
  create_menu_once();
  flat(objects.menu);
  lv_obj_set_style_bg_color(objects.menu, theme_bg(), 0);
  place(s_menu_content, 40, 0, 440, 272);
  flat(s_menu_content);
  lv_obj_set_style_bg_opa(s_menu_content, LV_OPA_TRANSP, 0);
  button_style(objects.obj6, 9);
  place(objects.obj6, 4, 4, 36, 36);
  lv_obj_t *back_label = button_label(objects.obj6);
  if (back_label) lv_obj_set_hidden(back_label, true);
  if (!s_back_icon) {
    s_back_icon = lv_image_create(objects.obj6);
    lv_image_set_src(s_back_icon, &img_lc_chev_left_16);
    passive(s_back_icon);
  }
  lv_obj_center(s_back_icon);
  tint(s_back_icon, theme_text());
  place(s_menu_title, 60, 12, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
  text(s_menu_title, &lv_font_montserrat_18, theme_text());
  flat(s_tab_track);
  place(s_tab_track, 20, 47, 404, 32);
  // Quiet segmented-control track: panel surface, thin muted outer border,
  // 8 px corners. Tab buttons keep their existing positions, so touch
  // areas, callbacks and spacing are unchanged.
  lv_obj_set_style_radius(s_tab_track, 8, 0);
  lv_obj_set_style_bg_color(s_tab_track, theme_panel(), 0);
  lv_obj_set_style_bg_opa(s_tab_track, LV_OPA_COVER, 0);
  lv_obj_set_style_border_width(s_tab_track, 1, 0);
  lv_obj_set_style_border_color(s_tab_track, theme_line(), 0);
  for (int i = 0; i < 4; ++i) {
    place(s_tab_btns[i], 3 + i * 100, 3, 97, 26);
    flat(s_panels[i]);
    place(s_panels[i], 20, 91, 404, 169);
    lv_obj_set_style_bg_opa(s_panels[i], LV_OPA_TRANSP, 0);
  }
  // Three 52 px rows, label line centers and control centers match.
  lv_label_set_text(objects.obj7, "Always on");
  lv_label_set_text(objects.obj8, "Brightness");
  text(objects.obj7, &lv_font_montserrat_14, theme_text());
  text(objects.obj8, &lv_font_montserrat_14, theme_text());
  text(s_appearance_title, &lv_font_montserrat_14, theme_text());
  place(objects.obj7, 0, 17, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
  place(objects.obj8, 0, 69, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
  place(s_appearance_title, 0, 121, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
  place(objects.always_on_toggle, 344, 13, 50, 26);
  place(objects.screen_brightness_slider, 204, 75, 190, 6);
  style_switch(objects.always_on_toggle);
  style_slider(objects.screen_brightness_slider);
  place(s_appearance_dark_btn, 204, 112, 96, 36);
  place(s_appearance_light_btn, 308, 112, 96, 36);
  appearance_style(s_appearance_dark_btn, s_theme == THEME_DARK);
  appearance_style(s_appearance_light_btn, s_theme == THEME_LIGHT);

  flat(objects.logging_interval_container);
  flat(objects.temperature_unit_container);
  lv_obj_set_style_bg_opa(objects.logging_interval_container, LV_OPA_TRANSP, 0);
  lv_obj_set_style_bg_opa(objects.temperature_unit_container, LV_OPA_TRANSP, 0);
  place(objects.logging_interval_container, 0, 0, 404, 80);
  place(objects.temperature_unit_container, 0, 84, 404, 64);
  text(objects.obj13, &lv_font_montserrat_14, theme_text());
  place(objects.obj13, 0, 9, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
  place(objects.logging_interval_slider, 196, 15, 196, 6);
  style_slider(objects.logging_interval_slider);
  lv_obj_t *ticks[] = {objects.obj9, objects.obj10, objects.obj11, objects.obj12};
  for (int i = 0; i < 4; ++i) {
    text(ticks[i], &lv_font_montserrat_12, theme_muted());
    place(ticks[i], 184 + i * 65, 35, 24, LV_SIZE_CONTENT);
    lv_obj_set_style_text_align(ticks[i], LV_TEXT_ALIGN_CENTER, 0);
  }
  text(objects.obj14, &lv_font_montserrat_14, theme_text());
  text(objects.obj15, &lv_font_montserrat_14, theme_muted());
  text(objects.obj16, &lv_font_montserrat_14, theme_muted());
  place(objects.obj14, 0, 17, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
  place(objects.obj16, 248, 17, 28, LV_SIZE_CONTENT); // F
  place(objects.obj15, 376, 17, 28, LV_SIZE_CONTENT); // C
  place(objects.temperature_unit_measurement_switch, 290, 13, 64, 26);
  style_switch(objects.temperature_unit_measurement_switch);
  place(s_clock_hint, 0, 140, 404, LV_SIZE_CONTENT);
  text(s_clock_hint, &lv_font_montserrat_12, theme_muted());

  flat(objects.te_mp_humidity_threshold_container);
  place(objects.te_mp_humidity_threshold_container, 0, 0, 404, 160);
  lv_obj_set_style_bg_opa(objects.te_mp_humidity_threshold_container,
                          LV_OPA_TRANSP, 0);
  lv_obj_set_hidden(objects.obj17, true); // tab already names Limits
  for (int i = 0; i < 2; ++i) {
    text(s_limit_headers[i], &lv_font_montserrat_12, theme_muted());
    place(s_limit_headers[i], i ? 312 : 224, 0, 76, LV_SIZE_CONTENT);
    lv_obj_set_style_text_align(s_limit_headers[i], LV_TEXT_ALIGN_CENTER, 0);
  }
  place(objects.temp_threshold_checkbox, 0, 35, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
  place(objects.humidity_threshold_checkbox, 0, 85, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
  style_checkbox(objects.temp_threshold_checkbox);
  style_checkbox(objects.humidity_threshold_checkbox);
  // These native thresholds have always been stored in Celsius; make the
  // editing unit explicit even when chart/readouts are displayed in °F.
  lv_checkbox_set_text(objects.temp_threshold_checkbox, "Temp (°C)");
  lv_checkbox_set_text(objects.humidity_threshold_checkbox, "Humidity (%)");
  lv_obj_t *fields[] = {objects.temp_upper_threshold_input,
                        objects.temp_lower_threshold_input,
                        objects.humidity_upper_threshold_input,
                        objects.humidity_lower_threshold_input};
  // One-time: the editing form moves beneath its wrapper (coordinates are
  // relative to the container origin, which the wrapper shares). The
  // generated Flow tick keeps owning the children's own HIDDEN/CHECKED
  // flags, so hiding the wrapper hides the whole form from paint and
  // input, and unhiding restores it exactly.
  if (!s_limit_wrapped && s_limit_edit_wrap) {
    lv_obj_set_parent(s_limit_headers[0], s_limit_edit_wrap);
    lv_obj_set_parent(s_limit_headers[1], s_limit_edit_wrap);
    lv_obj_set_parent(objects.temp_threshold_checkbox, s_limit_edit_wrap);
    lv_obj_set_parent(objects.humidity_threshold_checkbox, s_limit_edit_wrap);
    for (int i = 0; i < 4; ++i) lv_obj_set_parent(fields[i], s_limit_edit_wrap);
    s_limit_wrapped = true;
  }
  for (int i = 0; i < 4; ++i) {
    style_field(fields[i]);
    place(fields[i], (i & 1) ? 312 : 224, i < 2 ? 24 : 74, 76, 38);
  }
  // WF28 lock hint: one reserved line under the editor rows so locking
  // never reflows the card. Text switches between the locked and idle
  // explanations; the line itself stays put.
  if (!s_limit_hint) {
    s_limit_hint = lv_label_create(s_limit_edit_wrap ? s_limit_edit_wrap
                                                     : objects.te_mp_humidity_threshold_container);
    lv_label_set_long_mode(s_limit_hint, LV_LABEL_LONG_CLIP);
  }
  text(s_limit_hint, &lv_font_montserrat_12, theme_muted());
  lv_label_set_text(s_limit_hint, "Changes apply to the next recording.");
  place(s_limit_hint, 0, 132, 404, 22);
  // Read-only panel styling: two subtly bordered channel rows plus a
  // compact status panel. Normal-contrast labels, no danger-red, no
  // whole-panel disabled opacity — this is a normal state.
  for (int i = 0; i < 2; ++i) {
    lv_obj_set_style_bg_color(s_limit_ro_row[i], theme_surface(), 0);
    lv_obj_set_style_border_width(s_limit_ro_row[i], 1, 0);
    lv_obj_set_style_border_color(s_limit_ro_row[i], theme_line(), 0);
    lv_obj_set_style_border_color(s_limit_ro_row[i], theme_accent(),
                                  LV_STATE_PRESSED);
    text(s_limit_ro_name[i], &lv_font_montserrat_14, theme_text());
    text(s_limit_ro_range[i], &lv_font_montserrat_14, theme_text());
  }
  lv_obj_set_style_bg_color(s_limit_ro_status, theme_panel(), 0);
  lv_obj_set_style_border_width(s_limit_ro_status, 1, 0);
  lv_obj_set_style_border_color(s_limit_ro_status, theme_line(), 0);
  tint(s_limit_ro_icon, theme_muted());
  text(s_limit_ro_title, &lv_font_montserrat_14, theme_text());
  text(s_limit_ro_sub, &lv_font_montserrat_12, theme_muted());
  place(s_limit_ro_row[0], 0, 0, 404, 48);
  place(s_limit_ro_name[0], 16, 15, 180, 20);
  place(s_limit_ro_range[0], 184, 15, 204, 20);
  place(s_limit_ro_row[1], 0, 56, 404, 48);
  place(s_limit_ro_name[1], 16, 15, 180, 20);
  place(s_limit_ro_range[1], 184, 15, 204, 20);
  place(s_limit_ro_status, 0, 112, 404, 48);
  place(s_limit_ro_icon, 12, 12, 24, 24);
  place(s_limit_ro_title, 44, 5, 348, 18);
  place(s_limit_ro_sub, 44, 25, 348, 16);
  limits_ro_refresh(true);
  /* 404x169: 94 px information card, one policy row, two 44 px actions. */
  flat(s_storage_card);
  place(s_storage_card, 0, 0, 404, 94);
  lv_obj_set_style_bg_color(s_storage_card, theme_panel(), 0);
  lv_obj_set_style_bg_opa(s_storage_card, LV_OPA_COVER, 0);
  lv_obj_set_style_border_width(s_storage_card, 1, 0);
  lv_obj_set_style_border_color(s_storage_card, theme_line(), 0);
  lv_obj_set_style_radius(s_storage_card, 10, 0);
  passive(s_storage_card);
  place(s_storage_icon, 14, 13, 24, 24);
  tint(s_storage_icon, theme_text());
  passive(s_storage_icon);
  text(s_storage_title, &lv_font_montserrat_16, theme_text());
  place(s_storage_title, 48, 9, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
  text(s_storage_fs, &lv_font_montserrat_12, theme_muted());
  place(s_storage_fs, 48, 32, 232, 16);
  flat(s_storage_badge);
  passive(s_storage_badge);
  place(s_storage_badge, 288, 9, 102, 24);
  lv_obj_set_style_radius(s_storage_badge, 6, 0);
  lv_obj_set_style_bg_opa(s_storage_badge, LV_OPA_COVER, 0);
  text(s_storage_status, &lv_font_montserrat_12, theme_text());
  place(s_storage_status, 4, 4, 94, 16);
  lv_obj_set_style_text_align(s_storage_status, LV_TEXT_ALIGN_CENTER, 0);
  text(s_storage_pct, &lv_font_montserrat_12, theme_muted());
  place(s_storage_pct, 288, 35, 102, 16);
  lv_obj_set_style_text_align(s_storage_pct, LV_TEXT_ALIGN_RIGHT, 0);
  flat(s_storage_bar);
  passive(s_storage_bar);
  place(s_storage_bar, 14, 57, 376, 5);
  lv_obj_set_style_bg_opa(s_storage_bar, LV_OPA_COVER, LV_PART_MAIN);
  lv_obj_set_style_bg_color(s_storage_bar, theme_surface(), LV_PART_MAIN);
  lv_obj_set_style_bg_opa(s_storage_bar, LV_OPA_COVER, LV_PART_INDICATOR);
  lv_obj_set_style_bg_color(s_storage_bar, theme_accent(), LV_PART_INDICATOR);
  lv_obj_set_style_radius(s_storage_bar, 3, LV_PART_MAIN);
  lv_obj_set_style_radius(s_storage_bar, 3, LV_PART_INDICATOR);
  text(s_storage_cap, &lv_font_montserrat_12, theme_text());
  place(s_storage_cap, 14, 71, 176, 16);
  text(s_storage_free, &lv_font_montserrat_12, theme_text());
  place(s_storage_free, 200, 71, 190, 16);
  lv_obj_set_style_text_align(s_storage_free, LV_TEXT_ALIGN_RIGHT, 0);
  text(s_storage_dest, &lv_font_montserrat_12, theme_muted());
  place(s_storage_dest, 0, 103, 228, 16);
  text(s_storage_note, &lv_font_montserrat_12, theme_muted());
  place(s_storage_note, 232, 103, 172, 16);
  lv_obj_set_style_text_align(s_storage_note, LV_TEXT_ALIGN_RIGHT, 0);
  place(s_storage_refresh, 0, 125, 196, 44);
  storage_action_style(s_storage_refresh, false, false, 196, NULL);
  place(s_storage_format, 208, 125, 196, 44);
  storage_action_style(s_storage_format, true, false, 196,
                        s_storage_format_icon);
  s_storage_style_key = -1; /* Re-tint the cached state after theme changes. */

  flat(s_format_layer);
  place(s_format_layer, 0, 0, 480, 272);
  lv_obj_set_clickable(s_format_layer, true);
  lv_obj_set_click_focusable(s_format_layer, false);
  lv_obj_set_style_bg_color(s_format_layer, tok(0x000000), 0);
  lv_obj_set_style_bg_opa(s_format_layer, LV_OPA_60, 0);
  flat(s_format_card);
  place(s_format_card, 36, 28, 408, 216);
  lv_obj_set_style_bg_color(s_format_card, theme_panel(), 0);
  lv_obj_set_style_bg_opa(s_format_card, LV_OPA_COVER, 0);
  lv_obj_set_style_border_width(s_format_card, 1, 0);
  lv_obj_set_style_border_color(s_format_card, theme_line(), 0);
  lv_obj_set_style_radius(s_format_card, 12, 0);
  place(s_format_icon, 20, 20, 24, 24);
  passive(s_format_icon);
  tint(s_format_icon, storage_danger());
  text(s_format_title, &lv_font_montserrat_18, theme_text());
  place(s_format_title, 56, 22, 332, LV_SIZE_CONTENT);
  text(s_format_text, &lv_font_montserrat_14, theme_text());
  lv_obj_set_style_text_line_space(s_format_text, 3, 0);
  place(s_format_text, 20, 62, 368, 56);
  text(s_format_hint, &lv_font_montserrat_12, theme_muted());
  place(s_format_hint, 20, 126, 368, 16);
  place(s_format_confirm, 20, 152, 208, 44);
  storage_action_style(s_format_confirm, true, true, 208, NULL);
  place(s_format_cancel, 240, 152, 148, 44);
  storage_action_style(s_format_cancel, false, false, 148, NULL);
  if (s_edit_field) format_hide();
  lv_obj_t *kb = objects.number_keyboard;
  place(kb, 20, 108, 404, 152);
  lv_obj_set_style_bg_color(kb, theme_panel(), 0);
  lv_obj_set_style_bg_opa(kb, LV_OPA_COVER, 0);
  lv_obj_set_style_border_width(kb, 1, 0);
  lv_obj_set_style_border_color(kb, theme_line(), 0);
  lv_obj_set_style_pad_all(kb, 5, 0);
  lv_obj_set_style_radius(kb, 9, 0);
  lv_obj_set_style_shadow_width(kb, 0, 0);
  lv_obj_set_style_bg_color(kb, theme_surface(), LV_PART_ITEMS);
  lv_obj_set_style_bg_color(kb, theme_accent(), LV_PART_ITEMS | LV_STATE_CHECKED);
  lv_obj_set_style_text_color(kb, theme_text(), LV_PART_ITEMS);
  lv_obj_set_style_text_color(kb, theme_accent_text(), LV_PART_ITEMS | LV_STATE_CHECKED);
  lv_obj_set_style_text_font(kb, &lv_font_montserrat_16, LV_PART_ITEMS);
  lv_obj_set_style_border_color(kb, theme_line(), LV_PART_ITEMS);
  lv_obj_set_style_border_width(kb, 1, LV_PART_ITEMS);
  lv_obj_set_style_bg_color(kb, theme_accent(), LV_PART_ITEMS | LV_STATE_PRESSED);
  lv_obj_set_style_text_color(kb, theme_accent_text(),
                              LV_PART_ITEMS | LV_STATE_PRESSED);
  place(s_edit_hint, 20, 59, 264, LV_SIZE_CONTENT);
  text(s_edit_hint, &lv_font_montserrat_14, theme_text());
  style_field(s_edit_draft);
  place(s_edit_draft, 294, 48, 130, 38);
  lv_obj_set_style_border_color(s_edit_draft,
      lv_label_get_text(s_edit_error)[0] ? theme_warn() : theme_accent(), 0);
  place(s_edit_error, 20, 88, 404, LV_SIZE_CONTENT);
  text(s_edit_error, &lv_font_montserrat_12, theme_warn());
  lv_label_set_long_mode(s_edit_error, LV_LABEL_LONG_CLIP);
  button_style(s_edit_back, 9);
  place(s_edit_back, 4, 4, 36, 36);
  lv_obj_t *edit_icon = lv_obj_get_child(s_edit_back, 0);
  place(edit_icon, 10, 10, 16, 16);
  tint(edit_icon, theme_text());
  show_menu_tab(s_menu_tab);
  keyboard_sync();
}

static void status_container(lv_obj_t *o, int x, int w) {
  flat(o);
  place(o, x, 0, w, 32);
  lv_obj_set_style_bg_opa(o, LV_OPA_TRANSP, 0);
}
static void status_icon(lv_obj_t *o, const lv_image_dsc_t *src,
                         int x, lv_color_t color) {
  if (!o) return;
  lv_image_set_src(o, src);
  place(o, x, 4, 24, 24);
  lv_image_set_rotation(o, 0);
  lv_image_set_pivot(o, 12, 12);
  lv_image_set_scale(o, 171); // 16 px artwork centered in the 24 px box
  tint(o, color);
}
static void status_text(lv_obj_t *o, int x, int w) {
  place(o, x, 9, w, LV_SIZE_CONTENT);
  text(o, &lv_font_montserrat_12, theme_text());
  lv_label_set_long_mode(o, LV_LABEL_LONG_CLIP);
}
static void nav_button(lv_obj_t *btn, int x, int idx, bool next) {
  if (!btn) return;
  lv_obj_t *lb = button_label(btn);
  if (!s_nav_icons[idx]) {
    s_nav_icons[idx] = lv_image_create(btn);
    lv_image_set_src(s_nav_icons[idx],
                     next ? &img_lc_chev_right_16 : &img_lc_chev_left_16);
  }
  lv_label_set_text(lb, next ? "Next" : "Prev");
  button_style(btn, 7);
  place(btn, x, 6, 70, 28);
  // Preserve the original label object; reorder only its visual sibling.
  lv_obj_move_to_index(s_nav_icons[idx], next ? 1 : 0);
  row_button(btn, s_nav_icons[idx], lb, &lv_font_montserrat_12, 4);
  button_style(btn, 7);
  row_button(btn, s_nav_icons[idx], lb, &lv_font_montserrat_12, 4);
}

static void apply_main_screen(void) {
  if (!objects.main) return;
  flat(objects.main);
  lv_obj_set_style_bg_color(objects.main, theme_bg(), 0);
  flat(objects.top_bar);
  place(objects.top_bar, 0, 0, 480, 32);
  lv_obj_set_style_bg_color(objects.top_bar, theme_panel(), 0);
  lv_obj_set_style_bg_opa(objects.top_bar, LV_OPA_COVER, 0);
  lv_obj_set_style_border_color(objects.top_bar, theme_line(), 0);
  lv_obj_set_style_border_width(objects.top_bar, 1, 0);
  lv_obj_set_style_border_side(objects.top_bar, LV_BORDER_SIDE_BOTTOM, 0);
  status_container(objects.logging_icon_container, 6, 56);
  status_container(objects.lightbulb_icon_container, 62, 24);
  status_container(objects.sdcard_icon_container, 303, 68);
  status_container(objects.battery_icon_container, 371, 68);
  status_container(objects.wifi_icon_container, 439, 35);
  status_text(objects.obj0, 0, 28);
  // Recording LED visibility continues to be owned by EEZ.
  place(objects.obj1, 32, 13, 6, 6);
  lv_obj_set_style_shadow_width(objects.obj1, 0, 0);
  status_text(objects.logging_interval__label, 86, 68);
  status_text(objects.humidity_label, 154, 77);
  status_text(objects.temperature_label, 231, 72);
  status_icon(objects.obj2, &img_lc_bulb_24, 0, theme_text());
  status_icon(objects.sdcard_percentage_image, &img_lc_storage_24, 0, theme_text());
  status_text(objects.sdcard_percentage_label, 26, 42);
  status_icon(objects.battery_percentage_image, &img_lc_battery_24, 0, theme_text());
  // Generated % label shares the native n/a slot; theme_sync_dynamic()
  // toggles visibility per tick from the gauge snapshot validity (the
  // EEZ Flow keeps writing the text from the battery_percentage var).
  if (objects.battery_percentage_label)
    status_text(objects.battery_percentage_label, 26, 42);
  if (!s_batt_na) {
    s_batt_na = lv_label_create(objects.battery_icon_container);
    lv_label_set_text(s_batt_na, "n/a");
  }
  status_text(s_batt_na, 26, 42);
  status_icon(objects.obj3, &img_lc_warn_24, 5, theme_warn());
  status_icon(objects.obj4, &img_lc_wifi_24, 5, theme_text());
  /* Wi-Fi OFF keeps the readable glyph and adds one red diagonal stroke:
   * the stroke is a child of the Flow-owned OFF icon, so it inherits the
   * existing show/hide state with no polling or per-frame work. The
   * endpoints sit at (7,7)-(17,17), centered in the 24 px icon box: the
   * earlier (3,3)-(21,21) span poked past the glyph edges. Created once
   * here, re-tinted with the theme on every apply. Touch targets and
   * status-bar geometry are unchanged; radio state logic is untouched. */
  status_icon(objects.obj5, &img_lc_wifi_24, 5, theme_text());
  if (!s_wifi_off_slash && objects.obj5) {
    static const lv_point_precise_t slash_pts[2] = {{7, 7}, {17, 17}};
    s_wifi_off_slash = lv_line_create(objects.obj5);
    lv_line_set_points(s_wifi_off_slash, slash_pts, 2);
    lv_obj_set_style_line_width(s_wifi_off_slash, 3, 0);
    lv_obj_set_style_line_rounded(s_wifi_off_slash, true, 0);
    lv_obj_set_clickable(s_wifi_off_slash, false);
  }
  if (s_wifi_off_slash)
    lv_obj_set_style_line_color(s_wifi_off_slash, theme_temp(), 0);

  flat(objects.menu_bar);
  place(objects.menu_bar, 0, 32, 48, 240);
  lv_obj_set_style_bg_color(objects.menu_bar, theme_rail(), 0);
  lv_obj_set_style_bg_opa(objects.menu_bar, LV_OPA_COVER, 0);
  rail_button(objects.button_clear, 72, "Clear", &s_rail_icons[0], &img_lc_trash_18);
  rail_button(objects.button_wifi, 129, "Wi-Fi", &s_rail_icons[1], &img_lc_wifi_18);
  rail_button(objects.button_menu, 186, "Menu", &s_rail_icons[2], &img_lc_settings_18);
  rail_button(objects.button_start, 16, "Start", NULL, NULL);
  if (!s_rec_mark) {
    s_rec_mark = lv_label_create(objects.button_start);
    passive(s_rec_mark);
  }
  text(s_rec_mark, &lv_font_montserrat_16, theme_accent());
  place(s_rec_mark, 0, 3, 40, 19);
  lv_obj_set_style_text_align(s_rec_mark, LV_TEXT_ALIGN_CENTER, 0);
  button_style(objects.button_start, 10);
  lv_obj_set_style_text_color(s_rec_mark, theme_accent(), 0);
  lv_obj_set_style_text_color(s_rec_mark, theme_accent_text(), LV_STATE_CHECKED);
  lv_obj_set_style_text_color(s_rec_mark, theme_accent_text(), LV_STATE_PRESSED);
  // Semantic rail accents from the preview; actual Wi-Fi state is still in
  // the status bar and all RELEASED callbacks remain on the original buttons.
  text(button_label(objects.button_clear), &lv_font_montserrat_12, theme_warn());
  tint(s_rail_icons[0], theme_warn());
  text(button_label(objects.button_wifi), &lv_font_montserrat_12, theme_accent());
  tint(s_rail_icons[1], theme_accent());

  flat(objects.chart_area);
  place(objects.chart_area, 48, 32, 432, 240);
  lv_obj_set_style_bg_color(objects.chart_area, theme_bg(), 0);
  lv_obj_set_style_bg_opa(objects.chart_area, LV_OPA_COVER, 0);
  if (!s_date_native) {
    s_date_native = lv_label_create(objects.chart_area);
    s_date_caption = lv_label_create(objects.chart_area);
    // The generated full-identity label is retained for its Flow contract.
    lv_obj_set_hidden(objects.chart_date, true);
  }
  place(s_date_native, 12, 4, 250, 34);
  text(s_date_native, &lv_font_montserrat_12, theme_text());
  lv_label_set_long_mode(s_date_native, LV_LABEL_LONG_CLIP);
  lv_obj_set_style_text_line_space(s_date_native, 3, 0);
  place(s_date_caption, 12, 4, 38, 34);
  text(s_date_caption, &lv_font_montserrat_12, theme_muted());
  lv_obj_set_style_text_line_space(s_date_caption, 3, 0);
  nav_button(objects.chart_date_previous_button, 272, 0, false);
  nav_button(objects.chart_date_next_button, 350, 1, true);
  place(objects.chart_temp_humidity, 0, 60, 432, 180);
  chart_manager_update_chart(objects.chart_temp_humidity);
  // Styling only: keep both real series, values, ranges and efficient
  // threshold overlays; suppress dense markers and use restrained 2 px ink.
  lv_obj_set_style_line_width(objects.chart_temp_humidity, 2, LV_PART_ITEMS);
  lv_obj_set_style_width(objects.chart_temp_humidity, 0, LV_PART_INDICATOR);
  lv_obj_set_style_height(objects.chart_temp_humidity, 0, LV_PART_INDICATOR);
  if (!s_legend_temp_box) {
    s_legend_temp_box = lv_obj_create(objects.chart_area);
    s_legend_humid_box = lv_obj_create(objects.chart_area);
    s_legend_temp_text = lv_label_create(objects.chart_area);
    s_legend_humid_text = lv_label_create(objects.chart_area);
    lv_label_set_text(s_legend_humid_text, "Humidity %");
    // Dashed sample explains the limit overlays; a single neutral key covers
    // both colours (temp/humid keep their own solid swatches).
    s_legend_limit_line = lv_line_create(objects.chart_area);
    static const lv_point_precise_t limit_pts[] = {{1, 1}, {19, 1}};
    lv_line_set_points(s_legend_limit_line, limit_pts, 2);
    s_legend_limit_text = lv_label_create(objects.chart_area);
    lv_label_set_text(s_legend_limit_text, "Limits");
  }
  flat(s_legend_temp_box); flat(s_legend_humid_box);
  passive(s_legend_temp_box); passive(s_legend_humid_box);
  flat(s_legend_limit_line); passive(s_legend_limit_line);
  lv_obj_set_style_line_color(s_legend_limit_line, theme_muted(), 0);
  lv_obj_set_style_line_width(s_legend_limit_line, 2, 0);
  lv_obj_set_style_line_dash_width(s_legend_limit_line, 6, 0);
  lv_obj_set_style_line_dash_gap(s_legend_limit_line, 4, 0);
  lv_obj_set_style_bg_color(s_legend_temp_box, theme_temp(), 0);
  lv_obj_set_style_bg_opa(s_legend_temp_box, LV_OPA_COVER, 0);
  lv_obj_set_style_bg_color(s_legend_humid_box, theme_humid(), 0);
  lv_obj_set_style_bg_opa(s_legend_humid_box, LV_OPA_COVER, 0);
  text(s_legend_temp_text, &lv_font_montserrat_12, theme_muted());
  text(s_legend_humid_text, &lv_font_montserrat_12, theme_muted());
  text(s_legend_limit_text, &lv_font_montserrat_12, theme_muted());
  lv_label_set_text(s_legend_temp_text,
      get_var_temperature_unit_measurement_is_celsius() ? "Temperature °C" : "Temperature °F");
  layout_legend();
  if (!s_empty_hint) {
    s_empty_hint = lv_label_create(objects.chart_area);
    lv_obj_align(s_empty_hint, LV_ALIGN_CENTER, 0, 30);
    lv_obj_set_hidden(s_empty_hint, true);
  }
  text(s_empty_hint, &lv_font_montserrat_14, theme_muted());
  if (!s_ax_hum_top) {
    s_ax_hum_top = lv_label_create(objects.chart_area);
    s_ax_hum_bot = lv_label_create(objects.chart_area);
    s_ax_temp_top = lv_label_create(objects.chart_area);
    s_ax_temp_bot = lv_label_create(objects.chart_area);
    lv_label_set_text(s_ax_hum_top, "100%");
    lv_label_set_text(s_ax_hum_bot, "0%");
  }
  lv_obj_t *axes[] = {s_ax_hum_top, s_ax_hum_bot, s_ax_temp_top, s_ax_temp_bot};
  for (int i = 0; i < 4; ++i) {
    place(axes[i], i < 2 ? 6 : 370, (i & 1) ? 220 : 64,
          i < 2 ? 44 : 56, LV_SIZE_CONTENT);
    text(axes[i], &lv_font_montserrat_12, theme_muted());
    lv_obj_set_style_text_align(axes[i], i < 2 ? LV_TEXT_ALIGN_LEFT :
                                               LV_TEXT_ALIGN_RIGHT, 0);
  }
  lv_obj_t *dialogs[] = {objects.message_clear_button_too_short_press,
      objects.message_clear_button_3sec_press, objects.message_clear_button_10s_press,
      objects.message_logging_started, objects.message_logging_stopped,
      objects.message_wifi_connection};
  for (unsigned i = 0; i < sizeof(dialogs) / sizeof(dialogs[0]); ++i) {
    // Keep original animation/visibility chains and message semantics.
    style_field(dialogs[i]);
    lv_obj_set_style_bg_color(dialogs[i], theme_panel(), 0);
    place(dialogs[i], 72, 108, 384, 64);
    lv_obj_set_style_radius(dialogs[i], 12, 0);
    lv_obj_set_style_border_width(dialogs[i], 1, 0);
    lv_obj_set_style_border_color(dialogs[i], theme_line(), 0);
    lv_obj_set_style_border_side(dialogs[i], LV_BORDER_SIDE_FULL, 0);
    lv_obj_set_style_shadow_width(dialogs[i], 8, 0);
    lv_obj_set_style_shadow_opa(dialogs[i], LV_OPA_20, 0);
    lv_obj_set_style_shadow_offset_y(dialogs[i], 2, 0);
    lv_obj_set_style_shadow_color(dialogs[i], lv_color_black(), 0);
    lv_obj_set_style_text_font(dialogs[i], i == 5 ? &lv_font_montserrat_12 :
                                                 &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_align(dialogs[i], LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_pad_left(dialogs[i], 12, 0);
    lv_obj_set_style_pad_right(dialogs[i], 12, 0);
    lv_obj_set_style_pad_top(dialogs[i], i == 5 ? 9 : 23, 0);
    lv_obj_set_style_pad_bottom(dialogs[i], 8, 0);
    lv_obj_set_style_bg_opa(dialogs[i], LV_OPA_TRANSP, LV_PART_CURSOR);
    lv_obj_set_style_border_width(dialogs[i], 0, LV_PART_CURSOR);
    lv_obj_set_clickable(dialogs[i], false);
    lv_obj_set_scrollable(dialogs[i], false);
    static const char *const messages[] = {
      "Hold Clear: 3 s for this log, 10 s for all",
      "Current recording deleted", "All recordings deleted",
      "Recording started", "Recording stopped",
      "Connect to Chillog Wi-Fi\nchillog.local or 192.168.4.1\nSet time: chillog.local/clock"
    };
    lv_textarea_set_text(dialogs[i], messages[i]);
  }
  create_clear_card_once();
  clear_hold_init();
}

// WF06 Clear-hold progress card: one continuous 0-10 s fill with a labelled
// 3 s marker at exactly 30% and a labelled 10 s endpoint. Created once,
// hidden by default; the gesture owner (clear_hold.c) drives it.
static void create_clear_card_once(void) {
  if (s_clear_card || !objects.main)
    return;
  // Parent is the main screen (not the chart area): geometry below is screen
  // coordinates, sharing the exact 384x64 slot of the notice cards.
  s_clear_card = lv_obj_create(objects.main);
  flat(s_clear_card);
  passive(s_clear_card);
  place(s_clear_card, 72, 108, 384, 64);
  s_clear_state = lv_label_create(s_clear_card);
  s_clear_bar = lv_bar_create(s_clear_card);
  s_clear_elapsed = lv_label_create(s_clear_card);
  s_clear_mark = lv_obj_create(s_clear_card);
  flat(s_clear_mark);
  passive(s_clear_mark);
  s_clear_mark3 = lv_label_create(s_clear_card);
  lv_label_set_text(s_clear_mark3, "3 s");
  s_clear_end10 = lv_label_create(s_clear_card);
  lv_label_set_text(s_clear_end10, "10 s");
  lv_bar_set_range(s_clear_bar, 0, 1000);
  // 30% of the 288 px bar is 86.4 px: the 2 px marker covers 182-184 px,
  // centred within half a pixel of the exact milestone.
  place(s_clear_state, 12, 4, 360, 20);
  place(s_clear_bar, 24, 26, 288, 10);
  place(s_clear_mark, 110, 24, 2, 16);
  place(s_clear_elapsed, 24, 38, 60, 14);
  place(s_clear_mark3, 90, 38, 40, 14);
  place(s_clear_end10, 256, 38, 56, 14);
  lv_obj_set_style_text_align(s_clear_state, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_set_style_text_align(s_clear_mark3, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_set_style_text_align(s_clear_end10, LV_TEXT_ALIGN_RIGHT, 0);
  lv_obj_set_hidden(s_clear_card, true);
}

static void style_clear_card(bool warn) {
  if (!s_clear_card)
    return;
  lv_obj_set_style_bg_color(s_clear_card, theme_panel(), 0);
  lv_obj_set_style_bg_opa(s_clear_card, LV_OPA_COVER, 0);
  lv_obj_set_style_border_width(s_clear_card, 1, 0);
  lv_obj_set_style_border_color(s_clear_card, warn ? theme_warn() : theme_line(),
                                0);
  lv_obj_set_style_border_side(s_clear_card, LV_BORDER_SIDE_FULL, 0);
  lv_obj_set_style_radius(s_clear_card, 12, 0);
  text(s_clear_state, &lv_font_montserrat_14,
       warn ? theme_warn() : theme_text());
  text(s_clear_elapsed, &lv_font_montserrat_12, theme_muted());
  text(s_clear_mark3, &lv_font_montserrat_12, theme_muted());
  text(s_clear_end10, &lv_font_montserrat_12, theme_muted());
  lv_obj_set_style_bg_color(s_clear_mark, theme_muted(), 0);
  lv_obj_set_style_bg_opa(s_clear_mark, LV_OPA_COVER, 0);
  lv_obj_set_style_bg_color(s_clear_bar, theme_surface(), 0);
  lv_obj_set_style_bg_opa(s_clear_bar, LV_OPA_COVER, 0);
  lv_obj_set_style_bg_color(s_clear_bar, warn ? theme_warn() : theme_accent(),
                             LV_PART_INDICATOR);
  lv_obj_set_style_bg_opa(s_clear_bar, LV_OPA_COVER, LV_PART_INDICATOR);
}

void theme_clear_card_show(void) {
  create_clear_card_once();
  if (!s_clear_card)
    return;
  style_clear_card(false);
  theme_clear_card_progress(0);
  lv_obj_set_hidden(s_clear_card, false);
}

void theme_clear_card_hide(void) {
  if (s_clear_card)
    lv_obj_set_hidden(s_clear_card, true);
}

bool theme_clear_card_visible(void) {
  return s_clear_card && !lv_obj_is_hidden(s_clear_card);
}

void theme_clear_card_progress(int32_t elapsed_ms) {
  if (!s_clear_card)
    return;
  if (elapsed_ms < 0)
    elapsed_ms = 0;
  // Integer permille: 3000 ms fills exactly 300/1000 = 30%, aligned with the
  // marker. Flooring keeps the display from ever arming a milestone early.
  int32_t fill = elapsed_ms >= 10000 ? 1000 : elapsed_ms * 1000 / 10000;
  lv_bar_set_value(s_clear_bar, fill, LV_ANIM_OFF);
  char elapsed[16];
  snprintf(elapsed, sizeof(elapsed), "%d.%d s", (int)(elapsed_ms / 1000),
           (int)((elapsed_ms % 1000) / 100));
  if (strcmp(lv_label_get_text(s_clear_elapsed), elapsed))
    lv_label_set_text(s_clear_elapsed, elapsed);
  bool warn = elapsed_ms >= 10000;
  const char *state = elapsed_ms < 3000 ? "Release now cancels"
      : elapsed_ms < 10000              ? "Release to delete this log"
                                        : "Release to delete ALL logs";
  if (strcmp(lv_label_get_text(s_clear_state), state))
    lv_label_set_text(s_clear_state, state);
  style_clear_card(warn);
}

void theme_clear_card_result(const char *msg, bool warn) {
  if (!s_clear_card)
    return;
  style_clear_card(warn);
  if (msg && strcmp(lv_label_get_text(s_clear_state), msg))
    lv_label_set_text(s_clear_state, msg);
  lv_obj_set_hidden(s_clear_card, false);
}

void theme_manager_request(theme_id_t id) {
  if ((id != THEME_DARK && id != THEME_LIGHT) || id == s_theme) return;
  s_theme = id;
  s_save_pending = true;
  theme_apply_all();
}

void theme_apply_all(void) {
  apply_main_screen();
  apply_menu_screen();
  s_sync_init = false;
  theme_sync_dynamic();
  lock_screen_refresh();
}

void theme_sync_dynamic(void) {
  if (!objects.main) return;
  clear_hold_tick();
  bool logging = get_var_logging_active();
  // Only the recorder acknowledges Start/Stop. A pending command disables
  // repeat taps; the existing notice slot explains pending/success/failure.
  bool pending = recorder_has_pending();
  if (pending) lv_obj_add_state(objects.button_start, LV_STATE_DISABLED);
  else lv_obj_remove_state(objects.button_start, LV_STATE_DISABLED);
  int led = logging && ((lv_tick_get() / 500) % 2 == 0) ? 255 : 0;
  if (get_var_logging_led_brightness() != led)
    set_var_logging_led_brightness(led);
  const char *notice = recorder_notice();
  if (objects.message_logging_started) {
    if (notice) {
      if (strcmp(lv_textarea_get_text(objects.message_logging_started), notice))
        lv_textarea_set_text(objects.message_logging_started, notice);
      if (lv_obj_get_style_opa(objects.message_logging_started, 0) != LV_OPA_COVER)
        lv_obj_set_style_opa(objects.message_logging_started, LV_OPA_COVER, 0);
    }
    lv_obj_set_hidden(objects.message_logging_started, !notice);
  }
  if (objects.message_logging_stopped)
    lv_obj_set_hidden(objects.message_logging_stopped, true);
  lv_obj_t *lb = button_label(objects.button_start);
  const char *caption = logging ? "Stop" : "Start";
  if (lb && strcmp(lv_label_get_text(lb), caption)) lv_label_set_text(lb, caption);
  // Both glyphs are present in the existing Montserrat symbol range.
  const char *symbol = logging ? LV_SYMBOL_STOP : LV_SYMBOL_PLAY;
  if (s_rec_mark && strcmp(lv_label_get_text(s_rec_mark), symbol))
    lv_label_set_text(s_rec_mark, symbol);
  limits_lock_sync();

  const char *empty = !get_var_storage_available() ? "Storage unavailable" :
      !strcmp(get_var_display_date_current_log(), "No logs") ?
      "No recordings yet" : NULL;
  if (s_empty_hint) {
    bool show = empty != NULL;
    if (!s_sync_init || show != s_last_empty_visible)
      lv_obj_set_hidden(s_empty_hint, !show);
    if (show && (!s_sync_init || strcmp(empty, s_last_empty_text))) {
      lv_label_set_text(s_empty_hint, empty);
      snprintf(s_last_empty_text, sizeof(s_last_empty_text), "%s", empty);
    }
    s_last_empty_visible = show;
  }
  if (s_date_native) {
    char shown[128];
    const char *date = get_var_display_date_current_log();
    if (!strcmp(date, "No logs")) snprintf(shown, sizeof(shown), "No recordings yet");
    else chillog_format_view_period(shown, sizeof(shown));
    const char *captions = "";
    if (!strncmp(shown, "Start  ", 7) || !strncmp(shown, "Data  ", 6)) {
      bool exact = shown[0] == 'S';
      captions = exact ? "Start\nEnd" : "Data\nto";
      char *next = strchr(shown, '\n');
      if (next) {
        *next++ = '\0';
        char *value2 = strchr(next, ' ');
        while (value2 && *value2 == ' ') ++value2;
        char values[128];
        // WF12 restrained overview indication: a reduced saved view spans
        // the whole recording but is not lossless; the honest marker rides
        // in the existing period line (ASCII only, bounds-asserted).
        if (chart_manager_is_overview())
          snprintf(values, sizeof(values), "%s\n%s (overview)",
                   shown + (exact ? 7 : 6), value2 ? value2 : "");
        else
          snprintf(values, sizeof(values), "%s\n%s", shown + (exact ? 7 : 6),
                   value2 ? value2 : "");
        snprintf(shown, sizeof(shown), "%s", values);
      }
    }
    if (strcmp(captions, lv_label_get_text(s_date_caption)))
      lv_label_set_text(s_date_caption, captions);
    // Real column anchors; proportional-font spaces are not alignment.
    int x = captions[0] ? 52 : 12;
    if (lv_obj_get_x(s_date_native) != x) place(s_date_native, x, 4, 262 - x, 34);
    if (strcmp(shown, lv_label_get_text(s_date_native))) lv_label_set_text(s_date_native, shown);
    // Recording is already shown truthfully by the LED and Stop button.
    // Do not label a historical selected log LIVE using a global boolean.
  }
  if (s_legend_temp_text) {
    bool c = get_var_temperature_unit_measurement_is_celsius();
    const char *legend = c ? "Temperature °C" : "Temperature °F";
    if (strcmp(legend, lv_label_get_text(s_legend_temp_text))) {
      lv_label_set_text(s_legend_temp_text, legend);
      layout_legend();
    }
    // A website Settings change writes the same unit variable the TFT
    // switch owns (plain bool, no LVGL calls off the LVGL thread), but the
    // plotted chart caches converted values and ranges at build time. This
    // tick already runs under the LVGL lock on every UI pass, so detect the
    // actual change here and rebuild the loaded chart once: values, axis
    // ranges, threshold overlays and legend labels follow the new unit
    // while recording selection and Celsius source data stay untouched.
    // First sync only snapshots (the apply path just built the chart).
    static bool s_last_unit_celsius = true;
    static bool s_last_unit_valid = false;
    if (!s_last_unit_valid) {
      s_last_unit_celsius = c;
      s_last_unit_valid = true;
    } else if (c != s_last_unit_celsius) {
      s_last_unit_celsius = c;
      if (objects.chart_temp_humidity)
        chart_manager_update_chart(objects.chart_temp_humidity);
    }
    const char *top, *bot;
    static char s_top_buf[16], s_bot_buf[16];
    chart_manager_temp_axis_labels(s_top_buf, sizeof(s_top_buf), s_bot_buf,
                                   sizeof(s_bot_buf));
    top = s_top_buf;
    bot = s_bot_buf;
    if (strcmp(top, lv_label_get_text(s_ax_temp_top)))
      lv_label_set_text(s_ax_temp_top, top);
    if (strcmp(bot, lv_label_get_text(s_ax_temp_bot)))
      lv_label_set_text(s_ax_temp_bot, bot);
  }
  // WF14 explicit unavailable readings: Flow re-renders the status labels
  // from numeric vars every tick (NAN → "nan", -1 → "RH -1%"). While the
  // stream is invalid, show an explicit placeholder instead; genuine 0 %
  // still renders as "RH 0 %" via the valid path below (untouched here).
  // Runs under the LVGL lock on every UI pass; strcmp-guarded, no churn
  // while valid. Generated screens.c / EEZ project untouched.
  {
    bool unavailable = !get_var_sensor_valid() ||
                       !isfinite(get_var_current_temp()) ||
                       get_var_current_humidity() < 0;
    if (unavailable) {
      bool cf = get_var_temperature_unit_measurement_is_celsius();
      if (objects.temperature_label) {
        const char *t = cf ? "--°C" : "--°F";
        if (strcmp(t, lv_label_get_text(objects.temperature_label)))
          lv_label_set_text(objects.temperature_label, t);
      }
      if (objects.humidity_label) {
        const char *h = "RH --%";
        if (strcmp(h, lv_label_get_text(objects.humidity_label)))
          lv_label_set_text(objects.humidity_label, h);
      }
    }
  }
  // Battery (optional MAX17048): cached snapshot only, never I2C here.
  // Valid poll -> EEZ % label (Flow-written from the battery_percentage
  // var) visible, native "n/a" hidden. Invalid/absent -> the reverse, so
  // a missing gauge can never present the stale variable as a reading.
  {
    max17048_battery_t batt;
    bool batt_valid = max17048_get_battery(&batt) && batt.valid;
    static bool s_last_batt_valid = false;
    static bool s_batt_sync_init = false;
    if (!s_batt_sync_init || batt_valid != s_last_batt_valid) {
      if (objects.battery_percentage_label)
        lv_obj_set_hidden(objects.battery_percentage_label, !batt_valid);
      if (s_batt_na)
        lv_obj_set_hidden(s_batt_na, batt_valid);
      s_last_batt_valid = batt_valid;
      s_batt_sync_init = true;
    }
  }
  /* WF20 Storage presentation: cached snapshots only, never IO here.
   * Labels and states are written only when their actual values change. */
  if (s_storage_status) {
    chillog_storage_snapshot_t snap;
    if (app_storage_status_copy(&snap)) {
      char b[7][64];
      chillog_format_state_t fmt = app_format_state();
      bool fmt_busy = fmt == CHILLOG_FORMAT_BUSY;
      bool occupied = fmt_busy || fmt == CHILLOG_FORMAT_ARMED;
      bool known = snap.sd_valid && snap.sd_total > 0 &&
                   snap.sd_used <= snap.sd_total && snap.sd_free <= snap.sd_total;
      bool ready = snap.sd_state == CHILLOG_SD_AVAILABLE && known;
      bool full = ready && snap.sd_free < CHILLOG_STORE_MIN_FREE_BYTES;
      const char *status = "Unavailable";
      if (fmt_busy) status = "Formatting";
      else if (fmt == CHILLOG_FORMAT_ARMED) status = "Confirming";
      else if (snap.sd_state == CHILLOG_SD_BUSY) status = "Busy";
      else if (snap.sd_state == CHILLOG_SD_ABSENT) status = "No card";
      else if (ready) status = full ? "Full" : "Ready";
      snprintf(b[0], sizeof(b[0]), "%s", status);
      if (known) {
        char total[32], used[32], free_bytes[32];
        chillog_format_bytes(snap.sd_total, total, sizeof(total));
        chillog_format_bytes(snap.sd_used, used, sizeof(used));
        chillog_format_bytes(snap.sd_free, free_bytes, sizeof(free_bytes));
        snprintf(b[1], sizeof(b[1]), "%s | %s",
                 snap.fs_name[0] ? snap.fs_name : "Unknown FS", total);
        snprintf(b[2], sizeof(b[2]), "%s used", used);
        snprintf(b[3], sizeof(b[3]), "%s free", free_bytes);
      } else {
        const char *detail = snap.sd_state == CHILLOG_SD_ABSENT
                                 ? "Insert before power-on" : "Card not available";
        snprintf(b[1], sizeof(b[1]), "%s", detail);
        snprintf(b[2], sizeof(b[2]), "-- used");
        snprintf(b[3], sizeof(b[3]), "-- free");
      }
      const char *dest = (snap.dest_store == CHILLOG_STORE_SD) ? "SD card"
          : (snap.dest_store == CHILLOG_STORE_INTERNAL)
              ? "internal" : "unavailable";
      snprintf(b[4], sizeof(b[4]), "New logs: %s", dest);
      snprintf(b[5], sizeof(b[5]), "%s", fmt_busy ? "Keep power connected"
          : fmt == CHILLOG_FORMAT_ARMED ? "Confirmation pending"
          : (logging || pending) ? "Stop recording to format" : "Power off to swap cards");
      int pct = known && snap.sd_pct >= 0 && snap.sd_pct <= 100 ? snap.sd_pct : -1;
      if (pct >= 0) snprintf(b[6], sizeof(b[6]), "%d%% used", pct);
      else snprintf(b[6], sizeof(b[6]), "Space unknown");
      lv_obj_t *objs[] = {s_storage_status, s_storage_fs, s_storage_cap,
          s_storage_free, s_storage_dest, s_storage_note, s_storage_pct};
      for (int i = 0; i < 7; i++) {
        if (!s_storage_init || strcmp(b[i], s_storage_last[i]) != 0) {
          lv_label_set_text(objs[i], b[i]);
          memcpy(s_storage_last[i], b[i], strlen(b[i]) + 1);
        }
      }
      if (pct != s_storage_last_pct) {
        lv_bar_set_value(s_storage_bar, pct < 0 ? 0 : pct, LV_ANIM_OFF);
        s_storage_last_pct = pct;
      }
      int key = snap.sd_state | (fmt_busy << 3) | (logging << 4) |
                (pending << 5) | ((fmt == CHILLOG_FORMAT_ARMED) << 6) |
                (full << 7) | (known << 8);
      if (key != s_storage_style_key) {
        lv_color_t state_color = ready ? theme_accent() : theme_muted();
        if (snap.sd_state == CHILLOG_SD_UNAVAILABLE) state_color = storage_danger();
        if (occupied || snap.sd_state == CHILLOG_SD_BUSY || full)
          state_color = theme_warn();
        lv_obj_set_style_bg_color(s_storage_badge,
                                  lv_color_mix(state_color, theme_panel(), 24), 0);
        lv_obj_set_style_text_color(s_storage_status, state_color, 0);
        tint(s_storage_icon, state_color);
        lv_obj_set_style_bg_color(s_storage_bar,
            fmt_busy || !ready ? theme_muted() : full ? theme_warn() : theme_accent(),
            LV_PART_INDICATOR);
        lv_obj_set_state(s_storage_refresh, LV_STATE_DISABLED, occupied);
        lv_obj_set_state(s_storage_format, LV_STATE_DISABLED,
                          !ready || occupied || logging || pending);
        if (s_format_layer && !lv_obj_is_hidden(s_format_layer))
          lv_obj_set_state(s_format_confirm, LV_STATE_DISABLED,
                            !ready || logging || pending || fmt != CHILLOG_FORMAT_ARMED);
        s_storage_style_key = key;
      }
      s_storage_init = true;
    }
    if (s_format_layer && !lv_obj_is_hidden(s_format_layer) &&
        (lv_screen_active() != objects.menu || s_edit_field)) {
      if (app_format_state() == CHILLOG_FORMAT_ARMED) app_format_cancel();
      format_hide();
    }
  }
  keyboard_sync();
  format_progress_sync();
  s_sync_init = true;
}
