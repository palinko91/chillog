"""Compile and run the production catalog_names.h host test (ASan/UBSan).

No target filesystem, recordings, ESP-IDF, hardware or network.
"""
from pathlib import Path
import argparse, os, subprocess, tempfile
p = argparse.ArgumentParser()
_here_default = Path(__file__).resolve().parent
p.add_argument('--repo', type=Path, required=False,
               default=_here_default.parents[2])
args = p.parse_args()
repo = args.repo.resolve()
here = Path(__file__).resolve().parent
flags = ['-std=c++17', '-fsanitize=address,undefined',
         '-fno-omit-frame-pointer', '-g',
         '-I' + str(repo / 'main'),
         '-I' + str(here / 'stubs'),
         '-I' + str(repo / 'tests/host/resources/stubs')]
with tempfile.TemporaryDirectory(prefix='chillog-catalog-test-') as d:
    root = Path(d)
    subprocess.run(['g++', *flags, str(here / 'test_catalog_names.c'),
                    '-o', str(root / 'test')], check=True)
    subprocess.run([str(root / 'test')], check=True,
                   env=dict(os.environ, ASAN_OPTIONS='detect_leaks=0'))
print('CATALOG_NAMES_SUITE_PASS')
