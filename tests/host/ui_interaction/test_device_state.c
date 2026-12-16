/* Integrated device-state regression: real EEZ buttons, native actions,
 * recorder queues/stdio, list builder, chart worker, period and vars.
 * Only ESP hardware/time and the sensor execution loop are fixtures.
 * All files belong to one disposable host directory. Never sets a clock.
 */
#define _GNU_SOURCE
#include "app_flow_glue.h"
static bool format_busy_fixture;
bool app_format_is_busy(void){return format_busy_fixture;}
/* WF27 F2: counting format-reader doubles (override the weak chart defaults)
 * so drain tests prove lease hold/release balance on every path. */
static int test_format_readers = 0;
bool app_format_reader_enter(void){ if(format_busy_fixture) return false; test_format_readers++; return true; }
void app_format_reader_exit(void){ if(test_format_readers>0) test_format_readers--; }
#include "chart_manager.h"
#include "log_period.h"
#include "recorder.h"
#include "ui/actions.h"
#include "ui/screens.h"
#include "ui/ui.h"
#include "ui/vars.h"
#include "lvgl.h"
#include <assert.h>
#include <dirent.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#ifndef TEST_DIR
#error "The runner must supply a disposable fixture directory"
#endif
#include <stdint.h>
/* WF18 test control for the storage backend stub (never the ESP TU). */
void chillog_host_storage_config(const char *internal_dir, int sd_ready,
                                 uint64_t sd_total_bytes,
                                 uint64_t sd_free_bytes);
static time_t fake_now;
static unsigned catalog_reads;
DIR *device_test_opendir(const char *path) {
    ++catalog_reads;
    if (!strcmp(path, "/storage/logs")) return opendir(TEST_DIR);
    if (!strncmp(path, "/storage/logs/", 14)) {
        char local[320];
        snprintf(local, sizeof(local), "%s/%s", TEST_DIR, path + 14);
        return opendir(local);
    }
    /* WF18: SD Chillog dir maps into the fixture "sd" subdir. */
    if (!strcmp(path, "/sdcard/chillog")) {
        char local[320];
        snprintf(local, sizeof(local), "%s/sd", TEST_DIR);
        return opendir(local);
    }
    if (!strncmp(path, "/sdcard/chillog/", 16)) {
        char local[320];
        snprintf(local, sizeof(local), "%s/sd/%s", TEST_DIR, path + 16);
        return opendir(local);
    }
    return opendir(path);
}
int device_test_remove(const char *path) {
    if (!strncmp(path, "/storage/logs/", 14)) {
        char local[320];
        snprintf(local, sizeof(local), "%s/%s", TEST_DIR, path + 14);
        return remove(local);
    }
    if (!strncmp(path, "/sdcard/chillog/", 16)) {
        char local[320];
        snprintf(local, sizeof(local), "%s/sd/%s", TEST_DIR, path + 16);
        return remove(local);
    }
    return remove(path);
}
int device_test_stat(const char *path, struct stat *st) {
    if (!strncmp(path, "/storage/logs/", 14)) {
        char local[320];
        snprintf(local, sizeof(local), "%s/%s", TEST_DIR, path + 14);
        return stat(local, st);
    }
    if (!strncmp(path, "/sdcard/chillog/", 16)) {
        char local[320];
        snprintf(local, sizeof(local), "%s/sd/%s", TEST_DIR, path + 16);
        return stat(local, st);
    }
    return stat(path, st);
}
time_t device_test_time(time_t *out) { if (out) *out = fake_now; return fake_now; }
void app_set_backlight_percent(int32_t p) { (void)p; }
void app_wifi_bootsync_cancel_for_recording(void) {}
bool app_wifi_rec_clock_begin(void) { return true; }
void app_wifi_rec_clock_hold_clear(void) {}
lv_color_t theme_panel(void) { return lv_color_black(); }
lv_color_t theme_line(void) { return lv_color_black(); }
lv_color_t theme_temp(void) { return lv_color_black(); }
lv_color_t theme_humid(void) { return lv_color_black(); }

FILE *device_test_fopen(const char *path, const char *mode) {
    if (!strncmp(path, "/storage/logs/", 14)) {
        char local[320];
        snprintf(local, sizeof(local), "%s/%s", TEST_DIR, path + 14);
        return fopen(local, mode);
    }
    return fopen(path, mode);
}

static uint8_t pixels[480u * 272u * 2u];
static uint64_t closed_hash;
static uint64_t hash_old(void) {
    FILE *f=fopen(TEST_DIR "/old.csv","rb"); assert(f);
    uint64_t h=UINT64_C(1469598103934665603); int ch;
    while((ch=fgetc(f))!=EOF) { h^=(unsigned char)ch; h*=UINT64_C(1099511628211); }
    fclose(f); return h;
}
static void flush(lv_display_t *d, const lv_area_t *a, uint8_t *p) {
    (void)a; (void)p; lv_display_flush_ready(d);
}
static void pump(unsigned ms) {
    for (unsigned i = 0; i < ms; i += 10) {
        eez_flow_tick(); tick_screen(0); lv_tick_inc(10); lv_timer_handler();
    }
}
static void press_record(void) {
    lv_obj_send_event(objects.button_start, LV_EVENT_RELEASED, NULL);
    pump(30);
}
static int find_entry(const char *wanted) {
    for (int i = 0; i < chillog_nav_list_size(); ++i) {
        char name[128];
        assert(chillog_nav_entry_at(i, name, sizeof(name)));
        if (!strcmp(name, wanted)) return i;
    }
    return -1;
}
static void select_entry(const char *name) {
    int i = find_entry(name); assert(i >= 0);
    set_var_current_log_index(i); pump(30);
}
static void settle_saved(const char *name) {
    for (int i = 0; i < 200; ++i) {
        pump(10); chart_handoff_poll();
        if (chart_manager_view_matches(name)) return;
        usleep(1000);
    }
    assert(!"saved load failed to settle");
}

static FILE *active_file;
static char temp_path[256], active_stem[24], final_path[256];
static void assert_current_entry(const char *name) {
    char got[128];
    assert(chillog_nav_entry_at(get_var_current_log_index(), got, sizeof(got)));
    assert(!strcmp(got, name));
}
static void execute_command(bool fail) {
    rec_cmd_t cmd; assert(recorder_take(&cmd));
    rec_done_t done;
    if (cmd.type == REC_CMD_START) {
        snprintf(cmd.dir, sizeof(cmd.dir), "%s", fail ? TEST_DIR "/blocker" : TEST_DIR);
        snprintf(active_stem, sizeof(active_stem), "%s", cmd.stem);
        recorder_exec_start(&cmd, &active_file, temp_path, sizeof(temp_path), &done);
    } else {
        recorder_exec_stop(temp_path, active_stem, TEST_DIR, &active_file, &done);
        snprintf(final_path, sizeof(final_path), "%s", done.final_path);
    }
    assert(recorder_complete(&done));
    assert(recorder_poll() == 1); pump(30);
}
static void add_samples(void) {
    for (int i = 0; i < 5; ++i) {
        char stamp[32]; snprintf(stamp, sizeof(stamp), "2026-10-28 12:00:%02d", i + 1);
        assert(fprintf(active_file, "%s,22.00,50.00,,\n", stamp) > 0);
        assert(chart_manager_add_point(22, 50, stamp, "", "") == ESP_OK);
        log_period_sample(stamp);
    }
    assert(fflush(active_file) == 0);
}
static void start_session(void) {
    press_record(); assert(recorder_has_pending()); execute_command(false);
    assert(get_var_logging_active()); add_samples();
}
static void init_fixture(void) {
    mkdir(TEST_DIR, 0700);
    DIR *dir = opendir(TEST_DIR); assert(dir);
    struct dirent *e;
    while ((e = readdir(dir))) {
        if (e->d_name[0] == '.') continue;
        char path[320]; snprintf(path, sizeof(path), "%s/%s", TEST_DIR, e->d_name);
        assert(remove(path) == 0);
    }
    closedir(dir);
    FILE *old = fopen(TEST_DIR "/old.csv", "w"); assert(old);
    fputs("# chillog.start=2026-10-27 09:00:00\n"
          "timestamp,temp,humidity,temp_alert,humid_alert\n"
          "2026-10-27 09:00:01,20,40,,\n"
          "# chillog.end=2026-10-27 09:05:00\n", old);
    fclose(old);
    closed_hash=hash_old();
    for (int j=0;j<2;++j) {
        char path[256]; snprintf(path,sizeof(path),"%s/older%d.csv",TEST_DIR,j);
        FILE *f=fopen(path,"w"); assert(f);
        fputs("# chillog.start=2026-10-26 09:00:00\n"
              "timestamp,temp,humidity,temp_alert,humid_alert\n"
              "2026-10-26 09:00:01,19,45,,\n"
              "# chillog.end=2026-10-26 09:05:00\n",f);
        fclose(f);
    }
    FILE *b = fopen(TEST_DIR "/blocker", "w"); assert(b); fputs("x", b); fclose(b);
    struct tm now = {.tm_year=126, .tm_mon=9, .tm_mday=28, .tm_hour=12};
    fake_now = mktime(&now);
    lv_init();
    lv_display_t *d = lv_display_create(480, 272); assert(d);
    lv_display_set_color_format(d, LV_COLOR_FORMAT_RGB565);
    lv_display_set_buffers(d, pixels, NULL, sizeof(pixels), LV_DISPLAY_RENDER_MODE_FULL);
    lv_display_set_flush_cb(d, flush);
    extern const uint8_t assets[];
    extern const ext_img_desc_t images[];
    static ActionExecFunc actions[] = {action_delete_current_log, action_delete_all_logs,
                                      action_start_logging, action_stop_logging};
    eez_flow_init(assets, 18820, (lv_obj_t **)&objects, sizeof(objects), images, 6, actions);
    create_screens(); lv_screen_load(objects.main);
#ifdef DEVICE_STATE_BIND
    action_recording_controls_init();
#endif
    chart_manager_init(); recorder_init();
    set_var_storage_available(true);
    set_var_temperature_unit_measurement_is_celsius(true);
    update_log_files_list(); select_entry("old.csv"); settle_saved("old.csv");
}
int main(int argc, char **argv) {
    assert(argc == 2); init_fixture();
    if (!strcmp(argv[1], "pending-start")) {
        press_record();
        assert(recorder_has_pending());
        assert(!get_var_logging_active()); /* Flow must not pretend open succeeded. */
        assert(chart_manager_view_matches("old.csv"));
    } else if (!strcmp(argv[1], "return-period")) {
        start_session(); select_entry("old.csv"); settle_saved("old.csv");
        select_entry("LIVE"); chart_handoff_poll();
        assert(chart_manager_is_showing_live());
        char got[256], expected[256]; log_period_selected_name(got, sizeof(got));
        snprintf(expected, sizeof(expected), "%s", strrchr(temp_path, '/') + 1);
        assert(!strcmp(got, expected));
        log_period_format(got, sizeof(got));
        assert(strstr(got, "2026-10-28 12:00:00") && strstr(got, "Recording..."));
    } else if (!strcmp(argv[1], "stop-live")) {
        start_session(); select_entry("old.csv"); settle_saved("old.csv"); select_entry("LIVE");
        fake_now += 60; press_record(); assert(recorder_has_pending()); execute_command(false);
        assert(!get_var_logging_active());
        char got[128]; assert(chillog_nav_entry_at(get_var_current_log_index(), got, sizeof(got)));
        assert(!strcmp(got, strrchr(final_path, '/') + 1));
        settle_saved(got);
        char period[160]; log_period_format(period, sizeof(period));
        assert(strstr(period, "2026-10-28 12:01:00"));
    } else if (!strcmp(argv[1], "failed-start")) {
        press_record(); execute_command(true);
        assert(!get_var_logging_active() && !recorder_has_pending());
        assert(chart_manager_view_matches("old.csv"));
    } else if (!strcmp(argv[1], "stale-to-live")) {
        start_session();
        select_entry("old.csv"); /* enqueue a real completion but do not poll */
        usleep(50000);
        select_entry("LIVE");
        for (int i=0;i<20;++i) { pump(10); chart_handoff_poll(); usleep(1000); }
        assert(chart_manager_is_showing_live());
    } else if (!strcmp(argv[1], "pending-stop")) {
        start_session(); fake_now += 60;
        press_record();
        assert(recorder_has_pending() && get_var_logging_active());
        rec_cmd_t one; assert(recorder_take(&one));
        press_record(); /* one owner refuses duplicates while pending */
        rec_cmd_t duplicate; assert(!recorder_take(&duplicate));
    } else if (!strcmp(argv[1], "stop-history")) {
        start_session(); select_entry("old.csv"); settle_saved("old.csv");
        char before[160],after[160]; log_period_format(before,sizeof(before));
        fake_now += 60; press_record(); execute_command(false);
        assert_current_entry("old.csv"); log_period_format(after,sizeof(after));
        assert(!strcmp(before,after));
        assert(!get_var_logging_active() && !chart_manager_is_showing_live());
        assert(find_entry(strrchr(final_path,'/')+1)==0);
    } else if (!strcmp(argv[1], "pending-selection-refresh")) {
        start_session(); select_entry("old.csv");
        update_log_files_list(); /* applied period may still be LIVE */
        assert_current_entry("old.csv"); settle_saved("old.csv");
        char text[160]; chillog_format_view_period(text,sizeof(text));
        assert(strstr(text,"2026-10-27 09:00:00"));
    } else if (!strcmp(argv[1], "unknown-clock")) {
        fake_now=0; press_record(); execute_command(false);
        assert(get_var_logging_active());
        assert(strstr(temp_path,"ID_") && strstr(recorder_notice(),"time not set"));
        select_entry("old.csv"); settle_saved("old.csv"); select_entry("LIVE");
        char text[160]; chillog_format_view_period(text,sizeof(text));
        assert(strstr(text,"Time not set") && strstr(text,"Recording..."));
        assert(!strstr(text,"2026-10-27"));
    } else if (!strcmp(argv[1], "real-nav")) {
        start_session(); assert_current_entry("LIVE");
        for(int i=1;i<=3;++i) {
            pump(30);
            assert(!lv_obj_has_state(objects.chart_date_next_button,LV_STATE_DISABLED));
            lv_obj_send_event(objects.chart_date_next_button,LV_EVENT_RELEASED,NULL);
            pump(30); assert(get_var_current_log_index()==i);
            char name[128]; assert(chillog_nav_entry_at(i,name,sizeof(name))); settle_saved(name);
        }
        int frozen=chart_manager_get_point_count();
        for(int i=0;i<605;++i)
            assert(chart_manager_add_point(23,51,"2026-10-28 12:10:00","","")==ESP_OK);
        assert(chart_manager_get_point_count()==frozen);
        for(int i=2;i>=0;--i) {
            pump(30);
            assert(!lv_obj_has_state(objects.chart_date_previous_button,LV_STATE_DISABLED));
            lv_obj_send_event(objects.chart_date_previous_button,LV_EVENT_RELEASED,NULL);
            pump(30); assert(get_var_current_log_index()==i);
            char name[128]; assert(chillog_nav_entry_at(i,name,sizeof(name)));
            if(i) settle_saved(name);
        }
        assert(chart_manager_is_showing_live() && chart_manager_get_point_count()==500);
        char text[160]; chillog_format_view_period(text,sizeof(text));
        assert(strstr(text,"2026-10-28 12:00:00") && strstr(text,"Recording..."));
    } else if (!strcmp(argv[1], "no-ui-directory-scan")) {
        unsigned before=catalog_reads;
        start_session(); assert(catalog_reads==before);
        fake_now+=60; press_record(); execute_command(false);
        assert(catalog_reads==before);
    } else if (!strcmp(argv[1], "loading-header")) {
        start_session(); select_entry("old.csv");
        char text[160]; chillog_format_view_period(text,sizeof(text));
        assert(strstr(text,"Loading recording"));
        settle_saved("old.csv"); chillog_format_view_period(text,sizeof(text));
        assert(strstr(text,"2026-10-27 09:00:00") && !strstr(text,"Loading"));
    } else if (!strcmp(argv[1], "storage-refresh-after-delete")) {
        /* WF16: deletions must publish actual SPIFFS usage at once (the
         * 10-minute timer is not the refresh path). The stub reports
         * 275/1875 KiB -> 14%; the -99 sentinel proves the refresh call. */
        set_var_sdcard_fullness_percentage(-99);
        select_entry("older0.csv"); settle_saved("older0.csv");
        char deleted[128];
        assert(chillog_delete_selected_log(deleted, sizeof(deleted)));
        assert(!strcmp(deleted, "older0.csv"));
        assert(find_entry("older0.csv") < 0);
        assert(get_var_sdcard_fullness_percentage() == 14);
        set_var_sdcard_fullness_percentage(-99);
        int ndel = 0, nfail = 0;
        assert(chillog_delete_all_logs(&ndel, &nfail));
        assert(ndel >= 1 && nfail == 0);
        assert(get_var_sdcard_fullness_percentage() == 14);
        /* Restore old.csv byte-identical for the hash guard below. */
        FILE *rw = fopen(TEST_DIR "/old.csv", "w"); assert(rw);
        fputs("# chillog.start=2026-10-27 09:00:00\n"
              "timestamp,temp,humidity,temp_alert,humid_alert\n"
              "2026-10-27 09:00:01,20,40,,\n"
              "# chillog.end=2026-10-27 09:05:00\n", rw);
        fclose(rw);
    } else if (!strcmp(argv[1], "axis-live-saved-consistent")) {
        /* WF16: one range policy for live and saved views. Enabled live
         * limits participate even though clear() zeroes the saved store;
         * the same points give the same range, so Stop causes no jump. */
        set_var_temp_threshold_enabled(true);
        set_var_temp_upper_threshold(28.0f);
        set_var_temp_lower_threshold(20.0f);
        set_var_humidity_threshold_enabled(false);
        start_session(); /* 5 samples at 22.00 */
        assert(chart_manager_is_showing_live());
        assert(chart_manager_update_chart(objects.chart_temp_humidity) == ESP_OK);
        int32_t lmin = 0, lmax = 0;
        assert(chart_manager_temp_axis_d10(&lmin, &lmax));
        assert(lmin <= 190 && lmax >= 290); /* limits 20..28 + padding */
        fake_now += 60; press_record(); execute_command(false);
        assert(!get_var_logging_active());
        char got[128]; assert(chillog_nav_entry_at(get_var_current_log_index(), got, sizeof(got)));
        settle_saved(got);
        assert(chart_manager_update_chart(objects.chart_temp_humidity) == ESP_OK);
        int32_t smin = 0, smax = 0;
        assert(chart_manager_temp_axis_d10(&smin, &smax));
        assert(smin == lmin && smax == lmax);
    } else if (!strcmp(argv[1], "sd-scoped-delete")) {
        /* WF18: qualified SD identities list, resolve and delete inside the
         * Chillog dir only. The bare twin on internal flash is a distinct
         * identity (no collision, no retarget); unrelated card files and
         * the internal store survive single deletes; delete-all covers both
         * Chillog dirs and nothing else. */
        chillog_host_storage_config(TEST_DIR, 1,
                                    32ULL * 1024u * 1024u * 1024u,
                                    29ULL * 1024u * 1024u * 1024u);
        mkdir(TEST_DIR "/sd", 0700);
        FILE *s1 = fopen(TEST_DIR "/sd/s1.csv", "w"); assert(s1);
        fputs("timestamp,temp,humidity,temp_alert,humid_alert\n2026-10-26 15:00:00,20,40,,\n", s1);
        fclose(s1);
        FILE *sd = fopen(TEST_DIR "/sd/dup.csv", "w"); assert(sd);
        fputs("timestamp,temp,humidity,temp_alert,humid_alert\n2026-10-26 15:00:00,20,40,,\n", sd);
        fclose(sd);
        FILE *keep = fopen(TEST_DIR "/sd/keep.txt", "w"); assert(keep);
        fputs("unrelated card file", keep);
        fclose(keep);
        FILE *twin = fopen(TEST_DIR "/dup.csv", "w"); assert(twin);
        fputs("timestamp,temp,humidity,temp_alert,humid_alert\n2026-10-26 15:00:00,21,41,,\n", twin);
        fclose(twin);
        update_log_files_list();
        assert(find_entry("sd:s1.csv") >= 0);
        assert(find_entry("sd:dup.csv") >= 0);
        assert(find_entry("dup.csv") >= 0);
        assert(find_entry("s1.csv") < 0);
        set_var_sdcard_fullness_percentage(41);
        format_busy_fixture=true;update_storage_fullness();
        assert(get_var_sdcard_fullness_percentage()==41);
        format_busy_fixture=false;update_storage_fullness();
        assert(get_var_sdcard_fullness_percentage()==9);
        /* Format completion is a cached UI commit, not a directory scan.
         * Here media is mocked: filtering must NOT delete the source files. */
        select_entry("sd:s1.csv");
        assert(chillog_nav_finish_format(0));
        assert(find_entry("sd:s1.csv") < 0 && find_entry("sd:dup.csv") < 0);
        assert(find_entry("dup.csv") >= 0);
        assert(get_var_sdcard_fullness_percentage() == 0);
        FILE *unchanged = fopen(TEST_DIR "/sd/s1.csv", "r");assert(unchanged);fclose(unchanged);
        update_log_files_list(); /* restore catalog for existing delete cases */
        /* Single delete via the production UI path removes only the SD copy. */
        select_entry("sd:s1.csv");
        char deleted[128];
        assert(chillog_delete_selected_log(deleted, sizeof(deleted)));
        assert(!strcmp(deleted, "sd:s1.csv"));
        assert(find_entry("sd:s1.csv") < 0);
        assert(find_entry("dup.csv") >= 0);
        FILE *still = fopen(TEST_DIR "/dup.csv", "r"); assert(still); fclose(still);
        still = fopen(TEST_DIR "/sd/keep.txt", "r"); assert(still); fclose(still);
        /* Delete-all clears both Chillog dirs; keep.txt and blocker survive. */
        int ndel = 0, nfail = -99;
        assert(chillog_delete_all_logs(&ndel, &nfail));
        assert(nfail == 0);
        still = fopen(TEST_DIR "/sd/keep.txt", "r"); assert(still); fclose(still);
        still = fopen(TEST_DIR "/blocker", "r"); assert(still); fclose(still);
        /* Fullness follows the preferred store (SD here): 3/32 GiB -> 9%. */
        assert(get_var_sdcard_fullness_percentage() == 9);
        /* This case runs last: remove the fixture SD tree and restore the
         * shared recordings byte-identical for the hash guard below. */
        assert(remove(TEST_DIR "/sd/keep.txt") == 0);
        assert(rmdir(TEST_DIR "/sd") == 0);
        FILE *rw = fopen(TEST_DIR "/old.csv", "w"); assert(rw);
        fputs("# chillog.start=2026-10-27 09:00:00\n"
              "timestamp,temp,humidity,temp_alert,humid_alert\n"
              "2026-10-27 09:00:01,20,40,,\n"
              "# chillog.end=2026-10-27 09:05:00\n", rw);
        fclose(rw);
        for (int j = 0; j < 2; ++j) {
            char path[256]; snprintf(path, sizeof(path), "%s/older%d.csv", TEST_DIR, j);
            FILE *f = fopen(path, "w"); assert(f);
            fputs("# chillog.start=2026-10-26 09:00:00\n"
                  "timestamp,temp,humidity,temp_alert,humid_alert\n"
                  "2026-10-26 09:00:01,19,45,,\n"
                  "# chillog.end=2026-10-26 09:05:00\n", f);
            fclose(f);
        }
        chillog_host_storage_config(NULL, 0, 0, 0);
    } else if (!strcmp(argv[1], "format-drain-delete")) {
        /* WF27 F2: SD deletion/dir lifetimes hold the format-reader lease.
         * A BUSY transition racing admission loses the lease: single and
         * bulk deletes refuse with the target files surviving and no lease
         * leaked. Off-busy, the same paths admit, delete exactly the
         * resolved store copy, and release on every path. */
        chillog_host_storage_config(TEST_DIR, 1,
                                    32ULL * 1024u * 1024u * 1024u,
                                    29ULL * 1024u * 1024u * 1024u);
        assert(test_format_readers == 0);
        mkdir(TEST_DIR "/sd", 0700);
        FILE *sv = fopen(TEST_DIR "/sd/v.csv", "w"); assert(sv);
        fputs("timestamp,temp,humidity,temp_alert,humid_alert\n2026-10-26 15:00:00,20,40,,\n", sv);
        fclose(sv);
        FILE *iv = fopen(TEST_DIR "/v.csv", "w"); assert(iv);
        fputs("timestamp,temp,humidity,temp_alert,humid_alert\n2026-10-26 15:00:00,21,41,,\n", iv);
        fclose(iv);
        update_log_files_list();
        assert(find_entry("sd:v.csv") >= 0 && find_entry("v.csv") >= 0);
        select_entry("sd:v.csv");
        format_busy_fixture = true;
        char drained[128]; memset(drained, 0, sizeof(drained));
        assert(!chillog_delete_selected_log(drained, sizeof(drained)));
        assert(drained[0] == '\0');
        assert(access(TEST_DIR "/sd/v.csv", R_OK) == 0);
        int ddel = -1, dfail = -99;
        assert(!chillog_delete_all_logs(&ddel, &dfail));
        assert(access(TEST_DIR "/sd/v.csv", R_OK) == 0);
        assert(access(TEST_DIR "/v.csv", R_OK) == 0);
        assert(test_format_readers == 0);
        /* The legacy Flow bulk helper refuses the same way (no SD work). */
        action_delete_all_logs(NULL);
        assert(access(TEST_DIR "/sd/v.csv", R_OK) == 0);
        assert(access(TEST_DIR "/v.csv", R_OK) == 0);
        assert(test_format_readers == 0);
        format_busy_fixture = false;
        /* The refused Flow path rescanned without the SD side; rebuild the
         * catalog and reselect before the admitted dispatch. */
        update_log_files_list();
        select_entry("sd:v.csv");
        assert(chillog_delete_selected_log(drained, sizeof(drained)));
        assert(!strcmp(drained, "sd:v.csv"));
        assert(access(TEST_DIR "/sd/v.csv", R_OK) != 0);
        assert(access(TEST_DIR "/v.csv", R_OK) == 0);
        assert(test_format_readers == 0);
        assert(chillog_delete_all_logs(&ddel, &dfail));
        assert(dfail == 0);
        assert(access(TEST_DIR "/v.csv", R_OK) != 0);
        assert(test_format_readers == 0);
        assert(rmdir(TEST_DIR "/sd") == 0);
        /* Restore the shared recordings byte-identical for the hash guard
         * (delete-all above honestly removed every fixture CSV). */
        FILE *rw = fopen(TEST_DIR "/old.csv", "w"); assert(rw);
        fputs("# chillog.start=2026-10-27 09:00:00\n"
              "timestamp,temp,humidity,temp_alert,humid_alert\n"
              "2026-10-27 09:00:01,20,40,,\n"
              "# chillog.end=2026-10-27 09:05:00\n", rw);
        fclose(rw);
        for (int j = 0; j < 2; ++j) {
            char path[256]; snprintf(path, sizeof(path), "%s/older%d.csv", TEST_DIR, j);
            FILE *f = fopen(path, "w"); assert(f);
            fputs("# chillog.start=2026-10-26 09:00:00\n"
                  "timestamp,temp,humidity,temp_alert,humid_alert\n"
                  "2026-10-26 09:00:01,19,45,,\n"
                  "# chillog.end=2026-10-26 09:05:00\n", f);
            fclose(f);
        }
        chillog_host_storage_config(NULL, 0, 0, 0);
    } else if (!strcmp(argv[1], "limits-lock")) {
        /* WF28: all six recording-limit settings are read-only while a
         * session owns them (recording active) or a Start/Stop command is
         * pending. Enforcement lives in the production vars setters, so
         * every editing path (TFT editors, checkboxes, flows) is covered
         * without trusting any widget. After Stop completes, edits apply
         * to the next recording (its header carries the new values);
         * blocked edits are never queued. Failed Start recovers cleanly. */
        set_var_temp_threshold_enabled(true);
        set_var_temp_upper_threshold(28.0f);
        set_var_temp_lower_threshold(20.0f);
        set_var_humidity_threshold_enabled(true);
        set_var_humidity_upper_threshold(70.0f);
        set_var_humidity_lower_threshold(30.0f);
        assert(!chillog_limits_locked());
        assert(get_var_temp_threshold_enabled() &&
               get_var_temp_upper_threshold() == 28.0f &&
               get_var_temp_lower_threshold() == 20.0f &&
               get_var_humidity_threshold_enabled() &&
               get_var_humidity_upper_threshold() == 70.0f &&
               get_var_humidity_lower_threshold() == 30.0f);
        /* Start tap -> pending: the tap snapshot is immutable in the
         * queue and the lock engages before the background open. */
        press_record();
        assert(recorder_has_pending() && chillog_limits_locked());
        set_var_temp_threshold_enabled(false);
        set_var_temp_upper_threshold(99.0f);
        set_var_temp_lower_threshold(-99.0f);
        set_var_humidity_threshold_enabled(false);
        set_var_humidity_upper_threshold(99.0f);
        set_var_humidity_lower_threshold(-99.0f);
        assert(get_var_temp_threshold_enabled() &&
               get_var_temp_upper_threshold() == 28.0f &&
               get_var_temp_lower_threshold() == 20.0f &&
               get_var_humidity_threshold_enabled() &&
               get_var_humidity_upper_threshold() == 70.0f &&
               get_var_humidity_lower_threshold() == 30.0f);
        /* Background open succeeds -> recording active: still refused. */
        execute_command(false);
        assert(get_var_logging_active() && chillog_limits_locked());
        set_var_temp_upper_threshold(99.0f);
        set_var_humidity_threshold_enabled(false);
        assert(get_var_temp_upper_threshold() == 28.0f &&
               get_var_humidity_threshold_enabled());
        /* The open session header carries the tap-time values. */
        {
            char head[256]; FILE *tf = fopen(temp_path, "r"); assert(tf);
            assert(fread(head, 1, sizeof(head) - 1, tf) > 0); fclose(tf);
            head[sizeof(head) - 1] = '\0';
            assert(strstr(head, "temp_upper=28,temp_lower=20") &&
                   strstr(head, "humid_upper=70,humid_lower=30"));
        }
        /* Stop tap -> pending Stop: never unlocked during Stop. */
        fake_now += 60; press_record();
        assert(recorder_has_pending() && chillog_limits_locked());
        set_var_temp_upper_threshold(99.0f);
        set_var_humidity_lower_threshold(-99.0f);
        assert(get_var_temp_upper_threshold() == 28.0f &&
               get_var_humidity_lower_threshold() == 30.0f);
        /* Stop completes -> unlocked; edits accepted for the next session. */
        execute_command(false);
        assert(!get_var_logging_active() && !chillog_limits_locked());
        set_var_temp_upper_threshold(29.0f);
        set_var_temp_lower_threshold(21.0f);
        set_var_humidity_upper_threshold(71.0f);
        set_var_humidity_lower_threshold(31.0f);
        assert(get_var_temp_upper_threshold() == 29.0f &&
               get_var_temp_lower_threshold() == 21.0f &&
               get_var_humidity_upper_threshold() == 71.0f &&
               get_var_humidity_lower_threshold() == 31.0f);
        /* The next session header carries the new values. */
        fake_now += 61; press_record(); execute_command(false);
        assert(get_var_logging_active());
        {
            char head[256]; FILE *tf = fopen(temp_path, "r"); assert(tf);
            assert(fread(head, 1, sizeof(head) - 1, tf) > 0); fclose(tf);
            head[sizeof(head) - 1] = '\0';
            assert(strstr(head, "temp_upper=29,temp_lower=21") &&
                   strstr(head, "humid_upper=71,humid_lower=31"));
            assert(!strstr(head, "temp_upper=28") &&
                   !strstr(head, "humid_upper=70"));
        }
        fake_now += 60; press_record(); execute_command(false);
        assert(!get_var_logging_active() && !chillog_limits_locked());
        /* Failed Start recovers: no session exists, edits accepted again. */
        press_record(); execute_command(true);
        assert(!get_var_logging_active() && !recorder_has_pending() &&
               !chillog_limits_locked());
        set_var_temp_upper_threshold(28.0f);
        assert(get_var_temp_upper_threshold() == 28.0f);
    } else {
        assert(!"unknown scenario");
    }
    if (active_file) fclose(active_file);
    assert(hash_old()==closed_hash);
    printf("PASS: integrated device state %s\n", argv[1]);
    return 0;
}
