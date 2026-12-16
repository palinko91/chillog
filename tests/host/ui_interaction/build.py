"""Reproduce native 480x272 host renders using the repository's vendored LVGL.

No installers, downloads, CMake, SDK, display server, CI or hardware operations.
EEZ evaluation, ESP timers/NVS and chart data are fixtures: see REVIEW.md.
"""
from pathlib import Path
import argparse
import concurrent.futures
import hashlib
import shutil
import subprocess

p = argparse.ArgumentParser()
_here = Path(__file__).resolve().parent
_repo_default = _here.parents[2]
p.add_argument('--repo', type=Path, required=False, default=_repo_default)
p.add_argument('--out', type=Path, required=True)
p.add_argument('--asan', action='store_true')
args = p.parse_args()
source = args.repo.resolve()
lv = (source / 'components/lvgl').resolve()
here = Path(__file__).resolve().parent
out = args.out.resolve()
if not (lv / 'include/lvgl/lvgl.h').is_file():
    p.error('Expected the reviewed LVGL 9.6 include tree under --repo/components/lvgl')
for program in ('gcc', 'ar'):
    if not shutil.which(program):
        p.error(f'{program} unavailable; no automatic installation is performed')
out.mkdir(parents=True, exist_ok=True)
compat = out / 'compat'
compat.mkdir(exist_ok=True)
link = compat / 'lvgl'
if not link.exists():
    link.symlink_to(lv, target_is_directory=True)
elif link.resolve() != lv:
    p.error('Output directory belongs to another LVGL tree; use a fresh --out')

defines = ['LV_CONF_SKIP', 'LV_KCONFIG_IGNORE', 'LV_LVGL_H_INCLUDE_SIMPLE',
           'LV_COLOR_DEPTH=16', 'LV_USE_STDLIB_MALLOC=1',
           'LV_USE_STDLIB_STRING=1', 'LV_USE_STDLIB_SPRINTF=1',
           'LV_FONT_MONTSERRAT_12=1', 'LV_FONT_MONTSERRAT_14=1',
           'LV_FONT_MONTSERRAT_16=1', 'LV_FONT_MONTSERRAT_18=1',
           'LV_FONT_MONTSERRAT_32=1', 'LV_USE_SNAPSHOT=1']
flags = ['-std=c11', '-O1', '-g', '-ffunction-sections', '-fdata-sections']
# POSIX.1-2008 for strnlen used by the vendored LVGL string layer: strict
# C11 alone does not expose it (hard error on GCC 14). Vendored LVGL and
# diagnostics stay untouched; this only widens the libc feature set.
flags += ['-D_POSIX_C_SOURCE=200809L']
flags += ['-D' + d for d in defines]
flags += ['-I' + str(lv / 'include'), '-I' + str(lv / 'include/lvgl'),
          '-I' + str(lv)]
sanitize = ['-fsanitize=address,undefined', '-fno-omit-frame-pointer'] if args.asan else []
flags += sanitize

def compile_one(path, extra=()):
    key = hashlib.sha256((str(path) + repr(flags) + repr(extra)).encode()).hexdigest()[:24]
    obj = out / (key + '.o')
    # Recompile each source so header edits cannot silently reuse stale objects.
    result = subprocess.run(['gcc', *flags, *extra, '-c', str(path), '-o', str(obj)],
                            capture_output=True, text=True)
    if result.stderr:
        (out / (key + '.warnings')).write_text(result.stderr)
    if result.returncode:
        raise RuntimeError(str(path) + '\n' + result.stderr)
    return obj

sources = sorted((lv / 'src').rglob('*.c'))
with concurrent.futures.ThreadPoolExecutor(max_workers=8) as pool:
    objects = list(pool.map(compile_one, sources))
archive = out / 'liblvgl.a'
subprocess.run(['ar', 'rcs', str(archive), *map(str, objects)], check=True)
print('Compiled actual LVGL C sources:', len(sources), flush=True)

app = [source / 'main/theme_manager.c', source / 'main/lock_screen.c',
       source / 'main/log_period.c', source / 'main/storage_logic.c',
       source / 'main/live_feed.c',
       source / 'main/app_storage_status.c',
       source / 'main/ui/screens.c', source / 'main/ui_lucide/lucide_icons.c',
       *sorted((source / 'main/ui').glob('ui_image_*.c')), here / 'harness.c']
extra = ['-DCHILLOG_HOST_TEST', '-I' + str(compat), '-I' + str(here / 'stubs'),
         '-I' + str(source / 'main'), '-I' + str(source / 'main/ui'),
         '-Wall', '-Wextra', '-Wno-unused-parameter', '-Wno-unused-variable',
         '-Wno-deprecated-declarations', '-Werror=implicit-function-declaration',
         '-Werror=incompatible-pointer-types']
# Production chart loader/overlay and Clear-hold owner (not fixtures):
# fopen is redirected to disposable host tmpfiles (v2 precedent) and the
# Clear clock reads virtual LVGL tick time instead of the ESP timer.
app_fixtures = [
    (source / 'main/chart_manager.c',
     ['-Dfopen=chillog_harness_fopen', '-D_GNU_SOURCE']),
    (source / 'main/clear_hold.c',
     ['-DCHILLOG_HOST_VIRTUAL_TIME', '-Dfopen=chillog_harness_fopen']),
]
app_objects = [compile_one(path, extra) for path in app]
app_objects += [compile_one(path, extra + fx) for path, fx in app_fixtures]
binary = out / 'visual_review'
subprocess.run(['gcc', *map(str, app_objects), str(archive), *sanitize,
                '-Wl,--gc-sections', '-rdynamic', '-lm', '-pthread', '-o',
                str(binary)], check=True)
print('Built:', binary)
print('Run with an existing output directory to write native PPM renders and assertions.')
