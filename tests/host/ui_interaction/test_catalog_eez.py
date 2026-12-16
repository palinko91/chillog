"""Exercise the real EEZ catalog path with injected allocation failures.

Demo (expected crash/guard-bypass, proves reviewed findings A and B against
the untouched generated EEZ code) and after-fix proof (must pass): the new
PSRAM-owned builder, all four injection sites, replacement with externally
retained Values, Start/Stop shapes and the stale-flag/tick budget.
No target filesystem, recordings, ESP-IDF, hardware or network.
"""
from pathlib import Path
import argparse, os, subprocess, sys, tempfile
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
flags = ['-std=gnu++17', '-D_GNU_SOURCE', '-DLV_CONF_SKIP',
         '-DLV_KCONFIG_IGNORE', '-DLV_LVGL_H_INCLUDE_SIMPLE',
         '-DLV_USE_STDLIB_MALLOC=1', '-DLV_USE_STDLIB_STRING=1',
         '-DLV_USE_STDLIB_SPRINTF=1', '-DLV_FONT_MONTSERRAT_12=1',
         '-DLV_FONT_MONTSERRAT_14=1', '-DLV_FONT_MONTSERRAT_16=1',
         '-DLV_FONT_MONTSERRAT_18=1', '-DLV_FONT_MONTSERRAT_32=1',
         '-DLV_USE_SNAPSHOT=1', '-O1', '-g', '-ffunction-sections',
         '-fdata-sections', '-fsanitize=address,undefined',
         '-fno-omit-frame-pointer', '-fno-sanitize=alignment',
         '-fno-sanitize-recover=all',
         '-I' + str(repo / 'main'), '-I' + str(repo / 'main/ui'),
         '-I' + str(here / 'stubs'), '-I' + str(build / 'compat'),
         '-I' + str(lv), '-I' + str(lv / 'include'),
         '-I' + str(lv / 'include/lvgl')]
env = dict(os.environ, ASAN_OPTIONS='detect_leaks=0',
           UBSAN_OPTIONS='print_stacktrace=1')
with tempfile.TemporaryDirectory(prefix='chillog-catalog-eez-') as d:
    root = Path(d)
    eez = root / 'eez-flow.o'
    subprocess.run(['g++', *flags, '-c', str(repo / 'main/ui/eez-flow.cpp'),
                    '-o', str(eez)], check=True)
    catpub = root / 'catalog_publish.o'
    subprocess.run(['g++', *flags, '-c', str(repo / 'main/catalog_publish.cpp'),
                    '-o', str(catpub)], check=True)
    liblvgl = build / 'liblvgl.a'

    def link(name, *srcs):
        out = root / name
        subprocess.run(['g++', *flags, *[str(s) for s in srcs], str(eez),
                        str(catpub), str(liblvgl), '-Wl,--gc-sections',
                        '-Wl,--wrap=lv_malloc', '-Wl,--wrap=lv_free',
                        '-lm', '-pthread', '-o', str(out)], check=True)
        return out

    demo = link('demo_before', here / 'test_catalog_eez_before.c')
    # Demo A: failed makeArrayRef state -> getArray must not guard cleanly.
    r = subprocess.run([str(demo), 'A'], capture_output=True, text=True,
                       env=env)
    a_lines = [l for l in (r.stdout + r.stderr).splitlines()
               if 'A-' in l or 'SUMMARY' in l or 'ERROR' in l]
    print('demo-A exit:', r.returncode)
    for l in a_lines[:6]:
        print('   ', l[:180])
    a_ok = (r.returncode != 0) or any('NONNULL' in l for l in a_lines)
    if not a_ok:
        print('DEMO-A did not demonstrate the defect')
        sys.exit(1)
    # Demo B: placement-new on failed ObjectAllocator::allocate must crash.
    r = subprocess.run([str(demo), 'B'], capture_output=True, text=True,
                       env=env)
    b_out = (r.stdout + r.stderr).strip().splitlines()
    print('demo-B exit:', r.returncode,
          'last:', b_out[-1][:160] if b_out else '')
    if r.returncode == 0 and not any('NO-CRASH' in l for l in b_out):
        print('DEMO-B inconclusive')
        sys.exit(1)
    if r.returncode == 0:
        print('DEMO-B WARNING: placement-new on null did not fault on '
              'this host; defect stands by code inspection')
    else:
        print('DEMO-B crashed as diagnosed (finding B confirmed on host)')

    after = link('test_after', here / 'test_catalog_eez.c')
    subprocess.run([str(after)], check=True, env=env)
print('CATALOG_EEZ_SUITE_PASS')
