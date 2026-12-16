"""WF13 handoff gates: production loader + period snapshot ownership.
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
# Static ownership gates: worker must make no LVGL calls; UI poll no FS.
glue=(repo/'main/app_flow_glue.cpp').read_text()
m=re.search(r'static void chart_load_worker\(.*?^\}', glue, re.S|re.M)
assert m, "chart_load_worker not found"
worker=m.group(0)
assert not re.search(r'\blv_\w+|lvgl_port_\w+|lv_async_call|set_var_\w+|log_period_select', worker), \
    f"worker must not call LVGL/UI/period-globals: {worker[:400]}"
poll=re.search(r'void chart_handoff_poll\(.*?^\}', glue, re.S|re.M).group(0)
assert not re.search(r'\bfopen\s*\(|\bfseek\s*\(|\bfread\s*\(|\bfwrite\s*\(|\bopendir', poll), \
    "UI publication path must not read the filesystem"
assert 'log_period_select' not in poll, "UI poll must use snapshot apply, not select"
# WF17 boot-loop regression: the UI tick runs from boot while the handoff
# queues are created lazily on first saved-selection request. The poll must
# NULL-guard s_result_queue before any xQueueReceive (target FreeRTOS asserts
# on NULL and the device boot-loops with an empty file list).
assert re.search(r'if\s*\(\s*!s_result_queue\s*\)', poll), \
    "chart_handoff_poll must NULL-guard s_result_queue (WF17 boot-loop fix)"
cm=(repo/'main/chart_manager.c').read_text()
run=re.search(r'esp_err_t chart_manager_run_pending_load.*?^\}', cm, re.S|re.M).group(0)
assert not re.search(r'\blv_\w+|lvgl_port_\w+|lv_async_call|set_var_\w+|log_period_select', run), \
    "worker scan must not call LVGL/UI/period-globals"
app=re.search(r'esp_err_t chart_manager_apply_staged.*?^\}', cm, re.S|re.M).group(0)
assert not re.search(r'\bfopen\s*\(|\bfseek\s*\(|\bfread\s*\(|\bfwrite\s*\(', app), \
    "UI apply must not touch the filesystem"
print("PASS: WF13 static gates (worker no-LVGL, UI no-FS, snapshot handoff).")
flags=['-std=c11','-D_GNU_SOURCE','-DLV_CONF_SKIP','-DLV_KCONFIG_IGNORE',
       '-DLV_LVGL_H_INCLUDE_SIMPLE','-ffunction-sections','-fdata-sections',
       '-fsanitize=address,undefined','-fno-omit-frame-pointer','-g',
       '-Werror=implicit-function-declaration',
       '-I'+str(repo/'main'),'-I'+str(here/'stubs'),'-I'+str(build/'compat'),
       '-I'+str(lv),'-I'+str(lv/'include'),'-I'+str(lv/'include/lvgl')]
with tempfile.TemporaryDirectory(prefix='chillog-handoff-') as d:
    root=Path(d)
    subprocess.run(['gcc',*flags,'-Dfopen=chillog_test_fopen','-c',
                    str(repo/'main/chart_manager.c'),'-o',str(root/'chart.o')],check=True)
    subprocess.run(['gcc',*flags,'-c',
                    str(repo/'main/storage_logic.c'),'-o',str(root/'storage_logic.o')],check=True)
    subprocess.run(['gcc',*flags,'-c',
                    str(repo/'main/live_feed.c'),'-o',str(root/'live_feed.o')],check=True)
    subprocess.run(['gcc',*flags,str(root/'chart.o'),str(root/'live_feed.o'),str(root/'storage_logic.o'),str(repo/'main/log_period.c'),
                    str(here/'test_chart_handoff.c'),str(build/'liblvgl.a'),
                    '-Wl,--gc-sections','-lm','-pthread','-o',str(root/'handoff')],check=True)
    subprocess.run([str(root/'handoff')],check=True,
                    env=dict(os.environ,ASAN_OPTIONS='detect_leaks=0'))
print("PASS: WF13 handoff runtime gates (pairing/stale/cancel/pressure/stress).")
