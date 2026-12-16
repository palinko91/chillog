/*
 * SPDX-FileCopyrightText: 2022-2024 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "driver/ledc.h"
#include "esp_check.h"
#include "esp_err.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_rgb.h"
#include "esp_lcd_touch_gt911.h"
#include "esp_log.h"
#include "esp_lvgl_port.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lv_demos.h"

#include "app_flow_glue.h"
#include "app_format.h"
#include "app_storage.h"
#include "app_i2c.h"
#include "app_resources.h"
#include "app_wifi.h"
#include "chart_manager.h"
#include "lock_screen.h"
#include "max17048.h"
#include "recorder.h"
#include "pcf8563.h"
#include "theme_manager.h"
#include "ui/actions.h"
#include "ui/screens.h"
#include "ui/ui.h"
#include "ui/vars.h"

#include "esp_lcd_touch_gt911.h"
#include "esp_spiffs.h"

/* LCD size */
#define EXAMPLE_LCD_H_RES (480)
#define EXAMPLE_LCD_V_RES (272)

/* LCD settings */
#define EXAMPLE_LCD_LVGL_FULL_REFRESH (1)
#define EXAMPLE_LCD_LVGL_DIRECT_MODE (0)
#define EXAMPLE_LCD_LVGL_AVOID_TEAR (1)
#define EXAMPLE_LCD_RGB_BOUNCE_BUFFER_MODE (1)
#define EXAMPLE_LCD_DRAW_BUFF_DOUBLE (1)
#define EXAMPLE_LCD_DRAW_BUFF_HEIGHT (100)
#define EXAMPLE_LCD_RGB_BUFFER_NUMS (2)
#define EXAMPLE_LCD_RGB_BOUNCE_BUFFER_HEIGHT (17)

/* LCD pins */
#define EXAMPLE_LCD_GPIO_VSYNC (GPIO_NUM_41)
#define EXAMPLE_LCD_GPIO_HSYNC (GPIO_NUM_39)
#define EXAMPLE_LCD_GPIO_DE (GPIO_NUM_40)
#define EXAMPLE_LCD_GPIO_PCLK (GPIO_NUM_42)
#define EXAMPLE_LCD_GPIO_DISP (GPIO_NUM_NC)
#define EXAMPLE_LCD_GPIO_DATA0 (GPIO_NUM_8)
#define EXAMPLE_LCD_GPIO_DATA1 (GPIO_NUM_3)
#define EXAMPLE_LCD_GPIO_DATA2 (GPIO_NUM_46)
#define EXAMPLE_LCD_GPIO_DATA3 (GPIO_NUM_9)
#define EXAMPLE_LCD_GPIO_DATA4 (GPIO_NUM_1)
#define EXAMPLE_LCD_GPIO_DATA5 (GPIO_NUM_5)
#define EXAMPLE_LCD_GPIO_DATA6 (GPIO_NUM_6)
#define EXAMPLE_LCD_GPIO_DATA7 (GPIO_NUM_7)
#define EXAMPLE_LCD_GPIO_DATA8 (GPIO_NUM_15)
#define EXAMPLE_LCD_GPIO_DATA9 (GPIO_NUM_16)
#define EXAMPLE_LCD_GPIO_DATA10 (GPIO_NUM_4)
#define EXAMPLE_LCD_GPIO_DATA11 (GPIO_NUM_45)
#define EXAMPLE_LCD_GPIO_DATA12 (GPIO_NUM_48)
#define EXAMPLE_LCD_GPIO_DATA13 (GPIO_NUM_47)
#define EXAMPLE_LCD_GPIO_DATA14 (GPIO_NUM_21)
#define EXAMPLE_LCD_GPIO_DATA15 (GPIO_NUM_14)

#define GPIO_LCD_BL (GPIO_NUM_2)

/* Touch settings (shared I2C0 bus, see main/app_i2c.h) */
#define EXAMPLE_TOUCH_I2C_CLK_HZ (400000)

static const char *TAG = "CHILLOG_MAIN";

/* LCD IO and panel */
static esp_lcd_panel_handle_t lcd_panel = NULL;
static esp_lcd_touch_handle_t touch_handle = NULL;
static lv_display_t *lvgl_disp = NULL;
static lv_indev_t *lvgl_touch_indev = NULL;

static bool s_screen_locked = false;
static bool s_format_display_inhibit;
static int64_t s_last_touch_time = 0;
static esp_timer_handle_t s_inactivity_timer_handle = NULL;

#define BL_LEDC_TIMER LEDC_TIMER_0
#define BL_LEDC_MODE LEDC_LOW_SPEED_MODE
#define BL_LEDC_CHANNEL LEDC_CHANNEL_0
#define BL_LEDC_GPIO GPIO_LCD_BL
#define BL_LEDC_FREQ_HZ 5000
#define BL_LEDC_DUTY_RES LEDC_TIMER_10_BIT

static bool s_backlight_inited = false;

static void backlight_init(void) {
  ledc_timer_config_t timer_config = {
      .speed_mode = BL_LEDC_MODE,
      .duty_resolution = BL_LEDC_DUTY_RES,
      .timer_num = BL_LEDC_TIMER,
      .freq_hz = BL_LEDC_FREQ_HZ,
      .clk_cfg = LEDC_AUTO_CLK,
  };
  ledc_timer_config(&timer_config);

  ledc_channel_config_t ch_config = {
      .speed_mode = BL_LEDC_MODE,
      .channel = BL_LEDC_CHANNEL,
      .timer_sel = BL_LEDC_TIMER,
      .intr_type = LEDC_INTR_DISABLE,
      .gpio_num = BL_LEDC_GPIO,
      .duty = 0,
      .hpoint = 0,
  };
  ledc_channel_config(&ch_config);
  s_backlight_inited = true;
}

void app_set_backlight_percent(int32_t percent) {
  if (!s_backlight_inited)
    return;
  if (percent < 0)
    percent = 0;
  else if (percent > 100)
    percent = 100;
  uint32_t max_duty = (1U << BL_LEDC_DUTY_RES) - 1U;
  uint32_t duty = (uint32_t)percent * max_duty / 100U;
  ledc_set_duty(BL_LEDC_MODE, BL_LEDC_CHANNEL, duty);
  ledc_update_duty(BL_LEDC_MODE, BL_LEDC_CHANNEL);
}

void display_set_power(bool on) {
  int32_t val = get_var_screen_brightness();
  ESP_LOGI(TAG, "display_set_power: %s (brightness: %ld)", on ? "ON" : "OFF",
           (long)val);
  if (on)
    app_set_backlight_percent(val > 5 ? val : 100);
  else
    app_set_backlight_percent(0);
}

#define UI_TICK_PERIOD_MS 20
// WF04-UI01 diagnostic: monotonic timing around the LVGL lock + ui_tick.
// Summarized every 60 s (3000 calls); a single lock-wait stall >200 ms is
// warned once per window. Runs in the shared esp_timer task: a growing
// wait here means taskLVGL holds the mutex inside a long draw.
// WF15: the run section is split into Flow / theme-sync / handoff-poll
// phases (avg+max each) plus a named slow-phase warning, so the next capture
// attributes a long run to its holder instead of reporting one opaque max.
// Window (3000 calls), 200 ms threshold and watchdog behavior unchanged.
static uint32_t s_uitick_n = 0;
static int64_t s_uitick_wait_sum = 0, s_uitick_run_sum = 0;
static int64_t s_uitick_wait_max = 0, s_uitick_run_max = 0;
static int64_t s_uitick_flow_sum = 0, s_uitick_theme_sum = 0,
               s_uitick_poll_sum = 0;
static int64_t s_uitick_flow_max = 0, s_uitick_theme_max = 0,
               s_uitick_poll_max = 0;
static bool s_uitick_stall_warned = false;
static bool s_uitick_slow_warned = false;
static void ui_tick_timer_cb(void *arg) {
  int64_t t_wait = esp_timer_get_time();
  lvgl_port_lock(0);
  int64_t t_run = esp_timer_get_time();
  ui_tick();
  int64_t t_flow = esp_timer_get_time();
  theme_sync_dynamic(); // cheap presentation sync under the same lock
  int64_t t_poll = esp_timer_get_time();
  chart_handoff_poll(); // WF13: publish one coherent worker result (if any);
                        // non-blocking, no filesystem, same lock acquisition
  int64_t t_rec = esp_timer_get_time();
  app_format_poll_ui(); // cached format completion; same UI lock, no FS
  recorder_poll(); // WF15b: apply recorder completions (begin/finish, list);
                   // non-blocking, no filesystem, same lock acquisition
  chillog_nav_retry_stale(); // WF22-DIAG: re-attempt a stale catalog publish
                   // from the cached list (no filesystem, same lock acquisition)
  int64_t t_done = esp_timer_get_time();
  lvgl_port_unlock();
  int64_t w = t_run - t_wait;
  int64_t r = t_done - t_run;
  int64_t f = t_flow - t_run;
  int64_t th = t_poll - t_flow;
  int64_t p = t_rec - t_poll;
  int64_t rc = t_done - t_rec;
  s_uitick_n++;
  s_uitick_wait_sum += w;
  s_uitick_run_sum += r;
  s_uitick_flow_sum += f;
  s_uitick_theme_sum += th;
  s_uitick_poll_sum += p + rc;
  if (w > s_uitick_wait_max)
    s_uitick_wait_max = w;
  if (r > s_uitick_run_max)
    s_uitick_run_max = r;
  if (f > s_uitick_flow_max)
    s_uitick_flow_max = f;
  if (th > s_uitick_theme_max)
    s_uitick_theme_max = th;
  if (p + rc > s_uitick_poll_max)
    s_uitick_poll_max = p + rc;
  if (w > 200000 && !s_uitick_stall_warned) {
    s_uitick_stall_warned = true;
    ESP_LOGW(TAG, "ui_tick stalled waiting for LVGL lock: wait=%lld us",
             (long long)w);
  }
  if (r > 200000 && !s_uitick_slow_warned) {
    s_uitick_slow_warned = true;
    ESP_LOGW(TAG,
             "ui_tick slow run: run=%lld us (flow=%lld theme=%lld poll=%lld rec=%lld)",
             (long long)r, (long long)f, (long long)th, (long long)p,
             (long long)rc);
  }
  if ((s_uitick_n % 3000) == 0) {
    ESP_LOGI(TAG,
             "ui_tick x%lu: avg_wait=%lld us avg_run=%lld us "
             "max_wait=%lld us max_run=%lld us "
             "avg_flow=%lld avg_theme=%lld avg_poll=%lld us "
             "max_flow=%lld max_theme=%lld max_poll=%lld us",
             (unsigned long)s_uitick_n,
             (long long)(s_uitick_wait_sum / 3000),
             (long long)(s_uitick_run_sum / 3000),
             (long long)s_uitick_wait_max, (long long)s_uitick_run_max,
             (long long)(s_uitick_flow_sum / 3000),
             (long long)(s_uitick_theme_sum / 3000),
             (long long)(s_uitick_poll_sum / 3000), (long long)s_uitick_flow_max,
             (long long)s_uitick_theme_max, (long long)s_uitick_poll_max);
    s_uitick_wait_sum = s_uitick_run_sum = 0;
    s_uitick_flow_sum = s_uitick_theme_sum = s_uitick_poll_sum = 0;
    s_uitick_wait_max = s_uitick_run_max = 0;
    s_uitick_flow_max = s_uitick_theme_max = s_uitick_poll_max = 0;
    s_uitick_stall_warned = false;
    s_uitick_slow_warned = false;
  }
}
static esp_timer_handle_t ui_tick_timer_handle = NULL;

// WF04-UI01 diagnostic: 5 s heartbeat running INSIDE taskLVGL via lv_timer.
// Presence proves lv_timer_handler returns (rules out hang class A);
// lv_timer_get_idle() quantifies handler saturation (class B/C).
static uint32_t s_hb_count = 0;
static void lvgl_heartbeat_cb(lv_timer_t *t) {
  (void)t;
  s_hb_count++;
  // CLIB mode has no pool statistics; zero-init (all fields read 0).
  lv_mem_monitor_t mon = {0};
  lv_mem_monitor(&mon);
  ESP_LOGI(TAG,
           "lvgl heartbeat #%lu: tick=%lu idle=%d%% heap_free=%lu "
           "lvgl_mem=%d%% max=%lu",
           (unsigned long)s_hb_count, (unsigned long)lv_tick_get(),
           (int)lv_timer_get_idle(),
           (unsigned long)esp_get_free_heap_size(), (int)mon.used_pct,
           (unsigned long)mon.max_used);
}

static esp_err_t app_lcd_init(void) {
  esp_lcd_rgb_panel_config_t panel_conf = {
      .clk_src = LCD_CLK_SRC_DEFAULT,
      .timings =
          {
              .h_res = EXAMPLE_LCD_H_RES,
              .v_res = EXAMPLE_LCD_V_RES,
              .pclk_hz = 9 * 1000 * 1000,
              .hsync_back_porch = 43,
              .hsync_front_porch = 8,
              .hsync_pulse_width = 4,
              .vsync_back_porch = 12,
              .vsync_front_porch = 8,
              .vsync_pulse_width = 4,
              .flags.pclk_active_neg = true,
          },
      .data_width = 16,
      .in_color_format = LCD_COLOR_FMT_RGB565,
      .out_color_format = LCD_COLOR_FMT_RGB565,
      .dma_burst_size = 64,
      .de_gpio_num = EXAMPLE_LCD_GPIO_DE,
      .pclk_gpio_num = EXAMPLE_LCD_GPIO_PCLK,
      .vsync_gpio_num = EXAMPLE_LCD_GPIO_VSYNC,
      .hsync_gpio_num = EXAMPLE_LCD_GPIO_HSYNC,
      .disp_gpio_num = EXAMPLE_LCD_GPIO_DISP,
      .data_gpio_nums =
          {
              EXAMPLE_LCD_GPIO_DATA0,
              EXAMPLE_LCD_GPIO_DATA1,
              EXAMPLE_LCD_GPIO_DATA2,
              EXAMPLE_LCD_GPIO_DATA3,
              EXAMPLE_LCD_GPIO_DATA4,
              EXAMPLE_LCD_GPIO_DATA5,
              EXAMPLE_LCD_GPIO_DATA6,
              EXAMPLE_LCD_GPIO_DATA7,
              EXAMPLE_LCD_GPIO_DATA8,
              EXAMPLE_LCD_GPIO_DATA9,
              EXAMPLE_LCD_GPIO_DATA10,
              EXAMPLE_LCD_GPIO_DATA11,
              EXAMPLE_LCD_GPIO_DATA12,
              EXAMPLE_LCD_GPIO_DATA13,
              EXAMPLE_LCD_GPIO_DATA14,
              EXAMPLE_LCD_GPIO_DATA15,
          },
      .flags.fb_in_psram = true,
      .num_fbs = EXAMPLE_LCD_RGB_BUFFER_NUMS,
#if EXAMPLE_LCD_RGB_BOUNCE_BUFFER_MODE
      .bounce_buffer_size_px =
          EXAMPLE_LCD_H_RES * EXAMPLE_LCD_RGB_BOUNCE_BUFFER_HEIGHT,
#endif
  };
  ESP_ERROR_CHECK(esp_lcd_new_rgb_panel(&panel_conf, &lcd_panel));
  ESP_ERROR_CHECK(esp_lcd_panel_reset(lcd_panel));
  ESP_ERROR_CHECK(esp_lcd_panel_init(lcd_panel));
  return ESP_OK;
}

static i2c_master_bus_handle_t s_i2c_bus = NULL;

esp_err_t app_i2c_init(void) {
  if (s_i2c_bus != NULL)
    return ESP_OK;
  // Shared I2C0 bus for GT911 touch, SHT45 and PCF8563: same pins, speed and
  // internal pull-ups as the legacy-driver setup this replaces.
  const i2c_master_bus_config_t bus_cfg = {
      .i2c_port = APP_I2C_PORT,
      .sda_io_num = APP_I2C_SDA_GPIO,
      .scl_io_num = APP_I2C_SCL_GPIO,
      .clk_source = I2C_CLK_SRC_DEFAULT,
      .glitch_ignore_cnt = 7,
      .flags.enable_internal_pullup = true,
  };
  return i2c_new_master_bus(&bus_cfg, &s_i2c_bus);
}

i2c_master_bus_handle_t app_i2c_bus(void) { return s_i2c_bus; }

static esp_err_t app_touch_init(void) {
  // The bus carries the touch controller plus the sensor and RTC devices.
  ESP_ERROR_CHECK(app_i2c_init());

  const esp_lcd_touch_config_t tp_cfg = {
      .x_max = EXAMPLE_LCD_H_RES,
      .y_max = EXAMPLE_LCD_V_RES,
      .rst_gpio_num = GPIO_NUM_NC,
      .int_gpio_num = GPIO_NUM_NC,
      .levels = {.reset = 0, .interrupt = 0},
      .flags = {.swap_xy = 0, .mirror_x = 0, .mirror_y = 0},
  };
  esp_lcd_panel_io_handle_t tp_io_handle = NULL;
  esp_lcd_panel_io_i2c_config_t tp_io_config =
      ESP_LCD_TOUCH_IO_I2C_GT911_CONFIG();
  // The GT911 macro leaves the SCL speed at 0, which the 6.x panel-IO layer
  // rejects; keep the previous 400 kHz bus speed explicitly.
  tp_io_config.scl_speed_hz = EXAMPLE_TOUCH_I2C_CLK_HZ;
  ESP_ERROR_CHECK(
      esp_lcd_new_panel_io_i2c(app_i2c_bus(), &tp_io_config, &tp_io_handle));
  return esp_lcd_touch_new_i2c_gt911(tp_io_handle, &tp_cfg, &touch_handle);
}

static esp_err_t app_lvgl_init(void) {
  const lvgl_port_cfg_t lvgl_cfg = {.task_priority = 15,
                                    .task_stack = 16384,
                                    .task_affinity = 1,
                                    .task_max_sleep_ms = 500,
                                    .timer_period_ms = 5};
  ESP_ERROR_CHECK(lvgl_port_init(&lvgl_cfg));

  uint32_t buff_size = EXAMPLE_LCD_H_RES * EXAMPLE_LCD_V_RES;
  const lvgl_port_display_cfg_t disp_cfg = {
      .panel_handle = lcd_panel,
      .buffer_size = buff_size,
      .double_buffer = 1,
      .hres = EXAMPLE_LCD_H_RES,
      .vres = EXAMPLE_LCD_V_RES,
      .monochrome = false,
      .color_format = LV_COLOR_FORMAT_RGB565,
      .rotation = {.swap_xy = false, .mirror_x = false, .mirror_y = false},
      .flags = {.buff_dma = true,
                .buff_spiram = true,
                .full_refresh = true,
                .swap_bytes = false}};
  const lvgl_port_display_rgb_cfg_t rgb_cfg = {
      .flags = {.bb_mode = true, .avoid_tearing = true}};
  lvgl_disp = lvgl_port_add_disp_rgb(&disp_cfg, &rgb_cfg);

  const lvgl_port_touch_cfg_t touch_cfg = {.disp = lvgl_disp,
                                           .handle = touch_handle};
  lvgl_touch_indev = lvgl_port_add_touch(&touch_cfg);
  return ESP_OK;
}

static bool s_screen_awake_while_locked = false;

static void inactivity_timer_cb(void *arg) {
  (void)arg;
  /* Controller BUSY closes the small gap before the UI observes a job;
   * the result shield keeps ownership until Done. Never persist a setting. */
  if (s_format_display_inhibit || app_format_state() == CHILLOG_FORMAT_BUSY) {
    s_last_touch_time = esp_timer_get_time();
    return;
  }
  if (get_var_screen_always_on()) {
    s_last_touch_time = esp_timer_get_time();
    return;
  }
  if (s_screen_locked)
    return;

  if ((esp_timer_get_time() - s_last_touch_time) > 15 * 1000 * 1000) {
    ESP_LOGI(TAG, "15 second inactivity timeout - locking screen");
    lvgl_port_lock(0);
    s_screen_locked = true;
    s_screen_awake_while_locked = false;
    display_set_power(false);
    lock_screen_show();
    lvgl_port_unlock();
  }
}

static void touch_event_cb(lv_event_t *e) {
  if (s_screen_locked) {
    // Wake screen only once when first touched
    if (!s_screen_awake_while_locked) {
      ESP_LOGI(TAG, "Waking screen");
      display_set_power(true);
      s_screen_awake_while_locked = true;
    }
    // Events are handled by overlay's own callback
  } else {
    // Screen is unlocked - just reset inactivity timer
    s_last_touch_time = esp_timer_get_time();
  }
}

void app_unlock_screen(void) {
  ESP_LOGI(TAG, "Screen unlocked");
  s_screen_locked = false;
  s_screen_awake_while_locked = false;
  s_last_touch_time = esp_timer_get_time();
  display_set_power(true);
}

void app_reset_wake_flag(void) { s_screen_awake_while_locked = false; }

bool app_is_screen_locked(void) { return s_screen_locked; }

void app_format_keep_display_awake(bool active) {
  if (active == s_format_display_inhibit) return;
  s_format_display_inhibit = active;
  s_last_touch_time = esp_timer_get_time();
  if (active) {
    display_set_power(true);
  } else if (s_screen_locked) {
    /* A web-origin job may have started over a locked screen. Preserve
     * that lock; Done must never grant an unlocked application session. */
    s_screen_awake_while_locked = false;
    display_set_power(false);
  }
}

static esp_err_t app_spiffs_init(void) {
  esp_vfs_spiffs_conf_t conf = {.base_path = "/storage",
                                .partition_label = "storage",
                                .max_files = 5,
                                // NEVER format here: a failed mount must preserve
                                // existing sessions. Provision the image with an
                                // explicit storage flash instead.
                                .format_if_mount_failed = false};
  return esp_vfs_spiffs_register(&conf);
}

#include "nvs_flash.h"
void app_main(void) {
  esp_log_level_set("wifi", ESP_LOG_ERROR);
  app_resources_init();
  ESP_ERROR_CHECK(nvs_flash_init());
  // Precision UI: load the saved Dark/Light choice (default Dark) before any
  // frame is created; applied to the widget tree after ui_init() below.
  theme_manager_init();
  gpio_config_t bk_gpio_config = {.mode = GPIO_MODE_OUTPUT,
                                  .pin_bit_mask = 1ULL << GPIO_LCD_BL};
  ESP_ERROR_CHECK(gpio_config(&bk_gpio_config));
  backlight_init();
  app_set_backlight_percent(get_var_screen_brightness());
  ESP_ERROR_CHECK(app_lcd_init());
  app_resources_log("lcd_ready");
  if (app_spiffs_init() == ESP_OK) {
    set_var_storage_available(true);
  } else {
    // Mount failed (corrupt or never provisioned): sessions stay untouched,
    // storage features report unavailable instead of formatting anything.
    ESP_LOGE(TAG, "SPIFFS mount failed; sessions preserved, NOT formatted. "
                  "Provision the storage image with an explicit storage flash; "
                  "see docs/reports/REGRESSION_MATRIX.md.");
    set_var_storage_available(false);
  }
  // WF18: attempt the FAT32-or-exFAT card (insertion before power-on only).
  // formats; any failure leaves the device on internal flash. Mount runs
  // here at boot (bounded, fast-fail with no card), never in LVGL code.
  if (app_storage_mount_sd() == ESP_OK) {
    ESP_LOGI(TAG, "SD card mounted; new recordings prefer SD when healthy");
  } else {
    ESP_LOGI(TAG, "No SD card; internal flash only");
  }
  {
    // Recording is possible when at least one store is usable.
    uint64_t int_total = 0, int_used = 0;
    bool internal_ok =
        app_storage_capacity(CHILLOG_STORE_INTERNAL, &int_used, &int_total) ==
        ESP_OK;
    set_var_storage_available(internal_ok || app_storage_sd_ready());
  }
  ESP_ERROR_CHECK(app_touch_init());
  // Local zone before any RTC conversion: the RTC keeps wall-clock time and
  // mktime() below would otherwise read it as boot-default UTC (+1/+2 h).
  // Same project zone the SNTP and browser clock paths install.
  pcf8563_init_timezone();
  pcf8563_init();
  pcf8563_sync_system_time();
  ESP_ERROR_CHECK(app_lvgl_init());
  lvgl_port_lock(0);
  ui_init();
  // The generated Start/Stop Flow toggles logging_active synchronously.
  // Native recorder completions are asynchronous, so give the button one
  // native owner before it can dispatch that incompatible legacy graph.
  action_recording_controls_init();
  // Precision UI: palette + spec anchors over the existing widget tree
  // (generated files untouched; both screens exist from createAtStart).
  theme_apply_all();
  // WF04-UI01 diagnostic heartbeat (5 s, inside taskLVGL via lv_timer).
  lv_timer_create(lvgl_heartbeat_cb, 5000, NULL);
  lvgl_port_unlock();
  app_resources_log("ui_ready");
  action_sensor_init();
  max17048_monitor_start(); // optional gauge: own task, n/a when absent
  chart_manager_init();
  update_log_files_list();
  init_storage_monitoring();
  ESP_ERROR_CHECK(app_wifi_init());
  app_resources_log("wifi_initialized");

  const esp_timer_create_args_t tick_args = {.callback = &ui_tick_timer_cb,
                                             .name = "ui_tick"};
  esp_timer_create(&tick_args, &ui_tick_timer_handle);
  esp_timer_start_periodic(ui_tick_timer_handle, 20 * 1000);

  s_last_touch_time = esp_timer_get_time();
  lv_indev_add_event_cb(lvgl_touch_indev, touch_event_cb, LV_EVENT_ALL, NULL);

  const esp_timer_create_args_t inactive_args = {
      .callback = &inactivity_timer_cb, .name = "inactivity"};
  esp_timer_create(&inactive_args, &s_inactivity_timer_handle);
  esp_timer_start_periodic(s_inactivity_timer_handle, 1000 * 1000);

  while (1) {
    app_wifi_monitor();
    app_resources_poll(app_wifi_is_enabled());
    theme_manager_poll_save(); // deferred NVS write for Appearance changes
    vTaskDelay(pdMS_TO_TICKS(500));
  }
}
