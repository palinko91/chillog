"""Verify the embedded Precision website wiring without a device or SDK.

Checks main/web_server.c (embedded asset table, MIME, no-store, handler
order/capacity) and main/CMakeLists.txt (explicit EMBED_FILES, all present).
Host fixtures only; the target HTTP round-trip stays a device gate.
"""
from pathlib import Path
import re
import sys

repo = Path(sys.argv[1] if len(sys.argv) > 1 else
            Path(__file__).resolve().parents[2])
web = repo / 'main' / 'web'
server = (repo / 'main' / 'web_server.c').read_text()
cmake = (repo / 'main' / 'CMakeLists.txt').read_text()

# Canonical frontend set exists on disk.
pages = ['index.html', 'settings.html', 'clock.html', 'app.css', 'app.js',
         'chart.js']
for name in pages:
    assert (web / name).is_file(), f'missing main/web/{name}'

# Explicit embed list, no CONFIGURE_DEPENDS usage (comments excluded: the
# flag is documented as forbidden only as a live CMake directive).
code_lines = [ln.split('#', 1)[0] for ln in cmake.splitlines()]
assert not any('CONFIGURE_DEPENDS' in ln for ln in code_lines), \
    'forbidden embed glob mode'
for name in pages:
    assert f'"web/{name}"' in cmake, f'web/{name} not in EMBED_FILES'

# Embedded symbols for every asset.
for name in pages:
    sym = '_binary_' + name.replace('.', '_').replace('/', '_')
    assert f'{sym}_start' in server, f'{sym}_start not declared'
    assert f'{sym}_end' in server, f'{sym}_end not declared'

# Preserved URLs route to embedded bytes.
for uri in ['"/"', '"/web/index.html"', '"/web/wifi.html"',
            '"/web/settings.html"', '"/web/app.css"', '"/web/app.js"',
            '"/web/chart.js"', '"/clock"']:
    assert uri in server, f'{uri} route missing'

# Correct MIME types and no-store against stale browser copies.
for mime in ['text/html; charset=utf-8', 'text/css; charset=utf-8',
             'application/javascript; charset=utf-8']:
    assert mime in server, f'{mime} missing'
assert server.count('Cache-Control", "no-store') >= 2, 'no-store missing'

# Polling GET endpoints must never serve stale copies: the Wi-Fi status and
# scan handlers each set no-store like every other JSON endpoint.
for handler in ['api_wifi_status_handler', 'api_wifi_scan_handler']:
    body = re.search(r'static esp_err_t ' + handler +
                     r'\(httpd_req_t \*req\)\s*\{(.*?)\n\}\n',
                     server, re.S)
    assert body, f'{handler} body not found'
    assert 'Cache-Control", "no-store' in body.group(1), \
        f'{handler} missing no-store'

# Request-authority policy: unknown authorities must neither read device
# state/CSV nor invoke mutations. The serving identities come from the live
# Wi-Fi layer per request (mDNS name plus AP/STA getters) — no home-network
# addresses are hardcoded in the HTTP service.
assert 'chillog.local' in server, 'mDNS serving identity missing'
assert 'chillog_serving_identity' in server, 'serving-identity check missing'
assert 'app_wifi_get_sta_ip' in server, 'live STA identity not consulted'
assert '192.168.1.' not in server, 'hardcoded home-network address in HTTP service'
assert 'chillog_verified_host' in server, 'Host verification helper missing'
assert 'chillog_read_allowed' in server, 'read gate missing'
assert server.count('chillog_read_allowed(req)') >= 8, \
    'state/CSV reads must be Host-gated'
assert 'chillog_content_type_is_json' in server, \
    'exact essence media-type parser missing'
assert 'chillog_next_ctype_param_end' in server, \
    'quote-aware parameter splitter missing'
assert 'chillog_contains_json' not in server, \
    'substring media-type probe must be gone'
# Every legitimate POST in the shared frontend sends application/json, so
# the mutating-API Content-Type policy never blocks first-party use.
# (Visual design untouched; headers only.)
settings = (web / 'settings.html').read_text()
for url in ['/api/wifi/forget', '/api/wifi/disconnect', '/api/format/request',
            '/api/format/cancel', '/api/format/confirm', '/api/wifi/connect']:
    assert url in settings, f'{url} POST missing from settings page'
assert settings.count('Content-Type') >= 6, \
    'settings POSTs must carry application/json Content-Type'
assert "'Content-Type': 'application/json'" in settings

# Existing API shapes untouched, plus the WF28 live-follow cursor endpoint
# (query-string form keeps the cursor routable under the wildcard matcher).
for uri in ['/api/list', '/api/live', '/api/time', '/api/unit', '/api/storage', '/api/format', '/api/format/request', '/api/format/cancel', '/api/format/confirm', '/api/wifi/status', '/api/wifi/scan',
            '/api/wifi/connect', '/api/wifi/disconnect', '/api/wifi/forget',
            '/logs/']:
    assert uri in server, f'{uri} contract missing'
# The live template must tolerate the cursor query: an exact "/api/live"
# template would 404 "/api/live?gen=N" under the wildcard matcher, so the
# registered form carries "?*".
assert '"/api/live?*"' in server, 'live route must carry the "?*" query form'

# Handler capacity and order: embedded website registers before the SPIFFS
# catch-all, and capacity covers all registrations with headroom.
m = re.search(r'max_uri_handlers\s*=\s*(\d+)', server)
assert m and int(m.group(1)) >= 14, 'handler capacity too small'
table = re.search(r'\*const routes\[\]\s*=\s*\{([^}]+)\}', server)
assert table, 'checked registration table missing'
regs = re.findall(r'&(\w+)', table.group(1))
assert 'httpd_register_uri_handler(server, routes[i])' in server
need = {'api_health', 'api_list', 'api_live', 'api_wifi_status', 'api_wifi_scan', 'api_wifi_connect',
        'api_wifi_disconnect', 'api_wifi_forget', 'api_set_time', 'api_unit',
        'api_unit_set', 'api_storage', 'api_format', 'api_format_request',
        'api_format_cancel', 'api_format_confirm',
        'clock_page', 'web_root', 'web_files', 'file_download'}
assert need.issubset(set(regs)), f'missing registrations: {need - set(regs)}'
assert len(regs) == len(set(regs)), 'duplicate route registration'
assert int(m.group(1)) >= len(regs) + 1, 'no headroom beyond the route table'
assert regs.index('web_root') < regs.index('file_download'), \
    'embedded routes must precede the SPIFFS catch-all'
assert regs.index('web_files') < regs.index('file_download'), \
    'embedded routes must precede the SPIFFS catch-all'
assert regs.index('api_live') < regs.index('file_download'), \
    'live API must precede the SPIFFS catch-all'
assert 'root_download' not in server, 'stale SPIFFS root route still present'

print('PASS: embedded website wiring (routes/MIME/cache/order/capacity).')
