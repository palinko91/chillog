#include "vars.h"
#include "ui/eez-flow.h"
#include <math.h>
#include <string.h>

/* Implemented in main.c, drives LEDC PWM for LCD backlight */
extern void app_set_backlight_percent(int32_t percent);

static int32_t s_wifi_state = 0;
int32_t get_var_wifi_state() { return s_wifi_state; }
void set_var_wifi_state(int32_t value) { s_wifi_state = value; }

static bool s_logging_active = false;
bool get_var_logging_active() { return s_logging_active; }
void set_var_logging_active(bool value) { s_logging_active = value; }

static int32_t s_battery_percentage = 0;
int32_t get_var_battery_percentage() { return s_battery_percentage; }
void set_var_battery_percentage(int32_t value) { s_battery_percentage = value; }

static float s_current_temp = NAN; // No valid sample yet: displays as nan, never as 0.0
static bool s_sensor_valid = false; // Set by the sensor task, not by EEZ flows
bool get_var_sensor_valid() { return s_sensor_valid; }
void set_var_sensor_valid(bool value) { s_sensor_valid = value; }

static bool s_storage_available = false; // Set once at boot from mount result
bool get_var_storage_available() { return s_storage_available; }
void set_var_storage_available(bool value) { s_storage_available = value; }

// Helper function to convert temperature for display
float convert_temperature_for_display(float temp_c) {
  if (get_var_temperature_unit_measurement_is_celsius()) {
    return temp_c; // Celsius
  } else {
    return (temp_c * 9.0f / 5.0f) + 32.0f; // Fahrenheit
  }
}

float get_var_current_temp() {
  float val = convert_temperature_for_display(s_current_temp);
  return roundf(val * 100.0f) / 100.0f;
}
void set_var_current_temp(float value) { s_current_temp = value; }

static float s_current_humidity = -1.0f; // No valid sample yet: getter yields -1, never a fabricated 0%
int32_t get_var_current_humidity() {
  return (int32_t)roundf(s_current_humidity);
}
void set_var_current_humidity(float value) { s_current_humidity = value; }

static int32_t s_sdcard_fullness_percentage = 0;
int32_t get_var_sdcard_fullness_percentage() {
  return s_sdcard_fullness_percentage;
}
void set_var_sdcard_fullness_percentage(int32_t value) {
  s_sdcard_fullness_percentage = value;
}

static bool s_temperature_unit_measurement_is_celsius = true;
bool get_var_temperature_unit_measurement_is_celsius() {
  return s_temperature_unit_measurement_is_celsius;
}
void set_var_temperature_unit_measurement_is_celsius(bool value) {
  s_temperature_unit_measurement_is_celsius = value;
}

static int32_t s_logging_interval_seconds = 1;
int32_t get_var_logging_interval_seconds() {
  return s_logging_interval_seconds;
}
void set_var_logging_interval_seconds(int32_t value) {
  s_logging_interval_seconds = value;
}

static bool s_screen_always_on = false;
bool get_var_screen_always_on() { return s_screen_always_on; }
void set_var_screen_always_on(bool value) { s_screen_always_on = value; }

static int32_t s_logging_led_brightness = 0;
int32_t get_var_logging_led_brightness() { return s_logging_led_brightness; }
void set_var_logging_led_brightness(int32_t value) {
  s_logging_led_brightness = value;
}

static int32_t s_clear_press_start = 0;
int32_t get_var_clear_press_start() { return s_clear_press_start; }
void set_var_clear_press_start(int32_t value) { s_clear_press_start = value; }

static int32_t s_clear_press_hold_time = 0;
int32_t get_var_clear_press_hold_time() { return s_clear_press_hold_time; }
void set_var_clear_press_hold_time(int32_t value) {
  s_clear_press_hold_time = value;
}

static int32_t s_screen_brightness = 100;
int32_t get_var_screen_brightness() { return s_screen_brightness; }
void set_var_screen_brightness(int32_t value) {
  s_screen_brightness = value;
  app_set_backlight_percent(value);
}

static int32_t s_logging_interval_slider_position = 0;
int32_t get_var_logging_interval_slider_position() {
  return s_logging_interval_slider_position;
}
void set_var_logging_interval_slider_position(int32_t value) {
  s_logging_interval_slider_position = value;
}

static bool s_temp_threshold_enabled = false;
bool get_var_temp_threshold_enabled() { return s_temp_threshold_enabled; }
// WF28 recording-limit lock: the six threshold settings below refuse
// changes while a session owns them (recording active) or a Start/Stop
// command is still pending. Enforcement lives in the setters so every
// editing path (TFT editors, checkboxes, flows) is covered without
// trusting any single widget. Getters stay readable: the TFT overlay,
// sensor alert evaluation and the web feed keep showing the active
// session's own captured limits.
static bool s_limits_locked = false;
void chillog_limits_set_locked(bool locked) { s_limits_locked = locked; }
bool chillog_limits_locked(void) { return s_limits_locked || s_logging_active; }
void set_var_temp_threshold_enabled(bool value) {
  if (chillog_limits_locked())
    return;
  s_temp_threshold_enabled = value;
}

static bool s_humidity_threshold_enabled = false;
bool get_var_humidity_threshold_enabled() {
  return s_humidity_threshold_enabled;
}
void set_var_humidity_threshold_enabled(bool value) {
  if (chillog_limits_locked())
    return;
  s_humidity_threshold_enabled = value;
}

static float s_temp_upper_threshold = 30.0f;
float get_var_temp_upper_threshold() { return s_temp_upper_threshold; }
void set_var_temp_upper_threshold(float value) {
  if (chillog_limits_locked())
    return;
  s_temp_upper_threshold = value;
}

static float s_temp_lower_threshold = 0.0f;
float get_var_temp_lower_threshold() { return s_temp_lower_threshold; }
void set_var_temp_lower_threshold(float value) {
  if (chillog_limits_locked())
    return;
  s_temp_lower_threshold = value;
}

static float s_humidity_upper_threshold = 80.0f;
float get_var_humidity_upper_threshold() { return s_humidity_upper_threshold; }
void set_var_humidity_upper_threshold(float value) {
  if (chillog_limits_locked())
    return;
  s_humidity_upper_threshold = value;
}

static float s_humidity_lower_threshold = 20.0f;
float get_var_humidity_lower_threshold() { return s_humidity_lower_threshold; }
void set_var_humidity_lower_threshold(float value) {
  if (chillog_limits_locked())
    return;
  s_humidity_lower_threshold = value;
}

static char s_display_date_current_log[32] = "";
const char *get_var_display_date_current_log() {
  return s_display_date_current_log;
}
void set_var_display_date_current_log(const char *value) {
  // WF15b LIVE guard: the Flow graph recomputes display_date from
  // log_files_list on every DRAW_MAIN_BEGIN via
  // substring(list[index], 0, len-4). For the logical LIVE sentinel
  // ("LIVE", len 4) that yields "" and would blank the TFT label that the
  // Start tap set to the start-date/ID. While LIVE owns position 0
  // (logging && index 0), refuse empty writes so the live label survives
  // redraws; the native update_display_date restores the start-date/ID on
  // selection. History selections (index != 0) and the Start tap itself
  // (non-empty) pass through untouched.
  if (value == NULL || value[0] == '\0') {
    extern bool get_var_logging_active(void);
    extern int32_t get_var_current_log_index(void);
    if (get_var_logging_active() && get_var_current_log_index() == 0)
      return;
  }
  strncpy(s_display_date_current_log, value ? value : "",
          sizeof(s_display_date_current_log) - 1);
  s_display_date_current_log[sizeof(s_display_date_current_log) - 1] = '\0';
}

static int32_t s_current_log_index = 0;
int32_t get_var_current_log_index() { return s_current_log_index; }

void update_display_date(void);

void set_var_current_log_index(int32_t value) {
  s_current_log_index = value;
  update_display_date();
}
