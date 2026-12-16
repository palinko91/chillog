"""WF15b recorder gates: control off the UI task, exactly-once, no-drop.
No target FS or recordings; disposable host tmpdir + real stdio only.
"""
from pathlib import Path
import argparse
import os
import re
import subprocess
import tempfile

p = argparse.ArgumentParser()
_here_default = Path(__file__).resolve().parent
p.add_argument('--repo', type=Path, required=False,
               default=_here_default.parents[2])
p.add_argument('--build', type=Path, required=True)
args = p.parse_args()
repo = args.repo.resolve()
build = args.build.resolve()
lv = (repo / 'components/lvgl').resolve()
here = Path(__file__).resolve().parent

# Static gates: the button callbacks perform no filesystem work (open,
# flush, close, rename, mkdir, scans all live in recorder_exec_*); the
# sensor task drains commands and posts completions; the ui_tick poll
# applies them.
actions = (repo / 'main/ui/actions.cpp').read_text()
START_FN = r'void action_start_logging\(lv_event_t \*e\)'
STOP_FN = r'void action_stop_logging\(lv_event_t \*e\)'
FS_CALLS = (r'\bfopen\s*\(|\bfflush\s*\(|\bfclose\s*\(|\brename\s*\(|'
            r'\bmkdir\s*\(|\bopendir\s*\(|\bremove\s*\(')
for fn in (START_FN, STOP_FN):
    m = re.search(fn + r'.*?^}', actions, re.S | re.M)
    assert m, fn + " not found"
    body = m.group(0)
    assert not re.search(FS_CALLS, body), \
        fn + ": UI callback must not touch the filesystem"
    assert 'recorder_submit' in body, fn + ": must enqueue, not execute"
sensor = re.search(r'static void sensor_update_task.*?^}',
                   actions, re.S | re.M).group(0)
assert 'recorder_take' in sensor and 'recorder_complete' in sensor, \
    "sensor task must drain commands and post completions"
recorder_src = (repo / 'main/recorder.c').read_text() + \
    (repo / 'main/recorder.h').read_text()
assert 'xQueueOverwrite' not in recorder_src, \
    "no latest-wins overwrite on control queues"
mainc = (repo / 'main/main.c').read_text()
assert 'recorder_poll()' in mainc, "ui_tick must apply recorder completions"
print("PASS: WF15b static gates (FS in exec, enqueue/poll wiring).")

flags = ['-std=c11', '-D_GNU_SOURCE', '-DLV_CONF_SKIP', '-DLV_KCONFIG_IGNORE',
         '-DLV_LVGL_H_INCLUDE_SIMPLE', '-ffunction-sections',
         '-fdata-sections', '-fsanitize=address,undefined',
         '-fno-omit-frame-pointer', '-g',
         '-Werror=implicit-function-declaration',
         '-I' + str(repo / 'main'), '-I' + str(here / 'stubs'),
         '-I' + str(build / 'compat'),
         '-I' + str(lv), '-I' + str(lv / 'include'),
         '-I' + str(lv / 'include/lvgl')]
with tempfile.TemporaryDirectory(prefix='chillog-recorder-') as d:
    root = Path(d)
    subprocess.run(['gcc', *flags, '-c',
                    str(repo / 'main/chart_manager.c'),
                    '-o', str(root / 'chart.o')], check=True)
    subprocess.run(['gcc', *flags, '-c',
                    str(repo / 'main/storage_logic.c'),
                    '-o', str(root / 'storage_logic.o')], check=True)
    subprocess.run(['gcc', *flags, '-c',
                    str(repo / 'main/live_feed.c'),
                    '-o', str(root / 'live_feed.o')], check=True)
    subprocess.run(['gcc', *flags, str(root / 'chart.o'),
                    str(root / 'live_feed.o'),
                    str(root / 'storage_logic.o'),
                    str(repo / 'main/recorder.c'),
                    str(repo / 'main/log_period.c'),
                    str(repo / 'main/log_session.c'),
                    str(here / 'test_recorder.c'), str(build / 'liblvgl.a'),
                    '-Wl,--gc-sections', '-lm', '-pthread',
                    '-o', str(root / 'recorder')], check=True)
    subprocess.run([str(root / 'recorder')], check=True,
                   env=dict(os.environ, ASAN_OPTIONS='detect_leaks=0',
                            CHILLOG_RECORDER_TEST_DIR=str(root / 'files')))
print("PASS: WF15b recorder runtime gates (pending/exec/poll/failure).")
