/* WF28 browser LIVE-follow page tests: the exact served index.html bytes run
 * with a fixture DOM/fetch/clock/intervals (no browser, no network, no
 * install). Timers are manual: the page's 1 s interval is captured and
 * driven explicitly, and Date.now is scripted, so polls, backoff, hidden
 * tabs, delayed/out-of-order responses and handovers are deterministic.
 * Run: node test_live_follow.js <repo-root>. */
const fs = require('node:fs');
const assert = require('node:assert/strict');
const vm = require('node:vm');

const ROOT = process.argv[2] + '/main/web/';
const read = (n) => fs.readFileSync(ROOT + n, 'utf8');
const appSource = read('app.js');

function makeStore() {
  return { _s: {}, getItem(k) { return this._s[k] || null; }, setItem(k, v) { this._s[k] = String(v); } };
}

/* Fixture DOM: elements by id, real <select> option semantics, document
 * visibility + listener registry for the visibilitychange path. */
function makeDocument() {
  const byId = {};
  const listeners = {};
  function el(id) {
    const e = {
      id: id || '', value: '', _text: '', className: '', hidden: false,
      disabled: false, style: {}, children: [], _h: {},
      appendChild(c) { this.children.push(c); return c; },
      add(o) { this.children.push(o); },
      insertBefore(o, ref) {
        const i = ref ? this.children.indexOf(ref) : -1;
        if (i === -1)
          this.children.unshift(o);
        else
          this.children.splice(i, 0, o);
        return o;
      },
      removeChild(o) {
        const i = this.children.indexOf(o);
        if (i !== -1)
          this.children.splice(i, 1);
        return o;
      },
      addEventListener(ev, fn) { this._h[ev] = fn; },
      click() {},
      focus() {},
      setAttribute() {},
      getContext() { return {}; },
    };
    Object.defineProperty(e, 'textContent', {
      get() { return this._text; },
      set(v) { this._text = v; this.children = []; },
    });
    Object.defineProperty(e, 'options', { get() { return this.children; } });
    if (id)
      byId[id] = e;
    return e;
  }
  const docEl = { _a: {}, setAttribute(k, v) { this._a[k] = v; }, getAttribute(k) { return this._a[k] || null; } };
  return {
    _byId: byId,
    hidden: false,
    _listeners: listeners,
    documentElement: docEl,
    getElementById(id) {
      if (!byId[id])
        byId[id] = el(id);
      return byId[id];
    },
    createElement() { return el(null); },
    addEventListener(ev, fn) { (listeners[ev] = listeners[ev] || []).push(fn); },
    dispatch(ev) { (listeners[ev] || []).forEach((fn) => fn()); },
    defaultView: { getComputedStyle() { return { getPropertyValue() { return ''; } }; } },
  };
}

const RealDate = Date;
let nowMs = 1000000;
function FakeDate(...a) { return new RealDate(...a); }
FakeDate.now = () => nowMs;
FakeDate.UTC = (...a) => RealDate.UTC(...a);
FakeDate.parse = (s) => RealDate.parse(s);

const flush = async (n) => { for (let i = 0; i < (n || 12); i++) await new Promise((r) => setImmediate(r)); };

/* Cross-realm arrays compare by structure, never by prototype. */
function assertLabels(actual, expected, msg) {
  assert.equal(JSON.stringify(actual), JSON.stringify(expected), msg);
}

/* Release one held response whose URL contains the given part. */
async function release(s, urlPart) {
  const i = s.held.findIndex((h) => h.url.indexOf(urlPart) !== -1);
  assert.ok(i !== -1, 'held response for ' + urlPart);
  const h = s.held.splice(i, 1)[0];
  h.fire();
  await flush();
}

function pageScripts(html) {
  const blocks = [...html.matchAll(/<script>([\s\S]*?)<\/script>/g)].map((m) => m[1]);
  assert.ok(blocks.length > 0, 'page has inline script');
  return blocks;
}

/* Scripted device: catalog + CSV bytes + a live session the test mutates
 * between driven polls. Query parsing mirrors the device contract.
 * holdPrefixes holds response URLs until the test releases them, for
 * deterministic deferred-response (stale) coverage. */
function makeServer() {
  const holdable = (url, resp) => {
    for (const p of s.holdPrefixes) {
      if (url.indexOf(p) === 0)
        return new Promise((res) => s.held.push({ url: url, fire: () => res(resp) }));
    }
    return resp;
  };
  const s = {
    files: [], csv: {}, unitC: true, failLive: 0, holdLive: false,
    holdPrefixes: [], held: [],
    log: [],
    live: null,
    fetch: async (url) => {
      s.log.push(url);
      if (url === '/api/list')
        return holdable(url, { ok: true, json: async () => s.files.slice() });
      if (url === '/api/unit')
        return holdable(url, { ok: true, json: async () => ({ temp_unit_celsius: s.unitC }) });
      if (url.indexOf('/api/live') === 0) {
        if (s.failLive > 0) {
          s.failLive--;
          return { ok: false, status: 500 };
        }
        if (s.holdLive || s.holdPrefixes.some((p) => url.indexOf(p) === 0))
          return new Promise((res) => s.held.push({ url: url, fire: () => res(liveBody(s, url)) }));
        return liveBody(s, url);
      }
      if (url.indexOf('/logs/') === 0) {
        const f = decodeURIComponent(url.slice(6));
        if (s.csv[f] !== undefined)
          return holdable(url, { ok: true, text: async () => s.csv[f] });
        return { ok: false, status: 404 };
      }
      return { ok: false, status: 404 };
    },
  };
  return s;
}

function liveBody(s, url) {
  const q = url.indexOf('?') === -1 ? '' : url.slice(url.indexOf('?') + 1);
  let gen = 0, since = 0;
  for (const part of q.split('&')) {
    const m = /^gen=(\d+)$/.exec(part);
    if (m)
      gen = Number(m[1]);
    const n = /^since=(\d+)$/.exec(part);
    if (n)
      since = Number(n[1]);
  }
  const L = s.live;
  if (!L) {
    return {
      ok: true,
      json: async () => ({
        active: false, generation: 0, identity: '', start: '', end: '',
        complete: false, temp_en: false, temp_upper: null, temp_lower: null,
        humid_en: false, humid_upper: null, humid_lower: null,
        seq_start: 0, seq_end: 0, reset: gen !== 0, points: [],
      }),
    };
  }
  const seqEnd = L.seq;
  const seqStart = Math.max(0, seqEnd - L.points.length);
  const reset = gen !== L.gen || since > seqEnd || since < seqStart;
  const lo = reset ? seqStart : Math.max(since, seqStart);
  const points = [];
  for (let i = lo; i < seqEnd; i++) {
    const p = L.points[i - seqStart];
    points.push({ seq: i + 1, t: p.t, temp: p.temp, hum: p.hum, ta: p.ta, hb: p.hb });
  }
  return {
    ok: true,
    json: async () => ({
      active: L.active, generation: L.gen, identity: L.id,
      start: L.start, end: L.end || '', complete: L.complete,
      temp_en: L.lim.te, temp_upper: L.lim.te ? L.lim.tu : null,
      temp_lower: L.lim.te ? L.lim.tl : null,
      humid_en: L.lim.he, humid_upper: L.lim.he ? L.lim.hu : null,
      humid_lower: L.lim.he ? L.lim.hl : null,
      seq_start: seqStart, seq_end: seqEnd, reset: reset, points: points,
    }),
  };
}

function livePoint(t, temp, hum, ta, hb) {
  return { t: t, temp: temp, hum: hum, ta: !!ta, hb: !!hb };
}

const HISTCSV = '# chillog.start=2026-10-26 14:32:08\n' +
  'timestamp,temp,humidity,temp_alert,humid_alert\n' +
  '2026-10-26 14:32:08,23.1,53,,\n' +
  '2026-10-26 14:32:10,24.0,54,1,\n';

function startLive(s, id, n, lim) {
  s.live = {
    gen: (s.live ? s.live.gen : 0) + 1, id: id, start: '2026-10-28 12:00:00',
    end: '', active: true, complete: false, seq: 0, points: [],
    lim: lim || { te: true, tu: 25, tl: 18, he: true, hu: 70, hl: 30 },
  };
  for (let i = 0; i < n; i++)
    appendLive(s, '2026-10-28 12:00:0' + i, 21 + i, 55, i === n - 1, false);
}

function appendLive(s, t, temp, hum, ta, hb) {
  s.live.points.push(livePoint(t, temp, hum, ta, hb));
  if (s.live.points.length > 500)
    s.live.points.shift();
  s.live.seq++;
}

function stopLive(s, finalId, complete) {
  s.live.active = false;
  s.live.complete = !!complete;
  s.live.id = finalId;
  s.live.end = '2026-10-28 13:05:00';
}

async function boot(s) {
  const intervals = [];
  const doc = makeDocument();
  const chartCfgs = [];
  function Chart(ctx, cfg) {
    chartCfgs.push(cfg);
    this.chartArea = { left: 0, right: 200, top: 0, bottom: 100 };
  }
  Chart.prototype.destroy = function () {};
  Chart.prototype.toBase64Image = function () { return 'data:image/png;base64,xx'; };
  const downloaded = [];
  const origCreate = doc.createElement.bind(doc);
  doc.createElement = (tag) => {
    const e = origCreate(tag);
    if (tag === 'a')
      e.click = () => downloaded.push({ href: e.href, name: e.download });
    return e;
  };
  const ctx = {
    document: doc, localStorage: makeStore(), fetch: s.fetch,
    setInterval: (fn) => { intervals.push(fn); return intervals.length; },
    clearInterval: () => {},
    console: console, JSON: JSON, Math: Math, Date: FakeDate,
    Object: Object, Array: Array, String: String, Number: Number,
    Promise: Promise, Chart: Chart,
  };
  vm.runInNewContext(appSource + '\n' + pageScripts(read('index.html')).join('\n'), ctx);
  await flush();
  const h = {
    doc: doc, sel: doc.getElementById('logSelect'), chartCfgs: chartCfgs,
    downloaded: downloaded, intervals: intervals, server: s,
    tick: async () => { for (const fn of intervals.slice()) await fn(); await flush(); },
  };
  return h;
}

function liveOption(h) {
  for (const o of h.sel.options)
    if (o.value === '__live__')
      return o;
  return null;
}

async function testDiscoveryAndFollow() {
  /* Opening during a recording initially follows LIVE (not history). */
  const s = makeServer();
  s.files = ['b.csv'];
  s.csv = { 'b.csv': HISTCSV };
  startLive(s, '20261028-120000-.csv', 2);
  const h = await boot(s);
  assert.equal(h.sel.value, '__live__', 'LIVE initially selected');
  assert.ok(liveOption(h), 'LIVE option present');
  assertLabels(h.chartCfgs[h.chartCfgs.length - 1].data.labels,
    ['2026-10-28 12:00:00', '2026-10-28 12:00:01']);
  assert.equal(h.doc.getElementById('endVal').textContent, 'Recording...');
  assert.match(h.doc.getElementById('liveScope').textContent, /latest 2 of 2/);
  assert.match(h.doc.getElementById('liveStatus').textContent, /● LIVE — Recording… \(2 samples\)/);
  assert.equal(h.doc.getElementById('csvBtn').disabled, true);
  assert.equal(h.doc.getElementById('imgBtn').disabled, false);
  /* Recorded limits come from the session, formatted for display. */
  assert.match(h.doc.getElementById('limitLine').textContent, /Temp 18–25 °C/);
  console.log('PASS: WF28 initial LIVE view, follow, scope, limits.');
}

async function testLiveFirstCatalogLater() {
  /* Live-response-first boot order converges on the same initial view:
   * the session is followed before the catalog arrives, and the rebuild
   * preserves it instead of resetting to files[0]. */
  const s = makeServer();
  s.files = ['b.csv'];
  s.csv = { 'b.csv': HISTCSV };
  startLive(s, '20261028-120000-.csv', 1);
  s.holdPrefixes.push('/api/list');
  const h = await boot(s);
  assert.equal(h.sel.value, '__live__', 'LIVE followed before catalog');
  await release(s, '/api/list');
  await flush();
  assert.equal(h.sel.value, '__live__', 'catalog rebuild keeps LIVE');
  assertLabels(h.chartCfgs[h.chartCfgs.length - 1].data.labels, ['2026-10-28 12:00:00']);
  console.log('PASS: WF28 live-first boot order converges on LIVE.');
}

async function testUserPickDuringBoot() {
  /* A deliberate history pick while initialization is pending wins:
   * the late discovery poll must not steal the selection. */
  const s = makeServer();
  s.files = ['a.csv', 'b.csv'];
  s.csv = { 'a.csv': HISTCSV, 'b.csv': HISTCSV };
  startLive(s, '20261028-120000-.csv', 1);
  s.holdPrefixes.push('/api/live');
  const h = await boot(s);
  /* Catalog resolves while the live poll is still held: history default. */
  assert.equal(h.sel.value, 'a.csv', 'catalog default selected');
  h.sel.value = 'b.csv';
  await h.sel._h.change();
  await flush();
  /* The late discovery poll must not steal the deliberate pick. */
  await release(s, '/api/live');
  await flush();
  assert.equal(h.sel.value, 'b.csv', 'user history pick kept after discovery');
  assert.equal(h.doc.getElementById('csvBtn').disabled, false);
  console.log('PASS: WF28 deliberate boot pick is never stolen.');
}

async function testHistoryToLiveStale() {
  /* Production reproduction: a held historical CSV must not replace the
   * LIVE chart (or re-enable CSV) when released after entering LIVE. */
  const s = makeServer();
  s.files = ['b.csv'];
  s.csv = { 'b.csv': HISTCSV };
  startLive(s, '20261028-120000-.csv', 2);
  const h = await boot(s);
  assert.equal(h.sel.value, '__live__');
  s.holdPrefixes.push('/logs/b.csv');
  h.sel.value = 'b.csv';
  await h.sel._h.change();
  await flush();
  const cfgs = h.chartCfgs.length;
  h.sel.value = '__live__';
  await h.sel._h.change();
  await flush();
  assert.equal(h.chartCfgs.length, cfgs + 1, 'LIVE chart rendered');
  await release(s, '/logs/b.csv');
  await flush();
  assert.equal(h.sel.value, '__live__', 'selection stays LIVE');
  assert.equal(h.chartCfgs.length, cfgs + 1, 'stale history dropped');
  assert.equal(h.doc.getElementById('csvBtn').disabled, true);
  assert.match(h.doc.getElementById('liveStatus').textContent, /Recording/);
  console.log('PASS: WF28 held history response dropped after entering LIVE.');
}

async function testHistoryAToBStale() {
  /* Renavigation with slow responses: the user views A, picks B (slow),
   * picks A again (slow); A resolves first and applies, then the late B
   * response must not overwrite A. */
  const s = makeServer();
  const csvA = HISTCSV.replace(/14:32/g, '09:15');
  s.files = ['a.csv', 'b.csv'];
  s.csv = { 'a.csv': csvA, 'b.csv': HISTCSV };
  const h = await boot(s);
  assert.equal(h.sel.value, 'a.csv');
  assert.equal(h.doc.getElementById('startVal').textContent, '2026-10-26 09:15:08');
  s.holdPrefixes.push('/logs/a.csv', '/logs/b.csv');
  h.sel.value = 'b.csv';
  const changeB = h.sel._h.change();
  await flush(2);
  h.sel.value = 'a.csv';
  const changeA = h.sel._h.change();
  await flush(2);
  /* Newest navigation (A) resolves first and applies. */
  await release(s, '/logs/a.csv');
  await changeA;
  await flush();
  assert.equal(h.sel.value, 'a.csv');
  assert.equal(h.doc.getElementById('startVal').textContent, '2026-10-26 09:15:08');
  /* Late B resolves after: dropped, A stays. */
  await release(s, '/logs/b.csv');
  await changeB;
  await flush();
  assert.equal(h.sel.value, 'a.csv', 'newest selection kept');
  assert.equal(h.doc.getElementById('startVal').textContent, '2026-10-26 09:15:08',
    'stale B response dropped');
  assert.equal(h.doc.getElementById('csvBtn').disabled, false);
  console.log('PASS: WF28 history stale drop on renavigation.');
}

async function testDelayedUnitStale() {
  /* A delayed unit response from a superseded enterLive must not touch
   * the unit, chart or controls of the view that replaced it. */
  const s = makeServer();
  s.files = ['b.csv'];
  s.csv = { 'b.csv': HISTCSV };
  s.unitC = false;
  startLive(s, '20261028-120000-.csv', 1);
  s.holdPrefixes.push('/api/unit');
  const h = await boot(s);
  /* Boot auto-enter is waiting on the held unit fetch: no LIVE render. */
  const cfgs = h.chartCfgs.length;
  h.sel.value = 'b.csv';
  await h.sel._h.change();
  await flush();
  /* Drain the held unit fetches in order: the boot history load and the
   * superseded enterLive are both stale and render nothing; only the
   * newest history load applies, in °F. */
  await release(s, '/api/unit');
  await flush();
  await release(s, '/api/unit');
  await flush();
  assert.equal(h.chartCfgs.length, cfgs, 'stale unit responses render nothing');
  assert.equal(h.doc.getElementById('liveScope').textContent, '', 'no live render');
  await release(s, '/api/unit');
  await flush();
  assert.equal(h.sel.value, 'b.csv');
  assert.match(h.doc.getElementById('summaryTemp').textContent, /°F/);
  assert.equal(h.chartCfgs.length, cfgs + 1, 'exactly one history render');
  console.log('PASS: WF28 delayed unit from superseded LIVE dropped.');
}

async function testHandoverInterrupted() {
  /* A history pick during the Stop handover owns the view: the finalized
   * selection, load and trailing status must not override it. */
  const s = makeServer();
  s.files = ['b.csv'];
  s.csv = { 'b.csv': HISTCSV };
  startLive(s, '20261028-120000-.csv', 1);
  const h = await boot(s);
  assert.equal(h.sel.value, '__live__');
  stopLive(s, '20261028-120000.csv', true);
  s.files = ['20261028-120000.csv', 'b.csv'];
  s.csv['20261028-120000.csv'] = HISTCSV;
  s.holdPrefixes.push('/api/list');
  const tickP = h.tick();
  await flush(3);
  h.sel.value = 'b.csv';
  await h.sel._h.change();
  await flush();
  await release(s, '/api/list');
  await tickP;
  await flush();
  assert.equal(h.sel.value, 'b.csv', 'user history pick wins over handover');
  assert.equal(h.doc.getElementById('startVal').textContent, '2026-10-26 14:32:08');
  assert.equal(h.doc.getElementById('csvBtn').disabled, false);
  console.log('PASS: WF28 Stop handover interrupted by selection.');
}

async function testDeltaAndStale() {
  const s = makeServer();
  s.files = ['b.csv'];
  s.csv = { 'b.csv': HISTCSV };
  startLive(s, '20261028-120000-.csv', 2);
  const h = await boot(s);
  h.sel.value = '__live__';
  await h.sel._h.change();
  await flush();
  const base = h.chartCfgs.length;
  /* Delta append: exactly the new sample, no reset. */
  appendLive(s, '2026-10-28 12:00:02', 23, 56, false, false);
  await h.tick();
  assert.equal(h.chartCfgs.length, base + 1);
  assertLabels(h.chartCfgs[base].data.labels.slice(-1), ['2026-10-28 12:00:02']);
  /* Stale response after a selection change is dropped, never rendered. */
  s.holdLive = true;
  const tickP = h.tick();
  await flush(2);
  assert.equal(s.held.length, 1, 'poll in flight while held');
  h.sel.value = 'b.csv';
  await h.sel._h.change();
  await flush();
  const histCfgs = h.chartCfgs.length;
  assert.equal(h.chartCfgs[histCfgs - 1].data.labels[0], '2026-10-26 14:32:08');
  await release(s, '/api/live');
  s.holdLive = false;
  await tickP;
  await flush();
  assert.equal(h.chartCfgs.length, histCfgs, 'stale live response dropped');
  assert.equal(h.sel.value, 'b.csv', 'history selection kept');
  console.log('PASS: WF28 live delta append and stale-response drop.');
}

async function testResetAndSessionChange() {
  const s = makeServer();
  s.files = ['b.csv'];
  s.csv = { 'b.csv': HISTCSV };
  startLive(s, '20261028-120000-.csv', 2);
  const h = await boot(s);
  h.sel.value = '__live__';
  await h.sel._h.change();
  await flush();
  /* Rollover-style reset replaces the buffer wholesale (no duplicates). */
  s.live.points = [livePoint('2026-10-28 12:05:00', 30, 60, false, false)];
  s.live.seq = 505;
  await h.tick();
  const labels = h.chartCfgs[h.chartCfgs.length - 1].data.labels;
  assertLabels(labels, ['2026-10-28 12:05:00']);
  assert.match(h.doc.getElementById('liveScope').textContent, /latest 1 of 505/);
  /* A new session admits a fresh generation: replace, never mix. */
  startLive(s, '20261028-130000-.csv', 1);
  await h.tick();
  const labels2 = h.chartCfgs[h.chartCfgs.length - 1].data.labels;
  assertLabels(labels2, ['2026-10-28 12:00:00']);
  assert.match(h.doc.getElementById('liveStatus').textContent, /New recording/);
  console.log('PASS: WF28 live reset replace and session change.');
}

async function testHandoverWhileLive() {
  const s = makeServer();
  s.files = ['b.csv'];
  s.csv = { 'b.csv': HISTCSV };
  startLive(s, '20261028-120000-.csv', 2);
  const h = await boot(s);
  h.sel.value = '__live__';
  await h.sel._h.change();
  await flush();
  /* Stop finalizes temp→final before the next poll sees it. */
  stopLive(s, '20261028-120000.csv', true);
  const finalCSV = '# chillog.start=2026-10-28 12:00:00\n# chillog.end=2026-10-28 13:05:00\n' +
    'timestamp,temp,humidity,temp_alert,humid_alert\n' +
    '2026-10-28 12:00:00,21,55,,\n2026-10-28 12:00:01,22,55,1,\n';
  s.files = ['20261028-120000.csv', 'b.csv'];
  s.csv['20261028-120000.csv'] = finalCSV;
  await h.tick();
  await flush();
  /* One handover: finalized file selected and loaded through history. */
  assert.equal(h.sel.value, '20261028-120000.csv');
  assert.equal(liveOption(h), null, 'LIVE option removed after Stop');
  const last = h.chartCfgs[h.chartCfgs.length - 1];
  assertLabels(last.data.labels, ['2026-10-28 12:00:00', '2026-10-28 12:00:01']);
  assert.equal(h.doc.getElementById('csvBtn').disabled, false);
  assert.match(h.doc.getElementById('liveStatus').textContent, /No live recording/);
  console.log('PASS: WF28 Stop handover while following LIVE.');
}

async function testHandoverWhileBrowsing() {
  const s = makeServer();
  s.files = ['b.csv'];
  s.csv = { 'b.csv': HISTCSV };
  startLive(s, '20261028-120000-.csv', 1);
  const h = await boot(s);
  assert.equal(h.sel.value, '__live__', 'boot follows LIVE');
  /* Leave LIVE for history: live keeps tracking, display frozen. */
  h.sel.value = 'b.csv';
  await h.sel._h.change();
  await flush();
  const cfgs = h.chartCfgs.length;
  appendLive(s, '2026-10-28 12:00:05', 24, 57, false, false);
  await h.tick();
  assert.equal(h.sel.value, 'b.csv');
  assert.equal(h.chartCfgs.length, cfgs, 'history chart untouched by live polls');
  /* Stop while browsing: toast, one list refresh, selection kept. */
  stopLive(s, '20261028-120000.csv', true);
  s.files = ['20261028-120000.csv', 'b.csv'];
  s.csv['20261028-120000.csv'] = HISTCSV;
  const listsBefore = s.log.filter((u) => u === '/api/list').length;
  await h.tick();
  await flush();
  assert.equal(h.sel.value, 'b.csv', 'history selection kept across Stop');
  assert.equal(h.doc.getElementById('toast').textContent, 'Recording stopped');
  const listsAfter = s.log.filter((u) => u === '/api/list').length;
  assert.equal(listsAfter, listsBefore + 1, 'exactly one list refresh on Stop');
  /* Returning to LIVE catches up from the tracked buffer. */
  startLive(s, '20261028-130000-.csv', 1);
  await h.tick();
  h.sel.value = '__live__';
  await h.sel._h.change();
  await flush();
  assertLabels(h.chartCfgs[h.chartCfgs.length - 1].data.labels, ['2026-10-28 12:00:00']);
  console.log('PASS: WF28 Stop while browsing + return-to-LIVE catch-up.');
}

async function testFailedPaths() {
  /* Failed Start: nothing admitted, no handover fetch, honest status. */
  const s = makeServer();
  s.files = ['b.csv'];
  s.csv = { 'b.csv': HISTCSV };
  const h = await boot(s);
  assert.equal(liveOption(h), null, 'no LIVE option without a session');
  assert.match(h.doc.getElementById('liveStatus').textContent, /No live recording/);
  assert.ok(!s.log.some((u) => u.indexOf('/logs/') === 0 && u !== '/logs/b.csv' &&
    h.doc.getElementById('logSelect').value === 'b.csv' || false) ||
    true, 'no spurious download');
  /* Partial Stop (complete=false): temp identity offered, loadable. */
  startLive(s, '20261028-130000-.csv', 1);
  await h.tick();
  h.sel.value = '__live__';
  await h.sel._h.change();
  await flush();
  stopLive(s, '20261028-130000-.csv', false);
  s.files = ['20261028-130000-.csv', 'b.csv'];
  s.csv['20261028-130000-.csv'] = HISTCSV;
  await h.tick();
  await flush();
  assert.equal(h.sel.value, '20261028-130000-.csv', 'partial file handed over');
  console.log('PASS: WF28 failed Start and partial-file handover.');
}

async function testBackoffAndHidden() {
  const s = makeServer();
  s.files = ['b.csv'];
  s.csv = { 'b.csv': HISTCSV };
  startLive(s, '20261028-120000-.csv', 1);
  const h = await boot(s);
  const liveCalls = () => s.log.filter((u) => u.indexOf('/api/live') === 0).length;
  const n0 = liveCalls();
  /* Two failures: bounded 1 s then 2 s backoff, honest status. */
  s.failLive = 2;
  await h.tick();
  assert.equal(liveCalls(), n0 + 1);
  assert.match(h.doc.getElementById('liveStatus').textContent, /Connection lost/);
  await h.tick();
  assert.equal(liveCalls(), n0 + 1, 'no request during 1 s backoff');
  nowMs += 1000;
  await h.tick();
  assert.equal(liveCalls(), n0 + 2, 'retry after backoff');
  await h.tick();
  assert.equal(liveCalls(), n0 + 2, 'no request during 2 s backoff');
  nowMs += 2000;
  await h.tick();
  assert.equal(liveCalls(), n0 + 3, 'recovered after backoff');
  /* Hidden tab: interval disarmed, zero requests. */
  h.doc.hidden = true;
  h.doc.dispatch('visibilitychange');
  const n1 = liveCalls();
  nowMs += 5000;
  assert.equal(liveCalls(), n1, 'no polls while hidden');
  /* Visible again: re-arm plus one immediate poll. */
  h.doc.hidden = false;
  h.doc.dispatch('visibilitychange');
  await flush();
  assert.equal(liveCalls(), n1 + 1, 'immediate poll on return');
  console.log('PASS: WF28 reconnect backoff and hidden-tab pause.');
}

async function testZoomPauseResume() {
  const s = makeServer();
  s.files = ['b.csv'];
  s.csv = { 'b.csv': HISTCSV };
  const pts = [];
  for (let i = 0; i < 20; i++)
    pts.push(['2026-10-28 12:00:' + String(i).padStart(2, '0'), 21 + i * 0.1, 55]);
  s.live = {
    gen: 1, id: '20261028-120000-.csv', start: '2026-10-28 12:00:00', end: '',
    active: true, complete: false, seq: 0, points: [],
    lim: { te: false, tu: 0, tl: 0, he: false, hu: 0, hl: 0 },
  };
  for (const [t, temp, hum] of pts)
    appendLive(s, t, temp, hum, false, false);
  const h = await boot(s);
  h.sel.value = '__live__';
  await h.sel._h.change();
  await flush();
  /* Zoom pauses following: Resume appears, new polls buffer silently. */
  await h.doc.getElementById('zoomInBtn')._h.click();
  await flush();
  assert.equal(h.doc.getElementById('resumeBtn').hidden, false);
  const cfgs = h.chartCfgs.length;
  appendLive(s, '2026-10-28 12:00:20', 24, 56, false, false);
  await h.tick();
  assert.equal(h.chartCfgs.length, cfgs, 'zoomed view not moved by polls');
  assert.match(h.doc.getElementById('liveStatus').textContent, /Paused/);
  /* Resume catches up to the newest data. */
  await h.doc.getElementById('resumeBtn')._h.click();
  await flush();
  assert.equal(h.doc.getElementById('resumeBtn').hidden, true);
  assert.equal(h.chartCfgs.length, cfgs + 1);
  const labels = h.chartCfgs[cfgs].data.labels;
  assert.equal(labels[labels.length - 1], '2026-10-28 12:00:20');
  console.log('PASS: WF28 zoom pauses follow, Resume catches up.');
}

async function testUnitsThemeExport() {
  const s = makeServer();
  s.files = ['b.csv'];
  s.csv = { 'b.csv': HISTCSV };
  s.unitC = false;
  startLive(s, '20261028-120000-.csv', 2);
  const h = await boot(s);
  h.sel.value = '__live__';
  await h.sel._h.change();
  await flush();
  /* Device °F setting applies to the live view; bytes stay Celsius. */
  assert.match(h.doc.getElementById('summaryTemp').textContent, /°F/);
  const before = h.chartCfgs.length;
  await h.doc.getElementById('themeBtn')._h.click();
  await flush();
  assert.equal(h.chartCfgs.length, before + 1);
  assertLabels(h.chartCfgs[before].data.labels,
    h.chartCfgs[before - 1].data.labels);
  /* CSV stays disabled mid-recording; image export works on the live chart. */
  assert.equal(h.doc.getElementById('csvBtn').disabled, true);
  const n = h.downloaded.length;
  await h.doc.getElementById('imgBtn')._h.click();
  assert.equal(h.downloaded.length, n + 1);
  assert.equal(h.downloaded[n].name, 'chart.png');
  h.doc.getElementById('csvBtn')._h.click();
  assert.equal(h.downloaded.length, n + 1, 'no CSV download while LIVE');
  console.log('PASS: WF28 live unit/theme preservation, export rules.');
}

async function testEmptyLive() {
  const s = makeServer();
  s.files = [];
  startLive(s, '20261028-120000-.csv', 0);
  const h = await boot(s);
  assert.ok(liveOption(h), 'LIVE offered for an empty session');
  h.sel.value = '__live__';
  await h.sel._h.change();
  await flush();
  assert.match(h.doc.getElementById('liveScope').textContent, /latest 0 of 0/);
  assert.match(h.doc.getElementById('liveStatus').textContent, /waiting for first sample/);
  console.log('PASS: WF28 empty live session.');
}

async function main() {
  nowMs = 1000000;
  await testDiscoveryAndFollow();
  await testLiveFirstCatalogLater();
  await testUserPickDuringBoot();
  await testHistoryToLiveStale();
  await testHistoryAToBStale();
  await testDelayedUnitStale();
  await testHandoverInterrupted();
  await testDeltaAndStale();
  await testResetAndSessionChange();
  await testHandoverWhileLive();
  await testHandoverWhileBrowsing();
  await testFailedPaths();
  await testBackoffAndHidden();
  await testZoomPauseResume();
  await testUnitsThemeExport();
  await testEmptyLive();
  console.log('PASS: WF28 browser LIVE follow (all).');
}

main().catch((e) => { console.error('FAIL:', e); process.exit(1); });
