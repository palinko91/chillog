#ifndef EEZ_LVGL_UI_VARS_H
#define EEZ_LVGL_UI_VARS_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// enum declarations

// Flow global variables

enum FlowGlobalVariables {
  FLOW_GLOBAL_VARIABLE_LOGGING_INTERVAL_SECONDS_STEPS = 0,
  FLOW_GLOBAL_VARIABLE_LOG_FILES_LIST = 1
};

// Native global variables

extern int32_t get_var_wifi_state();
extern void set_var_wifi_state(int32_t value);
extern bool get_var_logging_active();
extern void set_var_logging_active(bool value);
extern int32_t get_var_battery_percentage();
extern void set_var_battery_percentage(int32_t value);
extern float get_var_current_temp();
extern void set_var_current_temp(float value);
// Validity of the currently displayed/logged sample. False after any
// transport/CRC failure and before the first valid sample; true again on
// recovery. Custom (non-EEZ) variable for application logic.
extern bool get_var_sensor_valid();
extern void set_var_sensor_valid(bool value);
// Storage availability: false when /storage failed to mount or was never
// provisioned. Start-logging refuses while false; existing files are left
// untouched (mount never formats: format_if_mount_failed=false in main.c).
extern bool get_var_storage_available();
extern void set_var_storage_available(bool value);
extern float convert_temperature_for_display(float temp_c);
extern int32_t get_var_current_humidity();
extern void set_var_current_humidity(float value);
extern int32_t get_var_sdcard_fullness_percentage();
extern void set_var_sdcard_fullness_percentage(int32_t value);
extern bool get_var_temperature_unit_measurement_is_celsius();
extern void set_var_temperature_unit_measurement_is_celsius(bool value);
extern int32_t get_var_logging_interval_seconds();
extern void set_var_logging_interval_seconds(int32_t value);
extern bool get_var_screen_always_on();
extern void set_var_screen_always_on(bool value);
extern int32_t get_var_logging_led_brightness();
extern void set_var_logging_led_brightness(int32_t value);
extern int32_t get_var_clear_press_start();
extern void set_var_clear_press_start(int32_t value);
extern int32_t get_var_clear_press_hold_time();
extern void set_var_clear_press_hold_time(int32_t value);
extern int32_t get_var_screen_brightness();
extern void set_var_screen_brightness(int32_t value);
extern int32_t get_var_logging_interval_slider_position();
extern void set_var_logging_interval_slider_position(int32_t value);
extern bool get_var_temp_threshold_enabled();
extern void set_var_temp_threshold_enabled(bool value);
extern bool get_var_humidity_threshold_enabled();
extern void set_var_humidity_threshold_enabled(bool value);
extern float get_var_temp_upper_threshold();
extern void set_var_temp_upper_threshold(float value);
extern float get_var_temp_lower_threshold();
extern void set_var_temp_lower_threshold(float value);
extern float get_var_humidity_upper_threshold();
extern void set_var_humidity_upper_threshold(float value);
extern float get_var_humidity_lower_threshold();
extern void set_var_humidity_lower_threshold(float value);
/* Handwritten WF28 addition (not EEZ-generated): recording-limit lock.
 * True while a session owns the limits (recording active) or a
 * Start/Stop command is pending; the six threshold setters above refuse
 * changes while true. Driven by the recorder flow (submit/completion). */
extern void chillog_limits_set_locked(bool locked);
extern bool chillog_limits_locked(void);
extern const char *get_var_display_date_current_log();
extern void set_var_display_date_current_log(const char *value);
extern int32_t get_var_current_log_index();
extern void set_var_current_log_index(int32_t value);

#ifdef __cplusplus
}
#endif

#endif /*EEZ_LVGL_UI_VARS_H*/