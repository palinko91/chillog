#include "lock_screen.h"
#include "ui_lucide/lucide_icons.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "theme_manager.h"
#include "ui/vars.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

// The recognizer below retains its original PRESSING-time >=130 px unlock,
// accepted directions, 3 s hold/release timer and power callbacks. Only the
// presentation follows the drag: a filled 64 px thumb, fine progress ring,
// local depth cue and continuous travel. Release springs the thumb back.
// Horizontal movement follows the finger; vertical movement is compressed
// continuously to fit the short display. There is no pre-unlock dead zone.
static const char *TAG = "LOCK_SCREEN";
#define UNLOCK_DISTANCE_PX 130.0f
#define THUMB_X 208
#define THUMB_Y 118

static lv_obj_t *s_overlay, *s_ring, *s_thumb, *s_icon;
static lv_obj_t *s_brand, *s_title, *s_values, *s_hint, *s_cues[3];
static lv_timer_t *s_refresh_timer;
static lv_point_t s_start_point = {-1, -1};
static esp_timer_handle_t s_relock_timer;
static bool s_relock_timer_expired;
static int32_t s_dx, s_dy, s_return_x, s_return_y;
static bool s_dragging;
static bool s_palette_valid;
static theme_id_t s_palette_id;

static void passive(lv_obj_t *o) {
  lv_obj_set_clickable(o, false);
  lv_obj_set_scrollable(o, false);
  lv_obj_set_click_focusable(o, false);
}
static void recolor(lv_obj_t *o, lv_color_t color) {
  lv_obj_set_style_image_recolor(o, color, 0);
  lv_obj_set_style_image_recolor_opa(o, LV_OPA_COVER, 0);
}
static void label_text(lv_obj_t *o, const char *value) {
  if (strcmp(lv_label_get_text(o), value)) lv_label_set_text(o, value);
}
static void thumb_offset(int32_t x, int32_t y) {
  s_dx = x; s_dy = y;
  if (s_thumb) lv_obj_set_pos(s_thumb, THUMB_X + x, THUMB_Y + y);
}
static void copy_opacity(int amount) {
  if (amount < 0) amount = 0;
  if (amount > 255) amount = 255;
  lv_obj_set_style_opa(s_title, amount, 0);
  lv_obj_set_style_opa(s_values, amount, 0);
  lv_obj_set_style_opa(s_hint, amount, 0);
  for (int i = 0; i < 3; ++i) lv_obj_set_style_opa(s_cues[i], amount / 2, 0);
}
static void return_exec(void *var, int32_t amount) {
  (void)var;
  thumb_offset(s_return_x * (1024 - amount) / 1024,
               s_return_y * (1024 - amount) / 1024);
  copy_opacity(amount * 255 / 1024);
}
static void spring_home(void) {
  if (!s_thumb) return;
  lv_anim_delete(s_thumb, return_exec);
  if (!s_dx && !s_dy) { copy_opacity(255); return; }
  s_return_x = s_dx; s_return_y = s_dy;
  lv_anim_t a;
  lv_anim_init(&a);
  lv_anim_set_var(&a, s_thumb);
  lv_anim_set_exec_cb(&a, return_exec);
  lv_anim_set_values(&a, 0, 1024);
  lv_anim_set_duration(&a, 198); // short settle, respects the global 66 ms cadence
  lv_anim_set_path_cb(&a, lv_anim_path_overshoot);
  lv_anim_start(&a);
}
static void drag_visual(int dx, int dy, float distance) {
  if (!s_thumb || !s_ring) return;
  // 0..130 raw px remains 0..130 horizontal / 0..78 vertical throughout.
  // The old 52 px hard cap made the control visibly stop before unlocking.
  // The recognizer below still sees the exact original raw displacement.
  thumb_offset(dx, (int32_t)lroundf(dy * 0.6f));
  int progress = (int)(distance * 100.0f / UNLOCK_DISTANCE_PX);
  lv_arc_set_value(s_ring, progress > 100 ? 100 : progress);
  // Vacate the thumb's vertical path gradually. Idle composition returns
  // after release; the ring continues to communicate progress while moving.
  int opa = 255 - progress * 8;
  if (opa < 0) opa = 0;
  copy_opacity(opa);
  label_text(s_hint, "Keep swiping");
}
static void relock_timer_cb(void *arg) {
  (void)arg;
  ESP_LOGI(TAG, "Relock timer expired (held too long)");
  s_relock_timer_expired = true;
  app_reset_wake_flag();
}

void lock_screen_refresh(void) {
  if (!s_overlay) return;
  if (!s_palette_valid || s_palette_id != theme_manager_get()) {
    lv_obj_set_style_bg_color(s_overlay, theme_bg(), 0);
    lv_obj_set_style_text_color(s_brand, theme_muted(), 0);
    lv_obj_set_style_text_color(s_title, theme_text(), 0);
    lv_obj_set_style_text_color(s_values, theme_muted(), 0);
    lv_obj_set_style_text_color(s_hint, theme_muted(), 0);
    lv_obj_set_style_arc_color(s_ring, theme_line(), LV_PART_MAIN);
    lv_obj_set_style_arc_color(s_ring, theme_accent(), LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(s_thumb, theme_accent(), 0);
    lv_obj_set_style_border_color(s_thumb,
        lv_color_mix(theme_panel(), theme_accent(), 48), 0);
    lv_obj_set_style_shadow_color(s_thumb, theme_text(), 0);
    recolor(s_icon, theme_accent_text());
    for (int i = 0; i < 3; ++i) recolor(s_cues[i], theme_muted());
    s_palette_id = theme_manager_get();
    s_palette_valid = true;
  }
  label_text(s_title, get_var_logging_active() ? "Recording continues" : "Locked");
  char readings[64];
  if (get_var_sensor_valid() && isfinite(get_var_current_temp()) &&
      get_var_current_humidity() >= 0) {
    snprintf(readings, sizeof(readings), "%.1f %s   |   %d %% RH",
             get_var_current_temp(),
             get_var_temperature_unit_measurement_is_celsius() ? "°C" : "°F",
             (int)get_var_current_humidity());
  } else {
    snprintf(readings, sizeof(readings), "Waiting for sensor");
  }
  label_text(s_values, readings);
  if (!s_dragging) label_text(s_hint, "Swipe in any direction to unlock");
}
static void refresh_cb(lv_timer_t *timer) {
  (void)timer;
  lock_screen_refresh();
}
static void cleanup_overlay(void) {
  if (s_refresh_timer) {
    lv_timer_delete(s_refresh_timer);
    s_refresh_timer = NULL;
  }
  if (s_thumb) lv_anim_delete(s_thumb, return_exec);
  if (s_overlay) lv_obj_delete(s_overlay);
  s_overlay = s_ring = s_thumb = s_icon = NULL;
  s_brand = s_title = s_values = s_hint = NULL;
  for (int i = 0; i < 3; ++i) s_cues[i] = NULL;
  s_start_point.x = s_start_point.y = -1;
  s_dx = s_dy = 0;
  s_dragging = false;
}

static void overlay_event_cb(lv_event_t *e) {
  lv_event_code_t code = lv_event_get_code(e);
  lv_indev_t *indev = lv_indev_get_act();
  if (!indev) return;
  lv_point_t curr_point;
  lv_indev_get_point(indev, &curr_point);

  if (code == LV_EVENT_PRESSING && s_start_point.x < 0) {
    if (curr_point.x < 0 || curr_point.y < 0) return;
    s_start_point = curr_point;
    s_dragging = true;
    lv_anim_delete(s_thumb, return_exec);
    thumb_offset(0, 0);
    lv_arc_set_value(s_ring, 0);
    label_text(s_hint, "Keep swiping");
    ESP_LOGI(TAG, "Touch start at (%d, %d)", curr_point.x, curr_point.y);
    s_relock_timer_expired = false;
    if (!s_relock_timer) {
      const esp_timer_create_args_t args = {
          .callback = &relock_timer_cb, .name = "relock"};
      esp_timer_create(&args, &s_relock_timer);
    }
    esp_timer_stop(s_relock_timer);
    esp_timer_start_once(s_relock_timer, 3 * 1000 * 1000);
  } else if (code == LV_EVENT_PRESSING && s_start_point.x >= 0) {
    if (curr_point.x < 0 || curr_point.y < 0) return;
    int dx = curr_point.x - s_start_point.x;
    int dy = curr_point.y - s_start_point.y;
    float dist = sqrtf((float)(dx * dx + dy * dy));
    drag_visual(dx, dy, dist);
    if (dist >= UNLOCK_DISTANCE_PX) {
      ESP_LOGI(TAG, "Screen unlocked (swipe: %.1f px)", dist);
      if (s_relock_timer) esp_timer_stop(s_relock_timer);
      cleanup_overlay();
      app_unlock_screen();
    }
  } else if (code == LV_EVENT_RELEASED) {
    if (s_start_point.x >= 0) {
      int dx = curr_point.x - s_start_point.x;
      int dy = curr_point.y - s_start_point.y;
      float dist = sqrtf((float)(dx * dx + dy * dy));
      ESP_LOGI(TAG, "Touch released (swipe: %.1f px, need 130)", dist);
    }
    s_dragging = false;
    lv_arc_set_value(s_ring, 0);
    label_text(s_hint, "Swipe in any direction to unlock");
    spring_home();
    s_start_point.x = s_start_point.y = -1;
    if (s_relock_timer_expired) {
      ESP_LOGI(TAG, "Turning off screen (held too long)");
      display_set_power(false);
      s_relock_timer_expired = false;
    }
  }
}
static lv_obj_t *make_label(const char *value, const lv_font_t *font, int y) {
  lv_obj_t *o = lv_label_create(s_overlay);
  lv_label_set_text(o, value);
  lv_obj_set_style_text_font(o, font, 0);
  lv_obj_set_style_text_letter_space(o, 0, 0);
  lv_obj_align(o, LV_ALIGN_TOP_MID, 0, y);
  passive(o);
  return o;
}
void lock_screen_show(void) {
  if (s_overlay) return;
  s_overlay = lv_obj_create(lv_screen_active());
  lv_obj_set_pos(s_overlay, 0, 0);
  lv_obj_set_size(s_overlay, 480, 272);
  lv_obj_set_style_pad_all(s_overlay, 0, 0);
  lv_obj_set_style_border_width(s_overlay, 0, 0);
  lv_obj_set_style_radius(s_overlay, 0, 0);
  lv_obj_set_style_bg_opa(s_overlay, LV_OPA_COVER, 0);
  lv_obj_set_layout(s_overlay, LV_LAYOUT_NONE);
  lv_obj_set_scrollable(s_overlay, false);
  lv_obj_set_clickable(s_overlay, true);
  lv_obj_add_event_cb(s_overlay, overlay_event_cb, LV_EVENT_ALL, NULL);
  s_brand = make_label("CHILLOG", &lv_font_montserrat_12, 23);
  lv_obj_set_style_text_letter_space(s_brand, 2, 0);
  s_title = make_label("Locked", &lv_font_montserrat_18, 48);
  s_values = make_label("", &lv_font_montserrat_12, 74);

  s_ring = lv_arc_create(s_overlay);
  lv_obj_set_size(s_ring, 96, 96);
  lv_obj_set_pos(s_ring, 192, 102);
  lv_arc_set_range(s_ring, 0, 100);
  lv_arc_set_bg_angles(s_ring, 0, 360);
  lv_arc_set_rotation(s_ring, 270);
  lv_arc_set_value(s_ring, 0);
  lv_obj_set_style_arc_width(s_ring, 2, LV_PART_MAIN);
  lv_obj_set_style_arc_width(s_ring, 2, LV_PART_INDICATOR);
  lv_obj_set_style_bg_opa(s_ring, LV_OPA_TRANSP, LV_PART_KNOB);
  lv_obj_set_style_border_width(s_ring, 0, LV_PART_KNOB);
  passive(s_ring);

  for (int i = 0; i < 3; ++i) {
    s_cues[i] = lv_image_create(s_overlay);
    lv_image_set_src(s_cues[i], i == 0 ? &img_lc_chev_left_16 :
                                                     &img_lc_chev_right_16);
    lv_obj_set_pos(s_cues[i], i == 0 ? 166 : i == 1 ? 300 : 232,
                              i == 2 ? 208 : 142);
    lv_obj_set_style_opa(s_cues[i], LV_OPA_50, 0);
    passive(s_cues[i]);
  }
  lv_image_set_pivot(s_cues[2], 8, 8);
  lv_image_set_rotation(s_cues[2], 900);

  s_thumb = lv_obj_create(s_overlay);
  lv_obj_set_size(s_thumb, 64, 64);
  lv_obj_set_pos(s_thumb, THUMB_X, THUMB_Y);
  lv_obj_set_style_pad_all(s_thumb, 0, 0);
  lv_obj_set_style_radius(s_thumb, 22, 0);
  lv_obj_set_style_border_width(s_thumb, 1, 0);
  lv_obj_set_style_shadow_width(s_thumb, 8, 0);
  lv_obj_set_style_shadow_opa(s_thumb, LV_OPA_20, 0);
  lv_obj_set_style_shadow_offset_y(s_thumb, 3, 0);
  passive(s_thumb);
  s_icon = lv_image_create(s_thumb);
  lv_image_set_src(s_icon, &img_lc_lock_24);
  lv_obj_center(s_icon);
  passive(s_icon);
  s_hint = make_label("Swipe in any direction to unlock",
                       &lv_font_montserrat_12, 228);
  s_dx = s_dy = 0;
  s_dragging = false;
  s_palette_valid = false;
  lock_screen_refresh();
  s_refresh_timer = lv_timer_create(refresh_cb, 500, NULL);
}
void lock_screen_handle_event(lv_event_t *e) {
  (void)e; // events are handled directly by the overlay
}
