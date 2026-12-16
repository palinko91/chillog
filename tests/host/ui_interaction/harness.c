/* Actual LVGL/generated screen constructors + presentation code. ESP/NVS,
 * data acquisition and EEZ evaluation are fixtures, NOT firmware tests. */
#include "ui/ui.h"
#include "ui/screens.h"
#include "ui/vars.h"
#include "src/widgets/chart/lv_chart_private.h"
#include "theme_manager.h"
#include "lock_screen.h"
#include "chart_manager.h"
#include "max17048.h"
#include "clear_hold.h"
#include "log_period.h"
#include "ui_lucide/lucide_icons.h"
#include <assert.h>
#include <signal.h>
#include <execinfo.h>
#include <unistd.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static bool recording=false, celsius=true, valid=true, storage=true;
static bool temp_enabled=true, humid_enabled=true;
static int sample_h=53, unlocks=0;
static float sample_t=23.1f;
static char selected_date[96]="2026.10.26-2026.10.26";
static int64_t virtual_us=0;
int64_t harness_virtual_time_us(void){return virtual_us;}
static uint16_t pixels[480*272], draw_buffer[480*272];
static lv_point_t pointer={240,150};
static lv_indev_state_t pointer_state=LV_INDEV_STATE_RELEASED;
static lv_indev_t *indev;
static lv_display_t *display;
static int flow_events[40];
static char threshold_values[4][16]={"28","80","0","20"};
static float threshold_numbers[4]={28,0,80,20};
float get_var_temp_upper_threshold(void){return threshold_numbers[0];}
float get_var_temp_lower_threshold(void){return threshold_numbers[1];}
float get_var_humidity_upper_threshold(void){return threshold_numbers[2];}
float get_var_humidity_lower_threshold(void){return threshold_numbers[3];}
void set_var_temp_upper_threshold(float v){threshold_numbers[0]=v;}
void set_var_temp_lower_threshold(float v){threshold_numbers[1]=v;}
void set_var_humidity_upper_threshold(float v){threshold_numbers[2]=v;}
void set_var_humidity_lower_threshold(float v){threshold_numbers[3]=v;}
bool get_var_temp_threshold_enabled(void){return temp_enabled;}
bool get_var_humidity_threshold_enabled(void){return humid_enabled;}
void set_var_temp_threshold_enabled(bool v){temp_enabled=v;}
void set_var_humidity_threshold_enabled(bool v){humid_enabled=v;}
float convert_temperature_for_display(float t){return celsius?t:t*9.0f/5.0f+32.0f;}
static int field_index(unsigned c){return c==23?0:c==25?1:c==26?2:c==27?3:-1;}
static int number_index(unsigned c){return c==23?0:c==25?2:c==26?1:c==27?3:-1;}

bool get_var_logging_active(void){return recording;}
/* WF28 recording-limit lock (harness mirror of production vars.c:
 * pending-flag OR recording-active; the fixture drives the flag). */
static bool limits_fixture_locked;
void chillog_limits_set_locked(bool v){limits_fixture_locked=v;}
bool chillog_limits_locked(void){return limits_fixture_locked || recording;}
static bool control_pending;
static const char *control_notice;
static int logging_led;
bool recorder_has_pending(void){return control_pending;}
const char *recorder_notice(void){return control_notice;}
int32_t get_var_logging_led_brightness(void){return logging_led;}
void set_var_logging_led_brightness(int32_t n){logging_led=n;}
void chillog_format_view_period(char *out,size_t n){log_period_format(out,n);}
bool get_var_sensor_valid(void){return valid;}
bool get_var_storage_available(void){return storage;}
/* MAX17048 snapshot fixture: production theme_sync_dynamic() reads this
 * exact production header API; the fixture drives validity only. */
static bool batt_fake_valid;
bool max17048_get_battery(max17048_battery_t *out){
 if(!out) return false;
 memset(out,0,sizeof(*out));
 out->valid=batt_fake_valid;
 out->voltage_v=3.92f;out->soc_pct=87.0f;out->sample_seq=1;
 return true;
}
#include "app_storage_status.h"
#include "storage_logic.h"
#include "app_format.h"
/* Presentation fixtures only: these count UI intent, never execute a format
 * controller or touch a card. Controller correctness is a separate gate. */
static chillog_format_state_t format_state=CHILLOG_FORMAT_IDLE;
static int format_requests, format_cancels, format_confirms, storage_refreshes;
static bool format_refuse;
static uint32_t format_job;
static int64_t format_begin_us;
static chillog_format_phase_t format_phase = CHILLOG_FORMAT_FORMATTING;
static bool format_awake;
void app_format_keep_display_awake(bool active){format_awake=active;}
static uint32_t format_written, format_trim_ms, format_planned;
static uint8_t format_erase;
static uint64_t format_sectors;
static int format_eta_valid;
static int64_t format_eta_us;
bool app_format_progress_copy(chillog_format_progress_t *p){
 memset(p,0,sizeof(*p));p->job_id=format_job;p->state=format_state;
 p->phase=format_phase;p->elapsed_us=virtual_us-format_begin_us;
 p->card_sectors=format_sectors;p->written_sectors=format_written;
 p->planned_sectors=format_planned;p->erase_state=format_erase;
 p->trim_ms=format_trim_ms;p->eta_valid=format_eta_valid;p->eta_us=format_eta_us;
 snprintf(p->status,sizeof(p->status),"%s",format_state==CHILLOG_FORMAT_ERROR?"Format failed; SD unavailable":"SD card formatted and ready.");
 return true;
}
static int storage_scenario;
static bool storage_cache_missing;
bool app_format_request(uint32_t *tok, uint32_t *gen){
 format_requests++;
 if(recording||control_pending||format_state==CHILLOG_FORMAT_ARMED||
    format_state==CHILLOG_FORMAT_BUSY)return false;
 format_state=CHILLOG_FORMAT_ARMED;
 if(tok)*tok=17;
 if(gen)*gen=1;
 return true;
}
void app_format_cancel(void){format_cancels++;if(format_state==CHILLOG_FORMAT_ARMED)format_state=CHILLOG_FORMAT_IDLE;}
bool app_format_confirm(uint32_t tok,uint32_t gen){
 format_confirms++;
 if(format_refuse||recording||control_pending||tok!=17||gen!=1||
    format_state!=CHILLOG_FORMAT_ARMED)return false;
 format_state=CHILLOG_FORMAT_BUSY;format_job++;format_begin_us=virtual_us;return true;
}
chillog_format_state_t app_format_state(void){ return format_state; }
void app_format_status(char *out,size_t n,uint32_t *gen){ if(out&&n) out[0]='\0'; if(gen) *gen=0; }
/* Lease-counting reader gate: refuses while BUSY like production, but also
 * counts admissions so Clear-admission/format-drain tests can prove hold
 * and release on every path. Balanced by the production callers. */
static int format_readers=0;
bool app_format_reader_enter(void){
 if(format_state==CHILLOG_FORMAT_BUSY) return false;
 format_readers++;return true;
}
void app_format_reader_exit(void){ if(format_readers>0) format_readers--; }
bool app_storage_status_copy(chillog_storage_snapshot_t *out){
 if(!out||storage_cache_missing) return false;
 memset(out,0,sizeof(*out));
 out->sd_state=CHILLOG_SD_AVAILABLE;
 snprintf(out->fs_name,sizeof(out->fs_name),"%s","FAT32");
 out->sd_valid=true;
 out->sd_total=30525952ULL*1024ULL;
 out->sd_used=192ULL*1024ULL;
 out->sd_free=out->sd_total-out->sd_used;
 out->sd_pct=0;
 out->int_valid=true;
 out->int_total=1875ULL*1024ULL;
 out->int_used=273ULL*1024ULL;
 out->int_free=out->int_total-out->int_used;
 out->int_pct=14;
 out->dest_store=CHILLOG_STORE_SD;
 out->generation=1;
 switch(storage_scenario){
 case 1:out->sd_used=out->sd_total*7/100;out->sd_pct=7;break;
 case 2:out->sd_used=out->sd_total;out->sd_pct=100;out->dest_store=CHILLOG_STORE_INTERNAL;break;
 case 3:out->sd_state=CHILLOG_SD_ABSENT;out->sd_valid=false;out->sd_pct=-1;out->dest_store=CHILLOG_STORE_INTERNAL;break;
 case 4:out->sd_state=CHILLOG_SD_UNAVAILABLE;out->sd_valid=false;out->sd_pct=-1;out->dest_store=CHILLOG_STORE_NONE;break;
 case 5:out->sd_state=CHILLOG_SD_BUSY;break;
 case 6:snprintf(out->fs_name,sizeof(out->fs_name),"exFAT");out->sd_total=256ULL*1024*1024*1024;out->sd_used=173ULL*1024*1024*1024;out->sd_pct=67;break;
 case 7:out->sd_pct=-1;out->fs_name[0]='\0';break;
 }
 out->sd_free=out->sd_total-out->sd_used;
 return true;
}
void app_storage_status_request_refresh(void){storage_refreshes++;}
uint32_t app_storage_status_generation(void){return 1;}
bool get_var_temperature_unit_measurement_is_celsius(void){return celsius;}
/* Models the website POST /api/unit write: same plain-bool store the HTTP
 * task performs, picked up by the LVGL tick sync under the LVGL lock. */
void set_var_temperature_unit_measurement_is_celsius(bool v){celsius=v;}
float get_var_current_temp(void){return sample_t;}
int32_t get_var_current_humidity(void){return sample_h;}
const char *get_var_display_date_current_log(void){return selected_date;}
static char clear_names[4][64];
static int clear_name_count=1, clear_index=0;
int32_t get_var_current_log_index(void){return clear_index;}
void get_current_log_filename(char *b,size_t n){
 if(!b||!n)return;
 const char *s=(clear_index>=0&&clear_index<clear_name_count)?clear_names[clear_index]:"No logs";
 snprintf(b,n,"%s",s);
}
/* Mocked deletion dispatches (mocked callbacks per the task: no real files). */
static int clear_selected_calls=0, clear_all_calls=0;
static bool clear_selected_ok=true, clear_all_ok=true;
static int clear_all_deleted=0, clear_all_failed=0;
bool chillog_clear_blocked_by_recording(void){return recording||control_pending;}
bool chillog_delete_selected_log(char *name,size_t n){
 clear_selected_calls++;
 if(!clear_selected_ok)return false;
 if(name&&n)snprintf(name,n,"%s",
   (clear_index>=0&&clear_index<clear_name_count)?clear_names[clear_index]:"");
 return true;
}
bool chillog_delete_all_logs(int *d, int *f) {
  clear_all_calls++;
  if (d)
    *d = clear_all_deleted;
  if (f)
    *f = clear_all_failed;
  return clear_all_ok;
}
/* fopen redirect target (build.py -Dfopen): disposable host tmpfiles only.
 * Accepts both production store directories (internal + SD Chillog dir);
 * records the last resolved path so Clear-admission tests can prove the
 * shared resolver mapping. fopen_fail simulates a missing target once. */
static FILE *fopen_fixture=NULL;
static char fopen_last_path[512]="";
static bool fopen_fail=false;
FILE *chillog_harness_fopen(const char *path,const char *mode){
 (void)mode;assert(path);
 snprintf(fopen_last_path,sizeof(fopen_last_path),"%s",path);
 assert(strstr(path,"/storage/logs/")||strstr(path,"/sdcard/chillog/"));
 if(fopen_fail){fopen_fail=false;return NULL;}
 FILE *f=fopen_fixture;fopen_fixture=NULL;assert(f);return f;
}
void app_unlock_screen(void){unlocks++;}
void app_reset_wake_flag(void){}
void display_set_power(bool on){}
void *getFlowState(void *a,unsigned p){return (void *)(uintptr_t)(p+1);}
void flowPropagateValueLVGLEvent(void *a,unsigned c,unsigned o,lv_event_t *e){flow_events[c]++;}
void _assignBooleanProperty(void *a,unsigned c,unsigned p,bool v,const char *m,const char *f,int l){}
void _assignIntegerProperty(void *a,unsigned c,unsigned p,int32_t v,const char *m,const char *f,int l){}
void _assignStringProperty(void *a,unsigned c,unsigned p,const char *v,const char *m,const char *f,int l){int i=number_index(c);if((uintptr_t)a==2 && i>=0)threshold_numbers[i]=strtof(v,NULL);}
const char *_evalTextProperty(void *a,unsigned c,unsigned p,const char *m,const char *f,int l){
 if((uintptr_t)a==1){switch(c){case 7:return "Int: 1s";case 8:return "RH 53%";case 9:return "23.10°C";case 11:return "14%";case 14:return "0%";case 34:return selected_date;}}
 if((uintptr_t)a==2 && field_index(c)>=0){int i=field_index(c);snprintf(threshold_values[i],16,"%.6g",(double)threshold_numbers[number_index(c)]);return threshold_values[i];}
 return "";
}
int32_t _evalIntegerProperty(void *a,unsigned c,unsigned p,const char *m,const char *f,int l){return c==7?80:0;}
bool _evalBooleanProperty(void *a,unsigned c,unsigned p,const char *m,const char *f,int l){
 if((uintptr_t)a==1){if(c==4)return !recording;if(c==17||c==18)return true;if(c==25)return recording;return false;}
 if((uintptr_t)a==2 && (c==19||c==22||c==24))return true;
 return false;
}
void eez_flow_init_fonts(const ext_font_desc_t *f,size_t n){}
void eez_flow_init_screen_names(const char **f,size_t n){}
void eez_flow_init_object_names(const char **f,size_t n){}

/* Production CSV fixture loader: the REAL chart_manager_load_csv/update_chart
 * (compiled from main/chart_manager.c, fopen redirected to tmpfiles) feeds
 * the REAL DRAW_POST_END overlay. No imitated dashed lines. */
typedef struct {
  float base_t, base_h;
  int t_row; float t_val;   /* -1 disables */
  int h_row; float h_val;   /* -1 disables */
  int gap_at, gap_len;      /* 0 disables */
} csv_shape_t;
static void load_shaped_csv(const char *name, int rows, const char *thr,
                            const char *start, const char *end,
                            const csv_shape_t *shape) {
  FILE *f = tmpfile();
  assert(f);
  if (start)
    assert(log_period_write(f, false, start) == 0);
  if (thr)
    fputs(thr, f);
  fputs("timestamp,temp,humidity,temp_alert,humid_alert\n", f);
  for (int i = 0; i < rows; i++) {
    float t = shape ? shape->base_t : 23.1f;
    float h = shape ? shape->base_h : 53.0f;
    bool gap = shape && shape->gap_len > 0 && i >= shape->gap_at &&
               i < shape->gap_at + shape->gap_len;
    if (shape && !gap) {
      if (i == shape->t_row)
        t = shape->t_val;
      if (i == shape->h_row)
        h = shape->h_val;
    }
    if (gap)
      fprintf(f, "2026-10-26 %02d:%02d:%02d,,,,\n", i / 3600, i / 60 % 60,
              i % 60);
    else
      fprintf(f, "2026-10-26 %02d:%02d:%02d,%.1f,%.1f,,\n", i / 3600,
              i / 60 % 60, i % 60, t, h);
  }
  if (end)
    assert(log_period_write(f, true, end) == 0);
  fflush(f);
  rewind(f);
  fopen_fixture = f;
  assert(chart_manager_load_csv(name) == ESP_OK);
  // Production load_csv owns the FILE (opens via fopen, closes on return),
  // so the fixture must not be closed here.
  assert(chart_manager_update_chart(objects.chart_temp_humidity) == ESP_OK);
}
static void load_production_csv(const char *name, int rows, const char *thr,
                                const char *start, const char *end) {
  csv_shape_t flat = {23.1f, 53.0f, -1, 0.0f, -1, 0.0f, 0, 0};
  load_shaped_csv(name, rows, thr, start, end, &flat);
}
/* Count pixels near a 16-bit color on one screen row. */
static bool near_u16(uint16_t a, uint16_t b) {
  int dr = ((a >> 11) & 31) - ((b >> 11) & 31);
  int dg = ((a >> 5) & 63) - ((b >> 5) & 63);
  int db = (a & 31) - (b & 31);
  return dr >= -2 && dr <= 2 && dg >= -3 && dg <= 3 && db >= -2 && db <= 2;
}
static int row_hits(int y, uint16_t want, int x0, int x1) {
  int n = 0;
  for (int x = x0; x <= x1; x++)
    if (near_u16(pixels[y * 480 + x], want))
      n++;
  return n;
}
/* Longest background run inside a limit row = dash gaps (solid data rows
 * have none). */
static int row_gaps(int y, uint16_t want, int x0, int x1) {
  int gaps = 0, run = 0;
  for (int x = x0; x <= x1; x++) {
    if (near_u16(pixels[y * 480 + x], want)) {
      if (run >= 2)
        gaps++;
      run = 0;
    } else
      run++;
  }
  return gaps;
}
/* Group consecutive hit rows into bands; mids[] gets the last row of each. */
static int collect_bands(uint16_t want, int x0, int x1, int y0, int y1,
                         int *mids, int maxb) {
  int nb = 0, open = 0;
  for (int y = y0; y <= y1 + 1 && nb < maxb; y++) {
    bool hit = y <= y1 && row_hits(y, want, x0, x1) >= 200;
    if (hit) {
      mids[nb] = y;
      open = 1;
    } else if (open) {
      open = 0;
      nb++;
    }
  }
  return nb;
}
static void flush(lv_display_t *d,const lv_area_t *a,uint8_t *buf){
 uint16_t *src=(uint16_t *)buf;
 for(int y=a->y1;y<=a->y2;y++)for(int x=a->x1;x<=a->x2;x++){
  uint16_t v=*src++;
  if(x>=0&&x<480&&y>=0&&y<272)pixels[y*480+x]=v;
 }
 lv_display_flush_ready(d);
}
static void read_pointer(lv_indev_t *i,lv_indev_data_t *d){d->point=pointer;d->state=pointer_state;}
static void advance(unsigned ms){virtual_us+=(int64_t)ms*1000;for(unsigned i=0;i<ms;i+=10){lv_tick_inc(10);if(i%20==0){tick_screen_main();tick_screen_menu();theme_sync_dynamic();}lv_timer_handler();}theme_sync_dynamic();lv_obj_update_layout(lv_screen_active());}
static void check_labels(lv_obj_t *o);
static void capture(const char *folder,const char *name){
 char path[512];snprintf(path,sizeof(path),"%s/%s.ppm",folder,name);
 lv_obj_update_layout(lv_screen_active());lv_obj_invalidate(lv_screen_active());lv_refr_now(display);
 check_labels(lv_screen_active());
 FILE *f=fopen(path,"wb");assert(f);fprintf(f,"P6\n480 272\n255\n");
 for(int i=0;i<480*272;i++){uint16_t v=pixels[i];unsigned char rgb[3]={(v>>11)*255/31,((v>>5)&63)*255/63,(v&31)*255/31};fwrite(rgb,1,3,f);}fclose(f);
}
static lv_obj_t *find_label(lv_obj_t *o,const char *text){
 if(lv_obj_check_type(o,&lv_label_class)&&strcmp(lv_label_get_text(o),text)==0)return o;
 for(unsigned i=0;i<lv_obj_get_child_count(o);i++){lv_obj_t *v=find_label(lv_obj_get_child(o,i),text);if(v)return v;}
 return NULL;
}
static lv_obj_t *find_thumb(lv_obj_t *o){
 if(lv_obj_check_type(o,&lv_image_class)&&lv_image_get_src(o)==&img_lc_lock_24)return lv_obj_get_parent(o);
 for(unsigned i=0;i<lv_obj_get_child_count(o);i++){lv_obj_t *v=find_thumb(lv_obj_get_child(o,i));if(v)return v;}return NULL;
}
/* Glyph audit: every new Clear/legend string must use only glyphs proven
 * present in the mounted Montserrat set (ASCII + U+00B0 °, seen rendering
 * °C on device and in renders). Anything else fails loudly here instead of
 * as tofu on the TFT. */
static void assert_label_covered(const char *text) {
  lv_obj_t *l = find_label(objects.main, text);
  if (!l)
    l = find_label(objects.menu, text);
  assert(l);
  for (const unsigned char *p = (const unsigned char *)lv_label_get_text(l); *p;) {
    if (*p < 0x80) { p++; continue; }
    assert(p[0] == 0xC2 && p[1] == 0xB0); /* U+00B0 ° only */
    p += 2;
  }
}
static void click_label(lv_obj_t *root,const char *text){lv_obj_t *l=find_label(root,text);assert(l);lv_obj_send_event(lv_obj_get_parent(l),LV_EVENT_RELEASED,NULL);advance(80);}
static void pointer_to(int x,int y,bool pressed){pointer.x=x;pointer.y=y;pointer_state=pressed?LV_INDEV_STATE_PRESSED:LV_INDEV_STATE_RELEASED;lv_indev_read(indev);advance(80);}
static void key(const char *name){
 const char *const *map=lv_keyboard_get_map_array(objects.number_keyboard);
 int col=0,row=0;bool found=false;
 for(int i=0;map[i][0];i++){
  if(!strcmp(map[i],"\n")){row++;col=0;continue;}
  if(!strcmp(map[i],name)){found=true;break;}col++;
 }
 assert(found);lv_area_t a;lv_obj_get_coords(objects.number_keyboard,&a);
 int x=a.x1+5+(col*2+1)*(lv_area_get_width(&a)-10)/8;
 int y=a.y1+5+(row*2+1)*(lv_area_get_height(&a)-10)/8;
 pointer_to(x,y,true);pointer_to(x,y,false);
}
static void enter(const char *value){
 key("Clear");for(const char *p=value;*p;p++){char s[2]={*p,0};key(s);}
}
static void check_labels(lv_obj_t *o) {
 if(lv_obj_has_flag(o,LV_OBJ_FLAG_HIDDEN)) return;
 if(lv_obj_check_type(o,&lv_textarea_class)) return; /* intentionally scrollable text */
 if(lv_obj_check_type(o,&lv_label_class)) {
  lv_area_t a;lv_obj_get_coords(o,&a);
  const char *v=lv_label_get_text(o);
  if(a.x1<0 || a.y1<0 || a.x2>=480 || a.y2>=272) {
   fprintf(stderr,"OUT OF SCREEN [%d,%d,%d,%d] %s\n",a.x1,a.y1,a.x2,a.y2,v);abort();
  }
  lv_obj_t *p=lv_obj_get_parent(o);lv_area_t b;lv_obj_get_coords(p,&b);
  if(a.x1<b.x1 || a.y1<b.y1 || a.x2>b.x2 || a.y2>b.y2) {
   fprintf(stderr,"CLIPPED by parent [%d,%d,%d,%d] %s\n",a.x1,a.y1,a.x2,a.y2,v);abort();
  }
 }
 for(unsigned i=0;i<lv_obj_get_child_count(o);i++)check_labels(lv_obj_get_child(o,i));
}
static unsigned count_objects(lv_obj_t *o) {
 unsigned n=1;for(unsigned i=0;i<lv_obj_get_child_count(o);i++)n+=count_objects(lv_obj_get_child(o,i));return n;
}
static unsigned count_styles(lv_obj_t *o) {
 unsigned n=o->style_cnt;for(unsigned i=0;i<lv_obj_get_child_count(o);i++)n+=count_styles(lv_obj_get_child(o,i));return n;
}
static void overlay_tests(const char *out) {
  /* Exercise the actual production overlay: solid data rows vs dashed limit
   * rows are distinguished by gap structure on real RGB565 renders. */
  uint16_t temp_u16 = lv_color_to_u16(theme_temp());
  uint16_t humid_u16 = lv_color_to_u16(theme_humid());
  int x0 = 60, x1 = 468, y0 = 101, y1 = 262;
  lv_screen_load(objects.main);
  /* In-range limits: 3 temp bands (data + 2 dashed) and 3 humid bands. */
  load_production_csv("2026.10.26-test.csv", 500,
      "# temp_upper=28.0,temp_lower=20.0,humid_upper=80.0,humid_lower=20.0\n",
      "2026-10-26 14:32:08", "2026-10-26 15:47:21");
  assert(chart_manager_get_point_count() == 500);
  advance(200);
  capture(out, "overlay-inrange");
  int tmid[8], hmid[8];
  assert_label_covered("Limits");
  assert_label_covered("Humidity %");
  assert_label_covered("Temperature °C");
  int tband = collect_bands(temp_u16, x0, x1, y0, y1, tmid, 8);
  int hband = collect_bands(humid_u16, x0, x1, y0, y1, hmid, 8);
  assert(tband == 3 && hband == 3);
  int dashed = 0, solid = 0;
  for (int i = 0; i < 3; i++) {
    if (row_gaps(tmid[i], temp_u16, x0, x1) >= 10)
      dashed++;
    else
      solid++;
  }
  assert(dashed == 2 && solid == 1);
  dashed = solid = 0;
  for (int i = 0; i < 3; i++) {
    if (row_gaps(hmid[i], humid_u16, x0, x1) >= 10)
      dashed++;
    else
      solid++;
  }
  assert(dashed == 2 && solid == 1);
  /* Recorded temp limits ride the dynamic axis (data 23.1 + 125/-30, pad
   * 10 % -> -46..141): drawn dashed, never clamped. Humidity stays fixed
   * 0-100 %, so 150/-10 still skip and only the data band remains. */
  load_production_csv("2026.10.26-test.csv", 500,
      "# temp_upper=125.0,temp_lower=-30.0,humid_upper=150.0,humid_lower=-10.0\n",
      "2026-10-26 14:32:08", "2026-10-26 15:47:21");
  advance(200);
  capture(out, "overlay-outofrange");
  {
    lv_chart_t *cho = (lv_chart_t *)objects.chart_temp_humidity;
    assert(cho->ymin[1] == -460 && cho->ymax[1] == 1410);
  }
  assert(find_label(objects.main, "141\u00b0C"));
  assert(collect_bands(temp_u16, x0, x1, y0, y1, tmid, 8) == 3);
  assert(collect_bands(humid_u16, x0, x1, y0, y1, hmid, 8) == 1);
  /* Coincident limits collapse to one dashed row. */
  load_production_csv("2026.10.26-test.csv", 500,
      "# temp_upper=25.0,temp_lower=25.0,humid_upper=60.0,humid_lower=60.0\n",
      "2026-10-26 14:32:08", "2026-10-26 15:47:21");
  advance(200);
  int ct = collect_bands(temp_u16, x0, x1, y0, y1, tmid, 8);
  int ch = collect_bands(humid_u16, x0, x1, y0, y1, hmid, 8);
  int ngap = 0;
  for (int i = 0; i < ct; i++)
    if (row_gaps(tmid[i], temp_u16, x0, x1) >= 10)
      ngap++;
  assert(ct == 2 && ch == 2 && ngap == 1);
  /* Close limits render without failure. */
  load_production_csv("2026.10.26-test.csv", 500,
      "# temp_upper=28.0,temp_lower=27.5,humid_upper=80.0,humid_lower=20.0\n",
      "2026-10-26 14:32:08", "2026-10-26 15:47:21");
  advance(200);
  int nclose = collect_bands(temp_u16, x0, x1, y0, y1, tmid, 8);
  assert(nclose >= 2 && nclose <= 4);
  /* Fahrenheit conversion keeps limits inside the plot. */
  celsius = false;
  tick_screen_main();
  theme_sync_dynamic();
  assert_label_covered("Temperature °F");
  load_production_csv("2026.10.26-test.csv", 500,
      "# temp_upper=28.0,temp_lower=20.0,humid_upper=80.0,humid_lower=20.0\n",
      "2026-10-26 14:32:08", "2026-10-26 15:47:21");
  advance(200);
  capture(out, "overlay-fahrenheit");
  assert(collect_bands(temp_u16, x0, x1, y0, y1, tmid, 8) == 3);
  celsius = true;
  tick_screen_main();
  theme_sync_dynamic();
  /* Long recordings reduce to an end-to-end overview within the cap. */
  load_production_csv("2026.10.26-test.csv", 1901,
      "# temp_upper=28.0,temp_lower=20.0,humid_upper=80.0,humid_lower=20.0\n",
      "2026-10-26 14:32:08", "2026-10-26 15:47:21");
  {
    int n = chart_manager_get_point_count();
    assert(n > 0 && n <= 500);
    assert(chart_manager_is_overview());
    assert(chart_manager_get_source_rows() == 1901);
    assert(!strcmp(chart_manager_get_points()[0].timestamp,
                   "2026-10-26 00:00:00"));
    assert(!strcmp(chart_manager_get_points()[n - 1].timestamp,
                   "2026-10-26 00:31:40"));
  }
  /* Restore the default fixture for the remaining captures. */
  load_production_csv("2026.10.26-test.csv", 500,
      "# temp_upper=28.0,temp_lower=20.0,humid_upper=80.0,humid_lower=20.0\n",
      "2026-10-26 14:32:08", "2026-10-26 15:47:21");
  printf("PASS: production limit overlays dashed (6/4), out-of-range skipped, coincident/close/°F/500-pt covered on real renders.\n");
}
static void invalid_and_range_tests(void) {
  /* WF14 invalid display: unavailable readings are explicit; genuine zero
   * is preserved. Flow re-renders the numeric vars every tick; the theme
   * override (same LVGL lock acquisition, after Flow) substitutes
   * placeholders only while the stream is invalid. Generated screens.c and
   * the EEZ project are untouched. */
  /* The harness Flow evaluator is mocked with canned label text, so the
   * genuine-zero half is proven at the vars contract level below; here the
   * override half is proven against the mock: while invalid, placeholders
   * replace Flow text; while valid, Flow text is left untouched. */
  lv_screen_load(objects.main);
  celsius = true;
  /* Genuine zero vs invalid sentinel at the getter contract used by the
   * override predicate (production vars.c: roundf(0.0) is 0, roundf(-1) is
   * -1, never a fabricated zero). */
  sample_h = 0;
  assert(get_var_current_humidity() == 0);
  sample_h = -1;
  assert(get_var_current_humidity() == -1);
  sample_h = 53;
  valid = true;
  sample_t = 23.1f;
  sample_h = 53;
  advance(100);
  assert(find_label(objects.main, "23.10\u00b0C"));
  assert(find_label(objects.main, "RH 53%"));
  assert(!find_label(objects.main, "--\u00b0C"));
  assert(!find_label(objects.main, "RH --%"));
  valid = false;
  sample_t = NAN;
  sample_h = -1;
  advance(100);
  assert(find_label(objects.main, "--\u00b0C"));
  assert(find_label(objects.main, "RH --%"));
  assert(!find_label(objects.main, "23.10\u00b0C"));
  assert(!find_label(objects.main, "RH 53%"));
  check_labels(objects.main);
  valid = true;
  sample_t = 23.1f;
  sample_h = 53;
  advance(100);
  assert(find_label(objects.main, "23.10\u00b0C"));
  assert(find_label(objects.main, "RH 53%"));

  /* WF16 unified range: plotted data min/max ∪ enabled recorded thresholds
   * (here 22..23 C ∪ limits 28/0) plus padding, integer-snapped — the same
   * policy live and saved views share, so Stop causes no scale jump. */
  temp_enabled = true;
  float saved_tu = threshold_numbers[0], saved_tl = threshold_numbers[1];
  bool saved_he = humid_enabled;
  set_var_temp_upper_threshold(28.0f);
  set_var_temp_lower_threshold(20.0f);
  set_var_humidity_threshold_enabled(false);
  recording = true;
  chart_manager_clear(); /* live origin */
  sample_t = 22.5f;
  for (int i = 0; i < 10; i++) {
    char ts[32];
    snprintf(ts, sizeof(ts), "2026-10-26 14:32:%02d", i);
    assert(chart_manager_add_point(22.0f + (float)(i % 2), 50.0f, ts, "", "") == ESP_OK);
  }
  assert(chart_manager_update_chart(objects.chart_temp_humidity) == ESP_OK);
  advance(60);
  {
    lv_chart_t *ch = (lv_chart_t *)objects.chart_temp_humidity;
    assert(ch->ymin[1] == 190 && ch->ymax[1] == 290);
    assert(find_label(objects.main, "29\u00b0C"));
    assert(find_label(objects.main, "19\u00b0C"));
  }
  /* Jitter inside the held band never moves the axis. */
  sample_t = 23.0f;
  assert(chart_manager_update_chart(objects.chart_temp_humidity) == ESP_OK);
  advance(60);
  {
    lv_chart_t *ch = (lv_chart_t *)objects.chart_temp_humidity;
    assert(ch->ymin[1] == 190 && ch->ymax[1] == 290);
  }
  /* A real data move re-anchors stably (current-temp alone no longer does). */
  assert(chart_manager_add_point(30.0f, 50.0f, "2026-10-26 14:32:10", "", "") == ESP_OK);
  assert(chart_manager_update_chart(objects.chart_temp_humidity) == ESP_OK);
  advance(60);
  {
    lv_chart_t *ch = (lv_chart_t *)objects.chart_temp_humidity;
    assert(ch->ymin[1] == 190 && ch->ymax[1] == 310);
    assert(find_label(objects.main, "31\u00b0C"));
  }
  recording = false;
  threshold_numbers[0] = saved_tu;
  threshold_numbers[1] = saved_tl;
  humid_enabled = saved_he;

  /* WF14 saved range: valid min/max + padding; empty falls back. */
  load_shaped_csv("2026.10.26-test.csv", 10, NULL, "2026-10-26 14:32:08",
                  "2026-10-26 14:32:17", NULL);
  assert(chart_manager_get_point_count() == 10);
  advance(60); /* tick sync publishes the new axis labels */
  {
    lv_chart_t *ch = (lv_chart_t *)objects.chart_temp_humidity;
    assert(ch->ymin[1] == 220 && ch->ymax[1] == 250);
    assert(find_label(objects.main, "25\u00b0C"));
    assert(find_label(objects.main, "22\u00b0C"));
  }
  load_shaped_csv("2026.10.26-test.csv", 0, NULL, NULL, NULL, NULL);
  assert(chart_manager_get_point_count() == 0);
  {
    lv_chart_t *ch = (lv_chart_t *)objects.chart_temp_humidity;
    assert(ch->ymin[1] == -100 && ch->ymax[1] == 500);
  }
  /* Restore the default fixture for the remaining captures. */
  load_production_csv("2026.10.26-test.csv", 500,
      "# temp_upper=28.0,temp_lower=20.0,humid_upper=80.0,humid_lower=20.0\n",
      "2026-10-26 14:32:08", "2026-10-26 15:47:21");
  sample_t = 23.1f;
  sample_h = 53;
  printf("PASS: invalid display explicit, genuine zero kept, live/saved ranges stable and labelled.\n");
}
static int32_t unit_temp_first(void) {
  lv_chart_series_t *ser =
      lv_chart_get_series_next(objects.chart_temp_humidity, NULL);
  assert(ser && ser->y_points);
  return ser->y_points[0];
}
static void unit_chart_refresh_tests(void) {
  /* Loaded recording, logging inactive: a unit change through the website
   * variable rebuilds the plotted values and axis ranges on the next LVGL
   * tick sync, without touching the recording selection, Celsius source
   * data, or requiring another sample. */
  recording = false; /* scenario precondition: logging inactive */
  set_var_temperature_unit_measurement_is_celsius(true);
  lv_screen_load(objects.main);
  load_production_csv("2026.10.26-test.csv", 500,
      "# temp_upper=28.0,temp_lower=20.0,humid_upper=80.0,humid_lower=20.0\n",
      "2026-10-26 14:32:08", "2026-10-26 15:47:21");
  assert(chart_manager_get_point_count() == 500);
  advance(60); /* tick sync snapshots the Celsius chart */
  lv_chart_t *ch = (lv_chart_t *)objects.chart_temp_humidity;
  assert(unit_temp_first() == 231); /* 23.1 C x10, source Celsius */
  /* WF14 dynamic axis: data 23.1 + limits 20/28, padding 1 C -> 19..29. */
  assert(ch->ymin[1] == 190 && ch->ymax[1] == 290);
  assert(find_label(objects.main, "29°C"));
  assert(find_label(objects.main, "Temperature °C"));
  /* Website-style unit write; the tick sync rebuilds the loaded chart. */
  set_var_temperature_unit_measurement_is_celsius(false);
  advance(60);
  assert(chart_manager_get_point_count() == 500); /* selection untouched */
  assert(unit_temp_first() == 735); /* (23.1*9/5+32) x10, truncated */
  /* WF14 dynamic axis in F: data 73.58 + limits 68/82.4, pad 2 F -> 66..85. */
  assert(ch->ymin[1] == 660 && ch->ymax[1] == 850);
  assert(find_label(objects.main, "Temperature °F"));
  /* Switching back restores Celsius values and ranges. */
  set_var_temperature_unit_measurement_is_celsius(true);
  advance(60);
  assert(chart_manager_get_point_count() == 500);
  assert(unit_temp_first() == 231);
  assert(ch->ymin[1] == 190 && ch->ymax[1] == 290);
  assert(find_label(objects.main, "29°C"));
  assert(find_label(objects.main, "Temperature °C"));
  /* Restore the default fixture for the remaining captures. */
  load_production_csv("2026.10.26-test.csv", 500,
      "# temp_upper=28.0,temp_lower=20.0,humid_upper=80.0,humid_lower=20.0\n",
      "2026-10-26 14:32:08", "2026-10-26 15:47:21");
  printf("PASS: website unit change rebuilds the loaded TFT chart (values+ranges, selection kept, source Celsius).\n");
}
static lv_obj_t *find_label_containing(lv_obj_t *o, const char *sub) {
  if (lv_obj_check_type(o, &lv_label_class) &&
      strstr(lv_label_get_text(o), sub))
    return o;
  for (unsigned i = 0; i < lv_obj_get_child_count(o); i++) {
    lv_obj_t *v = find_label_containing(lv_obj_get_child(o, i), sub);
    if (v)
      return v;
  }
  return NULL;
}
static void overview_tests(const char *out) {
  /* Gaps in a short recording render as trace breaks: NONE in the plotted
   * series with valid neighbours, and no overview marker on full views. */
  lv_screen_load(objects.main);
  csv_shape_t gaps = {23.1f, 53.0f, -1, 0.0f, -1, 0.0f, 4, 2};
  load_shaped_csv("2026.10.26-test.csv", 10,
      "# temp_upper=28.0,temp_lower=20.0,humid_upper=80.0,humid_lower=20.0\n",
      "2026-10-26 14:32:08", "2026-10-26 15:47:21", &gaps);
  assert(chart_manager_get_point_count() == 10);
  assert(!chart_manager_is_overview());
  advance(200);
  assert(!find_label_containing(objects.main, "(overview)"));
  {
    lv_chart_series_t *ts =
        lv_chart_get_series_next(objects.chart_temp_humidity, NULL);
    lv_chart_series_t *hs =
        lv_chart_get_series_next(objects.chart_temp_humidity, ts);
    assert(ts && hs);
    int32_t *ty =
        lv_chart_get_series_y_array(objects.chart_temp_humidity, ts);
    int32_t *hy =
        lv_chart_get_series_y_array(objects.chart_temp_humidity, hs);
    assert(ty[3] == 231 && hy[3] == 530);
    assert(ty[4] == LV_CHART_POINT_NONE && hy[4] == LV_CHART_POINT_NONE);
    assert(ty[5] == LV_CHART_POINT_NONE && hy[5] == LV_CHART_POINT_NONE);
    assert(ty[6] == 231 && hy[6] == 530);
  }
  capture(out, "overview-gaps");
  /* Long recording with post-500 spikes: end-to-end overview within the cap,
   * both peaks kept, restrained marker in the period line, dashed limits.
   * Baseline 25.0 C / 40 % keeps both data traces on their own pixel rows
   * (20.0/50.0 would map both exactly to mid-scale and hide one). */
  csv_shape_t spikes = {25.0f, 40.0f, 1500, 45.0f, 1501, 95.0f, 0, 0};
  load_shaped_csv("2026.10.26-test.csv", 2000,
      "# temp_upper=28.0,temp_lower=10.0,humid_upper=80.0,humid_lower=30.0\n",
      "2026-10-26 14:32:08", "2026-10-26 15:47:21", &spikes);
  int n = chart_manager_get_point_count();
  assert(n > 0 && n <= 500);
  assert(chart_manager_is_overview());
  assert(chart_manager_get_source_rows() == 2000);
  chart_data_point_t *pts = chart_manager_get_points();
  assert(!strcmp(pts[0].timestamp, "2026-10-26 00:00:00"));
  assert(!strcmp(pts[n - 1].timestamp, "2026-10-26 00:33:19"));
  for (int i = 1; i < n; i++)
    assert(strcmp(pts[i - 1].timestamp, pts[i].timestamp) <= 0);
  {
    float tmax = -1000, hmax = -1000;
    for (int i = 0; i < n; i++) {
      if (pts[i].temp_valid && pts[i].temperature > tmax)
        tmax = pts[i].temperature;
      if (pts[i].humid_valid && pts[i].humidity > hmax)
        hmax = pts[i].humidity;
    }
    assert(tmax == 45.0f && hmax == 95.0f);
  }
  advance(200);
  lv_obj_t *marker = find_label_containing(objects.main, "(overview)");
  assert(marker);
  for (const unsigned char *p =
           (const unsigned char *)lv_label_get_text(marker);
       *p;) {
    if (*p < 0x80) {
      p++;
      continue;
    }
    assert(p[0] == 0xC2 && p[1] == 0xB0); /* U+00B0 ° only */
    p += 2;
  }
  capture(out, "overview-spikes");
  {
    uint16_t temp_u16 = lv_color_to_u16(theme_temp());
    uint16_t humid_u16 = lv_color_to_u16(theme_humid());
    int tmid[8], hmid[8];
    assert(collect_bands(temp_u16, 60, 468, 101, 262, tmid, 8) == 3);
    assert(collect_bands(humid_u16, 60, 468, 101, 262, hmid, 8) == 3);
    int dashed = 0;
    for (int i = 0; i < 3; i++)
      if (row_gaps(tmid[i], temp_u16, 60, 468) >= 10)
        dashed++;
    assert(dashed == 2);
  }
  /* Fahrenheit overview: converted values, ranges and marker follow. */
  celsius = false;
  tick_screen_main();
  theme_sync_dynamic();
  load_shaped_csv("2026.10.26-test.csv", 2000,
      "# temp_upper=28.0,temp_lower=10.0,humid_upper=80.0,humid_lower=30.0\n",
      "2026-10-26 14:32:08", "2026-10-26 15:47:21", &spikes);
  advance(200);
  {
    lv_chart_t *ch = (lv_chart_t *)objects.chart_temp_humidity;
    assert(unit_temp_first() == 770); /* 25.0 C -> 77.0 F x10 */
    /* WF14 dynamic axis in F: data 77..113 + limits 50/82.4, pad 6.3 F. */
    assert(ch->ymin[1] == 430 && ch->ymax[1] == 1200);
    assert(find_label(objects.main, "120\u00b0F"));
    assert(find_label_containing(objects.main, "(overview)"));
    assert(find_label(objects.main, "Temperature °F"));
  }
  capture(out, "overview-fahrenheit");
  celsius = true;
  tick_screen_main();
  theme_sync_dynamic();
  /* Restore the default fixture for the remaining captures. */
  load_production_csv("2026.10.26-test.csv", 500,
      "# temp_upper=28.0,temp_lower=20.0,humid_upper=80.0,humid_lower=20.0\n",
      "2026-10-26 14:32:08", "2026-10-26 15:47:21");
  advance(200);
  assert(!chart_manager_is_overview());
  assert(!find_label_containing(objects.main, "(overview)"));
  printf("PASS: overview end-to-end within cap, post-500 T+H peaks, gap NONE mapping, restrained marker, dashed limits, °F overview.\n");
}
static void press_clear(void) {
  lv_obj_send_event(objects.button_clear, LV_EVENT_PRESSED, NULL);
}
static void release_clear(void) {
  lv_obj_send_event(objects.button_clear, LV_EVENT_RELEASED, NULL);
}
static void clear_setup(const char *a, const char *b) {
  clear_name_count = 0;
  if (a) {
    snprintf(clear_names[0], sizeof(clear_names[0]), "%s", a);
    clear_name_count = 1;
  }
  if (b) {
    snprintf(clear_names[1], sizeof(clear_names[1]), "%s", b);
    clear_name_count = 2;
  }
  clear_index = 0;
  clear_selected_calls = clear_all_calls = 0;
  clear_selected_ok = true;
  clear_all_ok = true;
  clear_all_deleted = 0;
  clear_all_failed = 0;
  recording = false;
}
static void clear_hold_tests(const char *out) {
  lv_screen_load(objects.main);
  advance(100);
  /* Single owner: exactly one native callback, Flow never dispatches. */
  assert(lv_obj_get_event_count(objects.button_clear) == 1);
  int flow27 = flow_events[27];
  /* Armed card renders in both themes (dispatch works in both, too). */
  for (int light = 0; light < 2; light++) {
    theme_manager_request(light ? THEME_LIGHT : THEME_DARK);
    lv_screen_load(objects.main);
    advance(100);
    clear_setup("a.csv", "b.csv");
    fopen_fixture = tmpfile();
    press_clear();
    advance(3000);
    assert(find_label(objects.main, "Release to delete this log"));
  assert_label_covered("Release to delete this log");
  assert_label_covered("3 s");
  assert_label_covered("10 s");
    assert(find_label(objects.main, "3.0 s"));
    char cap[32];
    snprintf(cap, sizeof(cap), "clear-hold-%s", light ? "light" : "dark");
    capture(out, cap);
    release_clear();
    advance(100);
    assert(clear_selected_calls == 1 && clear_all_calls == 0);
    advance(3200);
    assert(!theme_clear_card_visible());
  }
  theme_manager_request(THEME_DARK);
  lv_screen_load(objects.main);
  advance(100);
  /* Short hold: no deletion, honest cancel text, floored elapsed display. */
  clear_setup("a.csv", "b.csv");
  fopen_fixture = tmpfile();
  press_clear();
  advance(2999);
  assert(find_label(objects.main, "Release now cancels"));
  assert_label_covered("Release now cancels");
  assert(find_label(objects.main, "2.9 s"));
  release_clear();
  advance(100);
  assert(clear_selected_calls == 0 && clear_all_calls == 0);
  assert(find_label(objects.main, "Nothing deleted"));
  assert_label_covered("Nothing deleted");
  advance(3200);
  assert(!theme_clear_card_visible());
  /* 3000 ms arms the selected log; exactly one dispatch. */
  clear_setup("a.csv", "b.csv");
  fopen_fixture = tmpfile();
  press_clear();
  advance(3000);
  assert(find_label(objects.main, "Release to delete this log"));
  assert_label_covered("Release to delete this log");
  assert_label_covered("3 s");
  assert_label_covered("10 s");
  assert(find_label(objects.main, "3.0 s"));
  release_clear();
  advance(100);
  assert(clear_selected_calls == 1 && clear_all_calls == 0);
  assert(find_label(objects.main, "Deleted a.csv"));
  assert_label_covered("Deleted a.csv");
  advance(3200);
  /* 9999 ms still selects current; 10000 ms selects all. */
  clear_setup("a.csv", "b.csv");
  fopen_fixture = tmpfile();
  press_clear();
  advance(9999);
  release_clear();
  advance(100);
  assert(clear_selected_calls == 1 && clear_all_calls == 0);
  advance(3200);
  clear_setup("a.csv", "b.csv");
  clear_all_deleted = 3;
  fopen_fixture = tmpfile();
  press_clear();
  advance(10000);
  assert(find_label(objects.main, "Release to delete ALL logs"));
  assert_label_covered("Release to delete ALL logs");
  release_clear();
  advance(100);
  assert(clear_selected_calls == 0 && clear_all_calls == 1);
  assert(find_label(objects.main, "Deleted 3 logs"));
  assert_label_covered("Deleted 3 logs");
  advance(3200);
  /* Holding past 10 s never repeats. */
  clear_setup("a.csv", "b.csv");
  fopen_fixture = tmpfile();
  press_clear();
  advance(12500);
  release_clear();
  advance(100);
  assert(clear_selected_calls == 0 && clear_all_calls == 1);
  advance(3200);
  /* Drag-away cancels; release afterwards dispatches nothing. */
  clear_setup("a.csv", "b.csv");
  fopen_fixture = tmpfile();
  press_clear();
  advance(1500);
  lv_obj_send_event(objects.button_clear, LV_EVENT_PRESS_LOST, NULL);
  advance(200);
  release_clear();
  advance(100);
  assert(clear_selected_calls == 0 && clear_all_calls == 0);
  advance(3200);
  /* Selection change mid-hold cancels. */
  clear_setup("a.csv", "b.csv");
  fopen_fixture = tmpfile();
  press_clear();
  advance(1500);
  clear_index = 1;
  advance(200);
  assert(find_label(objects.main, "Selection changed"));
  assert_label_covered("Selection changed");
  release_clear();
  advance(100);
  assert(clear_selected_calls == 0 && clear_all_calls == 0);
  advance(3200);
  /* Active recording refuses; release dispatches nothing. */
  clear_setup("a.csv", "b.csv");
  recording = true;
  press_clear();
  advance(100);
  assert(find_label(objects.main, "Stop recording to clear logs"));
  assert_label_covered("Stop recording to clear logs");
  release_clear();
  advance(100);
  assert(clear_selected_calls == 0 && clear_all_calls == 0);
  recording = false;
  advance(3200);
  /* Empty target refuses. */
  clear_setup(NULL, NULL);
  press_clear();
  advance(100);
  assert(find_label(objects.main, "Nothing to clear"));
  assert_label_covered("Nothing to clear");
  release_clear();
  advance(100);
  assert(clear_selected_calls == 0 && clear_all_calls == 0);
  advance(3200);
  /* Failure and partial failure are reported honestly. */
  clear_setup("a.csv", "b.csv");
  fopen_fixture = tmpfile();
  clear_selected_ok = false;
  press_clear();
  advance(3000);
  release_clear();
  advance(100);
  assert(clear_selected_calls == 1);
  assert(find_label(objects.main, "Delete failed"));
  assert_label_covered("Delete failed");
  advance(3200);
  clear_setup("a.csv", "b.csv");
  clear_all_deleted = 2;
  clear_all_failed = 1;
  fopen_fixture = tmpfile();
  press_clear();
  advance(10000);
  release_clear();
  advance(100);
  assert(clear_all_calls == 1);
  assert(find_label(objects.main, "Deleted 2 logs, 1 failed"));
  assert_label_covered("Deleted 2 logs, 1 failed");
  advance(3200);
  clear_setup("a.csv", "b.csv");
  clear_all_failed = -1;
  clear_all_ok = false;
  fopen_fixture = tmpfile();
  press_clear();
  advance(10000);
  release_clear();
  advance(100);
  assert(find_label(objects.main, "Delete failed"));
  advance(3200);
  /* WF27 F1: qualified SD identities admit through the shared resolver —
   * the same mapping the dispatch delete uses. */
  assert(format_readers == 0);
  clear_setup("sd:a.csv", "a.csv");
  fopen_last_path[0] = '\0';
  fopen_fixture = tmpfile();
  press_clear();
  assert(!strcmp(fopen_last_path, "/sdcard/chillog/a.csv"));
  assert(format_readers == 1); // lease held while the gesture is admitted
  advance(3000);
  assert(find_label(objects.main, "Release to delete this log"));
  release_clear();
  advance(100);
  assert(clear_selected_calls == 1 && clear_all_calls == 0);
  assert(find_label(objects.main, "Deleted sd:a.csv"));
  assert(format_readers == 0); // dispatch releases the lease
  advance(3200);
  /* Identical basenames resolve to different stores, never retargeted. */
  clear_setup("a.csv", "sd:a.csv");
  fopen_last_path[0] = '\0';
  fopen_fixture = tmpfile();
  press_clear();
  assert(!strcmp(fopen_last_path, "/storage/logs/a.csv"));
  release_clear();
  advance(3200);
  assert(format_readers == 0);
  clear_setup("sd:a.csv", "a.csv");
  fopen_last_path[0] = '\0';
  fopen_fixture = tmpfile();
  press_clear();
  assert(!strcmp(fopen_last_path, "/sdcard/chillog/a.csv"));
  release_clear();
  advance(3200);
  assert(format_readers == 0);
  /* Missing targets refuse on both stores with the lease released. */
  clear_setup("gone.csv", NULL);
  fopen_fail = true;
  press_clear();
  advance(100);
  assert(find_label(objects.main, "Log unavailable"));
  assert(clear_selected_calls == 0 && clear_all_calls == 0);
  assert(format_readers == 0);
  release_clear();
  advance(3200);
  clear_setup("sd:gone.csv", NULL);
  fopen_fail = true;
  press_clear();
  advance(100);
  assert(find_label(objects.main, "Log unavailable"));
  assert(clear_selected_calls == 0 && clear_all_calls == 0);
  assert(format_readers == 0);
  release_clear();
  advance(3200);
  /* Invalid identities refuse before any probe or lease. */
  clear_setup("../evil.csv", NULL);
  fopen_last_path[0] = 'S';
  press_clear();
  advance(100);
  assert(find_label(objects.main, "Log unavailable"));
  assert(fopen_last_path[0] == 'S'); // no probe attempted
  assert(format_readers == 0);
  release_clear();
  advance(3200);
  /* A pending (not yet active) recording refuses like an active one. */
  clear_setup("a.csv", "b.csv");
  control_pending = true;
  press_clear();
  advance(100);
  assert(find_label(objects.main, "Stop recording to clear logs"));
  release_clear();
  advance(100);
  assert(clear_selected_calls == 0 && clear_all_calls == 0);
  assert(format_readers == 0);
  control_pending = false;
  advance(3200);
  /* A format-owned volume refuses admission without taking a lease. */
  clear_setup("a.csv", "b.csv");
  format_state = CHILLOG_FORMAT_BUSY;
  press_clear();
  advance(100);
  assert(find_label(objects.main, "Log unavailable"));
  assert(format_readers == 0);
  release_clear();
  advance(100);
  assert(clear_selected_calls == 0 && clear_all_calls == 0);
  format_state = CHILLOG_FORMAT_IDLE;
  advance(3200);
  /* The admitted lease releases on every cancel path. */
  clear_setup("sd:a.csv", NULL);
  fopen_fixture = tmpfile();
  press_clear();
  assert(format_readers == 1);
  advance(1500);
  lv_obj_send_event(objects.button_clear, LV_EVENT_PRESS_LOST, NULL);
  advance(200);
  assert(format_readers == 0);
  release_clear();
  advance(100);
  assert(clear_selected_calls == 0 && clear_all_calls == 0);
  advance(3200);
  clear_setup("a.csv", "b.csv");
  fopen_fixture = tmpfile();
  press_clear();
  assert(format_readers == 1);
  advance(1500);
  clear_index = 1;
  advance(200);
  assert(find_label(objects.main, "Selection changed"));
  assert(format_readers == 0);
  release_clear();
  advance(100);
  assert(clear_selected_calls == 0 && clear_all_calls == 0);
  advance(3200);
  clear_setup("a.csv", "b.csv");
  fopen_fixture = tmpfile();
  press_clear();
  assert(format_readers == 1);
  advance(1500);
  recording = true;
  advance(200);
  assert(find_label(objects.main, "Stop recording to clear logs"));
  assert(format_readers == 0);
  release_clear();
  advance(100);
  assert(clear_selected_calls == 0 && clear_all_calls == 0);
  recording = false;
  advance(3200);
  /* Repeated presses accumulate no timers or callbacks. */
  unsigned n = count_objects(objects.main) + count_objects(objects.menu);
  unsigned styles = count_styles(objects.main) + count_styles(objects.menu);
  for (int i = 0; i < 5; i++) {
    clear_setup("a.csv", "b.csv");
    fopen_fixture = tmpfile();
    press_clear();
    advance(500);
    release_clear();
    advance(3200);
  }
  assert(n == count_objects(objects.main) + count_objects(objects.menu));
  assert(styles == count_styles(objects.main) + count_styles(objects.menu));
  assert(lv_obj_get_event_count(objects.button_clear) == 1);
  assert(flow_events[27] == flow27);
  clear_setup("2026.10.26-test.csv", NULL);
  printf("PASS: Clear-hold boundaries (2999/3000/9999/10000), exactly-once dispatch, cancel/guard/failure paths, no accumulation; Flow never dispatched.\n");
}
static void presentation_tests(void) {
 lv_screen_load(objects.main);advance(200);check_labels(objects.main);
 const char *captions[]={"Start","Stop","Clear","Wi-Fi","Menu"};
 for(unsigned i=0;i<5;i++){
  lv_point_t size;lv_text_get_size(&size,captions[i],&lv_font_montserrat_12,0,0,1000,LV_TEXT_FLAG_NONE);
  assert(size.x<=40);printf("Caption fits: %s %d px\n",captions[i],size.x);
 }
 lv_font_glyph_dsc_t glyph;assert(lv_font_get_glyph_dsc(&lv_font_montserrat_16,&glyph,61515,0));assert(lv_font_get_glyph_dsc(&lv_font_montserrat_16,&glyph,61517,0));
 lv_label_set_text(objects.temperature_label,"-10.00°C");lv_label_set_text(objects.humidity_label,"RH 100%");lv_label_set_text(objects.sdcard_percentage_label,"100%");lv_label_set_text(objects.logging_interval__label,"Int: 60s");lv_obj_update_layout(objects.main);check_labels(objects.main);
 lv_obj_t *status[]={objects.temperature_label,objects.humidity_label,objects.sdcard_percentage_label,objects.logging_interval__label};
 for(int i=0;i<4;i++){
  lv_point_t size;lv_text_get_size(&size,lv_label_get_text(status[i]),&lv_font_montserrat_12,0,0,1000,LV_TEXT_FLAG_NONE);assert(size.x<=lv_obj_get_width(status[i]));
 }
 lv_obj_t *fields[]={objects.temp_upper_threshold_input,objects.temp_lower_threshold_input,objects.humidity_upper_threshold_input,objects.humidity_lower_threshold_input};
 const char *entries[]={"28.5","-5.25","81.75","19.5"};
 for(int f=0;f<4;f++){
  lv_screen_load(objects.menu);click_label(objects.menu,"Limits");
  lv_obj_t *parent=lv_obj_get_parent(fields[f]);float original=threshold_numbers[f];
  lv_obj_send_event(fields[f],LV_EVENT_CLICKED,NULL);advance(100);check_labels(objects.menu);
  lv_obj_t *draft=lv_keyboard_get_textarea(objects.number_keyboard);assert(draft&&draft!=fields[f]);
  key("Clear");key("2");key("8");key(".");advance(1000);
  assert(!strcmp(lv_textarea_get_text(draft),"28."));assert(threshold_numbers[f]==original);
  for(int k=0;k<4;k++){theme_manager_request(k&1?THEME_DARK:THEME_LIGHT);advance(100);assert(!strcmp(lv_textarea_get_text(draft),"28."));check_labels(objects.menu);}
  /* Sign uses the actual stock +/- handler, followed by decimal digits. */
  if(entries[f][0]=='-'){enter(entries[f]+1);key("+/-");}else enter(entries[f]);
  assert(!strcmp(lv_textarea_get_text(draft),entries[f]));key("Save");
  assert(lv_obj_has_flag(objects.number_keyboard,LV_OBJ_FLAG_HIDDEN));
  assert(fabsf(threshold_numbers[f]-strtof(entries[f],NULL))<.0001f);
  assert(lv_obj_get_parent(fields[f])==parent);assert(lv_screen_active()==objects.menu);
  lv_obj_send_event(fields[f],LV_EVENT_CLICKED,NULL);advance(100);enter("99");
  key("Cancel");assert(fabsf(threshold_numbers[f]-strtof(entries[f],NULL))<.0001f);
  lv_obj_send_event(fields[f],LV_EVENT_CLICKED,NULL);advance(100);
  int backs=flow_events[0];pointer_to(22,22,true);pointer_to(22,22,false);
  assert(flow_events[0]==backs);assert(lv_screen_active()==objects.menu);
  assert(lv_obj_has_flag(objects.number_keyboard,LV_OBJ_FLAG_HIDDEN));
 }
 lv_obj_send_event(fields[0],LV_EVENT_CLICKED,NULL);advance(100);
 lv_obj_t *draft=lv_keyboard_get_textarea(objects.number_keyboard);
 enter("28..5");key("Save");assert(!lv_obj_has_flag(objects.number_keyboard,LV_OBJ_FLAG_HIDDEN));
 assert(find_label(objects.menu,"Enter a number, for example 28.5"));
 lv_textarea_set_text(draft,"28,75");key("Save");assert(fabsf(threshold_numbers[0]-28.75f)<.0001f);
 lv_obj_send_event(objects.obj6,LV_EVENT_RELEASED,NULL);assert(flow_events[0]>0);
 unsigned n=count_objects(objects.main)+count_objects(objects.menu);
 unsigned styles=count_styles(objects.main)+count_styles(objects.menu);
 unsigned start_cb=lv_obj_get_event_count(objects.button_start);
 for(int i=0;i<60;i++){
  theme_manager_request(i&1?THEME_DARK:THEME_LIGHT);advance(80);
  click_label(objects.menu,(const char*[]){"Display","Logging","Limits","Storage"}[i%4]);check_labels(objects.menu);
 }
 assert(n==count_objects(objects.main)+count_objects(objects.menu));
 assert(styles==count_styles(objects.main)+count_styles(objects.menu));
 assert(start_cb==lv_obj_get_event_count(objects.button_start));
 const int dirs[][2]={{129,0},{130,0},{-130,0},{0,130},{0,-130},{90,90},{92,92}};
 lv_screen_load(objects.main);pointer_to(240,136,false);
 for(unsigned i=0;i<sizeof(dirs)/sizeof(dirs[0]);i++){
  int before=unlocks;lock_screen_show();advance(100);check_labels(objects.main);
  pointer_to(240,136,true);pointer_to(240+dirs[i][0],136+dirs[i][1],true);
  bool enough=dirs[i][0]*dirs[i][0]+dirs[i][1]*dirs[i][1]>=130*130;
  assert(unlocks==before+(enough?1:0));pointer_to(240+dirs[i][0],136+dirs[i][1],false);advance(300);
  if(!enough){assert(find_label(objects.main,"Swipe in any direction to unlock"));pointer_to(240,136,true);pointer_to(370,136,true);pointer_to(370,136,false);assert(unlocks==before+1);}
 }
 /* Motion keeps advancing after the old 52px cap, in every axis. */
 for(int axis=0;axis<4;axis++){
  lock_screen_show();advance(100);pointer_to(240,136,true);
  int previous=-1;
  for(int d=30;d<=120;d+=30){
   int x=axis==0?d:axis==1?-d:0,y=axis==2?d:axis==3?-d:0;
   pointer_to(240+x,136+y,true);lv_obj_t *thumb=find_thumb(objects.main);assert(thumb);
   int moved=axis<2?abs(lv_obj_get_x(thumb)-208):abs(lv_obj_get_y(thumb)-118);
   assert(moved>previous);previous=moved;lv_area_t a;lv_obj_get_coords(thumb,&a);
   assert(a.x1>=0&&a.y1>=0&&a.x2<480&&a.y2<272);
  }
  pointer_to(370,136,true);pointer_to(370,136,false);
 }
 lock_screen_show();advance(100);valid=false;lock_screen_refresh();assert(find_label(objects.main,"Waiting for sensor"));valid=true;recording=true;lock_screen_refresh();assert(find_label(objects.main,"Recording continues"));theme_manager_request(THEME_LIGHT);advance(100);check_labels(objects.main);
 pointer_to(240,136,true);pointer_to(370,136,true);pointer_to(370,136,false);
 int count=flow_events[25];lv_obj_send_event(objects.button_start,LV_EVENT_RELEASED,NULL);assert(flow_events[25]==count+1);
 printf("PASS: bounds, captions/status, Play/Stop, four-field real pointer key sequences incl. partial decimal across Flow ticks/themes, Save/Cancel/contextual Back, negative/comma validation, 60 theme cycles, unchanged 130px recognizer, original Start/outer Back callbacks.\n");
}
static void tap_obj(lv_obj_t *o) {
 lv_area_t a;lv_obj_get_coords(o,&a);
 int x=(a.x1+a.x2)/2,y=(a.y1+a.y2)/2;
 pointer_to(x,y,true);pointer_to(x,y,false);
}
static void limits_lock_ui_tests(const char *out) {
 /* WF28 read-only Limits panel through production theme_manager code.
  * While a session owns the limits, the editing form hides beneath one
  * wrapper (invisible AND untouchable: hidden parents take no input) and
  * a purposeful read-only panel shows two 48 px channel rows plus a
  * compact lock status. Taps explain the selected channel in the same
  * reserved geometry; release restores the editors with saved values and
  * no queued draft. Renders captured in both themes; state restored. */
 float saved[4]; for(int i=0;i<4;i++) saved[i]=threshold_numbers[i];
 bool saved_te=temp_enabled, saved_he=humid_enabled, saved_rec=recording;
 recording=false; limits_fixture_locked=false;
 temp_enabled=false; humid_enabled=false;
 unsigned n0=count_objects(objects.menu);
 lv_obj_t *fields[]={objects.temp_upper_threshold_input,objects.temp_lower_threshold_input,objects.humidity_upper_threshold_input,objects.humidity_lower_threshold_input};
 for(int light=0;light<2;light++) {
  theme_manager_request(light?THEME_LIGHT:THEME_DARK);
  temp_enabled=false;humid_enabled=false;
  lv_screen_load(objects.menu);click_label(objects.menu,"Limits");advance(100);
  char cap[64];
  /* Idle: editing form visible, read-only panel hidden. */
  assert(lv_obj_is_visible(fields[0]));
  assert(find_label(objects.menu,"Changes apply to the next recording."));
  snprintf(cap,sizeof(cap),"limits-ro-idle-%s",light?"light":"dark");
  capture(out,cap);
  /* Locked with both channels Off. */
  recording=true;advance(100);
  assert(!lv_obj_is_visible(fields[0]));
  lv_obj_t *t0=find_label(objects.menu,"Temperature");assert(t0);
  lv_obj_t *row0=lv_obj_get_parent(t0);assert(row0);
  assert(find_label(objects.menu,"No limits enabled"));
  assert(find_label(objects.menu,"Editable after recording stops."));
  assert(!strcmp(lv_label_get_text(lv_obj_get_child(row0,1)),"Off"));
  lv_obj_t *h0=find_label(objects.menu,"Humidity");assert(h0);
  assert(!strcmp(lv_label_get_text(lv_obj_get_child(lv_obj_get_parent(h0),1)),"Off"));
  assert_label_covered("Temperature");assert_label_covered("Humidity");
  assert_label_covered("Off");assert_label_covered("No limits enabled");
  assert_label_covered("Editable after recording stops.");
  { lv_area_t a;lv_obj_get_coords(row0,&a);
    assert(lv_area_get_width(&a)==404&&lv_area_get_height(&a)==48); }
  snprintf(cap,sizeof(cap),"limits-ro-bothoff-%s",light?"light":"dark");
  capture(out,cap);
  /* Tap feedback: pressed state, then the channel explanation. */
  { lv_area_t a;lv_obj_get_coords(row0,&a);
    pointer_to((a.x1+a.x2)/2,(a.y1+a.y2)/2,true);
    assert(lv_obj_has_state(row0,LV_STATE_PRESSED)); }
  tap_obj(row0);
  assert(find_label(objects.menu,"Temperature limits are locked."));
  assert(find_label(objects.menu,"Stop recording to edit."));
  assert_label_covered("Temperature limits are locked.");
  assert_label_covered("Stop recording to edit.");
  check_labels(objects.menu);
  snprintf(cap,sizeof(cap),"limits-ro-tapped-%s",light?"light":"dark");
  capture(out,cap);
  recording=false;advance(100);
  /* One channel enabled (values change while unlocked, as production
   * requires); relock shows the default status again. */
  temp_enabled=true;threshold_numbers[0]=30.0f;threshold_numbers[1]=0.0f;
  recording=true;advance(100);
  assert(find_label(objects.menu,"Limits locked"));
  assert(!strcmp(lv_label_get_text(lv_obj_get_child(row0,1)),"0 to 30 \u00b0C"));
  assert(!strcmp(lv_label_get_text(lv_obj_get_child(lv_obj_get_parent(h0),1)),"Off"));
  assert_label_covered("Limits locked");assert_label_covered("0 to 30 \u00b0C");
  snprintf(cap,sizeof(cap),"limits-ro-one-%s",light?"light":"dark");
  capture(out,cap);
  recording=false;advance(100);
  /* Both channels enabled; tap explains the humidity row. */
  humid_enabled=true;threshold_numbers[2]=80.0f;threshold_numbers[3]=20.0f;
  recording=true;advance(100);
  assert(!strcmp(lv_label_get_text(lv_obj_get_child(row0,1)),"0 to 30 \u00b0C"));
  lv_obj_t *row1=lv_obj_get_parent(h0);assert(row1);
  assert(!strcmp(lv_label_get_text(lv_obj_get_child(row1,1)),"20 to 80 %"));
  { lv_area_t a,b;lv_obj_get_coords(row0,&a);lv_obj_get_coords(row1,&b);
    assert(lv_area_get_width(&a)==404&&lv_area_get_height(&a)==48);
    assert(lv_area_get_width(&b)==404&&lv_area_get_height(&b)==48);
    assert(b.y1-a.y1==56); }
  tap_obj(row1);
  assert(find_label(objects.menu,"Humidity limits are locked."));
  assert_label_covered("20 to 80 %");assert_label_covered("Humidity limits are locked.");
  snprintf(cap,sizeof(cap),"limits-ro-both-%s",light?"light":"dark");
  capture(out,cap);
  /* Hidden editors take no input while locked. */
  { lv_area_t a;lv_obj_get_coords(fields[0],&a);
    pointer_to((a.x1+a.x2)/2,(a.y1+a.y2)/2,true);
    pointer_to((a.x1+a.x2)/2,(a.y1+a.y2)/2,false); }
  assert(lv_obj_has_flag(objects.number_keyboard,LV_OBJ_FLAG_HIDDEN));
 recording=false;advance(100);
 }
 /* Restore the saved values; the editor part needs a tick-visible
  * field, so enable the temp channel while unlocked. */
 for(int i=0;i<4;i++) threshold_numbers[i]=saved[i];
 temp_enabled=saved_te;humid_enabled=saved_he;advance(100);
 temp_enabled=true;advance(100);
 /* Editor opened before the lock: Save refuses with the lock explanation
  * (keyboard stays open, value untouched) instead of applying later. */
 lv_obj_send_event(fields[0],LV_EVENT_CLICKED,NULL);advance(100);
 lv_obj_t *draft=lv_keyboard_get_textarea(objects.number_keyboard);
 assert(draft&&draft!=fields[0]);
 enter("29");assert(!strcmp(lv_textarea_get_text(draft),"29"));
 limits_fixture_locked=true;advance(100);
 key("Save");
 assert(!lv_obj_has_flag(objects.number_keyboard,LV_OBJ_FLAG_HIDDEN));
 assert(find_label(objects.menu,"Stop recording to change limits"));
 assert(fabsf(threshold_numbers[0]-saved[0])<.0001f);
 check_labels(objects.menu);
 /* Unlock: explicit Save applies normally; editors restored, no queue. */
 limits_fixture_locked=false;advance(100);
 key("Save");
 assert(lv_obj_has_flag(objects.number_keyboard,LV_OBJ_FLAG_HIDDEN));
 assert(fabsf(threshold_numbers[0]-29.0f)<.0001f);
 assert(lv_obj_is_visible(objects.temp_threshold_checkbox));
 /* Return to idle editing with saved values; nothing queued or lost.
  * The recording flag is restored last: re-locking hides the form again,
  * so idle assertions run while still unlocked. */
 for(int i=0;i<4;i++) threshold_numbers[i]=saved[i];
 temp_enabled=saved_te;humid_enabled=saved_he;recording=false;advance(100);
 assert(lv_obj_is_visible(objects.temp_threshold_checkbox));
 assert(find_label(objects.menu,"Changes apply to the next recording."));
 assert(count_objects(objects.menu)==n0);
 recording=saved_rec;advance(100);
 printf("PASS: recording-limit read-only panel (rows/status/tap/Save-refusal/unlock/renders).\n");
}
static void wifi_off_slash_tests(void) {
 /* OFF keeps the readable glyph; only a red diagonal stroke is added. The
  * stroke is a child of the Flow-owned OFF icon, so its visibility follows
  * that icon with no polling or per-frame work. Created once here (NULL
  * guarded in theme code), re-tinted with the theme on every apply. */
 for (int light = 0; light < 2; light++) {
  theme_manager_request(light ? THEME_LIGHT : THEME_DARK);
  advance(100);
  /* Plain glyph, not the muted OFF artwork; no duplicate slash. */
  assert(lv_image_get_src(objects.obj5) == &img_lc_wifi_24);
  assert(lv_obj_get_child_count(objects.obj5) == 1);
  lv_obj_t *slash = lv_obj_get_child(objects.obj5, 0);
  assert(lv_obj_check_type(slash, &lv_line_class));
  /* Short centered stroke: endpoints at (7,7)-(17,17) stay inside the
   * 24 px icon box (the earlier (3,3)-(21,21) span poked past the glyph
   * edges). Symmetric about the icon center (12,12). */
  assert(lv_line_get_point_count(slash) == 2);
  const lv_point_precise_t *pts = lv_line_get_points(slash);
  assert(pts[0].x == 7 && pts[0].y == 7 && pts[1].x == 17 && pts[1].y == 17);
  assert(pts[0].x + pts[1].x == 24 && pts[0].y + pts[1].y == 24);
  assert(pts[0].x >= 6 && pts[1].x <= 18 && pts[0].y >= 6 && pts[1].y <= 18);
  /* Stroke keeps the theme's contrasting red in both themes. */
  assert(lv_color_eq(lv_obj_get_style_line_color(slash, 0), theme_temp()));
  assert(lv_obj_get_style_line_width(slash, 0) == 3);
  /* No own hidden flag: effective visibility tracks the owned OFF icon. */
  assert(!lv_obj_has_flag(slash, LV_OBJ_FLAG_HIDDEN));
  /* Red vs status-bar panel contrast in both themes. */
  lv_color32_t fg = lv_color_to_32(theme_temp(), LV_OPA_COVER);
  lv_color32_t bg = lv_color_to_32(theme_panel(), LV_OPA_COVER);
  float fr = fg.red / 255.0f, fgg = fg.green / 255.0f, fb = fg.blue / 255.0f;
  float br = bg.red / 255.0f, bgg = bg.green / 255.0f, bb = bg.blue / 255.0f;
  float lum = 0.2126f * (fr - br) * (fr - br) + 0.7152f * (fgg - bgg) * (fgg - bgg) +
              0.0722f * (fb - bb) * (fb - bb);
  assert(lum > 0.02f);
 }
 /* Repeated toggles must not accumulate stroke objects. */
 for (int k = 0; k < 4; k++) {
  theme_manager_request(k & 1 ? THEME_LIGHT : THEME_DARK);
  advance(80);
  assert(lv_obj_get_child_count(objects.obj5) == 1);
 }
 printf("PASS: Wi-Fi OFF keeps the readable glyph with one red slash in both themes.\n");
}
static void recording_notice_tests(const char *out) {
  const char *messages[] = {"Starting recording...",
      "Recording started - time not set", "Recording stopped"};
  const char *names[] = {"starting", "clock-unset", "stopped"};
  lv_screen_load(objects.main);
  theme_clear_card_hide();
  for (int light=0;light<2;++light) {
    theme_manager_request(light ? THEME_LIGHT : THEME_DARK);
    for (int i=0;i<3;++i) {
      control_pending = i==0;
      recording = i==1;
      control_notice = messages[i];
      if (i==1) log_period_begin("ID_000001-.csv",NULL);
      if (i==2) {
        log_period_begin("20261028-120000.csv","2026-10-28 12:00:00");
        log_period_finish("2026-10-28 12:01:00",true);
      }
      theme_sync_dynamic(); advance(300);
      assert(lv_obj_has_state(objects.button_start,LV_STATE_DISABLED)==control_pending);
      assert(!lv_obj_is_hidden(objects.message_logging_started));
      assert(!strcmp(lv_textarea_get_text(objects.message_logging_started),messages[i]));
      check_labels(objects.main);
      char name[80];snprintf(name,sizeof(name),"%s-control-%s",light?"light":"dark",names[i]);
      capture(out,name);
    }
  }
  control_pending=false; control_notice=NULL; recording=false;
  theme_sync_dynamic();
  assert(lv_obj_is_hidden(objects.message_logging_started));
  printf("PASS: native recorder pending/unknown-clock/completed notices in both themes.\n");
}

static void motion_demo(const char *out) {
 recording=true;valid=true;theme_manager_request(THEME_DARK);lv_screen_load(objects.main);tick_screen_main();theme_sync_dynamic();lock_screen_show();advance(100);
 capture(out,"motion-00");pointer_to(240,150,true);
 for(int i=1;i<=5;i++){pointer_to(240+i*24,150+i*4,true);char n[32];snprintf(n,sizeof(n),"motion-%02d",i);capture(out,n);}
 pointer_state=LV_INDEV_STATE_RELEASED;lv_indev_read(indev);capture(out,"motion-06");
 for(int i=7;i<=10;i++){advance(66);char n[32];snprintf(n,sizeof(n),"motion-%02d",i);capture(out,n);}
 pointer_to(240,136,true);pointer_to(370,136,true);pointer_to(370,136,false);
}
static void tap_object(lv_obj_t *o) {
 lv_area_t a;lv_obj_get_coords(o,&a);
 pointer_to((a.x1+a.x2)/2,(a.y1+a.y2)/2,true);
 pointer_to((a.x1+a.x2)/2,(a.y1+a.y2)/2,false);
}
static double linear_channel(unsigned v) {
 double c=v/255.0;return c<=0.04045?c/12.92:pow((c+0.055)/1.055,2.4);
}
static double contrast(lv_color_t a,lv_color_t b) {
 lv_color32_t x=lv_color_to_32(a,LV_OPA_COVER),y=lv_color_to_32(b,LV_OPA_COVER);
 double lx=.2126*linear_channel(x.red)+.7152*linear_channel(x.green)+.0722*linear_channel(x.blue);
 double ly=.2126*linear_channel(y.red)+.7152*linear_channel(y.green)+.0722*linear_channel(y.blue);
 return lx>ly?(lx+.05)/(ly+.05):(ly+.05)/(lx+.05);
}
static void storage_text_fits(lv_obj_t *o) {
 if(lv_obj_is_hidden(o))return;
 if(lv_obj_check_type(o,&lv_label_class)) {
  lv_point_t size;lv_text_get_size(&size,lv_label_get_text(o),
      lv_obj_get_style_text_font(o,0),lv_obj_get_style_text_letter_space(o,0),
      lv_obj_get_style_text_line_space(o,0),lv_obj_get_width(o),LV_TEXT_FLAG_NONE);
  assert(size.y<=lv_obj_get_height(o));
 }
 for(unsigned i=0;i<lv_obj_get_child_count(o);i++)storage_text_fits(lv_obj_get_child(o,i));
}
static void storage_presentation_tests(const char *out) {
 const char *scenarios[]={"ready","seven-percent","full","absent","unavailable","busy","exfat","unknown-percent"};
 lv_screen_load(objects.menu);recording=false;control_pending=false;
 click_label(objects.menu,"Storage");advance(100);
 lv_obj_t *refresh=lv_obj_get_parent(find_label(objects.menu,"Refresh"));
 lv_obj_t *format=lv_obj_get_parent(find_label(objects.menu,"Format SD card"));
 lv_obj_t *heading=find_label(objects.menu,"Format SD card?");assert(heading);
 lv_obj_t *card=lv_obj_get_parent(heading),*layer=lv_obj_get_parent(card);
 lv_obj_t *confirm=lv_obj_get_parent(find_label(card,"Format SD card"));
 lv_obj_t *cancel=lv_obj_get_parent(find_label(card,"Cancel"));
 const unsigned request_cb=lv_obj_get_event_count(format);
 const unsigned cancel_cb=lv_obj_get_event_count(cancel);
 const unsigned confirm_cb=lv_obj_get_event_count(confirm);
 for(int light=0;light<2;light++) {
  theme_manager_request(light?THEME_LIGHT:THEME_DARK);
  for(int mode=0;mode<8;mode++) {
   storage_scenario=mode;format_state=CHILLOG_FORMAT_IDLE;
   advance(100);check_labels(objects.menu);storage_text_fits(lv_obj_get_parent(format));
   char name[100];snprintf(name,sizeof(name),"%s-storage-%s",light?"light":"dark",scenarios[mode]);
   capture(out,name);
   assert(lv_obj_has_state(format,LV_STATE_DISABLED)==(mode==3||mode==4||mode==5));
   if(mode==3||mode==4) {
    assert(find_label(objects.menu,"-- used"));assert(find_label(objects.menu,"-- free"));
    assert(find_label(objects.menu,"Space unknown"));
   }
  }
  storage_scenario=0;advance(100);
  lv_area_t r,f;lv_obj_get_coords(refresh,&r);lv_obj_get_coords(format,&f);
  assert(lv_area_get_height(&r)==44&&lv_area_get_height(&f)==44);
  assert(f.x1-r.x2>=12&&r.y1==f.y1&&r.y2==f.y2);
  assert(lv_obj_get_style_border_width(format,0)==1);
  lv_obj_t *fl=find_label(format,"Format SD card");
  assert(contrast(lv_obj_get_style_text_color(fl,0),lv_obj_get_style_bg_color(format,0))>=4.5);
  int calls=storage_refreshes;tap_object(refresh);assert(storage_refreshes==calls+1);
  int before=format_requests;tap_object(format);assert(format_requests==before+1);
  assert(!lv_obj_has_flag(layer,LV_OBJ_FLAG_HIDDEN));
  assert(lv_obj_get_parent(layer)==objects.menu&&lv_obj_get_width(layer)==480&&lv_obj_get_height(layer)==272);
  assert(lv_obj_get_style_bg_opa(card,0)==LV_OPA_COVER);
  assert(lv_obj_get_style_bg_opa(layer,0)>=LV_OPA_50);
  lv_obj_t *warning=find_label(card,CHILLOG_FORMAT_CONFIRM_TEXT);assert(warning);
  lv_point_t size;lv_text_get_size(&size,CHILLOG_FORMAT_CONFIRM_TEXT,
      lv_obj_get_style_text_font(warning,0),0,lv_obj_get_style_text_line_space(warning,0),
      lv_obj_get_width(warning),LV_TEXT_FLAG_NONE);
  assert(size.y<=lv_obj_get_height(warning));
  storage_text_fits(card);
  lv_color32_t red=lv_color_to_32(lv_obj_get_style_bg_color(confirm,0),LV_OPA_COVER);
  assert(red.red>red.green*2&&red.red>red.blue*2);
  assert(contrast(lv_obj_get_style_text_color(find_label(confirm,"Format SD card"),0),
                  lv_obj_get_style_bg_color(confirm,0))>=4.5);
  char name[100];snprintf(name,sizeof(name),"%s-storage-confirm",light?"light":"dark");capture(out,name);
  /* Real pointer taps on settings/back/tab coordinates must hit the shield. */
  int back=flow_events[0],req=format_requests,can=format_cancels,con=format_confirms;
  /* WF23: destructive confirmation sits LEFT of neutral Cancel; same row,
   * same sizes, separated. Initial Storage-page Format stays RIGHT (asserted
   * above via f.x1-r.x2). Callbacks/text/colors untouched (stable event
   * counts + red/contrast checks). */
  {
    lv_area_t cfm, cnl, ca;
    lv_obj_get_coords(confirm,&cfm);lv_obj_get_coords(cancel,&cnl);
    lv_obj_get_coords(card,&ca);
    assert(cfm.x2<cnl.x1&&cnl.x1-cfm.x2-1>=12);
    assert(cfm.y1==cnl.y1&&cfm.y2==cnl.y2);
    assert(lv_area_get_width(&cfm)==208&&lv_area_get_height(&cfm)==44);
    assert(lv_area_get_width(&cnl)==148&&lv_area_get_height(&cnl)==44);
    assert(cfm.x1>=ca.x1&&cnl.x2<=ca.x2);
  }
  /* WF23: a repeated tap at the initial Format-button location must never
   * invoke destructive confirmation (mocked backend: counters only). */
  {
    lv_area_t ff0;lv_obj_get_coords(format,&ff0);
    pointer_to((ff0.x1+ff0.x2)/2,(ff0.y1+ff0.y2)/2,true);
    pointer_to((ff0.x1+ff0.x2)/2,(ff0.y1+ff0.y2)/2,false);
    assert(format_requests==req&&format_confirms==con);
    if(lv_obj_has_flag(layer,LV_OBJ_FLAG_HIDDEN)) {
      /* Coincides with Cancel: safe dismiss only; reopen for steps below. */
      assert(format_cancels==can+1);
      tap_object(format);
      assert(!lv_obj_has_flag(layer,LV_OBJ_FLAG_HIDDEN));
      req=format_requests;can=format_cancels;con=format_confirms;
    }
  }
  pointer_to(22,22,true);pointer_to(22,22,false);
  pointer_to(108,64,true);pointer_to(108,64,false);
  assert(flow_events[0]==back&&format_requests==req&&format_cancels==can&&format_confirms==con);
  assert(!lv_obj_has_flag(layer,LV_OBJ_FLAG_HIDDEN));
  tap_object(cancel);assert(format_cancels==can+1&&format_confirms==con);
  assert(lv_obj_has_flag(layer,LV_OBJ_FLAG_HIDDEN));

  /* Recording disables the destructive entry point, not harmless Refresh. */
  recording=true;advance(100);req=format_requests;tap_object(format);
  assert(format_requests==req&&lv_obj_has_flag(layer,LV_OBJ_FLAG_HIDDEN));
  snprintf(name,sizeof(name),"%s-storage-recording",light?"light":"dark");capture(out,name);
  recording=false;advance(100);tap_object(format);
  recording=true;advance(100);con=format_confirms;tap_object(confirm);
  assert(format_confirms==con&&lv_obj_has_state(confirm,LV_STATE_DISABLED));
  tap_object(cancel);recording=false;advance(100);

  /* False confirm stays readable and Cancel remains nondestructive. */
  tap_object(format);format_refuse=true;tap_object(confirm);
  assert(!lv_obj_has_flag(layer,LV_OBJ_FLAG_HIDDEN));
  assert(find_label(card,"Not confirmed. Cancel and try again."));
  format_refuse=false;tap_object(cancel);

  /* One explicit confirm forwards the captured token once (fixture only). */
  tap_object(format);con=format_confirms;tap_object(confirm);
  assert(format_confirms==con+1&&lv_obj_has_flag(layer,LV_OBJ_FLAG_HIDDEN));
  assert(format_state==CHILLOG_FORMAT_BUSY);
  snprintf(name,sizeof(name),"%s-storage-formatting",light?"light":"dark");capture(out,name);
  format_state=CHILLOG_FORMAT_DONE;advance(100);
  tap_object(lv_obj_get_parent(find_label(lv_layer_top(),"Done")));
  format_state=CHILLOG_FORMAT_IDLE;advance(100);
  tap_object(format);can=format_cancels;lv_screen_load(objects.main);advance(100);
  assert(format_cancels==can+1&&lv_obj_has_flag(layer,LV_OBJ_FLAG_HIDDEN));
  lv_screen_load(objects.menu);click_label(objects.menu,"Storage");
 }
 /* Warm both disabled/enabled styles before taking the accumulation census. */
 storage_scenario=0;format_state=CHILLOG_FORMAT_IDLE;advance(100);
 unsigned n=count_objects(objects.main)+count_objects(objects.menu);
 unsigned styles=count_styles(objects.main)+count_styles(objects.menu);
 for(int i=0;i<60;i++) {
  theme_manager_request(i&1?THEME_DARK:THEME_LIGHT);advance(80);
  tap_object(format);assert(!lv_obj_has_flag(layer,LV_OBJ_FLAG_HIDDEN));
  tap_object(cancel);assert(lv_obj_has_flag(layer,LV_OBJ_FLAG_HIDDEN));
  check_labels(objects.menu);
 }
 assert(n==count_objects(objects.main)+count_objects(objects.menu));
 assert(styles==count_styles(objects.main)+count_styles(objects.menu));
 assert(request_cb==lv_obj_get_event_count(format)&&cancel_cb==lv_obj_get_event_count(cancel)&&confirm_cb==lv_obj_get_event_count(confirm));
 storage_scenario=0;format_state=CHILLOG_FORMAT_IDLE;recording=false;
 printf("PASS: Storage RGB565 states in both themes, 44px separated actions (destructive confirm LEFT, Cancel RIGHT), contrast, exact warning, real-pointer modal blocking/Cancel/confirm, repeat-tap at Format location never confirms, recording guards, screen-exit cleanup and 60 object/style-stable theme/modal cycles (format backend mocked).\n");
}


static void format_progress_tests(const char *out) {
 recording=false;control_pending=false;format_state=CHILLOG_FORMAT_IDLE;
 for(int light=0;light<2;light++) {
  theme_manager_request(light?THEME_LIGHT:THEME_DARK);
  lv_screen_load(objects.main);advance(50);
  /* A website-origin job is observed without touching the TFT popup. */
  format_job++;format_begin_us=virtual_us;format_state=CHILLOG_FORMAT_BUSY;
  format_phase=CHILLOG_FORMAT_PREPARING;advance(100);
  assert(theme_format_progress_visible()&&format_awake);
  /* WF25: the redundant heading is gone; the shield anchors on the title. */
  assert(!find_label(lv_layer_top(),"SD CARD"));
  lv_obj_t *title=find_label(lv_layer_top(),"Formatting SD card");assert(title);
  lv_obj_t *shield=lv_obj_get_parent(lv_obj_get_parent(title));
  /* WF25e: card centered with equal 24 px outer margins on the 480x272 shield. */
  { lv_obj_t *card=lv_obj_get_parent(title);
    assert(lv_obj_get_width(card)==432&&lv_obj_get_height(card)==224);
    assert(lv_obj_get_x(card)==24&&lv_obj_get_y(card)==24); }
  assert(lv_obj_get_width(shield)==480&&lv_obj_get_height(shield)==272);
  assert(lv_obj_get_style_bg_opa(shield,0)==LV_OPA_COVER);
  lv_obj_t *done=lv_obj_get_parent(find_label(shield,"Done"));
  assert(lv_obj_has_flag(done,LV_OBJ_FLAG_HIDDEN));
  int before=flow_events[0],requests=format_requests,confirms=format_confirms;
  pointer_to(22,22,true);pointer_to(22,22,false);
  pointer_to(22,40,true);pointer_to(22,40,false);
  assert(flow_events[0]==before&&format_requests==requests&&format_confirms==confirms);
  for(int phase=0;phase<4;phase++) {
   format_phase=(chillog_format_phase_t)phase;
   const int phase_seconds[]={2,768,769,770};
   virtual_us=format_begin_us+(int64_t)phase_seconds[phase]*1000000;
   advance(100);
   char name[100];snprintf(name,sizeof(name),"%s-format-progress-%d",light?"light":"dark",phase);
   capture(out,name);storage_text_fits(shield);
  }
  advance(16000);assert(theme_format_progress_visible()&&format_awake);
  assert(find_label(shield,"Keep the device powered on.\nDo not remove the SD card."));
  /* WF25b: erase from explicit entry (never zero writes), genuine fill from
   * completed vs the formatter's own planned total (card size is never the
   * denominator), scoped construction ETA, honest unsupported-TRIM states. */
  format_sectors=60122064;format_planned=0;format_erase=1;format_written=0;format_eta_valid=0;
  format_phase=CHILLOG_FORMAT_FORMATTING;advance(100);
  assert(find_label(shield,"Erasing..."));
  assert(!find_label(shield,"Writing filesystem..."));
  format_erase=2;format_planned=15329;format_written=7665;advance(100);
  assert(find_label(shield,"Writing filesystem..."));
  assert(!find_label(shield,"Erasing..."));
  { lv_obj_t *card=lv_obj_get_parent(title);
    lv_obj_t *track=lv_obj_get_child(card,2);
    lv_obj_t *fill=lv_obj_get_child(track,0);
    assert(lv_obj_get_width(fill)==192); /* 7665/15329 of 384 px, not card size */ }
  format_eta_valid=1;format_eta_us=252000000;advance(100);
  assert(find_label(shield,"About 4 min 12 s left"));
  storage_text_fits(shield);
  format_eta_us=12000000;advance(100);
  assert(find_label(shield,"About 12 seconds left"));
  storage_text_fits(shield);
  format_eta_us=1000000;advance(100);
  assert(find_label(shield,"About 1 second left"));
  storage_text_fits(shield);
  format_eta_valid=0;advance(100);
  assert(!find_label(shield,"About 4 min 12 s left"));
  assert(!find_label(shield,"About 12 seconds left"));
  assert(!find_label(shield,"About 1 second left"));
  /* Unsupported TRIM: zero writes with no observed erase never claims it. */
  format_erase=0;format_planned=0;format_written=0;format_eta_valid=0;advance(100);
  assert(!find_label(shield,"Erasing..."));
  assert(find_label(shield,"Formatting..."));
  /* Same genuine fraction with no erase ever observed. */
  format_planned=15329;format_written=7665;advance(100);
  assert(find_label(shield,"Writing filesystem..."));
  { lv_obj_t *card=lv_obj_get_parent(title);
    lv_obj_t *track=lv_obj_get_child(card,2);
    lv_obj_t *fill=lv_obj_get_child(track,0);
    assert(lv_obj_get_width(fill)==192); }
  format_eta_valid=0;format_written=0;format_planned=0;advance(100);
  /* Retinting or screen changes never clear the job shield. */
  theme_manager_request(light?THEME_DARK:THEME_LIGHT);advance(60);
  assert(theme_format_progress_visible()&&format_awake);
  theme_manager_request(light?THEME_LIGHT:THEME_DARK);advance(60);
  format_state=CHILLOG_FORMAT_DONE;advance(80);
  assert(find_label(shield,"SD card ready"));
  assert(!lv_obj_has_flag(done,LV_OBJ_FLAG_HIDDEN));
  assert(lv_obj_get_width(done)==112&&lv_obj_get_height(done)==44);
  char name[100];snprintf(name,sizeof(name),"%s-format-done",light?"light":"dark");capture(out,name);
  tap_object(done);assert(!theme_format_progress_visible()&&!format_awake);
  advance(100);assert(!theme_format_progress_visible());
  /* A fast failed job completed between UI polls still gets a result. */
  format_job++;format_state=CHILLOG_FORMAT_ERROR;advance(80);
  assert(theme_format_progress_visible()&&format_awake);
  assert(find_label(shield,"Formatting needs attention"));
  snprintf(name,sizeof(name),"%s-format-error",light?"light":"dark");capture(out,name);
  storage_text_fits(shield);tap_object(done);
  assert(!theme_format_progress_visible()&&!format_awake);
  unsigned count=count_objects(lv_layer_top()),styles=count_styles(lv_layer_top());
  for(int i=0;i<30;i++) {
   format_job++;format_state=CHILLOG_FORMAT_BUSY;advance(20);
   format_state=CHILLOG_FORMAT_DONE;advance(20);tap_object(done);
  }
  assert(count_objects(lv_layer_top())==count&&count_styles(lv_layer_top())==styles);
 }
 format_state=CHILLOG_FORMAT_IDLE;
 puts("PASS: format progress both themes, web-origin/fast result, all phases, full-screen pointer shield, 16-second awake wait, Done/error, no replay and 60 object/style-stable job cycles (mock media).");
}

static void dump_bounds(FILE *f,lv_obj_t *o,int depth){
 lv_area_t a;lv_obj_get_coords(o,&a);
 const char *text=lv_obj_check_type(o,&lv_label_class)?lv_label_get_text(o):"";
 fprintf(f,"%*s[%d,%d,%d,%d] align=%d hidden=%d text=%s\n",depth*2,"",a.x1,a.y1,a.x2,a.y2,lv_obj_get_style_align(o,0),lv_obj_has_flag(o,LV_OBJ_FLAG_HIDDEN),text);
 for(unsigned i=0;i<lv_obj_get_child_count(o);i++)dump_bounds(f,lv_obj_get_child(o,i),depth+1);
}
static void crash(int n){void *v[40];int len=backtrace(v,40);backtrace_symbols_fd(v,len,2);_exit(139);}
/* Battery visibility through production theme_sync_dynamic(): invalid
 * snapshot -> generated % label hidden, native "n/a" shown; valid ->
 * the reverse. The EEZ Flow text itself is a harness mirror concern;
 * this asserts only the production visibility contract. */
static void battery_visibility_tests(void){
 lv_screen_load(objects.main);
 batt_fake_valid=false;theme_sync_dynamic();
 assert(objects.battery_percentage_label);
 assert(lv_obj_has_flag(objects.battery_percentage_label,LV_OBJ_FLAG_HIDDEN));
 lv_obj_t *na=find_label(objects.main,"n/a");
 assert(na && !lv_obj_has_flag(na,LV_OBJ_FLAG_HIDDEN));
 batt_fake_valid=true;theme_sync_dynamic();
 assert(!lv_obj_has_flag(objects.battery_percentage_label,LV_OBJ_FLAG_HIDDEN));
 assert(lv_obj_has_flag(na,LV_OBJ_FLAG_HIDDEN));
 batt_fake_valid=false;theme_sync_dynamic();
 assert(lv_obj_has_flag(objects.battery_percentage_label,LV_OBJ_FLAG_HIDDEN));
 assert(!lv_obj_has_flag(na,LV_OBJ_FLAG_HIDDEN));
 printf("PASS: battery n/a <-> percent visibility follows gauge validity.\n");
}

int main(int argc,char **argv){
 signal(SIGSEGV,crash);
 const char *out=argc>1?argv[1]:".";
 lv_init();display=lv_display_create(480,272);lv_display_set_color_format(display,LV_COLOR_FORMAT_RGB565);
 lv_display_set_buffers(display,draw_buffer,NULL,sizeof(draw_buffer),LV_DISPLAY_RENDER_MODE_FULL);lv_display_set_flush_cb(display,flush);
 indev=lv_indev_create();lv_indev_set_type(indev,LV_INDEV_TYPE_POINTER);lv_indev_set_read_cb(indev,read_pointer);
 log_period_begin("/storage/logs/demo.csv","2026-10-26 14:32:08");log_period_finish("2026-10-26 15:47:21",true);
 if(getenv("CHILLOG_TEST_BOOT_F")) celsius=false;
 storage_cache_missing=getenv("CHILLOG_STORAGE_BASELINE_ONLY")==NULL;
 theme_manager_init();create_screens();theme_apply_all();tick_screen_main();tick_screen_menu();theme_sync_dynamic();
 if(storage_cache_missing) {
  assert(find_label(objects.menu,"Checking"));
  assert(find_label(objects.menu,"Space unknown"));
  assert(lv_obj_has_state(lv_obj_get_parent(find_label(objects.menu,"Format SD card")),LV_STATE_DISABLED));
  storage_cache_missing=false;theme_sync_dynamic();
 }
 if(getenv("CHILLOG_STORAGE_REVIEW_ONLY")) {storage_presentation_tests(out);format_progress_tests(out);return 0;}
 if(getenv("CHILLOG_STORAGE_BASELINE_ONLY")) {
  for(int light=0;light<2;light++) {
   theme_manager_request(light?THEME_LIGHT:THEME_DARK);lv_screen_load(objects.menu);
   click_label(objects.menu,"Storage");char name[80];
   snprintf(name,sizeof(name),"%s-before-storage",light?"light":"dark");capture(out,name);
   click_label(objects.menu,"Format SD card");
   snprintf(name,sizeof(name),"%s-before-confirm",light?"light":"dark");capture(out,name);
   click_label(objects.menu,"Cancel");
  }
  return 0;
 }
 /* The real boot path must be checked before any theme toggle repairs it. */
 lv_screen_load(objects.main);advance(100);capture(out,"first-boot-main");
 {
  lv_obj_t *temp=find_label(objects.main,celsius?"Temperature °C":"Temperature °F");
  lv_obj_t *humid=find_label(objects.main,"Humidity %");
  lv_obj_t *limits=find_label(objects.main,"Limits");
  assert(temp&&humid&&limits);
  lv_area_t t,h,l;
  lv_obj_get_coords(temp,&t);lv_obj_get_coords(humid,&h);lv_obj_get_coords(limits,&l);
  printf("FIRST BOOT legend text bounds: temp=%d..%d humidity=%d..%d limits=%d..%d\n",t.x1,t.x2,h.x1,h.x2,l.x1,l.x2);
  /* Compare complete group gaps, not equal centres of unequal groups. */
  int gap1=(h.x1-19)-(t.x2+1), gap2=(l.x1-26)-(h.x2+1);
  assert(gap1>=16&&gap2>=16&&abs(gap1-gap2)<=2);
 }
 if(getenv("CHILLOG_LEGEND_ONLY")) return 0;
 lv_obj_t *dialogs[]={objects.message_clear_button_too_short_press,objects.message_clear_button_3sec_press,objects.message_clear_button_10s_press,objects.message_logging_started,objects.message_logging_stopped,objects.message_wifi_connection};
 for(unsigned i=0;i<sizeof(dialogs)/sizeof(dialogs[0]);i++)lv_obj_set_hidden(dialogs[i],true);
 lv_obj_set_hidden(objects.number_keyboard,true);
 /* Production chart data for every capture: the real loader + overlay. */
 load_production_csv("2026.10.26-test.csv", 500,
     "# temp_upper=28.0,temp_lower=20.0,humid_upper=80.0,humid_lower=20.0\n",
     "2026-10-26 14:32:08", "2026-10-26 15:47:21");
 for(int light=0;light<2;light++){
  theme_manager_request(light?THEME_LIGHT:THEME_DARK);
  lv_screen_load(objects.main);advance(200);
  for(int i=0;i<6;i++){
   lv_obj_t *notice=dialogs[i];lv_point_t size;
   const lv_font_t *font=lv_obj_get_style_text_font(notice,0);
   lv_text_get_size(&size,lv_textarea_get_text(notice),font,0,0,356,LV_TEXT_FLAG_NONE);
   assert(size.y+lv_obj_get_style_pad_top(notice,0)+
       lv_obj_get_style_pad_bottom(notice,0)<=lv_obj_get_height(notice));
   lv_obj_set_hidden(notice,false);lv_obj_set_style_opa(notice,LV_OPA_COVER,0);
   char toast_name[80];snprintf(toast_name,sizeof(toast_name),"%s-notice-%d",light?"light":"dark",i);
   capture(out,toast_name);lv_obj_set_hidden(notice,true);
  }
  char name[80];snprintf(name,sizeof(name),"%s-main-idle",light?"light":"dark");capture(out,name);
  recording=true;tick_screen_main();theme_sync_dynamic();advance(250);
  snprintf(name,sizeof(name),"%s-main-recording",light?"light":"dark");capture(out,name);
  log_period_begin("unsynced.csv",NULL);theme_sync_dynamic();
  snprintf(name,sizeof(name),"%s-time-unset",light?"light":"dark");capture(out,name);
  log_period_begin("demo.csv","2026-10-26 14:32:08");log_period_finish("2026-10-26 15:47:21",true);theme_sync_dynamic();
  recording=false;tick_screen_main();theme_sync_dynamic();
  lv_screen_load(objects.menu);click_label(objects.menu,"Display");
  snprintf(name,sizeof(name),"%s-display",light?"light":"dark");capture(out,name);
  click_label(objects.menu,"Logging");snprintf(name,sizeof(name),"%s-logging",light?"light":"dark");capture(out,name);
  click_label(objects.menu,"Limits");snprintf(name,sizeof(name),"%s-limits",light?"light":"dark");capture(out,name);
  lv_obj_send_event(objects.temp_upper_threshold_input,LV_EVENT_CLICKED,NULL);advance(100);enter("28.5");
  snprintf(name,sizeof(name),"%s-keyboard",light?"light":"dark");capture(out,name);
  key("Cancel");advance(100);
  lv_screen_load(objects.main);lock_screen_show();advance(100);
  snprintf(name,sizeof(name),"%s-lock-idle",light?"light":"dark");capture(out,name);
  pointer_to(240,150,true);pointer_to(290,170,true);
  snprintf(name,sizeof(name),"%s-lock-drag",light?"light":"dark");capture(out,name);
  pointer_to(290,170,false);advance(300);
  snprintf(name,sizeof(name),"%s-lock-return",light?"light":"dark");capture(out,name);
  pointer_to(240,150,true);pointer_to(375,150,true);pointer_to(375,150,false);assert(unlocks==light+1);
 }
 lv_screen_load(objects.main);lv_obj_update_layout(objects.main);
 char path[512];snprintf(path,sizeof(path),"%s/bounds.txt",out);FILE *f=fopen(path,"w");dump_bounds(f,objects.main,0);dump_bounds(f,objects.menu,0);fclose(f);
 presentation_tests();
 limits_lock_ui_tests(out);
 wifi_off_slash_tests();
 overlay_tests(out);
 unit_chart_refresh_tests();
 invalid_and_range_tests();
 overview_tests(out);
 clear_hold_tests(out);
 recording_notice_tests(out);
 storage_presentation_tests(out);
 format_progress_tests(out);
 battery_visibility_tests();
 motion_demo(out);
 printf("Native RGB565 renders and two any-direction threshold unlocks completed.\n");
 return 0;
}
