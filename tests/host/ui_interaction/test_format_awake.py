"""Execute the production inactivity/temporary-awake functions with a virtual
clock and mocked backlight/lock. No SDK, hardware or format operation."""
from pathlib import Path
import argparse, subprocess, tempfile
p=argparse.ArgumentParser(description=__doc__)
p.add_argument('--repo',type=Path,required=True)
a=p.parse_args(); source=(a.repo/'main/main.c').read_text()
def function(name):
    pos=source.index(name+'('); begin=source.rfind('\n',0,pos)+1
    start=source.index('{',pos);depth=1;i=start+1
    while depth:
        depth+=(source[i]=='{')-(source[i]=='}');i+=1
    return source[begin:i]
unit=r'''
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#define ESP_LOGI(...) ((void)0)
#define CHILLOG_FORMAT_BUSY 2
static bool s_screen_locked,s_screen_awake_while_locked,s_format_display_inhibit;
static bool preference,powered=true;
static int locks,state;
static int64_t now,s_last_touch_time;
int64_t esp_timer_get_time(void){return now;}
int app_format_state(void){return state;}
bool get_var_screen_always_on(void){return preference;}
void display_set_power(bool on){powered=on;}
void lvgl_port_lock(int n){(void)n;}
void lvgl_port_unlock(void){}
void lock_screen_show(void){locks++;}
'''+function('inactivity_timer_cb')+'\n'+function('app_format_keep_display_awake')+r'''
int main(void){
 now=1000000;app_format_keep_display_awake(true);
 now+=20000000;inactivity_timer_cb(0);
 assert(powered&&!s_screen_locked&&locks==0&&!preference);
 app_format_keep_display_awake(false);int64_t released=now;
 now+=14900000;inactivity_timer_cb(0);assert(!s_screen_locked);
 now+=200000;inactivity_timer_cb(0);assert(s_screen_locked&&!powered&&locks==1);
 assert(s_last_touch_time==released);
 /* A web-origin job can wake a locked screen without unlocking it. */
 app_format_keep_display_awake(true);assert(powered&&s_screen_locked);
 now+=120000000;inactivity_timer_cb(0);assert(powered&&locks==1);
 app_format_keep_display_awake(false);assert(!powered&&s_screen_locked);
 /* The controller closes the gap before the UI sees a new job. */
 s_screen_locked=false;state=CHILLOG_FORMAT_BUSY;now+=30000000;
 inactivity_timer_cb(0);assert(!s_screen_locked&&locks==1);
 state=0;preference=true;now+=30000000;inactivity_timer_cb(0);
 assert(!s_screen_locked&&preference);
 app_format_keep_display_awake(true);app_format_keep_display_awake(false);
 assert(preference); /* saved Always On never rewritten */
 return 0;
}
'''
with tempfile.TemporaryDirectory(prefix='chillog-format-awake-') as d:
    root=Path(d);(root/'test.c').write_text(unit)
    subprocess.run(['gcc','-std=c11','-Wall','-Wextra','-Werror',str(root/'test.c'),'-o',str(root/'test')],check=True)
    subprocess.run([str(root/'test')],check=True)
print('PASS: production inactivity/awake functions: long BUSY/result wait, fresh timeout, web-locked restoration, saved Always On preserved.')
