"""Execute production web_server.c with transport/driver fixtures under ASan.

Unlike source-text wiring checks, failed registration, fragmented requests,
large inventories and actual embedded bytes run through the real handlers.
This is not an ESP-IDF/RF/network test. No host clock or device storage changes.
"""
from pathlib import Path
import argparse
import json
import os
import subprocess
import tempfile

p = argparse.ArgumentParser()
p.add_argument('repo', nargs='?', type=Path, default=Path(__file__).resolve().parents[3])
p.add_argument('--source', type=Path)
p.add_argument('--case', action='append')
p.add_argument('--expect-fail', action='store_true')
args = p.parse_args()
repo = args.repo.resolve()
here = Path(__file__).resolve().parent
cases = args.case or ['json', 'start-failure', 'registration', 'routes', 'connect', 'fragmented', 'credentials',
                     'body-full', 'body-bounds', 'large-list', 'list-error', 'sd-stores', 'status', 'unit', 'health', 'health-battery',
                     'format-guard', 'authority', 'authority-quotes',
                     'live', 'live-400', 'live-handover']
with tempfile.TemporaryDirectory(prefix='chillog-http-test-') as tmp:
    out = Path(tmp)
    for name in ['esp_err.h', 'esp_heap_caps.h', 'esp_http_server.h', 'esp_log.h',
                 'esp_spiffs.h', 'esp_system.h', 'esp_timer.h', 'esp_vfs.h',
                 'esp_attr.h', 'freertos/FreeRTOS.h', 'freertos/task.h',
                 'freertos/semphr.h']:
        header = out / name
        header.parent.mkdir(parents=True, exist_ok=True)
        header.write_text('#include "http_fixture.h"\n')
    assembly = ['.section .rodata']
    for name in ['index.html', 'settings.html', 'clock.html', 'app.css', 'app.js', 'chart.js']:
        symbol = '_binary_' + name.replace('.', '_')
        assembly += [f'.global {symbol}_start', f'{symbol}_start:',
                     '.incbin ' + json.dumps(str(repo / 'main/web' / name)),
                     f'.global {symbol}_end', f'{symbol}_end:']
    assembly += ['.section .note.GNU-stack,"",@progbits']
    (out / 'assets.S').write_text('\n'.join(assembly) + '\n')
    binary = out / 'http_test'
    subprocess.run(['gcc', '-std=c11', '-D_GNU_SOURCE', '-DCHILLOG_HOST_TEST', '-O1', '-g',
                    '-fsanitize=address,undefined', '-fno-omit-frame-pointer',
                    '-Wall', '-Wextra', '-Wno-unused-parameter', '-Wno-unused-variable',
                    '-Werror=implicit-function-declaration',
                    '-I'+str(out), '-I'+str(here), '-I'+str(repo/'main'),
                    '-Dopendir=fixture_opendir', '-Dreaddir=fixture_readdir',
                    '-Dclosedir=fixture_closedir', '-Dfopen=fixture_fopen',
                    '-Dsettimeofday=fixture_settimeofday',
                    '-c', str(args.source or repo/'main/web_server.c'),
                    '-o', str(out/'server.o')], check=True)
    subprocess.run(['gcc', '-std=c11', '-D_GNU_SOURCE', '-DCHILLOG_HOST_TEST', '-O1', '-g',
                    '-fsanitize=address,undefined', '-fno-omit-frame-pointer',
                    '-Wall', '-Wextra', '-Wno-unused-parameter', '-Wno-unused-variable',
                    '-Werror=implicit-function-declaration',
                    '-I'+str(out), '-I'+str(here), '-I'+str(repo/'main'),
                    '-c', str(repo/'main/live_feed.c'),
                    '-o', str(out/'live_feed.o')], check=True)
    subprocess.run(['gcc', '-std=c11', '-D_GNU_SOURCE', '-DCHILLOG_HOST_TEST', '-O1', '-g',
                    '-fsanitize=address,undefined', '-fno-omit-frame-pointer',
                    '-Wall', '-Wextra', '-Wno-unused-parameter', '-Wno-unused-variable',
                    '-Werror=implicit-function-declaration',
                    '-I'+str(out), '-I'+str(here), '-I'+str(repo/'main'),
                    '-c', str(repo/'main/storage_logic.c'),
                    '-o', str(out/'storage_logic.o')], check=True)
    subprocess.run(['gcc', '-std=c11', '-D_GNU_SOURCE', '-DCHILLOG_HOST_TEST', '-O1', '-g',
                    '-fsanitize=address,undefined', '-fno-omit-frame-pointer',
                    '-I'+str(out), '-I'+str(here), '-I'+str(repo/'main'),
                    str(here/'http_fixture.c'), str(out/'server.o'),
                    str(out/'live_feed.o'),
                    str(out/'storage_logic.o'),
                    str(out/'assets.S'), '-o', str(binary)], check=True)
    env = dict(os.environ, ASAN_OPTIONS='detect_leaks=0')
    for case in cases:
        result_path = out / (case+'.body')
        r = subprocess.run([str(binary), case, str(result_path)], env=env,
                           capture_output=True, text=True)
        if args.expect_fail:
            assert r.returncode != 0, f'baseline unexpectedly passed {case}'
            detail = next((line for line in r.stderr.splitlines()
                           if 'ERROR:' in line or 'Assertion' in line), r.stderr[:200])
            print(f'REPRODUCED original defect: {case}: {detail}')
            continue
        if r.returncode:
            raise RuntimeError(f'{case}: exit {r.returncode}\n{r.stdout}\n{r.stderr}')
        print(r.stdout.strip())
        if case in ('large-list', 'status', 'health', 'health-battery'):
            value = json.loads(result_path.read_text())
            if case == 'large-list': assert len(value) == 100
            if case == 'status': assert value['sta_ssid'] == 'Cafe"Lab\\office'
            if case == 'health':
                assert value['battery_valid'] is False
                assert value['battery_pct'] is None and value['battery_v'] is None
            if case == 'health-battery':
                assert value['battery_valid'] is True
                assert value['battery_pct'] == 88
                assert abs(value['battery_v'] - 3.920) < 0.001
print('HTTP transport is a host fixture; enabled-radio HTTP remains a device gate.')
