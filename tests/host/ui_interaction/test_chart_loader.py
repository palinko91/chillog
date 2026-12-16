"""Exercise the production loader with disposable host CSV FILE fixtures.
Run after build.py; no target filesystem or recordings are opened.
"""
from pathlib import Path
import argparse, os, subprocess, tempfile
p=argparse.ArgumentParser()
_here_default = Path(__file__).resolve().parent
p.add_argument('--repo',type=Path,required=False,
               default=_here_default.parents[2])
p.add_argument('--build',type=Path,required=True)
args=p.parse_args()
repo=args.repo.resolve();build=args.build.resolve()
lv=(repo/'components/lvgl').resolve()
here=Path(__file__).resolve().parent
flags=['-std=c11','-D_GNU_SOURCE','-DLV_CONF_SKIP','-DLV_KCONFIG_IGNORE',
       '-DLV_LVGL_H_INCLUDE_SIMPLE','-ffunction-sections','-fdata-sections',
       '-fsanitize=address,undefined','-fno-omit-frame-pointer','-g',
       '-Werror=implicit-function-declaration',
       '-I'+str(repo/'main'),'-I'+str(here/'stubs'),'-I'+str(build/'compat'),
       '-I'+str(lv),'-I'+str(lv/'include'),'-I'+str(lv/'include/lvgl')]
with tempfile.TemporaryDirectory(prefix='chillog-csv-test-') as d:
    root=Path(d)
    subprocess.run(['gcc',*flags,'-DCHILLOG_HOST_TEST','-Dfopen=chillog_test_fopen','-c',
                    str(repo/'main/chart_manager.c'),'-o',str(root/'chart.o')],check=True)
    subprocess.run(['gcc',*flags,'-c',
                    str(repo/'main/storage_logic.c'),'-o',str(root/'storage_logic.o')],check=True)
    subprocess.run(['gcc',*flags,'-c',
                    str(repo/'main/live_feed.c'),'-o',str(root/'live_feed.o')],check=True)
    subprocess.run(['gcc',*flags,str(root/'chart.o'),str(root/'live_feed.o'),str(root/'storage_logic.o'),str(repo/'main/log_period.c'),
                    str(here/'test_chart_period.c'),str(build/'liblvgl.a'),
                    '-Wl,--gc-sections','-lm','-pthread','-o',str(root/'test')],check=True)
    subprocess.run([str(root/'test')],check=True,
                    env=dict(os.environ,ASAN_OPTIONS='detect_leaks=0'))
    subprocess.run(['gcc',*flags,str(root/'chart.o'),str(root/'live_feed.o'),str(root/'storage_logic.o'),str(repo/'main/log_period.c'),
                    str(here/'test_chart_overview.c'),str(build/'liblvgl.a'),
                    '-Wl,--gc-sections','-lm','-pthread','-o',str(root/'overview')],check=True)
    subprocess.run([str(root/'overview')],check=True,
                    env=dict(os.environ,ASAN_OPTIONS='detect_leaks=0'))
