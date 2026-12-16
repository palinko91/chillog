"""Compile real native Start/Stop + EEZ + recorder + view ownership together.
Only hardware, time and the sensor loop's command execution are fixtures.
--baseline permits demonstrating regressions against the unpatched source.
"""
from pathlib import Path
import argparse
import os
import subprocess
import tempfile

p = argparse.ArgumentParser()
p.add_argument('--repo', type=Path, default=Path(__file__).resolve().parents[3])
p.add_argument('--build', type=Path, required=True)
p.add_argument('--baseline', action='store_true')
p.add_argument('--case', action='append')
a = p.parse_args()
repo, build = a.repo.resolve(), a.build.resolve()
here = repo / 'tests/host/ui_interaction'
out = build / 'device-state'
out.mkdir(parents=True, exist_ok=True)
compat = out / 'compat'
compat.mkdir(exist_ok=True)
fixture = tempfile.TemporaryDirectory(prefix='chillog-state-')
(compat / 'esp_system.h').write_text('#pragma once\n')
(compat / 'esp_lvgl_port.h').write_text('''#pragma once
#include <stdbool.h>
static inline bool lvgl_port_lock(unsigned wait) {(void)wait;return true;}
static inline void lvgl_port_unlock(void) {}
''')
# These task helpers are not executed: native actions enqueue only. The real
# chart worker uses the canonical queue/pthread stubs.
(compat / 'device_task_extra.h').write_text('''#include "freertos/task.h"
#ifndef pdMS_TO_TICKS
#define pdMS_TO_TICKS(ms) (ms)
#endif
static inline void vTaskDelay(unsigned ticks) {(void)ticks;}
''')
flags = ['-std=c11', '-D_GNU_SOURCE', '-DLV_CONF_SKIP', '-DLV_KCONFIG_IGNORE',
         '-DLV_LVGL_H_INCLUDE_SIMPLE', '-DLV_COLOR_DEPTH=16',
         '-DLV_USE_STDLIB_MALLOC=1', '-DLV_USE_STDLIB_STRING=1',
         '-DLV_USE_STDLIB_SPRINTF=1', '-DLV_FONT_MONTSERRAT_12=1',
         '-DLV_FONT_MONTSERRAT_14=1', '-DLV_FONT_MONTSERRAT_16=1',
         '-DLV_FONT_MONTSERRAT_18=1', '-DLV_FONT_MONTSERRAT_32=1',
         '-DLV_USE_SNAPSHOT=1', '-O1', '-g', '-ffunction-sections', '-fdata-sections',
         '-fsanitize=address,undefined', '-fno-omit-frame-pointer',
         '-Werror=implicit-function-declaration',
         '-I'+str(compat), '-I'+str(here/'stubs'),
         '-I'+str(repo/'tests/host/sht45/stubs'), '-I'+str(build/'compat'),
         '-I'+str(repo/'main'), '-I'+str(repo/'main/ui'),
         '-I'+str(repo/'components/lvgl'), '-I'+str(repo/'components/lvgl/include'),
         '-I'+str(repo/'components/lvgl/include/lvgl')]
if not a.baseline:
    flags += ['-DDEVICE_STATE_BIND']
plan = [
    ('main/ui/eez-flow.cpp', []), ('main/ui/ui.c', []),
    ('main/ui/screens.c', []), ('main/ui/images.c', []), ('main/ui/vars.c', []),
    ('main/ui/actions.cpp', ['-Dtime=device_test_time', '-Dremove=device_test_remove',
                             '-Dopendir=device_test_opendir',
                             '-include', str(compat/'device_task_extra.h')]),
    ('main/recorder.c', ['-Dtime=device_test_time']), ('main/log_period.c', []),
    ('main/log_session.c', []),
    ('main/storage_logic.c', []),
    ('tests/host/ui_interaction/app_storage_host.c', []),
    ('main/chart_manager.c', ['-Dfopen=device_test_fopen']),
    ('main/live_feed.c', []),
    ('main/app_flow_glue.cpp', ['-DSTORAGE_BASE_PATH="'+fixture.name+'"',
                               '-Dopendir=device_test_opendir',
                               '-Dstat=device_test_stat']),
    ('main/catalog_publish.cpp', []),
    ('main/app_resources.c', []),
    ('tests/host/ui_interaction/test_device_state.c', ['-DTEST_DIR="'+fixture.name+'"']),
]
plan += [(str(f.relative_to(repo)), []) for f in sorted((repo/'main/ui').glob('ui_image_*.c'))]
objs=[]
for rel, extra in plan:
    obj = out / (rel.replace('/', '_')+'.o')
    use_flags = list(flags)
    if rel.endswith('.cpp'):
        use_flags = [f for f in use_flags if f not in
                     ('-std=c11', '-Werror=implicit-function-declaration')]
        use_flags.append('-std=gnu++17')
    # Unchanged EEZ embeds a packed 32-bit target asset image. Its host-only
    # pointer-alignment mismatch is outside this state fix. Keep all other
    # UBSan/ASan checks, including alignment in handwritten application code.
    if rel in ('main/ui/eez-flow.cpp', 'main/ui/ui.c', 'main/ui/screens.c'):
        use_flags.append('-fno-sanitize=alignment')
    result = subprocess.run(['gcc', *use_flags, *extra, '-c', str(repo/rel),
                             '-o', str(obj)], capture_output=True, text=True)
    if result.returncode:
        raise RuntimeError(rel + '\n' + result.stderr)
    objs.append(obj)
binary=out/'device_state'
subprocess.run(['gcc', *flags, *map(str, objs), str(build/'liblvgl.a'),
                '-Wl,--gc-sections', '-lm', '-pthread', '-lstdc++', '-o', str(binary)], check=True)
cases=a.case or ['pending-start','return-period','stop-live','failed-start','stale-to-live',
                'pending-stop','stop-history','pending-selection-refresh','unknown-clock','real-nav',
                'no-ui-directory-scan','loading-header','storage-refresh-after-delete',
                'axis-live-saved-consistent','sd-scoped-delete','format-drain-delete',
                'limits-lock']
for case in cases:
    subprocess.run([str(binary),case],check=True,
                   env=dict(os.environ,TZ='UTC',ASAN_OPTIONS='detect_leaks=0',
                            UBSAN_OPTIONS='halt_on_error=1'))
fixture.cleanup()
