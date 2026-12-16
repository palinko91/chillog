#ifndef CHART_MANAGER_H
#define CHART_MANAGER_H

#include "esp_err.h"
#include "lvgl.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MAX_CHART_POINTS 500
#define MAX_THRESHOLD_LINE_POINTS 2

typedef struct {
  char timestamp[32];
  float temperature;
  float humidity;
  bool temp_valid;
  bool humid_valid;
  char temp_alert[32];
  char humid_alert[32];
} chart_data_point_t;

// Thresholds are now handled by existing UI variables in vars.h

typedef struct {
  chart_data_point_t points[MAX_CHART_POINTS];
  int point_count;
  bool has_thresholds;
} chart_data_t;

esp_err_t chart_manager_init(void);
esp_err_t chart_manager_load_csv(const char *filename);
esp_err_t chart_manager_update_chart(lv_obj_t *chart_obj);
esp_err_t chart_manager_set_scroll_position(int position);
int chart_manager_get_point_count(void);
chart_data_point_t *chart_manager_get_points(void);
esp_err_t chart_manager_add_point(float temp, float hum, const char *timestamp,
                                  const char *temp_alert,
                                  const char *humid_alert);
void chart_manager_clear(void);
bool chart_manager_has_thresholds(void);

/* WF12: bounded full-file scan + stale-result protection for saved loads.
 * The scan core never calls LVGL and never writes UI variables: thresholds
 * are staged raw and applied on the LVGL task by chart_manager_apply_staged.
 * Live recording (chart_manager_add_point) is untouched by this protocol.
 * WF15 live/history ownership: the live rolling ring (s_live) is the single
 * active-recording buffer; the displayed chart (g_chart_data) is a separate
 * view. New samples always advance live; they reach the view only while the
 * view shows live. Recorded limits of a viewed file publish into a view
 * snapshot for the overlay/axis — browsing never writes the settings/alert
 * variables, which stay the intentional-edit + recording source. */
int32_t chart_manager_display_value(float value, bool valid, bool is_temp);
uint32_t chart_manager_request_saved_load(const char *filename);
esp_err_t chart_manager_run_pending_load(uint32_t gen);
esp_err_t chart_manager_apply_staged(uint32_t gen);
void chart_manager_invalidate_pending(void);
bool chart_manager_is_overview(void);
int chart_manager_get_source_rows(void);
/* WF15: true while the view shows the live rolling buffer (new samples are
 * rendered); false while a historical snapshot is displayed (frozen). */
bool chart_manager_is_showing_live(void);
/* WF15: point the view at the live buffer (wholesale catch-up copy, never a
 * merge with history). UI-lock only. */
void chart_manager_show_live(void);
/* WF15: true when the view already displays this saved file (skip rescan). */
bool chart_manager_view_matches(const char *filename);
/* WF15: values the threshold overlay/axis draw for the current view: live
 * settings variables while showing live, the viewed file's recorded limits
 * otherwise. Returns per-channel enablement; missing values read 0. */
void chart_manager_view_thresholds(bool *temp_en, float *temp_upper,
                                   float *temp_lower, bool *humid_en,
                                   float *humid_upper, float *humid_lower);
/* WF14 dynamic temperature axis: plot range, corner labels and the threshold
 * overlay share one range. Humidity stays 0-100%. Getters read the range
 * stored by the last chart_manager_update_chart (fallback until then). */
bool chart_manager_temp_axis_d10(int32_t *out_min_d10, int32_t *out_max_d10);
void chart_manager_temp_axis_labels(char *top, size_t top_n, char *bot,
                                    size_t bot_n);

#ifdef __cplusplus
}
#endif

#endif // CHART_MANAGER_H