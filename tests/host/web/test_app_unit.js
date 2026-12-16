/* Unit tests for main/web/app.js pure logic: CSV parsing, period display,
 * download URIs, badge allowlist, browser theme persistence. No DOM needed
 * beyond small fixtures. Run: node test_app_unit.js <repo-root>. */
const assert = require('node:assert/strict');
const Chillog = require(process.argv[2] + '/main/web/app.js');

function csv(rows, thr, start, end) {
  let s = '';
  if (start)
    s += '# chillog.start=' + start + '\n';
  if (thr)
    s += thr + '\n';
  s += 'timestamp,temp,humidity,temp_alert,humid_alert\n';
  for (const r of rows)
    s += r + '\n';
  if (end)
    s += '# chillog.end=' + end + '\n';
  return s;
}

/* Thresholds parse; missing/invalid samples become NaN gaps. */
let d = Chillog.parseCSV(csv(
  ['2026-10-26 14:32:08,23.1,53,,', '2026-10-26 14:32:09,,,1,',
   '2026-10-26 14:32:10,abc,53,,', '2026-10-26 14:32:11,24.0,,1,1',
   'short,line', ''],
  '# temp_upper=28.0,temp_lower=20.0,humid_upper=80.0,humid_lower=20.0',
  '2026-10-26 14:32:08', '2026-10-26 15:47:21'));
assert.equal(d.times.length, 4);
assert.equal(d.temps[0], 23.1);
assert.ok(Number.isNaN(d.temps[1]) && Number.isNaN(d.humids[1]));
assert.ok(Number.isNaN(d.temps[2]));
assert.ok(Number.isNaN(d.humids[3]));
assert.deepEqual([d.tAlerts[1], d.tAlerts[3]], [true, true]);
assert.deepEqual([d.hAlerts[0], d.hAlerts[3]], [false, true]);
assert.deepEqual(d.thresholds,
  { tempUpper: 28, tempLower: 20, humidUpper: 80, humidLower: 20 });
assert.equal(d.start, '2026-10-26 14:32:08');
assert.equal(d.end, '2026-10-26 15:47:21');

/* Malformed threshold comments never enable overlays. */
d = Chillog.parseCSV(csv(['2026-10-26 14:32:08,23.1,53,,'],
  '# temp_upper=28.0,temp_lower=oops', null, null));
assert.equal(d.thresholds, null);
assert.equal(d.times.length, 1);

/* Writer's supported header forms: combined, temperature-only (humid keys
 * omitted, current writer), humidity-only, historical empty values, and no
 * metadata. Each pair validated alone; empty/missing never becomes zero. */
d = Chillog.parseCSV(csv(['2026-10-26 14:32:08,23.1,53,,'],
  '# temp_upper=28,temp_lower=20', null, null));
assert.deepEqual(d.thresholds,
  { tempUpper: 28, tempLower: 20, humidUpper: null, humidLower: null });
d = Chillog.parseCSV(csv(['2026-10-26 14:32:08,23.1,53,,'],
  '# humid_upper=80,humid_lower=20', null, null));
assert.deepEqual(d.thresholds,
  { tempUpper: null, tempLower: null, humidUpper: 80, humidLower: 20 });
d = Chillog.parseCSV(csv(['2026-10-26 14:32:08,23.1,53,,'],
  '# temp_upper=26.0,temp_lower=20.0,humid_upper=,humid_lower=', null, null));
assert.deepEqual(d.thresholds,
  { tempUpper: 26, tempLower: 20, humidUpper: null, humidLower: null });
d = Chillog.parseCSV(csv(['2026-10-26 14:32:08,23.1,53,,'], null, null, null));
assert.equal(d.thresholds, null);
/* A malformed temperature pair never discards a valid humidity pair. */
d = Chillog.parseCSV(csv(['2026-10-26 14:32:08,23.1,53,,'],
  '# temp_upper=oops,temp_lower=20,humid_upper=80,humid_lower=20', null, null));
assert.deepEqual(d.thresholds,
  { tempUpper: null, tempLower: null, humidUpper: 80, humidLower: 20 });
/* Legitimate finite values: zero, negatives, decimals, recorder exponents. */
d = Chillog.parseCSV(csv(['2026-10-26 14:32:08,23.1,53,,'],
  '# temp_upper=0,temp_lower=-10.5,humid_upper=1e2,humid_lower=0', null, null));
assert.deepEqual(d.thresholds,
  { tempUpper: 0, tempLower: -10.5, humidUpper: 100, humidLower: 0 });
console.log('PASS: web app.js threshold header forms (writer variants, pair isolation, numerics).');

/* Data fields parse strictly with TFT channel bounds: parseFloat prefix,
 * hex and Infinity acceptances are gone; out-of-range is a gap, never a
 * clamp. Invalid fields stay independent gaps; valid zero/negative/
 * decimal/exponent values survive. */
d = Chillog.parseCSV(csv([
  '2026-10-26 14:32:08,0,-1,,',
  '2026-10-26 14:32:09,-10.5,1e2,,',
  '2026-10-26 14:32:10,12abc,53,,',
  '2026-10-26 14:32:11,0x10,53,,',
  '2026-10-26 14:32:12,200,53,,',
  '2026-10-26 14:32:13,23.1,101,,',
  '2026-10-26 14:32:14,Infinity,53,,',
  '2026-10-26 14:32:15, 23.1 , 53.0 ,,',
  '2026-10-26 14:32:16,.5,+.5,,',
  '2026-10-26 14:32:17,-40,100,,',
  '2026-10-26 14:32:18,125,0,,',
  '2026-10-26 14:32:19,-40.1,100.1,,'], null, null, null));
assert.equal(d.times.length, 12);
assert.equal(d.temps[0], 0);
assert.ok(Number.isNaN(d.humids[0]), 'humidity -1 below TFT range is a gap');
assert.deepEqual([d.temps[1], d.humids[1]], [-10.5, 100]);
assert.ok(Number.isNaN(d.temps[2]), '12abc no longer parses as 12');
assert.equal(d.humids[2], 53, 'humidity stays an independent value');
assert.ok(Number.isNaN(d.temps[3]), 'hex no longer parses as 16');
assert.ok(Number.isNaN(d.temps[4]), '200 C above TFT max is a gap, never clamped');
assert.equal(d.humids[4], 53);
assert.equal(d.temps[5], 23.1);
assert.ok(Number.isNaN(d.humids[5]), '101% above TFT max is a gap');
assert.ok(Number.isNaN(d.temps[6]), 'Infinity spelling is a gap');
assert.deepEqual([d.temps[7], d.humids[7]], [23.1, 53], 'surrounding spaces trim');
assert.deepEqual([d.temps[8], d.humids[8]], [0.5, 0.5], 'leading-dot decimals survive');
assert.deepEqual([d.temps[9], d.humids[9]], [-40, 100], 'exact bounds valid');
assert.deepEqual([d.temps[10], d.humids[10]], [125, 0], 'exact bounds valid');
assert.ok(Number.isNaN(d.temps[11]) && Number.isNaN(d.humids[11]), 'just outside bounds are gaps');
console.log('PASS: web app.js strict data parse (TFT bounds, independent gaps, numerics).');

/* Impossible calendar dates never normalize: the round-trip rejects them
 * instead of silently shifting the summary span. */
{
  const ms = (s) => Chillog.parseTimeMs(s);
  assert.ok(Number.isNaN(ms('2026-02-30 12:00:00')), 'Feb 30 never becomes Mar 2');
  assert.ok(Number.isNaN(ms('2026-04-31 00:00:00')), 'Apr 31 rejected');
  assert.ok(Number.isNaN(ms('2025-02-29 00:00:00')), 'non-leap Feb 29 rejected');
  assert.ok(Number.isFinite(ms('2024-02-29 12:00:00')), 'leap Feb 29 accepted');
  assert.ok(Number.isNaN(ms('2026-02-29 00:00:00')), 'non-leap Feb 29 rejected');
  assert.equal(ms('2026-10-26 14:32:08'), Date.UTC(2026, 9, 26, 14, 32, 8),
    'valid stamps keep exact UTC value');
  assert.equal(ms('2026-10-26T14:32'), Date.UTC(2026, 9, 26, 14, 32, 0),
    'T separator and omitted seconds keep working');
  console.log('PASS: web app.js parseTimeMs (impossible dates rejected, valid UTC kept).');
}

/* Strict parse through the summary consumer: gaps skipped, valid values
 * (including zero) counted, impossible stamps never size the span. */
{
  const rec = Chillog.parseCSV(csv([
    '2026-10-26 14:32:08,20,50,,',
    '2026-10-26 14:32:09,12abc,51,,',
    '2026-10-26 14:32:10,22,101,,',
    '2026-02-30 12:00:00,21,52,,'], null, null, null));
  const s = Chillog.summarizeRecording(rec, true);
  assert.equal(s.tempN, 3);
  assert.equal(s.humidN, 3);
  assert.equal(s.tempMin, 20);
  assert.equal(s.tempMax, 22);
  assert.equal(s.humidMin, 50);
  assert.equal(s.humidMax, 52);
  assert.equal(s.durationSec, 2, 'impossible stamp never sizes the span');
  const fs = Chillog.formatSummary(s, true);
  assert.match(fs.temp, /min 20, max 22/);
  assert.match(fs.humid, /\(3 samples\)/);
  console.log('PASS: web app.js strict parse through summary (gaps, counts, duration).');
}

/* Concise tick labels: string slicing only, no Date parsing. */
assert.equal(Chillog.tickLabel('2026-10-26 14:32:08', true), '14:32');
assert.equal(Chillog.tickLabel('2026-10-26T14:32:08', true), '14:32');
assert.equal(Chillog.tickLabel('2026-10-26 14:32:08', false), '10-26 14:32');
assert.equal(Chillog.tickLabel('2026-10-27 00:05:00', false), '10-27 00:05');
assert.equal(Chillog.tickLabel('short', true), 'short');
assert.equal(Chillog.tickLabel('2026-10-26', true), '2026-10-26');
assert.equal(Chillog.tickLabel(null, true), null);
console.log('PASS: web app.js tickLabel (same-day/multi-day/passthrough).');

/* Display conversion and summary formatting. Raw CSV values never change;
 * only rendered output converts. Zero stays visible, never hidden. */
assert.equal(Chillog.cToF(0), 32);
assert.equal(Chillog.cToF(100), 212);
assert.equal(Chillog.dispTemp(23.1, true), 23.1);
assert.equal(Chillog.dispTemp(23.1, false), 23.1 * 9 / 5 + 32);
assert.equal(Chillog.fmtNum2(12.6000004), '12.6');
assert.equal(Chillog.fmtNum2(36.2000008), '36.2');
assert.equal(Chillog.fmtNum2(28), '28');
assert.equal(Chillog.fmtNum2(0), '0');
assert.equal(Chillog.fmtNum2(-10.5), '-10.5');
assert.equal(Chillog.fmtNum2(23.10), '23.1');
console.log('PASS: web app.js display conversion (C/F identity, 2dp trim, valid zero).');

/* Display-unit write helper: one explicit POST per toggle, pending state,
 * echo validation, failure revert via readback, and no fetch on load.
 * CSV bytes stay identical under both units: conversion happens only in
 * dispTemp at render time. */
assert.equal(typeof Chillog.setDeviceUnit, 'function');
assert.equal(typeof Chillog.setUnitPressed, 'function');
{
  const pressed = {};
  const btns = {
    celsius: {
      disabled: false, className: '',
      setAttribute(k, v) { pressed['c:' + k] = v; }
    },
    fahrenheit: {
      disabled: false, className: '',
      setAttribute(k, v) { pressed['f:' + k] = v; }
    }
  };
  Chillog.setUnitPressed(btns, true);
  assert.equal(pressed['c:aria-pressed'], 'true');
  assert.equal(pressed['f:aria-pressed'], 'false');
  assert.match(btns.celsius.className, /btn-primary/);
  assert.match(btns.fahrenheit.className, /btn-outline/);
  Chillog.setUnitPressed(btns, false);
  assert.equal(pressed['c:aria-pressed'], 'false');
  assert.equal(pressed['f:aria-pressed'], 'true');
  console.log('PASS: web app.js setUnitPressed (aria + selected styling).');
}
async function testDeviceUnit() {
  const res = { textContent: '' };
  const mkBtns = () => ({
    celsius: { disabled: false, setAttribute() {} },
    fahrenheit: { disabled: false, setAttribute() {} }
  });
  let posted = null;
  let unitNow = true;
  global.fetch = async (url, opts) => {
    if (url === '/api/unit' && opts && opts.method === 'POST') {
      posted = JSON.parse(opts.body);
      unitNow = posted.temp_unit_celsius;
      return { ok: true, json: async () => ({ temp_unit_celsius: unitNow }) };
    }
    if (url === '/api/unit')
      return { ok: true, json: async () => ({ temp_unit_celsius: unitNow }) };
    throw new Error('unexpected ' + url);
  };
  assert.equal(posted, null, 'no unit fetch on library load');
  assert.equal(await Chillog.setDeviceUnit(false, mkBtns(), res), true);
  assert.deepEqual(posted, { temp_unit_celsius: false });
  assert.match(res.textContent, /Display unit: °F/);
  assert.equal(unitNow, false, 'device var follows the toggle');
  assert.equal(await Chillog.setDeviceUnit(true, mkBtns(), res), true);
  assert.deepEqual(posted, { temp_unit_celsius: true });
  assert.match(res.textContent, /Display unit: °C/);
  /* Echo mismatch is a failure, not a silent C. */
  global.fetch = async (url, opts) => {
    if (url === '/api/unit' && opts && opts.method === 'POST')
      return { ok: true, json: async () => ({ temp_unit_celsius: true }) };
    return { ok: true, json: async () => ({ temp_unit_celsius: true }) };
  };
  const b2 = mkBtns();
  assert.equal(await Chillog.setDeviceUnit(false, b2, res), false);
  assert.match(res.textContent, /Could not set unit/);
  assert.equal(b2.celsius.disabled, false);
  assert.equal(b2.fahrenheit.disabled, false);
  /* Offline device: honest failure, buttons released. */
  global.fetch = async (url) => {
    if (url === '/api/unit')
      throw new Error('offline');
    throw new Error('unexpected ' + url);
  };
  const b3 = mkBtns();
  assert.equal(await Chillog.setDeviceUnit(false, b3, res), false);
  assert.match(res.textContent, /Could not set unit/);
  assert.equal(b3.celsius.disabled, false);
  assert.equal(b3.fahrenheit.disabled, false);
  assert.equal(await Chillog.setDeviceUnit('F', mkBtns(), res), false);
  assert.equal(await Chillog.setDeviceUnit(true, null, res), false);
  delete global.fetch;
  console.log('PASS: web app.js setDeviceUnit (both directions, echo, failure, validation).');
}

/* CSV bytes are byte-identical under both units: parse once, convert only
 * for display. Switching units must never relabel Celsius as Fahrenheit
 * nor convert twice. */
{
  const t = csv(['2026-10-26 14:32:08,23.1,53,,'], null,
    '2026-10-26 14:32:08', '2026-10-26 15:47:21');
  const c = Chillog.parseCSV(t);
  const f = Chillog.parseCSV(t);
  assert.deepEqual(c.temps, f.temps, 'raw samples identical across units');
  assert.equal(c.temps[0], 23.1);
  assert.equal(Chillog.dispTemp(c.temps[0], true), 23.1);
  const f1 = Chillog.dispTemp(f.temps[0], false);
  assert.equal(f1, 23.1 * 9 / 5 + 32);
  assert.equal(Chillog.dispTemp(f1, true), f1, 'no double conversion of display values');
  console.log('PASS: web app.js unit keeps CSV bytes identical (convert once, at render).');
}

/* Non-string input is an empty recording, not a crash. */
d = Chillog.parseCSV(null);
assert.equal(d.times.length, 0);

/* Period display: all branches. */
let p = Chillog.formatPeriod({ active: true, metaStart: '2026-10-26 14:32:08' });
assert.deepEqual([p.start, p.end], ['2026-10-26 14:32:08', 'Recording...']);
p = Chillog.formatPeriod({ active: true });
assert.equal(p.start, 'Time not set');
p = Chillog.formatPeriod({ metaStart: '2026-10-26 14:32:08', metaEnd: '2026-10-26 15:47:21' });
assert.deepEqual([p.startLabel, p.start, p.endLabel, p.end],
  ['Start', '2026-10-26 14:32:08', 'End', '2026-10-26 15:47:21']);
p = Chillog.formatPeriod({ metaStart: '2026-10-26 14:32:08' });
assert.equal(p.end, 'Not recorded');
p = Chillog.formatPeriod({ hasRows: false, fileId: 'x.csv' });
assert.deepEqual([p.start, p.end], ['Time not set', 'Time not set']);
p = Chillog.formatPeriod({ hasRows: true, fileId: 'ID_000651-nosync.csv' });
assert.deepEqual([p.start, p.end], ['Time not set', 'Time not set']);
p = Chillog.formatPeriod({
  hasRows: true, fileId: '2026.10.26-2026.10.26.csv',
  first: '2026-10-26 00:00:00', last: '2026-10-26 00:31:40'
});
assert.deepEqual([p.startLabel, p.start, p.endLabel, p.end],
  ['Data', '2026-10-26 00:00:00', 'to', '2026-10-26 00:31:40']);

/* Download URIs encode hostile filenames; CSV timestamps stay verbatim. */
assert.equal(Chillog.downloadURI('a b.csv'), '/logs/a%20b.csv');
assert.equal(Chillog.downloadURI('x"><y.csv'), '/logs/x%22%3E%3Cy.csv');
assert.equal(Chillog.downloadURI('sd:x.csv'), '/logs/sd%3Ax.csv');

/* WF18 source badge: bare names stay verbatim, SD identities show the
 * source; values and download URLs keep the exact qualified identity. */
assert.equal(Chillog.displayName('a.csv'), 'a.csv');
assert.equal(Chillog.displayName('sd:x.csv'), 'x.csv [SD]');
assert.equal(Chillog.displayName('sd:'), ' [SD]');
assert.equal(Chillog.displayName(''), '');
assert.equal(Chillog.displayName(null), '');
assert.equal(Chillog.displayName(undefined), '');

/* Badge classes come from an allowlist, never from device strings. */
let badge = { className: '', textContent: '' };
Chillog.wifiBadge(badge, 'connected"><script>');
assert.equal(badge.className, 'badge badge-mute');
assert.equal(badge.textContent, 'connected"><script>');
Chillog.wifiBadge(badge, 'connected');
assert.equal(badge.className, 'badge badge-ok');

/* Browser theme persists locally, defaults to dark. */
const store = { _s: {}, getItem(k) { return this._s[k] || null; }, setItem(k, v) { this._s[k] = v; } };
global.localStorage = store;
global.document = undefined;
assert.equal(Chillog.currentTheme(), 'dark');
assert.equal(Chillog.applyTheme('light'), 'light');
assert.equal(store._s['chillog-theme'], 'light');
assert.equal(Chillog.toggleTheme(), 'dark');
delete global.localStorage;
delete global.document;

/* Device clock: explicit action only, one POST, pending/success/failure. */
(async () => {
  let posted = null;
  global.fetch = async (url, opts) => {
    posted = { url: url, body: JSON.parse(opts.body) };
    return { ok: true, json: async () => ({ success: true }) };
  };
  assert.equal(posted, null, 'no fetch on library load');
  const clkBtn = { disabled: false }, clkRes = { textContent: '' };
  assert.equal(await Chillog.setDeviceTime(clkBtn, clkRes), true);
  assert.equal(posted.url, '/api/time');
  assert.match(posted.body.epoch, /^\d+$/);
  assert.match(clkRes.textContent, /Time set/);
  assert.equal(clkBtn.disabled, false);
  global.fetch = async () => { throw new Error('offline'); };
  assert.equal(await Chillog.setDeviceTime(clkBtn, clkRes), false);
  assert.match(clkRes.textContent, /Could not set time/);
  assert.equal(clkBtn.disabled, false);
  delete global.fetch;

  global.fetch = async () => ({ ok: true, json: async () => ({ pending: true }) });
  assert.equal((await Chillog.requestJSON('/fixture')).pending, true);
  global.fetch = async () => ({ ok: false, status: 503 });
  await assert.rejects(Chillog.requestJSON('/fixture'), /503/);
  global.fetch = (url, options) => new Promise((resolve, reject) => {
    options.signal.addEventListener('abort', () => reject(new Error('aborted')));
  });
  await assert.rejects(Chillog.requestJSON('/fixture', {}, 5), /aborted/);
  delete global.fetch;

  await testDeviceUnit();

  console.log('PASS: web app.js units (CSV/period/URI/badge/theme/clock).');
})().catch((e) => { console.error(e); process.exitCode = 1; });

/* axisRange: every valid sample and relevant limit stays inside; a minimum
 * span keeps near-flat data readable; nothing valid means auto-scale. */
{
  let r = Chillog.axisRange([23.31, 23.33, 23.30], [28, 20], 2);
  assert.deepEqual([r.min, r.max], [20, 28]);
  r = Chillog.axisRange([23.31, 23.33, NaN, 23.30], null, 2);
  assert.ok(Math.abs((r.max - r.min) - 2) < 1e-9, 'minimum span enforced');
  assert.ok(r.min <= 23.30 && r.max >= 23.33, 'all valid data inside');
  assert.ok(r.min < 23.31 && r.max > 23.31, 'flat data stays centered');
  r = Chillog.axisRange([5], null, 0);
  assert.deepEqual([r.min, r.max], [5, 5]);
  assert.equal(Chillog.axisRange([NaN, NaN], [NaN], 2), null);
  assert.equal(Chillog.axisRange([], null, 2), null);
  assert.equal(Chillog.axisRange(null, null, 2), null);
  assert.equal(Chillog.axisRange(['x', undefined], null, 2), null);
  console.log('PASS: web app.js axisRange (limits kept, min span, gaps safe).');
}

/* zoomWindow: clamped slices for zoom/pan/reset; order and gaps survive
 * because the page slices (never resamples). */
{
  const w = Chillog.zoomWindow;
  assert.deepEqual([w(0, null, 'in').lo, w(0, null, 'in').hi], [0, -1]);
  let r = w(40, null, null);
  assert.deepEqual([r.lo, r.hi], [0, 39], 'null view is the full recording');
  r = w(40, null, 'in');
  assert.equal(r.hi - r.lo + 1, 20, 'zoom in halves the window');
  assert.ok(r.lo >= 0 && r.hi <= 39 && r.lo <= 10 && r.hi >= 29,
    'zoomed window stays centred');
  r = w(40, { lo: 10, hi: 29 }, 'in');
  assert.ok(r.hi - r.lo + 1 < 20 && r.hi - r.lo + 1 >= 10, 'zoom in shrinks');
  r = w(40, { lo: 10, hi: 29 }, 'out');
  assert.deepEqual([r.lo, r.hi], [0, 39], 'zoom out restores the full window');
  r = w(100, { lo: 40, hi: 59 }, 'right');
  assert.ok(r.lo > 40 && r.hi <= 99, 'pan moves forward clamped');
  r = w(100, { lo: 40, hi: 59 }, 'left');
  assert.ok(r.lo < 40 && r.lo >= 0, 'pan moves back clamped');
  r = w(100, { lo: 80, hi: 99 }, 'right');
  assert.deepEqual([r.lo, r.hi], [80, 99], 'pan clamps at the end');
  r = w(100, { lo: 0, hi: 19 }, 'left');
  assert.deepEqual([r.lo, r.hi], [0, 19], 'pan clamps at the start');
  r = w(100, { lo: 10, hi: 29 }, 'reset');
  assert.deepEqual([r.lo, r.hi], [0, 99], 'reset restores the full recording');
  r = w(5, null, 'in');
  assert.deepEqual([r.lo, r.hi], [0, 4], 'short recordings stay whole');
  console.log('PASS: web app.js zoomWindow (zoom/pan/reset clamped, order kept).');
}

/* zoomAt/panBy: anchored gesture windows share zoomWindow bounds; minimum
 * window, clamping and empty/short recordings behave identically. */
{
  const za = Chillog.zoomAt, pb = Chillog.panBy;
  let r = za(100, null, 50, 0.5);
  assert.equal(r.hi - r.lo + 1, 50, 'anchored zoom halves around the cursor');
  assert.ok(r.lo <= 50 && r.hi >= 50, 'anchor stays inside');
  r = za(100, { lo: 0, hi: 99 }, 10, 0.5);
  assert.ok(r.lo >= 0 && r.lo <= 10 && r.hi - r.lo + 1 === 50, 'anchor near start');
  r = za(100, { lo: 0, hi: 99 }, 95, 0.5);
  assert.ok(r.hi <= 99 && r.hi >= 95, 'anchor near end clamps');
  r = za(100, { lo: 40, hi: 59 }, 50, 0.5);
  assert.ok(r.hi - r.lo + 1 === 10, 'minimum window holds');
  r = za(100, { lo: 40, hi: 59 }, 50, 0.1);
  assert.ok(r.hi - r.lo + 1 === 10, 'minimum window never undercuts');
  r = za(100, { lo: 40, hi: 59 }, 50, 4);
  assert.deepEqual([r.lo, r.hi], [10, 89], 'anchored zoom out widens');
  r = za(100, { lo: 40, hi: 59 }, 50, 99);
  assert.deepEqual([r.lo, r.hi], [0, 99], 'zoom out past full restores all');
  r = za(5, null, 2, 0.5);
  assert.deepEqual([r.lo, r.hi], [0, 4], 'short recordings stay whole');
  r = za(0, null, 0, 0.5);
  assert.deepEqual([r.lo, r.hi], [0, -1], 'empty recording safe');
  r = za(100, { lo: 40, hi: 59 }, 50, 0);
  assert.deepEqual([r.lo, r.hi], [40, 59], 'bad factor keeps the window');
  r = za(100, { lo: 40, hi: 59 }, NaN, 0.5);
  assert.equal(r.hi - r.lo + 1, 10, 'bad anchor falls back to centre');
  r = pb(100, { lo: 40, hi: 59 }, -5);
  assert.deepEqual([r.lo, r.hi], [35, 54], 'drag pans back');
  r = pb(100, { lo: 40, hi: 59 }, 7);
  assert.deepEqual([r.lo, r.hi], [47, 66], 'drag pans forward');
  r = pb(100, { lo: 0, hi: 19 }, -50);
  assert.deepEqual([r.lo, r.hi], [0, 19], 'pan clamps at the start');
  r = pb(100, { lo: 80, hi: 99 }, 50);
  assert.deepEqual([r.lo, r.hi], [80, 99], 'pan clamps at the end');
  r = pb(100, { lo: 40, hi: 59 }, 0);
  assert.deepEqual([r.lo, r.hi], [40, 59], 'zero delta keeps the window');
  r = pb(5, null, 3);
  assert.deepEqual([r.lo, r.hi], [0, 4], 'short recordings stay whole');
  console.log('PASS: web app.js zoomAt/panBy (anchored, clamped, minima).');
}

/* Adaptive ticks: seconds at close zoom, HH:MM / month-day otherwise.
 * Slicing only — values and timezone semantics untouched. */
{
  assert.equal(Chillog.tickLabelSeconds('2026-10-26 14:32:08'), '14:32:08');
  assert.equal(Chillog.tickLabelSeconds('2026-10-26T14:32:08'), '14:32:08',
    'position-based slicing works for either separator');
  assert.equal(Chillog.tickLabelSeconds('short'), 'short');
  assert.equal(Chillog.tickLabelSeconds(null), null);
  const ms = (s) => Chillog.parseTimeMs(s);
  assert.ok(Chillog.showTickSeconds(ms('2026-10-26 14:32:00'), ms('2026-10-26 14:32:40')));
  assert.ok(!Chillog.showTickSeconds(ms('2026-10-26 14:00:00'), ms('2026-10-26 14:06:00')),
    'past five minutes stays HH:MM');
  assert.ok(!Chillog.showTickSeconds(NaN, 1), 'missing stamps never force seconds');
  assert.ok(!Chillog.showTickSeconds(5, 2), 'reversed stamps never force seconds');
  console.log('PASS: web app.js adaptive tick seconds (close zoom only).');
}

/* limitsLegendLabels: only the single 'Limits' entry becomes a neutral
 * dashed stroke; measurements keep their circles, plotted datasets and
 * toggle targets untouched. */
{
  const items = [
    { text: 'Humidity %', datasetIndex: 0, pointStyle: 'circle',
      fillStyle: 'h', strokeStyle: 'h', lineWidth: 1, hidden: false },
    { text: 'Temperature °C', datasetIndex: 1, pointStyle: 'circle',
      fillStyle: 't', strokeStyle: 't', lineWidth: 1, hidden: false },
    { text: 'Limits', datasetIndex: 2, pointStyle: 'circle',
      fillStyle: 't', strokeStyle: 't', lineWidth: 1, hidden: false },
    { text: 'Temp upper °C', datasetIndex: 3, pointStyle: 'circle',
      fillStyle: 't', strokeStyle: 't', lineWidth: 1, hidden: true }
  ];
  const mapped = Chillog.limitsLegendLabels(items, '#eee');
  assert.equal(mapped.length, 4);
  assert.equal(mapped[0], items[0], 'humidity passes through by reference');
  assert.equal(mapped[1], items[1], 'temperature passes through by reference');
  assert.equal(mapped[3], items[3], 'extra limit lines untouched');
  const lim = mapped[2];
  assert.notEqual(lim, items[2], 'limits entry is a copy, source kept');
  assert.equal(lim.text, 'Limits');
  assert.equal(lim.datasetIndex, 2, 'group toggle target kept');
  assert.equal(lim.hidden, false);
  assert.equal(lim.pointStyle, 'line', 'stroke, not a circle');
  assert.equal(lim.fillStyle, '#eee');
  assert.equal(lim.strokeStyle, '#eee', 'single neutral colour');
  assert.equal(lim.lineWidth, 2);
  assert.deepEqual(lim.lineDash, [6, 4], 'visibly dashed');
  /* Non-Limits entries with later indexes are never rewritten. */
  assert.equal(Chillog.limitsLegendLabels([], '#eee').length, 0);
  assert.equal(Chillog.limitsLegendLabels(null, '#eee'), null);
  const other = [{ text: 'Limits', datasetIndex: 1, pointStyle: 'circle' }];
  assert.equal(Chillog.limitsLegendLabels(other, '#eee')[0], other[0]);
  console.log('PASS: web app.js limitsLegendLabels (neutral dashed Limits marker).');
}

/* summarizeRecording: single-pass min/max/avg + valid counts + duration.
 * Missing/non-finite skipped, valid zeroes kept, Celsius raw preserved. */
{
  const rec = {
    times: ['2026-10-26 14:32:08', '2026-10-26 14:32:09', '2026-10-26 14:32:10',
      '2026-10-26 14:32:11', '2026-10-26 14:32:12'],
    temps: [23.1, NaN, 24.0, 0, Infinity],
    humids: [53, 54, NaN, 0, -Infinity]
  };
  let s = Chillog.summarizeRecording(rec, true);
  assert.equal(s.tempN, 3);
  assert.equal(s.humidN, 3);
  assert.equal(s.tempMin, 0, 'valid zero kept, never dropped');
  assert.equal(s.tempMax, 24);
  assert.ok(Math.abs(s.tempAvg - (23.1 + 24.0 + 0) / 3) < 1e-9);
  assert.equal(s.humidMin, 0);
  assert.equal(s.humidMax, 54);
  assert.ok(Math.abs(s.humidAvg - (53 + 54 + 0) / 3) < 1e-9);
  assert.equal(s.durationSec, 3, 'first..last valid-stamp rows span 3 s');
  /* Fahrenheit display converts aggregates; raw inputs untouched. */
  const f = Chillog.summarizeRecording(rec, false);
  assert.equal(f.tempN, 3);
  assert.equal(f.tempMin, 32, '0 C displays as 32 F');
  assert.ok(Math.abs(f.tempMax - (24 * 9 / 5 + 32)) < 1e-9);
  assert.ok(Math.abs(f.tempAvg - ((23.1 + 24 + 0) / 3 * 9 / 5 + 32)) < 1e-9);
  assert.equal(f.humidMax, 54, 'humidity never converts');
  assert.equal(rec.temps[0], 23.1, 'raw Celsius preserved');
  /* Empty recording stays honest; duration unknown. */
  const empty = Chillog.summarizeRecording({ times: [], temps: [], humids: [] }, true);
  assert.deepEqual([empty.tempN, empty.humidN], [0, 0]);
  assert.equal(empty.tempMin, null);
  assert.equal(empty.durationSec, null);
  const fe = Chillog.formatSummary(empty, true);
  assert.equal(fe.empty, true);
  assert.match(fe.temp, /No valid samples/);
  /* One-sided validity: temperature-only rows still size the duration. */
  const one = Chillog.summarizeRecording({
    times: ['2026-10-26 14:32:08', '2026-10-26 14:33:08'],
    temps: [20, 22], humids: [NaN, NaN]
  }, true);
  assert.equal(one.tempN, 2);
  assert.equal(one.humidN, 0);
  assert.equal(one.durationSec, 60);
  const fo = Chillog.formatSummary(one, true);
  assert.match(fo.temp, /min 20, max 22, avg 21 °C \(2 samples\)/);
  assert.match(fo.humid, /no valid samples/);
  assert.match(fo.duration, /Duration: 1 min/);
  /* Invalid timestamps never fabricate a duration. */
  const bad = Chillog.summarizeRecording({
    times: ['not-a-time', '2026-13-99 99:99:99'],
    temps: [20, 22], humids: [50, 51]
  }, true);
  assert.equal(bad.durationSec, null);
  assert.match(Chillog.formatSummary(bad, true).duration, /unknown/);
  /* Single valid stamp is a zero-length span, not unknown. */
  const single = Chillog.summarizeRecording({
    times: ['2026-10-26 14:32:08'], temps: [20], humids: [50]
  }, true);
  assert.equal(single.durationSec, 0);
  /* Duration units + Fahrenheit label. */
  assert.equal(Chillog.formatDuration(45), '45 s');
  assert.equal(Chillog.formatDuration(125), '2 min 5 s');
  assert.equal(Chillog.formatDuration(3600), '1 h');
  assert.equal(Chillog.formatDuration(7380), '2 h 3 min');
  assert.equal(Chillog.formatDuration(NaN), null);
  assert.equal(Chillog.formatDuration(-1), null);
  const ff = Chillog.formatSummary(
    Chillog.summarizeRecording(rec, false), false);
  assert.match(ff.temp, /°F/);
  assert.match(ff.humid, /% \(3 samples\)/);
  console.log('PASS: web app.js summarizeRecording (min/max/avg/counts/duration/units/empty).');
}

/* Theme persistence: the saved preference wins over the served markup on a
 * fresh page, init never overwrites it with the HTML default, and storage
 * failure leaves the page usable with working toggles (RAM truth). */
{
  const appPath = process.argv[2] + '/main/web/app.js';
  const fresh = () => {
    delete require.cache[require.resolve(appPath)];
    return require(appPath);
  };
  const mkStore = (initial) => ({
    _s: initial ? { 'chillog-theme': initial } : {},
    getItem(k) {
      return Object.prototype.hasOwnProperty.call(this._s, k) ? this._s[k] : null;
    },
    setItem(k, v) { this._s[k] = String(v); }
  });
  const mkDoc = (markup) => ({
    documentElement: {
      _a: markup ? { 'data-theme': markup } : {},
      getAttribute(k) { return this._a[k] || null; },
      setAttribute(k, v) { this._a[k] = v; }
    }
  });
  /* Saved Light beats the dark served markup; init re-saves Light. */
  let store = mkStore('light');
  global.localStorage = store;
  global.document = mkDoc('dark');
  let C = fresh();
  assert.equal(C.currentTheme(), 'light');
  assert.equal(C.applyTheme(C.currentTheme()), 'light');
  assert.equal(store._s['chillog-theme'], 'light', 'init keeps the saved preference');
  /* Invalid preference falls back to the default, never to a raw value. */
  store = mkStore('blue');
  global.localStorage = store;
  global.document = mkDoc('dark');
  C = fresh();
  assert.equal(C.currentTheme(), 'dark');
  /* Missing preference with unmarked document also defaults. */
  store = mkStore(null);
  global.localStorage = store;
  global.document = mkDoc(null);
  C = fresh();
  assert.equal(C.currentTheme(), 'dark');
  /* Throwing storage: usable default, toggles work both ways via RAM. */
  const bad = {
    getItem() { throw new Error('no storage'); },
    setItem() { throw new Error('denied'); }
  };
  global.localStorage = bad;
  global.document = mkDoc('dark');
  C = fresh();
  assert.equal(C.currentTheme(), 'dark');
  assert.equal(C.toggleTheme(), 'light');
  assert.equal(global.document.documentElement._a['data-theme'], 'light');
  assert.equal(C.currentTheme(), 'light', 'applied theme survives storage failure');
  assert.equal(C.toggleTheme(), 'dark');
  assert.equal(C.currentTheme(), 'dark');
  delete global.localStorage;
  delete global.document;
  console.log('PASS: web app.js theme persistence (saved-first, defaults, storage failure).');
}
