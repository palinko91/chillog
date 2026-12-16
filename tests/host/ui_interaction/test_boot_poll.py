"""WF17 boot-loop regression: runtime poll lifecycle on production code.

Compiles the production handoff path (chart_manager.c + log_period.c +
app_flow_glue.cpp + real Flow/LVGL) with the STRICT host queue fixture
(NULL handle aborts, like target FreeRTOS configASSERT). Disposable /tmp
fixtures only. No ESP-IDF, no hardware.

Asserts the two lifecycle states the source-text guard alone cannot prove:
(1) chart_handoff_poll() with never-created queues returns (pre-fix code
aborts the test binary here, mirroring the device boot loop); (2) normal
polling after queue creation publishes the worker result, then idles.
"""
from pathlib import Path
import argparse
import os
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

flags = ['-std=c11', '-D_GNU_SOURCE', '-DLV_CONF_SKIP', '-DLV_KCONFIG_IGNORE',
         '-DLV_LVGL_H_INCLUDE_SIMPLE', '-DLV_COLOR_DEPTH=16',
         '-DLV_USE_STDLIB_MALLOC=1', '-DLV_USE_STDLIB_STRING=1',
         '-DLV_USE_STDLIB_SPRINTF=1', '-DLV_FONT_MONTSERRAT_12=1',
         '-DLV_FONT_MONTSERRAT_14=1', '-DLV_FONT_MONTSERRAT_16=1',
         '-DLV_FONT_MONTSERRAT_18=1', '-DLV_FONT_MONTSERRAT_32=1',
         '-DLV_USE_SNAPSHOT=1', '-O1', '-g', '-ffunction-sections',
         '-fdata-sections', '-fsanitize=address,undefined',
         '-fno-omit-frame-pointer', '-Werror=implicit-function-declaration',
         '-I' + str(repo / 'main'), '-I' + str(repo / 'main/ui'),
         '-I' + str(here / 'stubs'), '-I' + str(build / 'compat'),
         '-I' + str(lv), '-I' + str(lv / 'include'),
         '-I' + str(lv / 'include/lvgl')]
images = sorted((repo / 'main/ui').glob('ui_image_*.c'))
with tempfile.TemporaryDirectory(prefix='chillog-bootpoll-') as d:
    root = Path(d)
    objs = []
    plan = [
        (repo / 'main/ui/eez-flow.cpp', []),
        (repo / 'main/ui/ui.c', []),
        (repo / 'main/ui/images.c', []),
        (repo / 'main/ui/screens.c', []),
        (repo / 'main/ui/vars.c', []),
        (repo / 'main/chart_manager.c', ['-Dfopen=bp_test_fopen']),
        (repo / 'main/live_feed.c', []),
        (repo / 'main/log_period.c', []),
        (repo / 'main/storage_logic.c', []),
        (here / 'app_storage_host.c', []),
        (repo / 'main/app_flow_glue.cpp',
         ['-DSTORAGE_BASE_PATH="/tmp/chillog-bootpoll-fs"']),
        (repo / 'main/catalog_publish.cpp', []),
        (repo / 'main/app_resources.c', []),
        (here / 'test_boot_poll.c', []),
    ]
    for path, extra in plan + [(p, []) for p in images]:
        obj = root / (path.stem + '.o')
        use_flags = list(flags)
        if path.suffix == '.cpp':
            use_flags = [f for f in use_flags if f not in
                         ('-std=c11', '-Werror=implicit-function-declaration')]
            use_flags.append('-std=gnu++17')
        # Unchanged packed 32-bit EEZ target assets are not 8-byte aligned
        # for the x86 host ABI. Limit this exception to generated TUs;
        # handwritten app code retains alignment + all other ASan/UBSan.
        if path.name in ('eez-flow.cpp', 'ui.c', 'screens.c'):
            use_flags.append('-fno-sanitize=alignment')
        result = subprocess.run(['gcc', *use_flags, *extra, '-c', str(path),
                                 '-o', str(obj)], capture_output=True, text=True)
        if result.returncode:
            raise RuntimeError(str(path) + '\n' + result.stderr)
        objs.append(obj)
    subprocess.run(['gcc', *flags, *[str(o) for o in objs],
                    str(build / 'liblvgl.a'),
                    '-Wl,--gc-sections', '-lm', '-pthread', '-lstdc++',
                    '-o', str(root / 'bootpoll')], check=True)
    subprocess.run([str(root / 'bootpoll')], check=True,
                   env=dict(os.environ, ASAN_OPTIONS='detect_leaks=0',
                            UBSAN_OPTIONS='halt_on_error=1'))
print("PASS: WF17 boot-poll runtime gates (pre-creation + post-creation).")
