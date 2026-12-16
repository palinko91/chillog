/* The production CSV loader is compiled, not reimplemented. fopen is the
 * only filesystem fixture; all files here are disposable host tmpfiles. */
#include "chart_manager.h"
#include "log_period.h"
#include <assert.h>
#include <string.h>
#include <stdio.h>
static FILE *prepared;
FILE *chillog_test_fopen(const char *path, const char *mode) {
  assert(!strcmp(mode,"r"));assert(strstr(path,"/storage/logs/"));
  FILE *f=prepared;prepared=NULL;return f;
}
static float upper, lower, humid_upper, humid_lower;
void set_var_temp_upper_threshold(float v){upper=v;}
void set_var_temp_lower_threshold(float v){lower=v;}
void set_var_humidity_upper_threshold(float v){humid_upper=v;}
void set_var_humidity_lower_threshold(float v){humid_lower=v;}
void set_var_temp_threshold_enabled(bool v){}
void set_var_humidity_threshold_enabled(bool v){}
float get_var_temp_upper_threshold(void){return upper;}
float get_var_temp_lower_threshold(void){return lower;}
float get_var_humidity_upper_threshold(void){return humid_upper;}
float get_var_humidity_lower_threshold(void){return humid_lower;}
bool get_var_temp_threshold_enabled(void){return false;}
bool get_var_humidity_threshold_enabled(void){return false;}
static void data(bool thresholds) {
  prepared=tmpfile();assert(prepared);
  log_period_write(prepared,false,"2026-10-26 00:00:00");
  if(thresholds)fputs("# temp_upper=28.75,temp_lower=-5.25,humid_upper=81.75,humid_lower=19.5\n",prepared);
  fputs("timestamp,temp,humidity,temp_alert,humid_alert\n",prepared);
  for(int i=0;i<1901;i++)fprintf(prepared,"2026-10-26 %02d:%02d:%02d,23.1,53,,\n",i/3600,i/60%60,i%60);
  log_period_write(prepared,true,"2026-10-26 00:32:00");rewind(prepared);
}
int main(void){
  for(int has_limits=0;has_limits<2;has_limits++){
    data(has_limits);assert(chart_manager_load_csv("test.csv")==ESP_OK);
    // 1901 rows no longer stop at the first 500: the overview spans the
    // whole period within the point cap, endpoints exact, period labels and
    // recorded limits intact.
    int n=chart_manager_get_point_count();
    assert(n>0&&n<=500);
    assert(chart_manager_is_overview());
    assert(chart_manager_get_source_rows()==1901);
    assert(!strcmp(chart_manager_get_points()[0].timestamp,"2026-10-26 00:00:00"));
    assert(!strcmp(chart_manager_get_points()[n-1].timestamp,"2026-10-26 00:31:40"));
    assert(chart_manager_has_thresholds()==(bool)has_limits);
    char text[160];log_period_format(text,sizeof(text));
    assert(strstr(text,"End   2026-10-26 00:32:00"));
    if(has_limits){
      // WF15: recorded limits publish into the view snapshot; the settings
      // variables are never rewritten by loading a file.
      assert(upper==0.0f&&lower==0.0f&&humid_upper==0.0f&&humid_lower==0.0f);
      bool te=false,he=false;float tu=0,tl=0,hu=0,hl=0;
      chart_manager_view_thresholds(&te,&tu,&tl,&he,&hu,&hl);
      assert(te&&tu==28.75f&&tl==-5.25f&&he&&hu==81.75f&&hl==19.5f);
    }
  }
  puts("PASS: production CSV loader, overview within cap spanning the full recording, end metadata past row 500, metadata does not enable threshold overlays, decimal threshold round-trip.");
}
