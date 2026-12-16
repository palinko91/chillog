"""Explicit, read-only device HTTP probe. Never enables radio or changes time.

Run only from a computer already connected to the device's AP or LAN. A WSL
DNS/routing failure is not proof that a phone on a different network failed.
The normal host suite does not execute this tool.
"""
from pathlib import Path
import argparse
import hashlib
import json
import time
from urllib.parse import urlsplit
from urllib.request import Request, urlopen

p = argparse.ArgumentParser()
p.add_argument('--base-url', required=True, help='Explicit http://192.168.4.1 or known device LAN URL')
p.add_argument('--duration', type=int, default=300, choices=range(0, 301))
p.add_argument('--interval', type=int, default=5, choices=range(1, 31))
p.add_argument('--timeout', type=int, default=3, choices=range(1, 11))
p.add_argument('--repo', type=Path, default=Path(__file__).resolve().parents[3])
args = p.parse_args()
u = urlsplit(args.base_url)
if (u.scheme != 'http' or not u.hostname or u.username or u.password or
        u.path not in ('', '/') or u.query or u.fragment):
    p.error('Use an explicit HTTP device origin without credentials or a path')
base = args.base_url.rstrip('/')
root = args.repo.resolve() / 'main/web'
started = time.monotonic()
failures = 0

def emit(**values):
    print(json.dumps(dict(elapsed_s=round(time.monotonic()-started, 3), **values)), flush=True)

def get(path):
    request = Request(base + path, headers={'Cache-Control': 'no-cache', 'Connection': 'close'})
    with urlopen(request, timeout=args.timeout) as response:
        body = response.read(600001)
        if len(body) > 600000:
            raise ValueError('response exceeds bounded probe size')
        return body, response.headers.get('Content-Type', '')

assets = [('/', 'index.html'), ('/web/index.html', 'index.html'),
          ('/web/wifi.html', 'settings.html'), ('/web/settings.html', 'settings.html'),
          ('/clock', 'clock.html'), ('/web/app.css', 'app.css'),
          ('/web/app.js', 'app.js'), ('/web/chart.js', 'chart.js')]
for path, name in assets:
    try:
        expected = (root / name).read_bytes()
        body, mime = get(path)
        good = body == expected
        failures += not good
        emit(path=path, ok=good, bytes=len(body), mime=mime,
             sha256=hashlib.sha256(body).hexdigest(), expected_bytes=len(expected))
    except Exception as e:
        failures += 1
        emit(path=path, ok=False, error=str(e))

deadline = time.monotonic() + args.duration
last_uptime = -1
while True:
    try:
        body, _ = get('/api/health')
        health = json.loads(body)
        uptime = health['uptime_ms']
        good = health.get('ok') is True and health.get('wifi_on') is True and uptime >= last_uptime
        if not good:
            raise ValueError('unhealthy radio state or uptime decreased')
        last_uptime = uptime
        emit(path='/api/health', ok=True, uptime_ms=uptime)
        body, _ = get('/')
        if body != (root / 'index.html').read_bytes():
            raise ValueError('root page bytes changed or are stale')
    except Exception as e:
        failures += 1
        emit(path='health/root', ok=False, error=str(e))
    remaining = deadline-time.monotonic()
    if remaining <= 0:
        break
    time.sleep(min(args.interval, remaining))
emit(summary='PASS' if failures == 0 else 'FAIL', failures=failures,
     note='HTTP observation only; correlate screen-off and explicit OFF with serial timestamps')
raise SystemExit(1 if failures else 0)
