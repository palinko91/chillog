#ifndef EEZ_LVGL_UI_SCREENS_H
#define EEZ_LVGL_UI_SCREENS_H

#include <lvgl/lvgl.h>

#ifdef __cplusplus
extern "C" {
#endif

// Screens

enum ScreensEnum {
    _SCREEN_ID_FIRST = 1,
    SCREEN_ID_MAIN = 1,
    SCREEN_ID_MENU = 2,
    _SCREEN_ID_LAST = 3
};

typedef struct _objects_t {
    lv_obj_t *main;
    lv_obj_t *menu;
    lv_obj_t *top_bar;
    lv_obj_t *logging_icon_container;
    lv_obj_t *obj0;
    lv_obj_t *obj1;
    lv_obj_t *lightbulb_icon_container;
    lv_obj_t *logging_interval__label;
    lv_obj_t *humidity_label;
    lv_obj_t *temperature_label;
    lv_obj_t *sdcard_icon_container;
    lv_obj_t *sdcard_percentage_label;
    lv_obj_t *sdcard_percentage_image;
    lv_obj_t *battery_icon_container;
    lv_obj_t *battery_percentage_label;
    lv_obj_t *battery_percentage_image;
    lv_obj_t *wifi_icon_container;
    lv_obj_t *menu_bar;
    lv_obj_t *button_menu;
    lv_obj_t *button_wifi;
    lv_obj_t *button_start;
    lv_obj_t *button_clear;
    lv_obj_t *chart_area;
    lv_obj_t *chart_date_next_button;
    lv_obj_t *chart_date_next_button_text;
    lv_obj_t *chart_date_previous_button;
    lv_obj_t *chart_date_previous_button_text;
    lv_obj_t *chart_date;
    lv_obj_t *chart_temp_humidity;
    lv_obj_t *message_clear_button_too_short_press;
    lv_obj_t *message_clear_button_3sec_press;
    lv_obj_t *message_clear_button_10s_press;
    lv_obj_t *message_logging_started;
    lv_obj_t *message_logging_stopped;
    lv_obj_t *message_wifi_connection;
    lv_obj_t *obj2;
    lv_obj_t *obj3;
    lv_obj_t *obj4;
    lv_obj_t *obj5;
    lv_obj_t *obj6;
    lv_obj_t *obj7;
    lv_obj_t *always_on_toggle;
    lv_obj_t *obj8;
    lv_obj_t *screen_brightness_slider;
    lv_obj_t *logging_interval_container;
    lv_obj_t *obj9;
    lv_obj_t *obj10;
    lv_obj_t *obj11;
    lv_obj_t *obj12;
    lv_obj_t *obj13;
    lv_obj_t *logging_interval_slider;
    lv_obj_t *temperature_unit_container;
    lv_obj_t *obj14;
    lv_obj_t *obj15;
    lv_obj_t *obj16;
    lv_obj_t *temperature_unit_measurement_switch;
    lv_obj_t *te_mp_humidity_threshold_container;
    lv_obj_t *obj17;
    lv_obj_t *temp_threshold_checkbox;
    lv_obj_t *temp_upper_threshold_input;
    lv_obj_t *humidity_threshold_checkbox;
    lv_obj_t *humidity_upper_threshold_input;
    lv_obj_t *temp_lower_threshold_input;
    lv_obj_t *humidity_lower_threshold_input;
    lv_obj_t *obj18;
    lv_obj_t *obj19;
    lv_obj_t *obj20;
    lv_obj_t *obj21;
    lv_obj_t *number_keyboard;
} objects_t;

extern objects_t objects;

void create_screen_main();
void tick_screen_main();

void create_screen_menu();
void tick_screen_menu();

void tick_screen_by_id(enum ScreensEnum screenId);
void tick_screen(int screen_index);

void create_screens();

#ifdef __cplusplus
}
#endif

#endif /*EEZ_LVGL_UI_SCREENS_H*/