/* Chillog Precision shared frontend. Safe by construction: device strings are
 * only ever assigned via textContent; filenames go through
 * encodeURIComponent; CSV timestamps are displayed verbatim, never shifted
 * into the phone timezone. Loads under node vm for host tests (no DOM access
 * at load time). */
var Chillog = (function () {
  'use strict';

  var THEME_KEY = 'chillog-theme';

  function doc() {
    return typeof document !== 'undefined' ? document : null;
  }

  /* Browser theme: persisted locally, never touches device NVS. The saved
   * preference wins over the markup default, so navigating between pages
   * restores the user's choice instead of the HTML default overwriting it.
   * Missing/invalid/unreadable preferences fall back to the default.
   * activeTheme is the in-page truth: once the page applies a theme
   * (restored or toggled), later reads use it, so failed storage still
   * leaves a usable page with working toggles. */
  var activeTheme = null;
  function currentTheme() {
    try {
      if (activeTheme === 'light' || activeTheme === 'dark')
        return activeTheme;
      var ls = typeof localStorage !== 'undefined' ? localStorage : null;
      var saved = ls ? ls.getItem(THEME_KEY) : null;
      if (saved === 'light' || saved === 'dark')
        return saved;
      var d = doc();
      if (d) {
        var attr = d.documentElement.getAttribute('data-theme');
        if (attr === 'light' || attr === 'dark')
          return attr;
      }
    } catch (e) { /* private mode: fall through */ }
    return 'dark';
  }

  function applyTheme(name) {
    var theme = name === 'light' ? 'light' : 'dark';
    activeTheme = theme;
    var d = doc();
    if (d)
      d.documentElement.setAttribute('data-theme', theme);
    try {
      var ls = typeof localStorage !== 'undefined' ? localStorage : null;
      if (ls)
        ls.setItem(THEME_KEY, theme);
    } catch (e) { /* private mode: RAM value kept */ }
    return theme;
  }

  function toggleTheme() {
    return applyTheme(currentTheme() === 'light' ? 'dark' : 'light');
  }

  function toast(msg) {
    var d = doc();
    if (!d)
      return;
    var t = d.getElementById('toast');
    if (!t)
      return;
    t.textContent = msg;
    t.style.display = 'block';
    setTimeout(function () { t.style.display = 'none'; }, 3000);
  }

  /* Compact mobile menu. Works with touch (click) and keyboard natively
   * (the control is a real button); Escape closes and returns focus to the
   * button, opening moves focus to the first destination, and aria-expanded
   * always reflects the state. Uses only fixture-safe DOM APIs. */
  function initMenu(btn, nav) {
    if (!btn || !nav || typeof btn.addEventListener !== 'function' ||
        typeof nav.addEventListener !== 'function')
      return null;
    var open = false;
    function links() {
      if (typeof nav.getElementsByTagName === 'function')
        return nav.getElementsByTagName('a');
      return [];
    }
    function apply() {
      var parts = (nav.className || '').split(/\s+/).filter(function (c) {
        return c && c !== 'menu-open';
      });
      if (open)
        parts.push('menu-open');
      nav.className = parts.join(' ');
      if (typeof btn.setAttribute === 'function')
        btn.setAttribute('aria-expanded', open ? 'true' : 'false');
    }
    function setOpen(next, focusTarget) {
      open = !!next;
      apply();
      if (open) {
        var items = links();
        if (items && items.length && typeof items[0].focus === 'function')
          items[0].focus();
      } else if (focusTarget !== false &&
                 typeof btn.focus === 'function') {
        btn.focus();
      }
    }
    btn.addEventListener('click', function () { setOpen(!open, false); });
    function onKey(e) {
      if (!e || e.key !== 'Escape')
        return;
      if (open)
        setOpen(false, true);
    }
    btn.addEventListener('keydown', onKey);
    nav.addEventListener('keydown', onKey);
    var items = links();
    for (var i = 0; i < items.length; i++) {
      (function (link) {
        if (link && typeof link.addEventListener === 'function')
          link.addEventListener('click', function () { setOpen(false, false); });
      })(items[i]);
    }
    apply();
    return {
      isOpen: function () { return open; },
      open: function () { setOpen(true, false); },
      close: function () { setOpen(false, false); }
    };
  }

  /* Temperature (or any) axis range: every valid sample and relevant limit
   * stays inside; a minimum span keeps near-flat data readable instead of
   * dramatic. Null when nothing valid exists (caller keeps auto-scale).
   * Pure: samples and CSV precision are never altered. */
  function axisRange(values, limits, minSpan) {
    var lo = Infinity, hi = -Infinity, i;
    function feed(x) {
      if (typeof x === 'number' && isFinite(x)) {
        if (x < lo)
          lo = x;
        if (x > hi)
          hi = x;
      }
    }
    if (values)
      for (i = 0; i < values.length; i++)
        feed(values[i]);
    if (limits)
      for (i = 0; i < limits.length; i++)
        feed(limits[i]);
    if (!isFinite(lo) || !isFinite(hi))
      return null;
    var span = (typeof minSpan === 'number' && minSpan > 0) ? minSpan : 0;
    if (hi - lo < span) {
      var mid = (hi + lo) / 2;
      lo = mid - span / 2;
      hi = mid + span / 2;
    }
    return { min: lo, max: hi };
  }

  function cssVar(name, fallback) {
    var d = doc();
    if (d && d.defaultView && d.defaultView.getComputedStyle)
      return d.defaultView.getComputedStyle(d.documentElement)
        .getPropertyValue(name).trim() || fallback;
    return fallback;
  }

  function chartColors() {
    return {
      temp: cssVar('--temp', '#ff9d83'),
      humid: cssVar('--humid', '#6cc9f1'),
      text: cssVar('--text', '#edf5fa'),
      muted: cssVar('--muted', '#a4b7c5'),
      line: cssVar('--line', '#293b49')
    };
  }

  /* Strict finite-number read for recorded metadata: trims, then accepts
   * only plain decimal/exponent notation (the recorder's %.9g output,
   * including zero, negatives and decimals). Empty, missing and non-numeric
   * values are NaN — never coerced to zero. */
  function parseNum(v) {
    if (typeof v !== 'string')
      return NaN;
    var s = v.trim();
    if (!/^[+-]?(\d+\.?\d*|\.\d+)([eE][+-]?\d+)?$/.test(s))
      return NaN;
    var n = parseFloat(s);
    return isFinite(n) ? n : NaN;
  }

  /* Threshold metadata from one '#' comment line. The recorder writes a
   * single line with the enabled channels only (temp pair, humid pair, or
   * both combined); older files repeat all four keys with empty values for
   * a disabled channel, and files without limits carry no such line.
   * Each pair is validated on its own: a malformed temperature pair never
   * discards a valid humidity pair. Returns null when neither pair is
   * valid; fields are numbers or null otherwise. */
  function parseThresholdLine(line) {
    var seen = {};
    var parts = line.slice(1).split(',');
    for (var i = 0; i < parts.length; i++) {
      var eq = parts[i].indexOf('=');
      if (eq < 0)
        continue;
      var key = parts[i].slice(0, eq).trim();
      if (key !== 'temp_upper' && key !== 'temp_lower' &&
          key !== 'humid_upper' && key !== 'humid_lower')
        continue;
      if (!(key in seen))
        seen[key] = parts[i].slice(eq + 1);
    }
    var tu = parseNum(seen.temp_upper), tl = parseNum(seen.temp_lower),
        hu = parseNum(seen.humid_upper), hl = parseNum(seen.humid_lower);
    var tempOk = isFinite(tu) && isFinite(tl);
    var humidOk = isFinite(hu) && isFinite(hl);
    if (!tempOk && !humidOk)
      return null;
    return {
      tempUpper: tempOk ? tu : null, tempLower: tempOk ? tl : null,
      humidUpper: humidOk ? hu : null, humidLower: humidOk ? hl : null
    };
  }

  /* Display conversion for recorded Celsius values. Raw samples, CSV
   * bytes, alert flags and stored thresholds are never altered — only
   * rendered output converts when the device measures in Fahrenheit. */
  function cToF(c) { return c * 9 / 5 + 32; }
  function dispTemp(celsiusValue, isCelsius) {
    return isCelsius ? celsiusValue : cToF(celsiusValue);
  }

  /* Summary formatting: at most two decimals, no trailing zeros.
   * 12.6000004 -> "12.6", 36.2 -> "36.2", 0 -> "0", -10.5 -> "-10.5". */
  function fmtNum2(x) { return String(Math.round(x * 100) / 100); }

  /* Supported TFT channel bounds (mirror main/chart_manager.c
   * CHART_TEMP_MIN_C/MAX_C, CHART_HUMID_MIN/MAX): CSV is always Celsius.
   * Out-of-range samples are gaps on both displays, never clamped. */
  var TEMP_MIN_C = -40, TEMP_MAX_C = 125, HUMID_MIN = 0, HUMID_MAX = 100;
  function parseChannel(v, lo, hi) {
    var n = parseNum(v);
    if (!isFinite(n) || n < lo || n > hi)
      return NaN;
    return n;
  }

  /* Strict timestamp read for summary duration: recorded "YYYY-MM-DD
   * HH:MM:SS" (or 'T' separator, optional seconds). Returns UTC ms or NaN.
   * Range-checked so overflow dates never become valid; the UTC round-trip
   * below rejects impossible calendar dates (2026-02-30 normalizes to
   * March 2 under Date.UTC) instead of silently shifting the span. No Date
   * parsing of display strings, and the value is used only for a duration
   * difference, never to shift displayed timestamps. */
  function parseTimeMs(s) {
    if (typeof s !== 'string')
      return NaN;
    var m = /^(\d{4})-(\d{2})-(\d{2})[ T](\d{2}):(\d{2})(?::(\d{2}))?$/.exec(s);
    if (!m)
      return NaN;
    var Y = +m[1], Mo = +m[2], D = +m[3], h = +m[4], mi = +m[5],
        sec = m[6] === undefined ? 0 : +m[6];
    if (Mo < 1 || Mo > 12 || D < 1 || D > 31 || h > 23 || mi > 59 || sec > 59)
      return NaN;
    var ms = Date.UTC(Y, Mo - 1, D, h, mi, sec);
    var chk = new Date(ms);
    if (chk.getUTCFullYear() !== Y || chk.getUTCMonth() !== Mo - 1 ||
        chk.getUTCDate() !== D)
      return NaN; // impossible calendar date, never a shifted span
    return ms;
  }

  /* Recording summary from the already-loaded (parsed) recording.
   * Single bounded pass over the rows: temperature/humidity minima, maxima
   * and sample averages plus per-measurement valid counts. Missing and
   * non-finite readings are skipped; valid zeroes count. Temperature
   * aggregates convert to the display unit only after averaging (linear, so
   * converting the mean equals the mean of converted values); raw samples
   * and CSV bytes are never altered. Duration spans the first to the last
   * valid timestamp on rows carrying at least one valid measurement, or
   * null when fewer than one such timestamp exists (a single valid stamp
   * yields 0 s). Returns nulls for min/max/avg when a channel has no valid
   * samples. Pure: O(n) time, O(1) extra. */
  function summarizeRecording(data, isCelsius) {
    var unitC = isCelsius !== false;
    var temps = (data && data.temps) || [];
    var humids = (data && data.humids) || [];
    var times = (data && data.times) || [];
    var tMin = Infinity, tMax = -Infinity, tSum = 0, tN = 0;
    var hMin = Infinity, hMax = -Infinity, hSum = 0, hN = 0;
    var firstMs = NaN, lastMs = NaN;
    var n = times.length;
    for (var i = 0; i < n; i++) {
      var t = temps[i], h = humids[i];
      var tOk = typeof t === 'number' && isFinite(t);
      var hOk = typeof h === 'number' && isFinite(h);
      if (tOk) {
        if (t < tMin)
          tMin = t;
        if (t > tMax)
          tMax = t;
        tSum += t;
        tN++;
      }
      if (hOk) {
        if (h < hMin)
          hMin = h;
        if (h > hMax)
          hMax = h;
        hSum += h;
        hN++;
      }
      if (tOk || hOk) {
        var ms = parseTimeMs(times[i]);
        if (isFinite(ms)) {
          if (!isFinite(firstMs))
            firstMs = ms;
          lastMs = ms;
        }
      }
    }
    var durationSec = null;
    if (isFinite(firstMs) && isFinite(lastMs) && lastMs >= firstMs)
      durationSec = Math.round((lastMs - firstMs) / 1000);
    function conv(v) { return dispTemp(v, unitC); }
    return {
      tempN: tN, humidN: hN,
      tempMin: tN ? conv(tMin) : null,
      tempMax: tN ? conv(tMax) : null,
      tempAvg: tN ? conv(tSum / tN) : null,
      humidMin: hN ? hMin : null,
      humidMax: hN ? hMax : null,
      humidAvg: hN ? hSum / hN : null,
      durationSec: durationSec
    };
  }

  /* Human duration for the summary: "45 s", "2 min 5 s", "1 h 3 min".
   * Returns null for anything that is not a finite non-negative second
   * count, so the caller can stay honest ("unknown") instead. */
  function formatDuration(sec) {
    if (typeof sec !== 'number' || !isFinite(sec) || sec < 0)
      return null;
    var s = Math.floor(sec);
    if (s < 60)
      return s + ' s';
    var m = Math.floor(s / 60);
    if (m < 60) {
      var rest = s % 60;
      return rest ? m + ' min ' + rest + ' s' : m + ' min';
    }
    var h = Math.floor(m / 60);
    var rm = m % 60;
    return rm ? h + ' h ' + rm + ' min' : h + ' h';
  }

  /* Honest display lines for the summary box. Temperature carries the
   * selected unit; humidity stays in %. Channels without valid samples say
   * so instead of showing zeroes; unknown durations stay unknown. Pure. */
  function formatSummary(s, isCelsius) {
    var deg = isCelsius !== false ? '°C' : '°F';
    function count(n) { return n + (n === 1 ? ' sample' : ' samples'); }
    var temp, humid, duration;
    if (!s || (s.tempN === 0 && s.humidN === 0)) {
      temp = 'No valid samples in this recording.';
      humid = '';
      duration = '';
      return { temp: temp, humid: humid, duration: duration, empty: true };
    }
    if (s.tempN > 0) {
      temp = 'Temperature: min ' + fmtNum2(s.tempMin) + ', max ' +
        fmtNum2(s.tempMax) + ', avg ' + fmtNum2(s.tempAvg) + ' ' + deg +
        ' (' + count(s.tempN) + ')';
    } else {
      temp = 'Temperature: no valid samples';
    }
    if (s.humidN > 0) {
      humid = 'Humidity: min ' + fmtNum2(s.humidMin) + ', max ' +
        fmtNum2(s.humidMax) + ', avg ' + fmtNum2(s.humidAvg) + ' %' +
        ' (' + count(s.humidN) + ')';
    } else {
      humid = 'Humidity: no valid samples';
    }
    var d = formatDuration(s.durationSec);
    duration = d === null ? 'Duration: unknown (timestamps missing)'
      : 'Duration: ' + d;
    return { temp: temp, humid: humid, duration: duration, empty: false };
  }

  /* Concise mobile tick label derived from the recorded timestamp string.
   * Same-day recordings show time only; multi-day recordings keep a short
   * month-day prefix. String slicing only — no Date parsing, so values and
   * timezone interpretation are untouched; full timestamps stay in tooltips
   * (Chart.js default title) and the period display. */
  function tickLabel(label, sameDay) {
    if (typeof label !== 'string' || label.length < 16)
      return label;
    var time = label.slice(11, 16);
    if (!/^\d{2}:\d{2}$/.test(time))
      return label;
    if (sameDay)
      return time;
    return label.slice(5, 10) + ' ' + time;
  }

  /* Parse one recording CSV. Comments never become data; missing or invalid
   * samples become NaN so Chart.js leaves honest gaps. Data fields reuse the
   * strict numeric read (no parseFloat prefix/hex/Infinity acceptance) and
   * the supported TFT channel bounds, so an invalid field is an independent
   * gap on both displays; valid zero/negative/decimal/exponent values
   * survive. Raw bytes are never altered. */
  function parseCSV(text) {
    var out = {
      times: [], temps: [], humids: [], tAlerts: [], hAlerts: [],
      thresholds: null, start: null, end: null
    };
    if (typeof text !== 'string')
      return out;
    var lines = text.split('\n');
    for (var i = 0; i < lines.length; i++) {
      var line = lines[i].trim();
      if (!line)
        continue;
      if (line.charAt(0) === '#') {
        var m = /^#\s*chillog\.start=(.+)$/.exec(line);
        if (m) {
          out.start = m[1].trim();
          continue;
        }
        m = /^#\s*chillog\.end=(.+)$/.exec(line);
        if (m) {
          out.end = m[1].trim();
          continue;
        }
        var th = parseThresholdLine(line);
        if (th)
          out.thresholds = th;
        continue;
      }
      if (/^timestamp,/i.test(line))
        continue;
      var cols = line.split(',');
      if (cols.length < 5)
        continue;
      var t = parseChannel(cols[1], TEMP_MIN_C, TEMP_MAX_C),
          h = parseChannel(cols[2], HUMID_MIN, HUMID_MAX);
      out.times.push(cols[0]);
      out.temps.push(isFinite(t) ? t : NaN);
      out.humids.push(isFinite(h) ? h : NaN);
      out.tAlerts.push(cols[3] === '1');
      out.hAlerts.push(cols[4] === '1');
    }
    return out;
  }

  /* Recording period for display. o: {active, metaStart, metaEnd, first,
   * last, hasRows, fileId}. Unknown clocks stay unknown; unfinished ends
   * stay unfinished; legacy sample bounds are labelled Data/to. */
  function formatPeriod(o) {
    o = o || {};
    if (o.active)
      return { startLabel: 'Start', start: o.metaStart || 'Time not set',
               endLabel: 'End', end: 'Recording...' };
    if (o.metaStart)
      return { startLabel: 'Start', start: o.metaStart,
               endLabel: 'End', end: o.metaEnd || 'Not recorded' };
    if (!o.hasRows)
      return { startLabel: 'Start', start: 'Time not set',
               endLabel: 'End', end: 'Time not set' };
    if (/^ID_/.test(o.fileId || ''))
      return { startLabel: 'Start', start: 'Time not set',
               endLabel: 'End', end: 'Time not set' };
    return { startLabel: 'Data', start: o.first || 'Time not set',
             endLabel: 'to', end: o.last || 'Not recorded' };
  }

  function downloadURI(file) {
    return '/logs/' + encodeURIComponent(file);
  }

  /* WF18: storage-qualified list identities. Bare names live on internal
   * flash; "sd:" names live in the card's Chillog directory. Labels show
   * the source badge; values and download URLs keep the exact identity so
   * identical basenames on both stores cannot collide. */
  function displayName(file) {
    if (typeof file !== 'string')
      return '';
    if (file.indexOf('sd:') === 0)
      return file.slice(3) + ' [SD]';
    return file;
  }

  function setBadge(el, kind, text) {
    var allow = { ok: 'badge-ok', warn: 'badge-warn', bad: 'badge-bad', mute: 'badge-mute' };
    el.className = 'badge ' + (allow[kind] || allow.mute);
    el.textContent = text;
  }

  function wifiBadge(el, status) {
    var map = { connected: 'ok', connecting: 'warn', failed: 'bad' };
    var known = Object.prototype.hasOwnProperty.call(map, status);
    setBadge(el, known ? map[status] : 'mute', status || 'unknown');
  }

  function triggerDownload(href, name) {
    var d = doc();
    if (!d)
      return false;
    var a = d.createElement('a');
    a.href = href;
    a.download = name;
    a.click();
    return true;
  }

  /* Keep Settings requests bounded, including while a body is being read. */
  async function requestJSON(url, options, timeoutMs) {
    var controller = typeof AbortController !== 'undefined' ? new AbortController() : null;
    var request = Object.assign({}, options || {});
    if (controller) request.signal = controller.signal;
    var timer = controller ? setTimeout(function () { controller.abort(); }, timeoutMs || 8000) : null;
    try {
      var response = await fetch(url, request);
      if (!response.ok) throw new Error('HTTP ' + response.status);
      return await response.json();
    } finally {
      if (timer !== null) clearTimeout(timer);
    }
  }

  /* Explicit clock copy: shared by Settings and /clock, one POST per click. */
  async function setDeviceTime(button, result) {
    if (!button || !result)
      return false;
    button.disabled = true;
    result.textContent = 'Setting time…';
    var controller = typeof AbortController !== 'undefined' ? new AbortController() : null;
    var timer = null;
    if (controller)
      timer = setTimeout(function () { controller.abort(); }, 8000);
    try {
      var options = {
        method: 'POST', headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({ epoch: String(Math.floor(Date.now() / 1000)) })
      };
      if (controller)
        options.signal = controller.signal;
      var response = await fetch('/api/time', options);
      if (!response.ok)
        throw new Error('request failed');
      var data = await response.json();
      if (!data.success)
        throw new Error('clock update failed');
      result.textContent = 'Time set. New recordings will use this clock.';
      return true;
    } catch (e) {
      result.textContent = 'Could not set time. Check the Chillog Wi-Fi connection and try again.';
      return false;
    } finally {
      if (timer)
        clearTimeout(timer);
      button.disabled = false;
    }
  }

  /* Pressed-state painter shared by the Settings unit toggle: no fetch,
   * fixture-safe (setAttribute/disabled only). */
  function setUnitPressed(buttons, isCelsius) {
    if (!buttons)
      return;
    var btnC = buttons.celsius || null, btnF = buttons.fahrenheit || null;
    if (btnC) {
      if (typeof btnC.setAttribute === 'function')
        btnC.setAttribute('aria-pressed', isCelsius ? 'true' : 'false');
      if (typeof btnC.className === 'string')
        btnC.className = isCelsius ? 'btn btn-primary' : 'btn btn-outline';
    }
    if (btnF) {
      if (typeof btnF.setAttribute === 'function')
        btnF.setAttribute('aria-pressed', isCelsius ? 'false' : 'true');
      if (typeof btnF.className === 'string')
        btnF.className = isCelsius ? 'btn btn-outline' : 'btn btn-primary';
    }
  }

  /* Display-unit write: one POST per explicit toggle click. Mirrors the
   * clock helper (pending/disabled buttons, honest failure text, reverted
   * state). The device applies the same EEZ variable its TFT switch owns;
   * this page only re-reads it with GET. Returns true on success. */
  async function setDeviceUnit(celsius, buttons, result) {
    if (typeof celsius !== 'boolean' || !buttons || !result)
      return false;
    var btnC = buttons.celsius || null, btnF = buttons.fahrenheit || null;
    function paint(activeCelsius) {
      if (btnC) {
        btnC.disabled = true;
        if (typeof btnC.setAttribute === 'function')
          btnC.setAttribute('aria-pressed',
            activeCelsius ? 'true' : 'false');
      }
      if (btnF) {
        btnF.disabled = true;
        if (typeof btnF.setAttribute === 'function')
          btnF.setAttribute('aria-pressed',
            activeCelsius ? 'false' : 'true');
      }
    }
    function release() {
      if (btnC)
        btnC.disabled = false;
      if (btnF)
        btnF.disabled = false;
    }
    paint(celsius);
    result.textContent = 'Setting unit…';
    try {
      var options = {
        method: 'POST', headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({ temp_unit_celsius: celsius })
      };
      var response = await fetch('/api/unit', options);
      if (!response.ok)
        throw new Error('request failed');
      var data = await response.json();
      if (!data || typeof data.temp_unit_celsius !== 'boolean' ||
          data.temp_unit_celsius !== celsius)
        throw new Error('unit update failed');
      setUnitPressed(buttons, celsius);
      result.textContent =
        'Display unit: °' + (celsius ? 'C' : 'F') +
        '. Recordings stay in Celsius; views convert for display.';
      return true;
    } catch (e) {
      /* Revert the pressed state: read back the device truth. */
      var actual = !celsius;
      try {
        var uread = await fetch('/api/unit');
        var ujson = await uread.json();
        if (ujson && typeof ujson.temp_unit_celsius === 'boolean')
          actual = ujson.temp_unit_celsius;
      } catch (ignored) { /* keep the toggled-back guess */ }
      paint(actual);
      result.textContent =
        'Could not set unit. Check the Chillog Wi-Fi connection and try again.';
      return false;
    } finally {
      release();
    }
  }

  /* Limits legend marker: the single 'Limits' entry (first limit dataset)
   * draws as a short, visibly dashed horizontal stroke in a neutral theme
   * color instead of a coloured circle. Uses the stock Chart.js legend
   * drawing path: with usePointStyle kept on, pointStyle 'line' strokes
   * honoring the item's strokeStyle/lineWidth/lineDash (verified in the
   * vendored drawPoint), so toBase64Image exports carry the same marker.
   * Temperature/Humidity items pass through untouched (still circles).
   * Pure and fixture-safe: no Chart access, no DOM. */
  function limitsLegendLabels(items, neutral) {
    if (!items || typeof items.map !== 'function')
      return items;
    return items.map(function (item) {
      if (!item || item.text !== 'Limits' ||
          typeof item.datasetIndex !== 'number' || item.datasetIndex < 2)
        return item;
      var out = {};
      for (var key in item)
        if (Object.prototype.hasOwnProperty.call(item, key))
          out[key] = item[key];
      out.pointStyle = 'line';
      out.fillStyle = neutral;
      out.strokeStyle = neutral;
      out.lineWidth = 2;
      out.lineDash = [6, 4];
      out.lineCap = 'butt';
      return out;
    });
  }

  /* Chart explore window over the full recording: zoom in/out around the
   * current centre, pan by a quarter window, reset to the whole recording.
   * n is the recording length; view is {lo, hi} inclusive indices (or null
   * for the full recording). Returns a clamped {lo, hi} slice: order and
   * NaN gaps are preserved because callers slice (never resample). Pure. */
  function minWindowFor(n) {
    var m = Math.max(10, Math.floor(n * 0.02));
    return m > n ? n : m;
  }
  function normalizeView(n, view) {
    var lo = 0, hi = n - 1;
    if (view && typeof view.lo === 'number' && typeof view.hi === 'number') {
      lo = Math.max(0, Math.min(n - 1, Math.floor(view.lo)));
      hi = Math.max(0, Math.min(n - 1, Math.floor(view.hi)));
      if (hi < lo) {
        lo = 0;
        hi = n - 1;
      }
    }
    return { lo: lo, hi: hi };
  }
  function clampSize(n, minWin, size) {
    if (size < minWin)
      size = minWin;
    if (size > n)
      size = n;
    return size;
  }
  /* Place a window of `size` samples around `center`, clamped inside the
   * recording. Shared by every zoom/pan path so bounds stay identical. */
  function placeWindow(n, center, size) {
    var half = size / 2;
    var lo = Math.max(0, Math.round(center - half));
    var hi = lo + size - 1;
    if (hi > n - 1) {
      hi = n - 1;
      lo = hi - size + 1;
    }
    return { lo: lo, hi: hi };
  }
  function zoomWindow(n, view, action) {
    var full = { lo: 0, hi: n - 1 };
    if (typeof n !== 'number' || n <= 0)
      return full;
    var v = normalizeView(n, view);
    var lo = v.lo, hi = v.hi;
    var minWin = minWindowFor(n);
    if (action === 'reset' || n <= minWin)
      return full;
    var size = hi - lo + 1;
    var center = (lo + hi) / 2;
    if (action === 'in')
      size = clampSize(n, minWin, Math.ceil(size / 2));
    else if (action === 'out')
      size = clampSize(n, minWin, size * 2);
    else if (action === 'left' || action === 'right') {
      var step = Math.max(1, Math.floor(size / 4));
      center += (action === 'left' ? -step : step);
      size = clampSize(n, minWin, size);
    } else {
      return { lo: lo, hi: hi };
    }
    return placeWindow(n, center, size);
  }

  /* Anchored zoom for wheel/pinch gestures: the window rescales by `factor`
   * (<1 narrows, >1 widens) around the `center` sample index instead of the
   * window middle, with the same minimum window and bounds as zoomWindow.
   * Pure; callers slice, never resample. */
  function zoomAt(n, view, center, factor) {
    var full = { lo: 0, hi: n - 1 };
    if (typeof n !== 'number' || n <= 0)
      return full;
    if (typeof factor !== 'number' || !(factor > 0) || !isFinite(factor))
      return normalizeView(n, view);
    var v = normalizeView(n, view);
    var minWin = minWindowFor(n);
    if (n <= minWin)
      return full;
    if (typeof center !== 'number' || !isFinite(center))
      center = (v.lo + v.hi) / 2;
    center = Math.max(0, Math.min(n - 1, center));
    var size = clampSize(n, minWin, Math.round((v.hi - v.lo + 1) * factor));
    if (size >= n)
      return full;
    return placeWindow(n, center, size);
  }

  /* Index pan for drag gestures: shift the window by `delta` samples
   * (negative looks back, positive forward), clamped. Pure. */
  function panBy(n, view, delta) {
    var full = { lo: 0, hi: n - 1 };
    if (typeof n !== 'number' || n <= 0)
      return full;
    var v = normalizeView(n, view);
    var minWin = minWindowFor(n);
    if (n <= minWin)
      return full;
    if (typeof delta !== 'number' || !isFinite(delta) || delta === 0)
      return v;
    var size = clampSize(n, minWin, v.hi - v.lo + 1);
    return placeWindow(n, (v.lo + v.hi) / 2 + Math.round(delta), size);
  }

  /* Close-zoom tick label: full HH:MM:SS from the recorded string when the
   * window is tight, so adjacent ticks stop repeating identical HH:MM text.
   * String slicing only — no Date parsing, no timezone shift; tooltips keep
   * the complete timestamp either way. */
  function tickLabelSeconds(label) {
    if (typeof label !== 'string' || label.length < 19)
      return label;
    var time = label.slice(11, 19);
    if (!/^\d{2}:\d{2}:\d{2}$/.test(time))
      return label;
    return time;
  }

  /* Seconds on the axis while the visible window spans at most a few
   * minutes; otherwise the established HH:MM / month-day form. Pure. */
  function showTickSeconds(firstMs, lastMs) {
    if (typeof firstMs !== 'number' || typeof lastMs !== 'number' ||
        !isFinite(firstMs) || !isFinite(lastMs) || lastMs < firstMs)
      return false;
    return (lastMs - firstMs) <= 300000;
  }

  return {
    THEME_KEY: THEME_KEY,
    currentTheme: currentTheme,
    applyTheme: applyTheme,
    toggleTheme: toggleTheme,
    toast: toast,
    chartColors: chartColors,
    parseCSV: parseCSV,
    parseTimeMs: parseTimeMs,
    formatPeriod: formatPeriod,
    downloadURI: downloadURI,
    displayName: displayName,
    setBadge: setBadge,
    wifiBadge: wifiBadge,
    triggerDownload: triggerDownload,
    requestJSON: requestJSON,
    setDeviceTime: setDeviceTime,
    setDeviceUnit: setDeviceUnit,
    setUnitPressed: setUnitPressed,
    initMenu: initMenu,
    axisRange: axisRange,
    tickLabel: tickLabel,
    tickLabelSeconds: tickLabelSeconds,
    showTickSeconds: showTickSeconds,
    zoomWindow: zoomWindow,
    zoomAt: zoomAt,
    panBy: panBy,
    cToF: cToF,
    dispTemp: dispTemp,
    fmtNum2: fmtNum2,
    summarizeRecording: summarizeRecording,
    formatDuration: formatDuration,
    formatSummary: formatSummary,
    limitsLegendLabels: limitsLegendLabels
  };
})();
if (typeof module !== 'undefined' && module.exports)
  module.exports = Chillog;
