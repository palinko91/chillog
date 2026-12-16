"""WF15 live/history gates: production ownership + immutability.
No target FS or recordings; disposable host tmpfiles + pthreads only.
"""
from pathlib import Path
import argparse, os, re, subprocess, tempfile
p=argparse.ArgumentParser()
_here_default = Path(__file__).resolve().parent
p.add_argument('--repo',type=Path,required=False, default=_here_default.parents[2])
p.add_argument('--build',type=Path,required=True)
args=p.parse_args()
repo=args.repo.resolve();build=args.build.resolve()
lv=(repo/'components/lvgl').resolve()
here=Path(__file__).resolve().parent
# Static ownership gates: live ring owns new samples; the view is conditional
# (history is frozen by construction, not by skipping refreshes); browsing a
# saved file never writes the settings/alert variables; the sensor task only
# rebuilds the chart while showing live.
cm=(repo/'main/chart_manager.c').read_text()
add=re.search(r'esp_err_t chart_manager_add_point.*?^}', cm, re.S|re.M).group(0)
assert 'live_feed_append' in add, "new samples must advance the shared live feed"
assert re.search(r'if\s*\(\s*s_showing_live\s*\)', add), \
    "view append must be conditional on showing live"
for fn in ('esp_err_t chart_manager_apply_staged\\(uint32_t gen\\)',
           'esp_err_t chart_manager_load_csv\\(const char \\*filename\\)'):
    m=re.search(fn + r'.*?^}', cm, re.S|re.M)
    assert m, fn + " not found"
    assert 'set_var_' not in m.group(0), \
        fn + ": browsing must never write settings/alert variables"
actions=(repo/'main/ui/actions.cpp').read_text()
assert 'chart_manager_is_showing_live' in actions, \
    "sensor task must gate chart rebuilds on the live view"
recorder=(repo/'main/recorder.c').read_text()
assert 'log_period_active_renamed' in recorder, \
    "stop-poll path must follow the temp-to-final rename"
print("PASS: WF15 static gates (live ring, conditional view, no var writes).")
flags=['-std=c11','-D_GNU_SOURCE','-DLV_CONF_SKIP','-DLV_KCONFIG_IGNORE',
       '-DLV_LVGL_H_INCLUDE_SIMPLE','-ffunction-sections','-fdata-sections',
       '-fsanitize=address,undefined','-fno-omit-frame-pointer','-g',
       '-Werror=implicit-function-declaration',
       '-I'+str(repo/'main'),'-I'+str(here/'stubs'),'-I'+str(build/'compat'),
       '-I'+str(lv),'-I'+str(lv/'include'),'-I'+str(lv/'include/lvgl')]
with tempfile.TemporaryDirectory(prefix='chillog-live-history-') as d:
    root=Path(d)
    subprocess.run(['gcc',*flags,'-Dfopen=chillog_test_fopen','-c',
                    str(repo/'main/chart_manager.c'),'-o',str(root/'chart.o')],check=True)
    subprocess.run(['gcc',*flags,'-c',
                    str(repo/'main/storage_logic.c'),'-o',str(root/'storage_logic.o')],check=True)
    subprocess.run(['gcc',*flags,'-c',
                    str(repo/'main/live_feed.c'),'-o',str(root/'live_feed.o')],check=True)
    subprocess.run(['gcc',*flags,str(root/'chart.o'),str(root/'live_feed.o'),str(root/'storage_logic.o'),str(repo/'main/log_period.c'),
                    str(here/'test_live_history.c'),str(build/'liblvgl.a'),
                    '-Wl,--gc-sections','-lm','-pthread','-o',str(root/'livehist')],check=True)
    subprocess.run([str(root/'livehist')],check=True,
                    env=dict(os.environ,ASAN_OPTIONS='detect_leaks=0'))
print("PASS: WF15 live/history runtime gates (frozen view, catch-up, limits, rename, cap).")
