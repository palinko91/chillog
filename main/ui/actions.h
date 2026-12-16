#ifndef EEZ_LVGL_UI_EVENTS_H
#define EEZ_LVGL_UI_EVENTS_H

#include <lvgl/lvgl.h>

#ifdef __cplusplus
extern "C" {
#endif

extern void action_delete_current_log(lv_event_t *e);
extern void action_delete_all_logs(lv_event_t *e);
// WF06 native Clear-hold dispatch (main/clear_hold.c is the single owner).
extern bool chillog_clear_blocked_by_recording(void);
extern bool chillog_delete_selected_log(char *deleted_name, size_t name_size);
extern bool chillog_delete_all_logs(int *deleted, int *failed);
extern void get_current_log_filename(char *buffer, size_t buffer_size);
extern void action_start_logging(lv_event_t *e);
extern void action_stop_logging(lv_event_t *e);
extern void action_sensor_init(void);
// Bind the Start/Stop button to the asynchronous recorder owner. UI-lock only.
extern void action_recording_controls_init(void);
// WF15b: live session display label (start-date/ID captured at the Start
// tap). update_display_date uses it to restore the LIVE label when the
// Flow graph's substring assignment would otherwise blank it (see vars.c
// guard). Empty when no session has started.
extern const char *chillog_live_display_date(void);

#ifdef __cplusplus
}
#endif

#endif /*EEZ_LVGL_UI_EVENTS_H*/
