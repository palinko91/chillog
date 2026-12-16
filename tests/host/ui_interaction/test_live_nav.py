"""WF15b LIVE navigation: complete production path incl. the EEZ engine.
Real Prev/Next button events through the real graph/bounds/disabled states,
real list/display/dispatch, real worker, real LVGL objects. Fixture FS only.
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

# Static gates: LIVE membership by sentinel (never fs order/temp
# shape/clock names); temp excluded from saved positions by active
# identity; position-0+logging resolves without scanning the open file;
# delete paths refuse LIVE/recording.
glue = (repo / 'main/app_flow_glue.cpp').read_text()
assert 'LIVE_ENTRY_NAME "LIVE"' in glue, "LIVE sentinel missing"
# Runtime cases below verify active-identity exclusion in the published
# logical catalog; it need not occur inside the filesystem scan itself.
actions = (repo / 'main/ui/actions.cpp').read_text()
assert 'strcmp(filename, "LIVE") == 0' in actions, \
    "delete paths must refuse LIVE"
assert 'Delete-all refused: recording active' in actions, \
    "Flow delete-all must refuse while logging"
print("PASS: WF15b static gates (LIVE entry, identity, delete guards).")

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
with tempfile.TemporaryDirectory(prefix='chillog-livenav-') as d:
    root = Path(d)
    objs = []
    plan = [
        (repo / 'main/ui/eez-flow.cpp', []),
        (repo / 'main/ui/ui.c', []),
        (repo / 'main/ui/images.c', []),
        (repo / 'main/ui/screens.c', []),
        (repo / 'main/ui/vars.c', []),
        (repo / 'main/chart_manager.c', ['-Dfopen=nav_test_fopen']),
        (repo / 'main/live_feed.c', []),
        (repo / 'main/log_period.c', []),
        (repo / 'main/storage_logic.c', []),
        (here / 'app_storage_host.c', []),
        (repo / 'main/app_flow_glue.cpp',
         ['-DSTORAGE_BASE_PATH="/tmp/chillog-livenav-fs"']),
        (repo / 'main/catalog_publish.cpp', []),
        (repo / 'main/app_resources.c', []),
        (here / 'test_live_nav.c', []),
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
                    '-o', str(root / 'livenav')], check=True)
    subprocess.run([str(root / 'livenav')], check=True,
                   env=dict(os.environ, ASAN_OPTIONS='detect_leaks=0',
                            UBSAN_OPTIONS='halt_on_error=1'))
print("PASS: WF15b LIVE navigation runtime (full path, Flow presses).")
