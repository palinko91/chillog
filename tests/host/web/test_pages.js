/* Page-level tests for the embedded Precision website: exact served bytes are
 * executed with DOM/fetch fixtures (no browser, no network, no install).
 * Run: node test_pages.js <repo-root>. */
const fs = require('node:fs');
const assert = require('node:assert/strict');
const vm = require('node:vm');

const ROOT = process.argv[2] + '/main/web/';
const read = (n) => fs.readFileSync(ROOT + n, 'utf8');
const appSource = read('app.js');

function makeStore() {
  return { _s: {}, getItem(k) { return this._s[k] || null; }, setItem(k, v) { this._s[k] = String(v); } };
}

/* Minimal DOM: elements by id plus created nodes; no HTML parsing anywhere. */
function makeDocument() {
  const byId = {};
  function el(id) {
    const e = {
      id: id || '', value: '', _text: '', className: '', hidden: false,
      disabled: false, style: {}, children: [], _h: {},
      appendChild(c) { this.children.push(c); return c; },
      add(o) { this.children.push(o); },
      /* Real <select>: options is a live view over children; the WF28
       * LIVE entry is inserted/removed at runtime. */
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
    /* Real DOM: assigning textContent replaces all children. */
    Object.defineProperty(e, 'textContent', {
      get() { return this._text; },
      set(v) { this._text = v; this.children = []; }
    });
    /* Real <select>: options is a live view over children. */
    Object.defineProperty(e, 'options', { get() { return this.children; } });
    if (id)
      byId[id] = e;
    return e;
  }
  const docEl = { _a: {}, setAttribute(k, v) { this._a[k] = v; }, getAttribute(k) { return this._a[k] || null; } };
  return {
    _byId: byId,
    documentElement: docEl,
    getElementById(id) {
      if (!byId[id])
        byId[id] = el(id);
      return byId[id];
    },
    createElement() { return el(null); },
    defaultView: { getComputedStyle() { return { getPropertyValue() { return ''; } }; } },
  };
}

function contextWith(doc, store, fetch, extra) {
  return Object.assign({
    document: doc, localStorage: store, fetch: fetch,
    setTimeout: (fn) => { Promise.resolve().then(() => fn()); return 0; },
    clearTimeout: () => {},
    setInterval: (fn) => 0,
    console: console, JSON: JSON, Math: Math, Date: Date,
    AbortController: AbortController, Object: Object, Array: Array,
    String: String, Number: Number, Promise: Promise,
  }, extra || {});
}

const flush = async (n) => { for (let i = 0; i < (n || 8); i++) await new Promise((r) => setImmediate(r)); };

function pageScripts(html) {
  const blocks = [...html.matchAll(/<script>([\s\S]*?)<\/script>/g)].map((m) => m[1]);
  assert.ok(blocks.length > 0, 'page has inline script');
  return blocks;
}

async function testRecordings() {
  const files = ['b.csv', 'a b.csv'];
  const csvText = '# chillog.start=2026-10-26 14:32:08\n' +
    '# temp_upper=28.0,temp_lower=20.0,humid_upper=80.0,humid_lower=20.0\n' +
    'timestamp,temp,humidity,temp_alert,humid_alert\n' +
    '2026-10-26 14:32:08,23.1,53,,\n' +
    '2026-10-26 14:32:09,,,,\n' +
    '2026-10-26 14:32:10,24.0,54,1,\n';
  let chartCfgs = [];
  function Chart(ctx, cfg) { chartCfgs.push(cfg); this._cfg = cfg; }
  Chart.prototype.destroy = function () {};
  Chart.prototype.toBase64Image = function () { return 'data:image/png;base64,xx'; };
  const downloaded = [];
  const doc = makeDocument();
  const origCreate = doc.createElement.bind(doc);
  doc.createElement = (tag) => {
    const e = origCreate(tag);
    if (tag === 'a') {
      e.click = () => downloaded.push({ href: e.href, name: e.download });
    }
    return e;
  };
  const fetch = async (url, opts) => {
    if (url === '/api/list')
      return { ok: true, json: async () => files };
    if (url === '/api/unit')
      return { ok: true, json: async () => ({ temp_unit_celsius: true }) };
    if (url.indexOf('/logs/') === 0)
      return { ok: true, text: async () => csvText };
    return { ok: false, status: 404 };
  };
  const ctx = contextWith(doc, makeStore(), fetch, { Chart: Chart });
  vm.runInNewContext(appSource + '\n' + pageScripts(read('index.html')).join('\n'), ctx);
  await flush();
  /* List populated with safe text nodes; first file auto-loaded. */
  const sel = doc.getElementById('logSelect');
  assert.equal(sel.children.length, 2);
  assert.equal(sel.children[0].value, 'b.csv');
  assert.equal(sel.children[0].textContent, 'b.csv');
  assert.equal(sel.value, 'b.csv');
  /* Period shows metadata start/end with seconds. */
  assert.equal(doc.getElementById('startVal').textContent, '2026-10-26 14:32:08');
  assert.equal(doc.getElementById('endVal').textContent, 'Not recorded');
  assert.equal(doc.getElementById('period').hidden, false);
  /* Chart: 2 solid measurements + 4 dashed limits, NaN gap preserved. */
  assert.equal(chartCfgs.length, 1);
  const sets = chartCfgs[0].data.datasets;
  assert.equal(sets.length, 6);
  assert.equal(sets[0].borderDash, undefined);
  assert.equal(sets[1].borderDash, undefined);
  for (let i = 2; i < 6; i++)
    /* Cross-realm values: compare structurally, not by prototype. */
    assert.equal(JSON.stringify(sets[i].borderDash), '[6,4]');
  assert.ok(Number.isNaN(sets[0].data[1]), 'missing temp sample is a gap');
  assert.ok(sets[2].data.every((v) => v === 28), 'limit line is constant');
  /* Temperature axis keeps every valid sample and relevant limit inside
   * with readable precision; humidity ticks stay integral; the legend
   * keeps breathing room. Samples and CSV precision are untouched. */
  const yT = chartCfgs[0].options.scales.yT;
  assert.equal(yT.suggestedMin, 20);
  assert.equal(yT.suggestedMax, 28);
  assert.equal(yT.ticks.precision, 2);
  assert.equal(chartCfgs[0].options.scales.yH.ticks.precision, 0);
  const legend = chartCfgs[0].options.plugins.legend.labels;
  assert.equal(legend.padding, 14);
  assert.equal(legend.boxWidth, 12);
  /* Alert summary is visible text, not markup. */
  assert.match(doc.getElementById('alertLine').textContent, /1 temperature alert/);
  /* Recording summary: collapsed native details, honest min/max/avg/counts. */
  assert.equal(doc.getElementById('summaryBox').hidden, false);
  assert.equal(doc.getElementById('summaryBox').open, false);
  assert.match(doc.getElementById('summaryTemp').textContent,
    /Temperature: min 23\.1, max 24, avg .* °C \(2 samples\)/);
  assert.match(doc.getElementById('summaryHumid').textContent,
    /Humidity: min 53, max 54, avg .* % \(2 samples\)/);
  assert.match(doc.getElementById('summaryDur').textContent, /Duration: 2 s/);
  /* Theme toggle preserves selection and data. */
  const before = chartCfgs.length;
  await doc.getElementById('themeBtn')._h.click();
  await flush();
  assert.equal(chartCfgs.length, before + 1);
  assert.equal(chartCfgs[1].data.labels[0], '2026-10-26 14:32:08');
  /* CSV download encodes the real filename; image export works. */
  sel.value = 'a b.csv';
  await sel._h.change();
  await flush();
  doc.getElementById('csvBtn')._h.click();
  assert.equal(downloaded[0].href, '/logs/a%20b.csv');
  assert.equal(downloaded[0].name, 'a b.csv');
  doc.getElementById('imgBtn')._h.click();
  assert.equal(downloaded[1].name, 'chart.png');
  console.log('PASS: recordings page (list/selection/period/dashed limits/gaps/theme/download/export).');
}

async function testRecordingsSdBadge() {
  /* WF18: qualified SD identities keep exact values for selection/download
   * while labels show the source badge. */
  const files = ['sd:dup.csv', 'dup.csv'];
  const csvText = '# chillog.start=2026-10-26 14:32:08\n' +
    'timestamp,temp,humidity,temp_alert,humid_alert\n' +
    '2026-10-26 14:32:08,23.1,53,,\n';
  const doc = makeDocument();
  const fetched = [];
  const fetch = async (url, opts) => {
    fetched.push(url);
    if (url === '/api/list')
      return { ok: true, json: async () => files };
    if (url === '/api/unit')
      return { ok: true, json: async () => ({ temp_unit_celsius: true }) };
    if (url.indexOf('/logs/') === 0)
      return { ok: true, text: async () => csvText };
    return { ok: false, status: 404 } };
  const ctx = contextWith(doc, makeStore(), fetch, { Chart: function () {} });
  vm.runInNewContext(appSource + '\n' + pageScripts(read('index.html')).join('\n'), ctx);
  await flush();
  const sel = doc.getElementById('logSelect');
  assert.equal(sel.children.length, 2);
  assert.equal(sel.children[0].value, 'sd:dup.csv');
  assert.equal(sel.children[0].textContent, 'dup.csv [SD]');
  assert.equal(sel.children[1].value, 'dup.csv');
  assert.equal(sel.children[1].textContent, 'dup.csv');
  /* First entry auto-loads through the qualified download URI. */
  assert.ok(fetched.indexOf('/logs/sd%3Adup.csv') !== -1,
    'SD download uses the qualified identity');
  /* Reselecting the bare twin resolves to internal flash, not the card. */
  sel.value = 'dup.csv';
  await sel._h.change();
  await flush();
  assert.ok(fetched.indexOf('/logs/dup.csv') !== -1,
    'bare identity downloads the internal file');
  console.log('PASS: recordings SD badge (qualified values, badged labels, distinct downloads).');
}

async function testRecordingLimitForms() {
  /* Writer's real header forms drive datasets, axes, ranges, dashes and the
   * truthful limits line — not just the parser. Temperatures around 23 °C
   * keep the yT min-span path live alongside the limits. */
  const mk = async (header) => {
    const csvText = '# chillog.start=2026-10-26 14:32:08\n' + header +
      'timestamp,temp,humidity,temp_alert,humid_alert\n' +
      '2026-10-26 14:32:08,23.1,53,,\n' +
      '2026-10-26 14:32:10,23.3,54,1,\n';
    const chartCfgs = [];
    function Chart(ctx, cfg) { chartCfgs.push(cfg); }
    Chart.prototype.destroy = function () {};
    const doc = makeDocument();
    const fetch = async (url) => {
      if (url === '/api/list')
        return { ok: true, json: async () => ['r.csv'] };
      if (url === '/api/unit')
        return { ok: true, json: async () => ({ temp_unit_celsius: true }) };
      if (url.indexOf('/logs/') === 0)
        return { ok: true, text: async () => csvText };
      return { ok: false, status: 404 };
    };
    const ctx = contextWith(doc, makeStore(), fetch, { Chart: Chart });
    vm.runInNewContext(appSource + '\n' + pageScripts(read('index.html')).join('\n'), ctx);
    await flush();
    return { doc: doc, chartCfgs: chartCfgs };
  };
  const dashed = (sets) => sets.filter((s) =>
    JSON.stringify(s.borderDash) === '[6,4]');

  /* Temperature-only (current writer: humid keys omitted). */
  let r = await mk('# temp_upper=28,temp_lower=20\n');
  let sets = r.chartCfgs[0].data.datasets;
  assert.equal(sets.length, 4, '2 solid + 2 temp limits');
  assert.equal(dashed(sets).length, 2);
  assert.ok(dashed(sets).every((s) => s.yAxisID === 'yT'), 'temp limits on yT');
  assert.ok(dashed(sets).some((s) => s.data.every((v) => v === 28)));
  assert.ok(dashed(sets).some((s) => s.data.every((v) => v === 20)));
  assert.equal(r.chartCfgs[0].options.scales.yT.suggestedMin, 20);
  assert.equal(r.chartCfgs[0].options.scales.yT.suggestedMax, 28);
  assert.equal(r.doc.getElementById('limitLine').textContent,
    'Limits: Temp 20–28 °C.');
  assert.equal(r.doc.getElementById('limitLine').hidden, false);
  /* Easy hover: index mode shows the recorded timestamp plus both
   * measurements; limit lines stay out of the tooltip. */
  assert.equal(r.chartCfgs[0].options.interaction.mode, 'index');
  assert.equal(r.chartCfgs[0].options.interaction.intersect, false);
  assert.equal(typeof r.chartCfgs[0].options.plugins.tooltip.filter, 'function');
  assert.equal(typeof r.chartCfgs[0].options.plugins.tooltip.callbacks.title, 'function');
  assert.equal(typeof r.chartCfgs[0].options.plugins.tooltip.callbacks.label, 'function');
  assert.equal(r.chartCfgs[0].options.plugins.tooltip.filter({ datasetIndex: 0 }), true);
  assert.equal(r.chartCfgs[0].options.plugins.tooltip.filter({ datasetIndex: 2 }), false);
  assert.equal(r.chartCfgs[0].options.plugins.tooltip.callbacks.title([{ dataIndex: 1 }]),
    r.chartCfgs[0].data.labels[1], 'hover title is the recorded timestamp');
  assert.match(r.chartCfgs[0].options.plugins.tooltip.callbacks.label({ datasetIndex: 1, parsed: { y: 23.3 } }),
    /Temperature: 23.3/, 'hover shows temperature');
  assert.match(r.chartCfgs[0].options.plugins.tooltip.callbacks.label({ datasetIndex: 0, parsed: { y: NaN } }),
    /no data/, 'hover marks missing samples');
  assert.equal(typeof r.chartCfgs[0].options.scales.x.ticks.callback, 'function');
  /* Theme redraw preserves the recorded limits. */
  await r.doc.getElementById('themeBtn')._h.click();
  await flush();
  assert.equal(r.chartCfgs.length, 2);
  assert.equal(r.chartCfgs[1].data.datasets.length, 4);
  assert.ok(r.chartCfgs[1].data.datasets.some((s) =>
    JSON.stringify(s.borderDash) === '[6,4]' && s.data.every((v) => v === 28)));

  /* User-reported long decimals trim to two places, zeros stripped. */
  r = await mk('# temp_upper=36.2000008,temp_lower=12.6000004\n');
  assert.equal(r.doc.getElementById('limitLine').textContent,
    'Limits: Temp 12.6–36.2 °C.');
  /* Axis ranges keep full recorded precision (no clipping, no rounding). */
  assert.ok(Math.abs(r.chartCfgs[0].options.scales.yT.suggestedMin - 12.6000004) < 1e-9);
  assert.ok(Math.abs(r.chartCfgs[0].options.scales.yT.suggestedMax - 36.2000008) < 1e-9);

  /* Valid zero stays visible, never hidden or treated as missing. */
  r = await mk('# temp_upper=28,temp_lower=0\n');
  assert.equal(r.doc.getElementById('limitLine').textContent,
    'Limits: Temp 0–28 °C.');
  assert.equal(r.doc.getElementById('limitLine').hidden, false);

  /* Humidity-only (current writer: temp keys omitted). */
  r = await mk('# humid_upper=80,humid_lower=20\n');
  sets = r.chartCfgs[0].data.datasets;
  assert.equal(sets.length, 4, '2 solid + 2 humid limits');
  assert.ok(dashed(sets).every((s) => s.yAxisID === 'yH'), 'humid limits on yH');
  assert.ok(dashed(sets).some((s) => s.data.every((v) => v === 80)));
  assert.equal(r.doc.getElementById('limitLine').textContent,
    'Limits: Humid 20–80 %.');

  /* Historical empty-value form: temp pair valid, humid empty. */
  r = await mk('# temp_upper=26.0,temp_lower=20.0,humid_upper=,humid_lower=\n');
  sets = r.chartCfgs[0].data.datasets;
  assert.equal(sets.length, 4, 'empty humid pair renders nothing');
  assert.ok(dashed(sets).every((s) => s.yAxisID === 'yT'));
  assert.equal(r.doc.getElementById('limitLine').textContent,
    'Limits: Temp 20–26 °C.');

  /* Malformed temp pair keeps the valid humid pair. */
  r = await mk('# temp_upper=oops,temp_lower=20,humid_upper=80,humid_lower=20\n');
  sets = r.chartCfgs[0].data.datasets;
  assert.equal(sets.length, 4);
  assert.ok(dashed(sets).every((s) => s.yAxisID === 'yH'));
  assert.equal(r.doc.getElementById('limitLine').textContent,
    'Limits: Humid 20–80 %.');

  /* No metadata: the optional summary stays hidden, measurements untouched. */
  r = await mk('');
  sets = r.chartCfgs[0].data.datasets;
  assert.equal(sets.length, 2, 'measurements only');
  assert.equal(r.doc.getElementById('limitLine').hidden, true);
  assert.equal(sets[0].data.length, 2);
  console.log('PASS: recording limit forms (writer variants, axes, ranges, dashes, theme, export-safe).');
}

async function testFahrenheitAndLegend() {
  /* Device °F setting converts displayed measurements, limits, ranges and
   * summaries; raw CSV values, alerts and downloads stay Celsius. The legend
   * shows two measurements plus one conditional Limits key; Limits toggles
   * every recorded limit line as a group. */
  const csvText = '# chillog.start=2026-10-26 14:32:08\n' +
    '# temp_upper=28,temp_lower=20,humid_upper=80,humid_lower=20\n' +
    'timestamp,temp,humidity,temp_alert,humid_alert\n' +
    '2026-10-26 14:32:08,23.1,53,,\n' +
    '2026-10-26 14:32:10,24.0,54,1,\n';
  const chartCfgs = [];
  function Chart(ctx, cfg) { chartCfgs.push(cfg); }
  Chart.prototype.destroy = function () {};
  const doc = makeDocument();
  const fetch = async (url) => {
    if (url === '/api/list')
      return { ok: true, json: async () => ['f.csv'] };
    if (url === '/api/unit')
      return { ok: true, json: async () => ({ temp_unit_celsius: false }) };
    if (url.indexOf('/logs/') === 0)
      return { ok: true, text: async () => csvText };
    return { ok: false, status: 404 };
  };
  const ctx = contextWith(doc, makeStore(), fetch, { Chart: Chart });
  vm.runInNewContext(appSource + '\n' + pageScripts(read('index.html')).join('\n'), ctx);
  await flush();
  assert.equal(chartCfgs.length, 1);
  const cfg = chartCfgs[0];
  const sets = cfg.data.datasets;
  assert.equal(sets.length, 6);
  /* Converted measurements, raw humidity/alerts untouched. */
  assert.equal(sets[1].label, 'Temperature °F');
  assert.ok(Math.abs(sets[1].data[0] - (23.1 * 9 / 5 + 32)) < 1e-9);
  /* Cross-realm values: compare structurally, not by prototype. */
  assert.equal(JSON.stringify(sets[0].data), '[53,54]', 'humidity stays raw');
  assert.equal(JSON.stringify(sets[1].pointRadius), '[0,4]', 'alert markers preserved');
  /* Converted limits on their own axes with dashed styling. */
  assert.equal(sets[2].label, 'Limits');
  assert.ok(sets.slice(2).every((s) =>
    JSON.stringify(s.borderDash) === '[6,4]'));
  assert.ok(Math.abs(sets[2].data[0] - 82.4) < 1e-6, 'upper limit °F');
  assert.ok(sets[2].yAxisID === 'yT');
  assert.ok(Math.abs(cfg.options.scales.yT.suggestedMin - 68) < 1e-9);
  assert.ok(Math.abs(cfg.options.scales.yT.suggestedMax - 82.4) < 1e-6);
  assert.equal(cfg.options.scales.yT.title.text, 'Temperature °F');
  assert.equal(cfg.options.scales.yH.max, 100);
  /* Converted, trimmed summary; hover keeps timestamp + measurements. */
  assert.match(doc.getElementById('limitLine').textContent,
    /Limits: Temp 68–82.4 °F, Humid 20–80 %\./);
  assert.equal(doc.getElementById('limitLine').hidden, false);
  assert.equal(cfg.options.interaction.mode, 'index');
  assert.equal(cfg.options.interaction.intersect, false);
  assert.equal(typeof cfg.options.plugins.tooltip.callbacks.title, 'function');
  assert.equal(cfg.options.plugins.tooltip.filter({ datasetIndex: 1 }), true);
  assert.equal(cfg.options.plugins.tooltip.filter({ datasetIndex: 4 }), false);
  assert.equal(cfg.options.plugins.tooltip.callbacks.title([{ dataIndex: 0 }]),
    cfg.data.labels[0], 'hover title is the recorded timestamp');
  /* Legend filter: two measurements plus the Limits key. */
  const shown = [0, 1, 2, 3, 4, 5].filter((i) =>
    cfg.options.plugins.legend.labels.filter({ datasetIndex: i }));
  assert.deepEqual(shown, [0, 1, 2]);
  /* Limits toggles the group; measurements toggle alone. */
  const vis = { 0: true, 1: true, 2: true, 3: true, 4: true, 5: true };
  const fake = { data: { datasets: sets },
    isDatasetVisible: (i) => !!vis[i],
    show: (i) => { vis[i] = true; }, hide: (i) => { vis[i] = false; } };
  const onClick = cfg.options.plugins.legend.onClick;
  onClick({}, { datasetIndex: 2 }, { chart: fake });
  assert.deepEqual([vis[2], vis[3], vis[4], vis[5]], [false, false, false, false]);
  assert.equal(vis[0], true);
  onClick({}, { datasetIndex: 2 }, { chart: fake });
  assert.deepEqual([vis[2], vis[3], vis[4], vis[5]], [true, true, true, true]);
  onClick({}, { datasetIndex: 0 }, { chart: fake });
  assert.equal(vis[0], false);
  assert.equal(vis[1], true);
  /* Limits marker: neutral dashed stroke via the shared helper, not a
   * coloured circle; usePointStyle stays on for the measurement circles.
   * The stock default generator runs first, so plotted colours/dashes
   * (asserted above) feed the legend unchanged. */
  const labels = cfg.options.plugins.legend.labels;
  assert.equal(labels.usePointStyle, true);
  assert.equal(typeof labels.generateLabels, 'function');
  const made = [
    { text: 'Humidity %', datasetIndex: 0, pointStyle: 'circle',
      fillStyle: 'humid', strokeStyle: 'humid', lineWidth: 1 },
    { text: 'Temperature °F', datasetIndex: 1, pointStyle: 'circle',
      fillStyle: 'temp', strokeStyle: 'temp', lineWidth: 1 },
    { text: 'Limits', datasetIndex: 2, pointStyle: 'circle',
      fillStyle: 'temp', strokeStyle: 'temp', hidden: false, lineWidth: 2 }
  ];
  Chart.defaults = { plugins: { legend: { labels: {
    generateLabels: function () { return made; } } } } };
  const mapped = labels.generateLabels.call({}, {});
  assert.equal(mapped.length, 3);
  assert.equal(mapped[0].pointStyle, 'circle', 'humidity stays a circle');
  assert.equal(mapped[1].pointStyle, 'circle', 'temperature stays a circle');
  const lim = mapped[2];
  assert.equal(lim.pointStyle, 'line', 'limits marker is a stroke, not a circle');
  assert.equal(JSON.stringify(lim.lineDash), '[6,4]');
  assert.equal(lim.lineWidth, 2);
  assert.equal(lim.strokeStyle, lim.fillStyle, 'single neutral colour');
  assert.equal(typeof lim.strokeStyle, 'string');
  assert.equal(lim.datasetIndex, 2, 'group toggle target kept');
  assert.equal(lim.hidden, false);
  assert.equal(lim.text, 'Limits');
  /* Theme redraw preserves converted limits and the compact legend. */
  await doc.getElementById('themeBtn')._h.click();
  await flush();
  assert.equal(chartCfgs.length, 2);
  assert.equal(chartCfgs[1].data.datasets.length, 6);
  assert.equal(chartCfgs[1].data.datasets[1].label, 'Temperature °F');
  assert.ok(chartCfgs[1].data.datasets[2].data.every((v) => Math.abs(v - 82.4) < 1e-6));
  console.log('PASS: Fahrenheit display (converted views, raw CSV, legend group, theme).');
}

async function testHumidLimitsStayPercent() {
  /* Humidity limits are percentages in both unit modes: only the
   * temperature axis converts. Covers the reported defect (20/80 %
   * rendered as ~68/176 in Fahrenheit, one line lost off-chart). */
  const mk = async (unitC, header) => {
    const csvText = '# chillog.start=2026-10-26 14:32:08\n' + header +
      'timestamp,temp,humidity,temp_alert,humid_alert\n' +
      '2026-10-26 14:32:08,23.1,53,,\n' +
      '2026-10-26 14:32:10,24.0,54,1,\n';
    const chartCfgs = [];
    function Chart(ctx, cfg) { chartCfgs.push(cfg); }
    Chart.prototype.destroy = function () {};
    const doc = makeDocument();
    const fetch = async (url) => {
      if (url === '/api/list')
        return { ok: true, json: async () => ['h.csv'] };
      if (url === '/api/unit')
        return { ok: true, json: async () => ({ temp_unit_celsius: unitC }) };
      if (url.indexOf('/logs/') === 0)
        return { ok: true, text: async () => csvText };
      return { ok: false, status: 404 };
    };
    const ctx = contextWith(doc, makeStore(), fetch, { Chart: Chart });
    vm.runInNewContext(appSource + '\n' + pageScripts(read('index.html')).join('\n'), ctx);
    await flush();
    return { chartCfgs: chartCfgs, doc: doc };
  };
  const dashed = (s) => JSON.stringify(s.borderDash) === '[6,4]';
  /* Humidity-only 20-80 stays exactly 20 and 80 in both unit modes. */
  for (const unitC of [true, false]) {
    const r = await mk(unitC, '# humid_upper=80,humid_lower=20\n');
    assert.equal(r.chartCfgs.length, 1);
    const sets = r.chartCfgs[0].data.datasets;
    assert.equal(sets.length, 4, 'humidity-only: 2 measurements + 2 limits');
    assert.ok(sets.slice(2).every((s) => s.yAxisID === 'yH' && dashed(s)));
    assert.equal(JSON.stringify(sets[2].data), '[80,80]', 'humid upper unconverted');
    assert.equal(JSON.stringify(sets[3].data), '[20,20]', 'humid lower unconverted');
  }
  /* Combined limits in Fahrenheit: temperature converts, humidity does not;
   * a valid zero humidity limit stays a visible zero, never dropped. */
  const f = await mk(false, '# temp_upper=28,temp_lower=20,humid_upper=80,humid_lower=0\n');
  const fs = f.chartCfgs[0].data.datasets;
  assert.equal(fs.length, 6);
  assert.ok(Math.abs(fs[2].data[0] - 82.4) < 1e-6, 'temp upper converts to F');
  assert.ok(Math.abs(fs[3].data[0] - 68) < 1e-9, 'temp lower converts to F');
  assert.equal(JSON.stringify(fs[4].data), '[80,80]', 'humid upper stays percent');
  assert.equal(JSON.stringify(fs[5].data), '[0,0]', 'valid zero humid stays zero');
  /* Theme change and reselection keep the same plotted values and axes. */
  await f.doc.getElementById('themeBtn')._h.click();
  await flush();
  assert.equal(f.chartCfgs.length, 2);
  const rs = f.chartCfgs[1].data.datasets;
  assert.equal(JSON.stringify(rs[4].data), '[80,80]');
  assert.equal(JSON.stringify(rs[5].data), '[0,0]');
  assert.ok(rs.slice(2).every((s) => dashed(s)));
  const sel = f.doc.getElementById('logSelect');
  sel.value = 'h.csv';
  await sel._h.change();
  await flush();
  assert.equal(f.chartCfgs.length, 3);
  const qs = f.chartCfgs[2].data.datasets;
  assert.equal(JSON.stringify(qs[4].data), '[80,80]', 'reselection keeps percents');
  assert.equal(JSON.stringify(qs[5].data), '[0,0]');
  /* Missing humidity pair stays absent; temperature-only still converts. */
  const t = await mk(false, '# temp_upper=28,temp_lower=20\n');
  assert.equal(t.chartCfgs[0].data.datasets.length, 4, 'no humid limits plotted');
  assert.ok(Math.abs(t.chartCfgs[0].data.datasets[2].data[0] - 82.4) < 1e-6);
  console.log('PASS: humidity limits stay percent in C and F (theme/reselect safe).');
}

async function testRecordingsEmptyAndError() {
  const mk = async (listImpl) => {
    const doc = makeDocument();
    function Chart() {}
    Chart.prototype.destroy = function () {};
    const fetch = async (url) => {
      if (url === '/api/list')
        return listImpl();
      throw new Error('offline');
    };
    const ctx = contextWith(doc, makeStore(), fetch, { Chart: Chart });
    vm.runInNewContext(appSource + '\n' + pageScripts(read('index.html')).join('\n'), ctx);
    await flush();
    return doc;
  };
  let doc = await mk(async () => ({ ok: true, json: async () => [] }));
  assert.equal(doc.getElementById('emptyState').hidden, false);
  doc = await mk(async () => ({ ok: false, status: 500 }));
  assert.equal(doc.getElementById('errorState').hidden, false);
  assert.match(doc.getElementById('errorState').textContent, /connection/);
  console.log('PASS: recordings page empty/error states.');
}

async function testSettings() {
  const posted = [];
  let confirmed = false;
  const doc = makeDocument();
  const fetch = async (url, opts) => {
    if (url === '/api/wifi/status')
      return {
        ok: true,
        json: async () => ({
          sta_status: 'connected', sta_ssid: '<img src=x>', sta_ip: '192.0.2.5',
          sta_configured: true
        })
      };
    if (url === '/api/wifi/scan?start=1')
      return { ok: true, json: async () => [] };
    if (url === '/api/wifi/scan')
      return { ok: true, json: async () => [{ ssid: 'ExampleNet <b>', rssi: -50 }] };
    if (url === '/api/wifi/connect') {
      posted.push(JSON.parse(opts.body));
      return { ok: true, json: async () => ({ success: true }) };
    }
    if (url === '/api/wifi/forget') {
      posted.push({ forget: true });
      return { ok: true, json: async () => ({}) };
    }
    if (url === '/api/wifi/disconnect') {
      posted.push({ disconnect: true });
      return { ok: true, json: async () => ({ success: true }) };
    }
    if (url === '/api/time') {
      posted.push({ clock: true, epoch: JSON.parse(opts.body).epoch });
      return { ok: true, json: async () => ({ success: true }) };
    }
    if (url === '/api/unit') {
      if (opts && opts.method === 'POST') {
        posted.push({ unit: JSON.parse(opts.body).temp_unit_celsius });
        return {
          ok: true,
          json: async () => ({
            temp_unit_celsius: posted[posted.length - 1].unit
          })
        };
      }
      return { ok: true, json: async () => ({ temp_unit_celsius: true }) };
    }
    throw new Error('unexpected ' + url);
  };
  const ctx = contextWith(doc, makeStore(), fetch, {
    window: { confirm: () => { confirmed = true; return true; } },
  });
  vm.runInNewContext(appSource + '\n' + pageScripts(read('settings.html')).join('\n'), ctx);
  await flush(12);
  /* Hostile SSID lands in textContent, never markup; badge from allowlist. */
  assert.equal(doc.getElementById('staName').textContent, '<img src=x>');
  assert.equal(doc.getElementById('staBadge').className, 'badge badge-ok');
  assert.equal(doc.getElementById('forgetBtn').hidden, false);
  /* Scan renders safe items; picking fills the form. */
  await doc.getElementById('scanBtn')._h.click();
  await flush(20);
  const list = doc.getElementById('scanResults');
  assert.ok(list.children.length > 0);
  assert.equal(list.children[0].children[0].textContent, 'ExampleNet <b>');
  list.children[0]._h.click();
  assert.equal(doc.getElementById('ssid').value, 'ExampleNet <b>');
  /* Empty SSID is a form error, not a request. */
  doc.getElementById('ssid').value = '';
  const nBefore = posted.length;
  await doc.getElementById('connectBtn')._h.click();
  await flush();
  assert.equal(posted.length, nBefore);
  assert.equal(doc.getElementById('wifiError').hidden, false);
  /* Valid connect posts JSON and forget confirms. */
  doc.getElementById('ssid').value = 'ExampleNet';
  doc.getElementById('password').value = 'secret';
  await doc.getElementById('connectBtn')._h.click();
  await flush();
  assert.equal(posted[posted.length - 1].ssid, 'ExampleNet');
  assert.equal(posted[posted.length - 1].password, 'secret');
  await doc.getElementById('disconnectBtn')._h.click();
  await flush();
  assert.ok(posted[posted.length - 1].disconnect);
  await doc.getElementById('forgetBtn')._h.click();
  await flush();
  assert.ok(confirmed && posted[posted.length - 1].forget);
  /* Clock action lives in Settings: one click posts the epoch. */
  await doc.getElementById('clockBtn')._h.click();
  await flush();
  const clk = posted[posted.length - 1];
  assert.ok(clk.clock);
  assert.match(clk.epoch, /^\d+$/);
  assert.match(doc.getElementById('clockResult').textContent, /Time set/);
  /* Unit toggle reads the device truth on load, writes on explicit clicks.
   * Pressed state rides className here (fixture setAttribute is a no-op). */
  assert.match(doc.getElementById('unitCBtn').className, /btn-primary/);
  assert.match(doc.getElementById('unitFBtn').className, /btn-outline/);
  await doc.getElementById('unitFBtn')._h.click();
  await flush();
  assert.equal(posted[posted.length - 1].unit, false);
  assert.match(doc.getElementById('unitResult').textContent, /Display unit: °F/);
  assert.match(doc.getElementById('unitFBtn').className, /btn-primary/);
  assert.match(doc.getElementById('unitCBtn').className, /btn-outline/);
  await doc.getElementById('unitCBtn')._h.click();
  await flush();
  assert.equal(posted[posted.length - 1].unit, true);
  assert.match(doc.getElementById('unitResult').textContent, /Display unit: °C/);
  assert.equal(doc.getElementById('unitCBtn').disabled, false);
  assert.equal(doc.getElementById('unitFBtn').disabled, false);
  console.log('PASS: settings page (status/scan/connect/forget/clock, safe text).');
}

function testStaticShell() {
  for (const name of ['index.html', 'settings.html', 'clock.html']) {
    const html = read(name);
    assert.match(html, /<meta name="viewport"/);
    assert.match(html, /<a class="brand" href="\/">Chillog<\/a>/);
    assert.match(html, /<a href="\/"[^>]*>Recordings<\/a>/);
    assert.match(html, /<a href="\/web\/wifi\.html"[^>]*>Settings<\/a>/);
    assert.match(html, /id="themeBtn"/);
  }
  const clock = read('clock.html');
  assert.match(clock, /<a class="btn btn-outline" href="\/web\/wifi\.html">Back to Settings<\/a>/);
  assert.match(clock, /<a class="btn btn-outline" href="\/">Back to recordings<\/a>/);
  const settings = read('settings.html');
  assert.match(settings, /<button class="btn btn-primary" id="clockBtn" type="button">Use this device's time<\/button>/);
  assert.match(settings, /id="clockResult"/);
  assert.match(settings, /<h2 id="unitTitle">Display units<\/h2>/);
  assert.match(settings, /role="radiogroup" aria-label="Temperature display unit"/);
  assert.match(settings, /<button class="btn btn-outline" id="unitCBtn" type="button" aria-pressed="true">°C<\/button>/);
  assert.match(settings, /<button class="btn btn-outline" id="unitFBtn" type="button" aria-pressed="false">°F<\/button>/);
  assert.match(settings, /id="unitResult"/);
  assert.match(settings, /Chillog\.setDeviceUnit\((true|false), unitButtons\(\),/);
  assert.match(settings, /Chillog\.setUnitPressed\(btns, isCelsius\)/);
  const index = read('index.html');
  /* Limits legend marker: neutral dashed stroke through the shared helper,
   * stock default generator first, usePointStyle kept for the circles;
   * plotted limit series keep their own colours and [6,4] dashes. */
  assert.match(index, /usePointStyle: true/);
  assert.match(index, /generateLabels: function \(chart\) \{/);
  assert.match(index, /Chillog\.limitsLegendLabels\(/);
  assert.match(index, /Chart\.defaults\.plugins\.legend\.labels\.generateLabels/);
  assert.ok(/borderDash: \[6, 4\]/.test(index), 'plotted limit dashes kept');
  for (const src of [appSource, ...['index.html', 'settings.html', 'clock.html'].map(read)]) {
    assert.ok(!/innerHTML\s*=/.test(src), 'no innerHTML assembly with device data');
  }
  console.log('PASS: shell static checks (nav/theme/back-links/clock link, no innerHTML).');
}

async function testMenu() {
  /* Hamburger menu: touch/click toggles, keyboard Escape closes, a plain
   * keypress never closes, and the destinations stay the same anchors.
   * (aria-expanded is a setAttribute call here — a no-op in this fixture —
   * so state is asserted through the menu-open class instead.) */
  const doc = makeDocument();
  const fetch = async () => ({ ok: true, json: async () => [] });
  function Chart() {}
  Chart.prototype.destroy = function () {};
  const ctx = contextWith(doc, makeStore(), fetch, { Chart: Chart });
  vm.runInNewContext(appSource + '\n' + pageScripts(read('index.html')).join('\n'), ctx);
  await flush();
  const btn = doc.getElementById('menuBtn');
  const nav = doc.getElementById('siteNav');
  assert.ok(btn && nav, 'menu control and nav exist');
  const isOpen = () => (' ' + (nav.className || '') + ' ').indexOf(' menu-open ') !== -1;
  assert.equal(isOpen(), false, 'menu closed by default');
  await btn._h.click();
  assert.equal(isOpen(), true, 'touch/click opens the menu');
  await nav._h.keydown({ key: 'Enter' });
  assert.equal(isOpen(), true, 'plain keypress never closes');
  await nav._h.keydown({ key: 'Escape' });
  assert.equal(isOpen(), false, 'Escape closes');
  await btn._h.keydown({ key: 'Escape' });
  assert.equal(isOpen(), false, 'Escape while closed is a no-op');
  console.log('PASS: mobile menu (touch/keyboard/Escape/truthful state).');
}

async function testPendingConnect() {
  for (const outcome of ['connected', 'failed', 'timeout']) {
    const doc = makeDocument();
    let connecting = false, polls = 0;
    const fetch = async (url) => {
      if (url === '/api/wifi/connect') {
        connecting = true;
        return { ok: true, status: 202, json: async () => ({ success: true, pending: true }) };
      }
      if (url === '/api/wifi/status') {
        if (connecting) polls++;
        const state = !connecting ? 'disconnected' :
          outcome === 'failed' ? 'failed' :
          outcome === 'connected' && polls >= 3 ? 'connected' : 'connecting';
        if (state === 'connecting') assert.notEqual(doc.getElementById('toast').textContent, 'Connected.');
        return { ok: true, json: async () => ({
          sta_status: state, sta_connected: state === 'connected', sta_configured: true
        }) };
      }
      throw new Error('unexpected ' + url);
    };
    const ctx = contextWith(doc, makeStore(), fetch);
    vm.runInNewContext(appSource + '\n' + pageScripts(read('settings.html')).join('\n'), ctx);
    await flush();
    doc.getElementById('ssid').value = 'ExampleNet';
    await doc.getElementById('connectBtn')._h.click();
    await flush();
    assert.equal(doc.getElementById('connectBtn').disabled, false);
    if (outcome === 'connected') {
      assert.ok(polls >= 3);
      assert.equal(doc.getElementById('toast').textContent, 'Connected.');
    } else {
      assert.match(doc.getElementById('wifiError').textContent, new RegExp(outcome));
      assert.notEqual(doc.getElementById('toast').textContent, 'Connected.');
    }
  }
  console.log('PASS: pending connection waits for real status, reports failed/timeout, releases controls.');
}

async function testUnitFailure() {
  /* Offline device: the toggle reports honestly, reverts to the read-back
   * unit and releases both buttons — never stuck, never mislabelled. */
  const doc = makeDocument();
  const fetch = async (url, opts) => {
    if (url === '/api/unit' && !(opts && opts.method === 'POST'))
      return { ok: true, json: async () => ({ temp_unit_celsius: true }) };
    throw new Error('offline');
  };
  const ctx = contextWith(doc, makeStore(), fetch, {});
  vm.runInNewContext(appSource + '\n' + pageScripts(read('settings.html')).join('\n'), ctx);
  await flush(12);
  await doc.getElementById('unitFBtn')._h.click();
  await flush();
  assert.match(doc.getElementById('unitResult').textContent, /Could not set unit/);
  assert.match(doc.getElementById('unitCBtn').className, /btn-primary/);
  assert.match(doc.getElementById('unitFBtn').className, /btn-outline/);
  assert.equal(doc.getElementById('unitCBtn').disabled, false);
  assert.equal(doc.getElementById('unitFBtn').disabled, false);
  console.log('PASS: unit toggle failure reverts and releases controls.');
}

async function testEarlyThemeInit() {
  /* The saved theme is restored in <head>, before the stylesheet, so the
   * first paint already uses the right variables (no dark flash on the way
   * to Light). Read-only: the snippet never writes storage. */
  function headScript(html, name) {
    const head = html.match(/<head>([\s\S]*?)<\/head>/)[1];
    assert.ok(head.indexOf('<script>') !== -1 &&
      head.indexOf('<script>') < head.indexOf('stylesheet'),
      name + ': synchronous init runs before the stylesheet');
    const scripts = [...head.matchAll(/<script>([\s\S]*?)<\/script>/g)]
      .map((m) => m[1]);
    assert.equal(scripts.length, 1, name + ': exactly one head script');
    const s = scripts[0];
    assert.ok(s.indexOf('setItem') === -1, name + ': init never writes storage');
    assert.ok(s.indexOf('fetch') === -1 && s.indexOf('setTimeout') === -1 &&
      s.indexOf('setInterval') === -1 && s.indexOf('async') === -1 &&
      s.indexOf('defer') === -1, name + ': no network, timers or deferral');
    assert.ok(s.indexOf('getItem') !== -1 && s.indexOf('setAttribute') !== -1,
      name + ': restores the validated preference');
    return s;
  }
  const pages = ['index.html', 'settings.html', 'clock.html'];
  const snippets = pages.map((p) => headScript(read(p), p));
  assert.equal(snippets[0], snippets[1], 'same init on every page');
  assert.equal(snippets[1], snippets[2], 'same init on every page');
  /* Behaviour: the head snippet alone flips a fresh markup-dark document. */
  const runHead = (snippet, stored, throwing) => {
    const doc = makeDocument();
    doc.documentElement.setAttribute('data-theme', 'dark'); // served markup
    const seen = {};
    const store = throwing ? {
      getItem() { throw new Error('no storage'); },
      setItem(k, v) { seen[k] = v; }
    } : {
      _s: stored ? { 'chillog-theme': stored } : {},
      getItem(k) {
        return Object.prototype.hasOwnProperty.call(this._s, k) ? this._s[k] : null;
      },
      setItem(k, v) { seen[k] = v; }
    };
    const ctx = { document: doc, localStorage: store, console: console };
    vm.runInNewContext(snippets[0], ctx);
    return { attr: doc.documentElement._a['data-theme'], writes: seen };
  };
  for (const saved of ['light', 'dark']) {
    const r = runHead(snippets[0], saved, false);
    assert.equal(r.attr, saved, 'saved ' + saved + ' restored before paint');
    assert.deepEqual(r.writes, {}, 'init performs no storage writes');
  }
  for (const saved of ['blue', '', null]) {
    const r = runHead(snippets[0], saved, false);
    assert.equal(r.attr, 'dark', 'invalid/missing keeps the markup default');
    assert.deepEqual(r.writes, {}, 'init performs no storage writes');
  }
  const r = runHead(snippets[0], null, true);
  assert.equal(r.attr, 'dark', 'storage failure keeps the default, no throw');
  assert.deepEqual(r.writes, {}, 'init performs no storage writes');
  console.log('PASS: early head theme init (before paint, read-only, validated).');
}

async function testThemePersistence() {
  /* Saved preference survives navigation: fresh page documents sharing one
   * origin's storage restore the choice instead of the markup default.
   * Same-origin simulation = one shared store across fresh documents. */
  const PALETTES = {
    dark: { '--temp': '#ff9d83', '--humid': '#6cc9f1', '--text': '#edf5fa',
            '--muted': '#a4b7c5', '--line': '#293b49' },
    light: { '--temp': '#ba4d39', '--humid': '#007d9f', '--text': '#132c3a',
             '--muted': '#536b7a', '--line': '#cbd8df' }
  };
  function navDoc(store) {
    const doc = makeDocument();
    doc.documentElement.setAttribute('data-theme', 'dark'); // served markup
    const pal = () => (doc.documentElement._a['data-theme'] === 'light' ?
      PALETTES.light : PALETTES.dark);
    doc.defaultView = { getComputedStyle() {
      return { getPropertyValue(n) { return pal()[n] || ''; } };
    } };
    return doc;
  }
  const themeOf = (doc) => doc.documentElement._a['data-theme'];
  const btnOf = (doc) => doc.getElementById('themeBtn').textContent;
  /* Light persists across Recordings -> Settings -> Clock -> reload. */
  const store = makeStore();
  store.setItem('chillog-theme', 'light');
  const offline = async () => { throw new Error('offline'); };
  let doc = navDoc(store);
  let ctx = contextWith(doc, store, offline, {});
  vm.runInNewContext(appSource + '\n' + pageScripts(read('index.html')).join('\n'), ctx);
  await flush();
  assert.equal(themeOf(doc), 'light', 'recordings restores saved Light');
  assert.equal(store._s['chillog-theme'], 'light', 'init keeps the preference');
  assert.equal(btnOf(doc), 'Dark mode');
  for (const page of ['settings.html', 'clock.html', 'index.html']) {
    doc = navDoc(store);
    ctx = contextWith(doc, store, offline, {});
    vm.runInNewContext(appSource + '\n' + pageScripts(read(page)).join('\n'), ctx);
    await flush();
    assert.equal(themeOf(doc), 'light', page + ' keeps Light');
    assert.equal(btnOf(doc), 'Dark mode', page + ' button wording');
  }
  /* Toggle on Settings flips the preference; Recordings follows. */
  doc = navDoc(store);
  ctx = contextWith(doc, store, offline, {});
  vm.runInNewContext(appSource + '\n' + pageScripts(read('settings.html')).join('\n'), ctx);
  await flush();
  await doc.getElementById('themeBtn')._h.click();
  await flush();
  assert.equal(themeOf(doc), 'dark');
  assert.equal(store._s['chillog-theme'], 'dark', 'toggle updates the preference');
  assert.equal(btnOf(doc), 'Light mode');
  doc = navDoc(store);
  ctx = contextWith(doc, store, offline, {});
  vm.runInNewContext(appSource + '\n' + pageScripts(read('index.html')).join('\n'), ctx);
  await flush();
  assert.equal(themeOf(doc), 'dark');
  /* Invalid and missing preferences fall back to the default. */
  for (const initial of ['blue', null]) {
    const st = makeStore();
    if (initial)
      st.setItem('chillog-theme', initial);
    doc = navDoc(st);
    ctx = contextWith(doc, st, offline, {});
    vm.runInNewContext(appSource + '\n' + pageScripts(read('index.html')).join('\n'), ctx);
    await flush();
    assert.equal(themeOf(doc), 'dark', 'invalid/missing -> default');
    assert.equal(btnOf(doc), 'Light mode');
  }
  /* Throwing storage: page stays usable, toggles work both ways. */
  const bad = {
    getItem() { throw new Error('no storage'); },
    setItem() { throw new Error('denied'); }
  };
  doc = navDoc(bad);
  ctx = contextWith(doc, bad, offline, {});
  vm.runInNewContext(appSource + '\n' + pageScripts(read('clock.html')).join('\n'), ctx);
  await flush();
  assert.equal(themeOf(doc), 'dark');
  await doc.getElementById('themeBtn')._h.click();
  await flush();
  assert.equal(themeOf(doc), 'light', 'toggle works without storage');
  assert.equal(btnOf(doc), 'Dark mode');
  await doc.getElementById('themeBtn')._h.click();
  await flush();
  assert.equal(themeOf(doc), 'dark', 'toggle works back without storage');
  /* Toggles update chart colours through the real page wiring. */
  const csvText = '# chillog.start=2026-10-26 14:32:08\n' +
    'timestamp,temp,humidity,temp_alert,humid_alert\n' +
    '2026-10-26 14:32:08,23.1,53,,\n';
  const chartCfgs = [];
  function Chart(ctx2, cfg) { chartCfgs.push(cfg); }
  Chart.prototype.destroy = function () {};
  const fetch = async (url) => {
    if (url === '/api/list')
      return { ok: true, json: async () => ['t.csv'] };
    if (url === '/api/unit')
      return { ok: true, json: async () => ({ temp_unit_celsius: true }) };
    if (url.indexOf('/logs/') === 0)
      return { ok: true, text: async () => csvText };
    throw new Error('offline');
  };
  const cstore = makeStore();
  cstore.setItem('chillog-theme', 'light');
  doc = navDoc(cstore);
  ctx = contextWith(doc, cstore, fetch, { Chart: Chart });
  vm.runInNewContext(appSource + '\n' + pageScripts(read('index.html')).join('\n'), ctx);
  await flush();
  assert.equal(chartCfgs.length, 1);
  assert.equal(chartCfgs[0].data.datasets[1].borderColor, '#ba4d39',
    'chart uses the restored light temperature colour');
  await doc.getElementById('themeBtn')._h.click();
  await flush();
  assert.equal(chartCfgs.length, 2);
  assert.equal(chartCfgs[1].data.datasets[1].borderColor, '#ff9d83',
    'toggle repaints the chart in dark colours');
  /* Browser theme never touches device NVS (no NVS API usage). */
  assert.ok(appSource.indexOf('nvs_open') === -1 &&
    appSource.indexOf('nvs_get') === -1 &&
    appSource.indexOf('nvs_set') === -1);
  console.log('PASS: theme persists across pages, toggles repaint, storage failure safe.');
}

async function testZoomPanReset() {
  /* Compact toolbar + gestures: icon buttons zoom/reset; wheel zooms around
   * the cursor; drag pans; pinch zooms; legend/outside-plot input and
   * browser Ctrl/Cmd zoom stay native; slicing never resamples, so order and
   * NaN gaps survive; hover keeps timestamp plus both measurements. */
  const html = read('index.html');
  assert.ok(html.indexOf('panLeftBtn') === -1 && html.indexOf('panRightBtn') === -1,
    'large pan arrows removed');
  assert.ok(html.indexOf('zoombar') !== -1 && html.indexOf('role="toolbar"') !== -1,
    'toolbar row present');
  for (const name of ['aria-label="Zoom in"', 'aria-label="Zoom out"',
    'aria-label="Reset view"', 'title="Zoom in"',
    'title="Show full recording"'])
    assert.ok(html.indexOf(name) !== -1, name + ' present');
  /* WF15b: toolbar is a normal-flow row above the canvas inside the chart
   * card — never an overlay on legend/plot/axes/tooltips. DOM order plus
   * static CSS place it before the canvas with reserved height. */
  const css = read('app.css');
  const zb = css.indexOf('zoombar');
  assert.ok(zb !== -1, 'zoombar styled');
  assert.ok(html.indexOf('zoombar') < html.indexOf('id="chart"'),
    'toolbar precedes canvas in DOM order');
  assert.ok(html.indexOf('zoombar') < html.indexOf('chart-box') ||
    html.indexOf('class="zoombar"') < html.indexOf('<canvas'),
    'toolbar row sits above the canvas element');
  assert.ok(css.indexOf('position: absolute') === -1 ||
    css.slice(zb, zb + 400).indexOf('absolute') === -1,
    'toolbar never absolutely positioned over the plot');
  assert.ok(css.slice(zb, zb + 400).indexOf('justify-content: flex-end') !== -1,
    'toolbar right-aligned group');
  assert.ok(css.slice(zb, zb + 400).indexOf('min-height: 44px') !== -1,
    'toolbar reserves its height');
  assert.ok(html.indexOf('M20 12a8 8 0 1 1-2.34-5.66') !== -1,
    'reset uses a circular arrow, not fullscreen corners');
  assert.ok(html.indexOf('M4 9V4h5M15 4h5v5M20 15v5h-5M9 20H4v-5') === -1,
    'fullscreen-corners reset icon removed');
  let rows = 'timestamp,temp,humidity,temp_alert,humid_alert\n';
  for (let i = 0; i < 40; i++)
    rows += '2026-10-26 14:' + String(i).padStart(2, '0') + ':00,' +
      (20 + i * 0.1).toFixed(1) + ',' + (50 + (i % 5)) + ',,\n';
  const csvText = '# chillog.start=2026-10-26 14:00:00\n' + rows;
  const chartCfgs = [];
  function Chart(ctx, cfg) {
    chartCfgs.push(cfg);
    this.chartArea = { left: 40, right: 380, top: 20, bottom: 280 };
  }
  Chart.prototype.destroy = function () {};
  const doc = makeDocument();
  const fetch = async (url) => {
    if (url === '/api/list')
      return { ok: true, json: async () => ['z.csv'] };
    if (url === '/api/unit')
      return { ok: true, json: async () => ({ temp_unit_celsius: true }) };
    if (url.indexOf('/logs/') === 0)
      return { ok: true, text: async () => csvText };
    return { ok: false, status: 404 };
  };
  const ctx = contextWith(doc, makeStore(), fetch, { Chart: Chart });
  vm.runInNewContext(appSource + '\n' + pageScripts(read('index.html')).join('\n'), ctx);
  await flush();
  assert.equal(chartCfgs.length, 1);
  assert.equal(chartCfgs[0].data.labels.length, 40, 'full recording first');
  for (const id of ['zoomInBtn', 'zoomOutBtn', 'resetZoomBtn'])
    assert.equal(doc.getElementById(id).disabled, false, id + ' enabled');
  const fullFirst = chartCfgs[0].data.labels[0];
  const fullLast = chartCfgs[0].data.labels[39];
  const canvas = doc.getElementById('chart');
  const wheel = canvas._h['wheel'];
  const down = canvas._h['pointerdown'];
  const move = canvas._h['pointermove'];
  const up = canvas._h['pointerup'];
  const cancel = canvas._h['pointercancel'];
  assert.ok(wheel && down && move && up && cancel, 'gesture handlers wired');
  await doc.getElementById('zoomInBtn')._h.click();
  await flush();
  assert.equal(chartCfgs.length, 2, 'zoom renders again');
  assert.ok(chartCfgs[1].data.labels.length < 40, 'zoom narrows the window');
  assert.ok(chartCfgs[1].data.labels.length >= 10, 'zoom keeps a readable minimum');
  assert.ok(chartCfgs[1].data.labels[0] >= fullFirst, 'window stays ordered');
  assert.ok(chartCfgs[1].data.labels[chartCfgs[1].data.labels.length - 1] <= fullLast);
  assert.equal(chartCfgs[1].data.datasets[0].data.length,
    chartCfgs[1].data.labels.length, 'humidity follows the window');
  assert.equal(chartCfgs[1].data.datasets[1].data.length,
    chartCfgs[1].data.labels.length, 'temperature follows the window');
  /* Wheel over the plot zooms around the cursor. */
  const beforeWheel = chartCfgs.length;
  wheel({ clientX: 200, clientY: 150, deltaY: -100, ctrlKey: false,
    metaKey: false, preventDefault() {} });
  await flush();
  assert.equal(chartCfgs.length, beforeWheel + 1, 'wheel renders again');
  const wheelCfg = chartCfgs[chartCfgs.length - 1];
  assert.ok(wheelCfg.data.labels.length < chartCfgs[beforeWheel - 1].data.labels.length,
    'wheel narrows the window');
  assert.ok(wheelCfg.data.labels[0] >= chartCfgs[beforeWheel - 1].data.labels[0],
    'anchored window stays inside');
  /* Browser zoom and outside-plot scrolling stay native. */
  wheel({ clientX: 200, clientY: 150, deltaY: -100, ctrlKey: true,
    metaKey: false, preventDefault() { throw new Error('must not intercept'); } });
  await flush();
  assert.equal(chartCfgs.length, beforeWheel + 1, 'ctrl+wheel untouched');
  wheel({ clientX: 200, clientY: 5, deltaY: -100, ctrlKey: false,
    metaKey: false, preventDefault() { throw new Error('must not intercept'); } });
  await flush();
  assert.equal(chartCfgs.length, beforeWheel + 1, 'legend wheel untouched');
  /* Drag pans forward/back through time; release ends it. */
  const dragFirst = wheelCfg.data.labels[0];
  down({ pointerId: 1, clientX: 200, clientY: 150 });
  move({ pointerId: 1, clientX: 120, clientY: 150 });
  await flush();
  const dragCfg = chartCfgs[chartCfgs.length - 1];
  assert.ok(dragCfg.data.labels.length === wheelCfg.data.labels.length, 'drag keeps size');
  assert.ok(dragCfg.data.labels[0] > dragFirst, 'drag pans forward');
  up({ pointerId: 1 });
  const afterUp = chartCfgs.length;
  move({ pointerId: 1, clientX: 40, clientY: 150 });
  await flush();
  assert.equal(chartCfgs.length, afterUp, 'released pointer ignored');
  /* Legend presses never start a drag. */
  down({ pointerId: 2, clientX: 200, clientY: 5 });
  move({ pointerId: 2, clientX: 100, clientY: 5 });
  await flush();
  assert.equal(chartCfgs.length, afterUp, 'legend drag untouched');
  cancel({ pointerId: 2 });
  /* Pinch zooms around its midpoint; cancel ends it. */
  down({ pointerId: 3, clientX: 150, clientY: 150 });
  down({ pointerId: 4, clientX: 250, clientY: 150 });
  const pinchBase = chartCfgs[chartCfgs.length - 1].data.labels.length;
  move({ pointerId: 4, clientX: 300, clientY: 150 });
  await flush();
  const pinchCfg = chartCfgs[chartCfgs.length - 1];
  assert.ok(pinchCfg.data.labels.length < pinchBase, 'pinch-out narrows');
  cancel({ pointerId: 3 });
  cancel({ pointerId: 4 });
  /* Theme change preserves the selected window. */
  const winLen = pinchCfg.data.labels.length;
  const winFirst = pinchCfg.data.labels[0];
  await doc.getElementById('themeBtn')._h.click();
  await flush();
  const themeCfg = chartCfgs[chartCfgs.length - 1];
  assert.equal(themeCfg.data.labels.length, winLen, 'theme keeps the window');
  assert.equal(themeCfg.data.labels[0], winFirst, 'theme keeps the position');
  await doc.getElementById('resetZoomBtn')._h.click();
  await flush();
  assert.equal(chartCfgs[chartCfgs.length - 1].data.labels.length, 40,
    'reset restores the full recording');
  assert.equal(chartCfgs[chartCfgs.length - 1].data.labels[0], fullFirst);
  /* WF16 real-path wheel semantics (verified against real Chromium +
   * vendored Chart.js with a 3,786-row recording: 3786 -> 3029 on one
   * wheel-in, fractional deltas narrow, reset restores, wheel-out at full
   * keeps full, legend-band wheel never renders). High-resolution wheels
   * report fractional deltaY; direction alone drives the zoom. */
  wheel({ clientX: 200, clientY: 150, deltaY: -15.5, ctrlKey: false,
    metaKey: false, preventDefault() {} });
  await flush();
  const fracCfg = chartCfgs[chartCfgs.length - 1];
  assert.ok(fracCfg.data.labels.length < 40, 'fractional wheel narrows');
  wheel({ clientX: 200, clientY: 150, deltaY: -120, ctrlKey: false,
    metaKey: false, preventDefault() {} });
  await flush();
  const twiceCfg = chartCfgs[chartCfgs.length - 1];
  assert.ok(twiceCfg.data.labels.length < fracCfg.data.labels.length,
    'second wheel narrows further');
  assert.ok(twiceCfg.data.labels[0] >= fracCfg.data.labels[0],
    'anchored zoom stays inside');
  await doc.getElementById('resetZoomBtn')._h.click();
  await flush();
  assert.equal(chartCfgs[chartCfgs.length - 1].data.labels.length, 40,
    'reset restores full before wheel-out');
  wheel({ clientX: 200, clientY: 150, deltaY: 240, ctrlKey: false,
    metaKey: false, preventDefault() {} });
  await flush();
  assert.ok(chartCfgs[chartCfgs.length - 1].data.labels.length === 40,
    'wheel-out at full keeps the full recording');
  /* Wide window: HH:MM ticks without seconds. */
  const wideTick = chartCfgs[0].options.scales.x.ticks.callback;
  assert.equal(wideTick(0), '14:00');
  console.log('PASS: compact toolbar gestures slice without resampling.');
}

async function testCloseZoomSeconds() {
  /* Close zoom: seconds on ticks instead of repeated HH:MM; tooltips keep
   * full timestamps; summary still covers the full recording. */
  let rows = 'timestamp,temp,humidity,temp_alert,humid_alert\n';
  for (let i = 0; i < 40; i++)
    rows += '2026-10-26 14:32:' + String(i).padStart(2, '0') + ',23.1,53,,\n';
  const csvText = '# chillog.start=2026-10-26 14:32:00\n' + rows;
  const chartCfgs = [];
  function Chart(ctx, cfg) {
    chartCfgs.push(cfg);
    this.chartArea = { left: 40, right: 380, top: 20, bottom: 280 };
  }
  Chart.prototype.destroy = function () {};
  const doc = makeDocument();
  const fetch = async (url) => {
    if (url === '/api/list')
      return { ok: true, json: async () => ['s.csv'] };
    if (url === '/api/unit')
      return { ok: true, json: async () => ({ temp_unit_celsius: true }) };
    if (url.indexOf('/logs/') === 0)
      return { ok: true, text: async () => csvText };
    return { ok: false, status: 404 };
  };
  const ctx = contextWith(doc, makeStore(), fetch, { Chart: Chart });
  vm.runInNewContext(appSource + '\n' + pageScripts(read('index.html')).join('\n'), ctx);
  await flush();
  assert.equal(chartCfgs.length, 1);
  const tick = chartCfgs[0].options.scales.x.ticks.callback;
  assert.equal(tick(0), '14:32:00', 'seconds at close zoom');
  assert.equal(tick(39), '14:32:39');
  const tip = chartCfgs[0].options.plugins.tooltip.callbacks;
  assert.equal(tip.title([{ dataIndex: 5 }]), '2026-10-26 14:32:05',
    'tooltip keeps the full timestamp');
  assert.equal(doc.getElementById('summaryTemp').textContent.indexOf('Temperature:') !== -1,
    true, 'summary present');
  console.log('PASS: close-zoom seconds ticks, full-timestamp tooltips.');
}

(async () => {
  await testRecordings();
  await testRecordingsSdBadge();
  await testRecordingLimitForms();
  await testFahrenheitAndLegend();
  await testHumidLimitsStayPercent();
  await testEarlyThemeInit();
  await testThemePersistence();
  await testRecordingsEmptyAndError();
  await testSettings();
  await testUnitFailure();
  await testPendingConnect();
  await testMenu();
  await testZoomPanReset();
  await testCloseZoomSeconds();
  testStaticShell();
  console.log('PASS: Precision website pages.');
})().catch((e) => { console.error(e); process.exitCode = 1; });
