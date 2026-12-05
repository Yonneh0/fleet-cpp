/* fleet board */
'use strict';
(function () {

  var SPARK_MAX = 60;
  var EVENT_CAP = 500;
  var BACK_S = [2, 4, 8, 16, 32, 60];
  var OK_TXT = { ok: 1, up: 1, ready: 1, live: 1, idle: 1, running: 1 };
  var BAD_TXT = { err: 1, error: 1, fail: 1, failed: 1, down: 1, offline: 1, refused: 1, dead: 1 };
  var WARN_TXT = { warn: 1, warning: 1, stale: 1, draining: 1, auth: 1, filtered: 1 };

  var hist = {};
  var events = [];
  var seen = {};
  var newestTs = '';
  var newestSeq = null;
  var backoff = 0;
  var timer = null;

  // OPS (P12/A1): the page renders buttons ONLY from the server's descriptor list — it
  // carries no command knowledge of its own. armed = ARM->CONFIRM timestamps for
  // destructive ops (3 s window); the 2 s board repaint re-renders from the timestamp,
  // so expiry survives repaints without a timer army.
  var opsList = null;
  var armed = {};
  var ARM_MS = 3000;
  var OP_LABEL = {
    'fold': 'Fold now',
    'restart-memoryd': 'Restart memoryd',
    'judge-window-open': 'Judge open',
    'judge-window-close': 'Judge close',
    'rescan': 'Rescan now'
  };

  var $hosts = document.getElementById('hosts');
  var $pill = document.getElementById('pill');
  var $clock = document.getElementById('clock');
  var $evbody = document.getElementById('evbody');
  var $opsrow = document.getElementById('opsrow');

  function esc(v) {
    return String(v).replace(/[&<>"]/g, function (c) {
      return c === '&' ? '&amp;' : c === '<' ? '&lt;' : c === '>' ? '&gt;' : '&quot;';
    });
  }

  function num(v) {
    return typeof v === 'number' && isFinite(v) ? v : null;
  }

  function fnum(v) {
    v = num(v);
    if (v === null) return null;
    var a = Math.abs(v);
    if (a >= 100) return String(Math.round(v));
    if (a >= 1) return String(Math.round(v * 10) / 10);
    return String(Math.round(v * 100) / 100);
  }

  function trunc(s, n) {
    s = String(s == null ? '' : s);
    return s.length > n ? s.slice(0, n - 1) + '\u2026' : s;
  }

  function pct(a, b) {
    if (a === null || b === null || b <= 0) return null;
    return Math.max(0, Math.min(100, a / b * 100));
  }

  function pair(a, b) {
    if (a === null && b === null) return null;
    return (fnum(a) === null ? '--' : fnum(a)) + ' / ' + (fnum(b) === null ? '--' : fnum(b));
  }

  function upstr(v) {
    if (v === null) return null;
    v = Math.floor(v);
    var d = Math.floor(v / 86400);
    var h = Math.floor(v % 86400 / 3600);
    var m = Math.floor(v % 3600 / 60);
    if (d > 0) return d + 'd ' + h + 'h';
    if (h > 0) return h + 'h ' + m + 'm';
    if (m > 0) return m + 'm';
    return Math.max(0, v % 60) + 's';
  }

  function colorBy(v, warnAt, critAt) {
    if (v === null) return 'gray';
    if (critAt !== null && v >= critAt) return 'red';
    if (warnAt !== null && v >= warnAt) return 'amber';
    return 'green';
  }

  function pushSample(id, key, v) {
    v = num(v);
    if (v === null) return;
    var m = hist[id] || (hist[id] = {});
    var a = m[key] || (m[key] = []);
    a.push(v);
    if (a.length > SPARK_MAX) a.shift();
  }

  // hist holds one sparkline series set per host id. Prune by the id-set rule: drop
  // every id absent from the current board, so departed/renamed hosts cannot leak
  // forever (same lifecycle rule the seen map follows at the EVENT_CAP splice).
  function pruneHist(keep) {
    var k;
    for (k in hist) {
      if (Object.prototype.hasOwnProperty.call(hist, k) && !keep[k]) delete hist[k];
    }
  }

  function spark(id, key, color) {
    var a = (hist[id] && hist[id][key]) || [];
    var head = '<div class="spk"><svg viewBox="0 0 120 18" preserveAspectRatio="none">';
    var tail = '</svg><div class="tks">';
    if (a.length < 2) {
      return head + '<line x1="0" y1="15" x2="120" y2="15" stroke="' + color +
        '" stroke-opacity="0.25" stroke-width="1.2"/>' + tail +
        '<span>--</span><span>--</span></div></div>';
    }
    var mn = Infinity, mx = -Infinity, i;
    for (i = 0; i < a.length; i++) {
      if (a[i] < mn) mn = a[i];
      if (a[i] > mx) mx = a[i];
    }
    var rng = (mx - mn) || 1;
    var pts = [];
    for (i = 0; i < a.length; i++) {
      pts.push((i / (a.length - 1) * 120).toFixed(1) + ',' +
        (16.4 - (a[i] - mn) / rng * 13.2).toFixed(1));
    }
    return head + '<line x1="0" y1="16.4" x2="120" y2="16.4" stroke="#2a2e35" stroke-width="1"/>' +
      '<polyline points="' + pts.join(' ') + '" fill="none" stroke="' + color +
      '" stroke-width="1.4" stroke-linejoin="round"/>' + tail +
      '<span>' + fnum(mn) + '</span><span>' + fnum(mx) + '</span></div></div>';
  }

  var COLORS = { cyan: '#2dd4d6', green: '#41d184', amber: '#e8b33c', red: '#e46060', gray: '#7d838c' };

  // P13-B: sparkline from an EXPLICIT serve-supplied array (history[] passthrough). A null/NaN hole
  // is a gap, never a fabricated point; a series with <2 real points renders the flat base line.
  // Same viewBox as spark() so both draw identically. The web draws what the serve measured; if the
  // array is absent/short the caller falls back to client successive-fetch (spark()), A0 law intact.
  function sparkArr(a, color) {
    var head = '<div class="spk"><svg viewBox="0 0 120 18" preserveAspectRatio="none">';
    var tail = '</svg><div class="tks">';
    var mn = Infinity, mx = -Infinity, cnt = 0, i, v;
    for (i = 0; i < a.length; i++) {
      v = a[i];
      if (typeof v !== 'number' || !isFinite(v)) continue;
      cnt++;
      if (v < mn) mn = v;
      if (v > mx) mx = v;
    }
    if (cnt < 2) {
      // fewer than two real samples: flat base line, min/max only if one point exists
      var lo = cnt === 1 ? fnum(mn) : '--', hi = cnt === 1 ? fnum(mx) : '--';
      return head + '<line x1="0" y1="15" x2="120" y2="15" stroke="' + color +
        '" stroke-opacity="0.25" stroke-width="1.2"/>' + tail +
        '<span>' + lo + '</span><span>' + hi + '</span></div></div>';
    }
    var rng = (mx - mn) || 1, n = a.length, x, pts = [];
    for (i = 0; i < n; i++) {
      v = a[i];
      if (typeof v !== 'number' || !isFinite(v)) continue;  // leave the hole out: polyline gaps
      x = n > 1 ? (i / (n - 1) * 120) : 0;
      pts.push(x.toFixed(1) + ',' + (16.4 - (v - mn) / rng * 13.2).toFixed(1));
    }
    return head + '<line x1="0" y1="16.4" x2="120" y2="16.4" stroke="#2a2e35" stroke-width="1"/>' +
      '<polyline points="' + pts.join(' ') + '" fill="none" stroke="' + color +
      '" stroke-width="1.4" stroke-linejoin="round"/>' + tail +
      '<span>' + fnum(mn) + '</span><span>' + fnum(mx) + '</span></div></div>';
  }

  // Prefer a serve-supplied history series (>=2 real points) over the client accumulated series.
  // history[] first, client accumulation only when the serve published no series (no plan law).
  function sparkSrv(id, key, color, hist) {
    if (Array.isArray(hist)) {
      var cnt = 0, i;
      for (i = 0; i < hist.length; i++) {
        if (typeof hist[i] === 'number' && isFinite(hist[i])) cnt++;
      }
      if (cnt >= 2) return sparkArr(hist, color);
    }
    return spark(id, key, color);
  }

  function histOf(s, key) {
    return (s && s.history && typeof s.history === 'object') ? s.history[key] : undefined;
  }

  function cell(o) {
    var ck = o.color || 'cyan';
    var v = (o.txt !== undefined) ? o.txt : fnum(o.val);
    var isNull = (v === null || v === undefined);
    var h = '<div class="cell">';
    h += '<div class="lb" title="' + esc(o.label) + '">' + esc(trunc(o.label, 24)) + '</div>';
    h += '<div class="vl ' + (isNull ? 'tnull' : 't-' + ck) + '">' +
      (isNull ? '--' : esc(v)) +
      (isNull || !o.unit ? '' : '<em>' + esc(o.unit) + '</em>') + '</div>';
    if (o.sub) h += '<div class="sb">' + esc(o.sub) + '</div>';
    if (o.bar !== undefined && o.bar !== null) {
      h += '<div class="bar"><i style="width:' + Math.max(0, Math.min(100, o.bar)).toFixed(1) +
        '%;background:' + COLORS[ck] + '"></i></div>';
    }
    if (o.key) h += spark(o.id, o.key, COLORS[ck]);
    h += '</div>';
    return h;
  }

  function dotFor(h) {
    var s = String(h.state == null ? '' : h.state).toLowerCase();
    if (s === 'down' || s === 'offline' || s === 'dead' || s === 'error') return 'bad';
    if (h.stale === true || s === 'stale') return 'warn';
    if (s.indexOf('auth') >= 0 || s.indexOf('refus') >= 0 || s.indexOf('filter') >= 0) return 'warn';
    if (s === 'listening') return 'warn';
    if (s === 'ready' || s === 'ok' || s === 'up' || s === 'live') return 'ok';
    return 'unk';
  }

  function stateWord(h) {
    var s = String(h.state == null ? '' : h.state).trim().toLowerCase();
    if (!s) return null;
    return trunc(s.split(/\s+/)[0], 12);
  }

  function hid(h, idx) {
    return String(h.id == null ? 'h' + idx : h.id);
  }

  function sampleHost(h, idx) {
    var id = hid(h, idx);
    var c = h.cpu || {}, m = h.mem || {}, i;
    pushSample(id, 'cpu.load', c.load_pct);
    pushSample(id, 'cpu.temp', c.temp_c);
    pushSample(id, 'cpu.power', c.power_w);
    pushSample(id, 'cpu.clock', c.clock_mhz);
    pushSample(id, 'mem.used', m.used_gib);
    pushSample(id, 'mem.swap', m.swap_used_gib);
    pushSample(id, 'mem.pct', pct(num(m.used_gib), num(m.total_gib)));
    var ds = Array.isArray(h.disk) ? h.disk : [];
    for (i = 0; i < ds.length; i++) {
      var d = ds[i] || {};
      pushSample(id, 'disk.' + i + '.pct', num(d.pct) !== null ? num(d.pct) : pct(num(d.used_gib), num(d.total_gib)));
    }
    var nsn = Array.isArray(h.net) ? h.net : [];
    for (i = 0; i < nsn.length; i++) pushSample(id, 'net.' + i + '.rx', (nsn[i] || {}).rx_mibs);
    var gsn = Array.isArray(h.gpus) ? h.gpus : [];
    for (i = 0; i < gsn.length; i++) {
      var g = gsn[i] || {};
      pushSample(id, 'gpu.' + i + '.util', g.util_pct);
      pushSample(id, 'gpu.' + i + '.temp', g.temp_c);
      pushSample(id, 'gpu.' + i + '.power', g.power_w);
      pushSample(id, 'gpu.' + i + '.fan', g.fan_pct);
    }
    var ssn = Array.isArray(h.serves) ? h.serves : [];
    for (i = 0; i < ssn.length; i++) {
      var sv = ssn[i] || {};
      pushSample(id, 'srv.' + i + '.req', sv.requests);
      pushSample(id, 'srv.' + i + '.ctx', pct(num(sv.ctx_used), num(sv.ctx_size)));
    }
    if (h.memory && typeof h.memory === 'object') {
      for (i = 0; i <= 4; i++) pushSample(id, 'mmt.' + i, h.memory['t' + i]);
      pushSample(id, 'mmt.q', h.memory.queue_depth);
    }
  }

  // P13-B serve-row parity blocks (A0.2 monitor parity). G15 ABSOLUTE: labels <=3 words, ZERO
  // prose, mono numerals (CSS), null -> gray dash via cell()/dash(); no invented data (a figure the
  // serve did not publish prints "--", never a guessed number). Dark monitor language, existing
  // cards/bars/dots reused. The core four cells are UNTOUCHED; parity blocks append below them and
  // render ONLY from published keys (missing key => the whole block is skipped, not a row of dashes).
  function renderServe(id, idx, s) {
    var ctxp = pct(num(s.ctx_used), num(s.ctx_size));
    // Context dial: light it from the two published numbers when present (ctx_used stays null;
    // this is the same pct() arithmetic the cell already runs, over two published numbers).
    if (ctxp === null) ctxp = pct(num(s.live_prompt_tokens), num(s.ctx_size));
    var head = (num(s.port) !== null ? ':' + s.port : '');
    if (s.model) head += (head ? '  ' : '') + trunc(s.model, 28);
    var stxt = null;
    var scol = 'gray';
    if (s.ok === true) { stxt = s.live_state ? trunc(s.live_state, 10) : null; scol = s.live_state ? 'green' : 'gray'; }
    else if (s.ok === false) { stxt = 'down'; scol = 'red'; }

    var h = '<div class="sub">';
    if (head) h += '<div class="sh">' + esc(head) + '</div>';
    h += '<div class="grid">';
    h += cell({ id: id, label: 'Serve State', txt: stxt, color: scol });
    h += cell({ id: id, key: 'srv.' + idx + '.req', label: 'Requests', val: num(s.requests), color: 'cyan' });
    h += cell({ id: id, key: 'srv.' + idx + '.ctx', label: 'Ctx Fill', val: ctxp, unit: '%', color: 'cyan', bar: ctxp, sub: pair(num(s.live_prompt_tokens), num(s.ctx_size)) });
    h += cell({ id: id, label: 'VRAM Free', val: num(s.vram_free_mib), unit: 'MiB', color: 'cyan' });
    h += '</div>';

    // GPU clocks line (only if the serve published a clock figure).
    var clk = num(s.gpu_clock_mhz);
    if (clk !== null) {
      var sub = clk + ' MHz';
      if (num(s.gpu_clock_max_mhz) !== null) sub += '  \u00b7  max ' + num(s.gpu_clock_max_mhz);
      if (num(s.gpu_mem_clock_mhz) !== null) sub += '  \u00b7  mem ' + num(s.gpu_mem_clock_mhz);
      if (num(s.gpu_pcie_gen) !== null) sub += '  \u00b7  x gen ' + num(s.gpu_pcie_gen);
      h += '<div class="sb">' + esc(sub) + '</div>';
    }

    // History sparklines: from the serve-supplied history[] arrays when present, else client fetch.
    var hs = s.history && typeof s.history === 'object' ? s.history : null;
    var sparkDefs = [
      ['gpu_util', 'GPU Util', '%', 'cyan'], ['gpu_temp', 'GPU Temp', 'C', 'cyan'],
      ['gpu_power', 'GPU Power', 'W', 'cyan'], ['gpu_clock_mhz', 'GPU Clock', 'MHz', 'cyan'],
      ['tok_s', 'Gen Rate', '', 'green'], ['cpu', 'CPU Load', '%', 'cyan']
    ];
    var hasHist = false, di;
    for (di = 0; di < sparkDefs.length; di++) {
      if (histOf(s, sparkDefs[di][0]) !== undefined) { hasHist = true; break; }
    }
    if (hasHist) {
      h += '<div class="grid srvspk">';
      for (di = 0; di < sparkDefs.length; di++) {
        var hk = sparkDefs[di][0];
        var ser = histOf(s, hk);
        var last = null;
        if (Array.isArray(ser)) {
          for (var k = ser.length - 1; k >= 0; k--) {
            if (typeof ser[k] === 'number' && isFinite(ser[k])) { last = ser[k]; break; }
          }
        }
        h += '<div class="cell"><div class="lb">' + esc(sparkDefs[di][1]) + '</div>' +
          '<div class="vl ' + (last === null ? 'tnull' : 't-' + sparkDefs[di][3]) + '">' +
          (last === null ? '--' : fnum(last)) +
          (!sparkDefs[di][2] || last === null ? '' : '<em>' + sparkDefs[di][2] + '</em>') +
          '</div>' + sparkSrv(id, 'srv.' + idx + '.' + hk, COLORS[sparkDefs[di][3]], ser) + '</div>';
      }
      h += '</div>';
    }

    // Percentile stats (p50/p95/p99). Only if the serve published a perf block with at least one
    // value; the perf block is always serialized, so we detect emptiness by scanning the leaves.
    h += perfBlock(s.perf);

    // Conversation cache block (only if the serve published a cache block with a real leaf).
    h += cacheBlock(s.cache);

    // Recent requests table (only if the serve published rows).
    h += recentTable(s.recent);

    // Model cards (only if the serve tracks models at all — see modelsBlock).
    h += modelsBlock(s.models);

    h += '</div>';
    return h;
  }

  // Model cards for a serve — the predecessor's model-tracking surface (its card
  // law at ols imagegen.html:20: each card names what a model holds RIGHT NOW,
  // which one a run would draw with, and that selecting one reads no weights and
  // asks for no memory), re-skinned to the fleet board's law. Fields are read
  // from the board doc and never guessed: name, quant ("as shipped" when the run
  // takes the file's own form — the predecessor's word for native, kept because
  // it is the honest one), vram_mib, holds (in memory | on disk | not fetched),
  // in_use, since (ISO UTC seconds, G17).
  // An ABSENT models field means the server does not track models: no block at
  // all, never a row of dashes. An EMPTY array is a real reported state and says
  // "none resident". Unknown words print verbatim in gray rather than being
  // mapped onto a colour the data did not earn.
  function modelsBlock(models) {
    if (!Array.isArray(models)) return '';
    var out = '<div class="reqtbl"><div class="sh">models</div>';
    if (!models.length) return out + '<div class="sb">none resident</div></div>';
    out += '<table class="rt2 mdl"><thead><tr><th>Model</th><th>Form</th>' +
      '<th>Holds</th><th class="rt">MiB</th><th class="rt">Since UTC</th></tr></thead><tbody>';
    for (var i = 0; i < models.length && i < 12; i++) {
      var m = models[i] || {};
      var hd = m.holds === null || m.holds === undefined ? null : String(m.holds);
      var hcol = 'gray';
      if (hd === 'in memory') hcol = 'green';
      else if (hd === 'not fetched') hcol = 'amber';
      var name = esc(trunc(m.name == null ? (m.file == null ? '--' : m.file) : m.name, 24));
      if (m.in_use === true) name += ' <span class="tag">in use</span>';
      out += '<tr><td>' + name + '</td>' +
        '<td>' + (m.quant == null ? '<span class="tnull">--</span>' : esc(trunc(m.quant, 12))) + '</td>' +
        '<td class="v-' + hcol + '">' + esc(hd === null ? '--' : trunc(hd, 12)) + '</td>' +
        '<td class="rt">' + cellnum(m.vram_mib) + '</td>' +
        '<td class="t">' + esc(m.since == null || m.since === '' ? '--' : showTs(m.since)) + '</td></tr>';
    }
    out += '</tbody></table>';
    // The memory window, when the server states it: how many may stand at once
    // and how much was handed back when it filled. This is the predecessor's
    // LRU-release law made visible, so "why did my model leave" has an answer.
    var m0 = models[0] || {};  // the first row carries the window; a null row is not a crash
    if (num(m0.window_max) !== null) {
      var res = 0;
      for (var j = 0; j < models.length; j++) if ((models[j] || {}).holds === 'in memory') res++;
      out += '<div class="sb">' + res + ' of ' + num(m0.window_max) +
        ' resident  \u00b7  least recently used leaves first</div>';
    }
    out += '</div>';
    return out;
  }

  // perf stats: a tight grid over decode tok/s and TTFT, p50/p95/p99. No block if perf absent or
  // every leaf null. Cell labels <=3 words; the row is a small mono table (no prose).
  function perfBlock(perf) {
    if (!perf || typeof perf !== 'object') return '';
    function trip(m) { return m && typeof m === 'object' ? m : {}; }
    var dt = trip(perf.decode_tok_s), ft = trip(perf.first_token_s), du = trip(perf.duration_s);
    function any(m) { return num(m.p50) !== null || num(m.p95) !== null || num(m.p99) !== null; }
    if (!any(dt) && !any(ft) && !any(du)) return '';
    function pcell(lbl, m) {
      return '<div class="pc"><span class="pl">' + lbl + '</span>' +
        '<span class="pv">' + (num(m.p50) === null ? '--' : fnum(num(m.p50))) + '</span>' +
        '<span class="pv">' + (num(m.p95) === null ? '--' : fnum(num(m.p95))) + '</span>' +
        '<span class="pv">' + (num(m.p99) === null ? '--' : fnum(num(m.p99))) + '</span></div>';
    }
    var out = '<div class="perf">';
    out += '<div class="ph"><span class="pl">Metric</span><span class="pv">p50</span><span class="pv">p95</span><span class="pv">p99</span></div>';
    if (any(dt)) out += pcell('Tok/s', dt);
    if (any(ft)) out += pcell('TTFT s', ft);
    if (any(du)) out += pcell('Dur s', du);
    out += '</div>';
    return out;
  }

  // Conversation cache: enabled dot + a tight stat grid. Only if a real leaf is present.
  function cacheBlock(cache) {
    if (!cache || typeof cache !== 'object') return '';
    var has = cache.enabled === true || cache.enabled === false ||
      num(cache.budget_mib) !== null || num(cache.slots) !== null || num(cache.parked) !== null ||
      num(cache.evictions) !== null || num(cache.parks) !== null || num(cache.restores) !== null;
    if (!has) return '';
    function cc(lbl, v, unit) {
      var n = num(v);
      return '<div class="cell"><div class="lb">' + lbl + '</div><div class="vl ' +
        (n === null ? 'tnull' : 't-cyan') + '">' + (n === null ? '--' : esc(n)) +
        (!unit || n === null ? '' : '<em>' + unit + '</em>') + '</div></div>';
    }
    var out = '<div class="cache">';
    out += '<div class="grid">';
    out += cell({ id: 'cache' + (cache.enabled ? 1 : 0), label: 'Cache', txt: cache.enabled === true ? 'on' : (cache.enabled === false ? 'off' : null), color: cache.enabled === true ? 'green' : 'gray' });
    out += cc('Slots', cache.slots);
    out += cc('Parked', cache.parked);
    out += cc('Budget', cache.budget_mib, 'MiB');
    out += cc('Parks', cache.parks);
    out += cc('Restores', cache.restores);
    out += cc('Evictions', cache.evictions);
    out += '</div></div>';
    return out;
  }

  // Recent requests table. Column labels <=3 words (G15). Times formatted to UTC HH:MM:SS (G17: UI
  // shortens for render only). Null column -> gray dash, never a zero. Renders only when rows exist.
  function recentTable(recent) {
    if (!Array.isArray(recent) || !recent.length) return '';
    var rows = recent.slice(0, 8), out = '', i, r, tm, fin;
    out += '<div class="reqtbl"><table class="rt2">';
    out += '<thead><tr><th>Time UTC</th><th>State</th><th class="rt">Prompt</th>' +
      '<th class="rt">Reused</th><th class="rt">Out</th><th class="rt">TTFT</th>' +
      '<th class="rt">Tok/s</th></tr></thead><tbody>';
    for (i = 0; i < rows.length; i++) {
      r = rows[i] || {};
      tm = num(r.time);
      fin = r.finish == null ? null : String(r.finish);
      var fcol = (fin && /^(stop|eos|end|done|length)$/.test(fin.toLowerCase())) ? 'green' : 'amber';
      var fs = fin === null ? '--' : trunc(fin, 8);
      out += '<tr><td class="t">' + esc(fmtClock(tm)) + '</td>' +
        '<td class="v-' + fcol + '">' + esc(fs) + '</td>' +
        '<td class="rt">' + cellnum(r.prompt_tokens) + '</td>' +
        '<td class="rt">' + cellnum(r.reused) + '</td>' +
        '<td class="rt">' + cellnum(r.output_tokens) + '</td>' +
        '<td class="rt">' + cellnum(r.first_engine_token_s) + '</td>' +
        '<td class="rt">' + cellnum(r.decode_tok_s) + '</td></tr>';
    }
    out += '</tbody></table></div>';
    return out;
  }

  function cellnum(v) {
    var n = num(v);
    return n === null ? '<span class="tnull">--</span>' : esc(fnum(n));
  }

  // request epoch-seconds -> "HH:MM:SS" UTC (display-only; the collector shortens its OWN ts via format_hms, and serve-published epoch numbers arrive raw here).
  function fmtClock(secs) {
    if (secs === null) return '--';
    var d = new Date(secs * 1000);
    if (isNaN(d.getTime())) return '--';
    function p(x) { return x < 10 ? '0' + x : String(x); }
    return p(d.getUTCHours()) + ':' + p(d.getUTCMinutes()) + ':' + p(d.getUTCSeconds());
  }

  function renderHost(h, idx) {
    var id = hid(h, idx);
    var c = h.cpu || {}, m = h.mem || {}, i, html = '';

    html += '<section class="host card' + (h.stale === true ? ' stale' : '') + '">';
    var dot = dotFor(h);
    var stw = stateWord(h);

    html += '<header class="hh"><span class="dot ' + dot + '"></span>' +
      '<span class="nm">' + esc(trunc(h.name == null ? id : h.name, 14)) + '</span>' +
      '<span class="stw k-' + dot + '">' + esc(stw === null ? '--' : stw) + '</span>' +
      '<span class="rl">' + esc(trunc(h.role, 20)) + '</span>' +
      (h.stale === true ? '<span class="ag">' + (num(h.age_s) === null ? '--' : Math.round(num(h.age_s)) + 's') + '</span>' : '') +
      '</header>';

    var mt = '';
    if (c.model) mt += trunc(c.model, 30);
    if (num(c.cores) !== null) mt += (mt ? '  \u00b7  ' : '') + c.cores + 'c';
    if (mt) html += '<div class="mt">' + esc(mt) + '</div>';

    html += '<div class="grid">';

    var load = num(c.load_pct);
    var ctemp = num(c.temp_c);
    html += cell({ id: id, key: 'cpu.load', label: 'CPU Load', val: load, unit: '%', color: colorBy(load, 70, 90) });
    html += cell({ id: id, key: 'cpu.temp', label: 'CPU Temp', val: ctemp, unit: 'C', color: colorBy(ctemp, 75, 88) });
    html += cell({ id: id, key: 'cpu.power', label: 'CPU Power', val: num(c.power_w), unit: 'W', color: 'cyan' });
    html += cell({ id: id, key: 'cpu.clock', label: 'CPU Clock', val: num(c.clock_mhz), unit: 'MHz', color: 'cyan' });

    var mpct = pct(num(m.used_gib), num(m.total_gib));
    html += cell({ id: id, key: 'mem.used', label: 'Mem Used', val: num(m.used_gib), unit: 'GiB', color: colorBy(mpct, 85, 95), bar: mpct, sub: pair(num(m.used_gib), num(m.total_gib)) });
    html += cell({ id: id, key: 'mem.swap', label: 'Swap Used', val: num(m.swap_used_gib), unit: 'GiB', color: 'cyan' });
    html += cell({ id: id, label: 'Uptime', txt: upstr(num(h.up_s)), color: 'cyan' });

    var ds = Array.isArray(h.disk) ? h.disk : [];
    for (i = 0; i < ds.length; i++) {
      var d = ds[i] || {};
      var dp = num(d.pct) !== null ? num(d.pct) : pct(num(d.used_gib), num(d.total_gib));
      html += cell({ id: id, key: 'disk.' + i + '.pct', label: trunc(d.mnt == null ? 'Disk' : d.mnt, 10), val: dp, unit: '%', color: colorBy(dp, 85, 95), bar: dp, sub: pair(num(d.used_gib), num(d.total_gib)) });
    }

    var ns = Array.isArray(h.net) ? h.net : [];
    for (i = 0; i < ns.length; i++) {
      var n = ns[i] || {};
      var tx = fnum(num(n.tx_mibs));
      var sub = 'Tx ' + (tx === null ? '--' : tx);
      if (n.link) sub += '  \u00b7  ' + trunc(n.link, 10);
      html += cell({ id: id, key: 'net.' + i + '.rx', label: trunc(n['if'] == null ? 'Net' : n['if'], 10), val: num(n.rx_mibs), unit: 'MiB/s', color: 'cyan', sub: sub });
    }

    var gs = Array.isArray(h.gpus) ? h.gpus : [];
    for (i = 0; i < gs.length; i++) {
      var g = gs[i] || {};
      var gmp = pct(num(g.mem_used_mib), num(g.mem_total_mib));
      var gt = num(g.temp_c);
      html += '<div class="sub">';
      if (g.name) html += '<div class="sh">' + esc(trunc(g.name, 20)) + '</div>';
      html += '<div class="grid">';
      html += cell({ id: id, key: 'gpu.' + i + '.util', label: 'GPU Util', val: num(g.util_pct), unit: '%', color: 'cyan' });
      html += cell({ id: id, key: 'gpu.' + i + '.temp', label: 'GPU Temp', val: gt, unit: 'C', color: colorBy(gt, 80, 92) });
      html += cell({ id: id, key: 'gpu.' + i + '.power', label: 'GPU Power', val: num(g.power_w), unit: 'W', color: 'cyan' });
      html += cell({ id: id, key: 'gpu.' + i + '.fan', label: 'Fan Speed', val: num(g.fan_pct), unit: '%', color: 'cyan' });
      html += cell({ id: id, label: 'GPU Mem', val: num(g.mem_used_mib), unit: 'MiB', color: colorBy(gmp, 90, 98), bar: gmp, sub: pair(num(g.mem_used_mib), num(g.mem_total_mib)) });
      html += '</div></div>';
    }

    var ss = Array.isArray(h.serves) ? h.serves : [];
    for (i = 0; i < ss.length; i++) html += renderServe(id, i, ss[i] || {});

    if (h.memory && typeof h.memory === 'object') {
      // The memoryd card (P3 slot), rendered like the serve sub-blocks so it sits BESIDE
      // them. The collector's honest-partial law is what this reads: ok=false is a degraded
      // card, never a missing host — so the numbers that did not answer print '--' (tnull)
      // and the reason rides the sub-header (code in the header text, full message in the
      // title tooltip, which is display-only and never a label).
      var mm = h.memory;
      var mcol = mm.ok === true ? 'green' : (mm.ok === false ? 'red' : 'gray');
      var mtxt = mm.ok === true ? 'live' : (mm.ok === false ? (mm.code === 'no_token' ? 'no token' : 'down') : null);
      var ftxt = null, fcol = 'gray';
      if (mm.fold != null) { ftxt = trunc(mm.fold, 12); fcol = mm.fold === 'OK' ? 'green' : 'amber'; }
      var mhead = 'memoryd';
      if (mm.code && mm.code !== 'OK') mhead += '  \u00b7  ' + trunc(mm.code, 12);
      var mtip = mm.message ? ' title="' + esc(trunc(mm.message, 160)) + '"' : '';
      html += '<div class="sub">';
      html += '<div class="sh"' + mtip + '>' + esc(mhead) + '</div>';
      html += '<div class="grid">';
      html += cell({ id: id, label: 'Memory', txt: mtxt, color: mcol });
      var ml = ['T0 Fuel', 'T1', 'T2', 'T3', 'T4'];
      for (i = 0; i <= 4; i++) {
        html += cell({ id: id, key: 'mmt.' + i, label: ml[i], val: num(mm['t' + i]), color: 'cyan' });
      }
      html += cell({ id: id, key: 'mmt.q', label: 'Queue', val: num(mm.queue_depth), color: 'cyan', sub: pair(num(mm.queue_depth), num(mm.queue_max)) });
      html += cell({ id: id, label: 'Fold', txt: ftxt, color: fcol });
      html += '</div></div>';
    }

    html += '</div>';
    html += opsFooter(id, h.stale);
    html += '</section>';
    return html;
  }

  function setPill(kind, txt) {
    $pill.innerHTML = '<span class="dot ' + kind + '"></span><span class="pt">' + esc(trunc(txt, 14)) + '</span>';
  }

  // ---- OPS (P12/A1) ------------------------------------------------------
  // The buttons ARE the labels (G15): <= 3 words, uppercase pills in CSS, no prose
  // anywhere. The list comes ONLY from the server (GET /api/op); an entry we cannot
  // match by name renders nothing. Feedback = the events ring, never a toast.

  function opBtn(op, hostId, stale) {
    var key = op.name + '|' + hostId;
    var armedNow = armed[key] && armed[key] > Date.now();
    var label = OP_LABEL[op.name] || op.name;
    var txt = armedNow ? 'Confirm' : label;
    var dis = stale === true || op.state !== 'live';
    var cls = 'opbtn' + (armedNow ? ' armed' : '');
    return '<button type="button" class="' + cls + '" data-k="' + esc(key) +
      '" data-op="' + esc(op.name) + '" data-host="' + esc(hostId) + '"' +
      (dis ? ' disabled' : '') + '>' + esc(trunc(txt, 18)) + '</button>';
  }

  // Host-card footer: only entries scoped to THIS host id. Stale host → every button
  // disabled (you cannot fire at a box the board does not currently believe in).
  function opsFooter(hostId, stale) {
    if (!opsList) return '';
    var out = [], i, op;
    for (i = 0; i < opsList.length; i++) {
      op = opsList[i];
      if (!op || op.host !== hostId) continue;
      out.push(opBtn(op, hostId, stale));
    }
    if (!out.length) return '';
    return '<div class="ops">' + out.join('') + '</div>';
  }

  // The global Ops row: hostless entries (rescan + the 501 stubs, gray by state).
  function renderOps() {
    if (!$opsrow) return;
    var out = [], i, op;
    if (opsList) {
      for (i = 0; i < opsList.length; i++) {
        op = opsList[i];
        if (!op || op.host) continue;
        out.push(opBtn(op, '', false));
      }
    }
    if (!out.length) {
      $opsrow.hidden = true;
      $opsrow.innerHTML = '';
      return;
    }
    $opsrow.hidden = false;
    $opsrow.innerHTML = out.join('');
  }

  function findOp(name, hostId) {
    var i, op;
    if (!opsList) return null;
    for (i = 0; i < opsList.length; i++) {
      op = opsList[i];
      if (op && op.name === name && (op.host || '') === hostId) return op;
    }
    return null;
  }

  function fireOp(op, hostId) {
    apiPost('/api/op', { name: op.name, args: {} }, 8000).then(function () {
      /* the ring carries the truth (op-<name> row); the page says nothing else */
    }, function (err) {
      // 401 rides the existing pill; every other refusal is already in the response —
      // the board never talks about it twice and never paraphrases it.
      authFail(err);
    });
  }

  function disarmKey(key, name, hostId) {
    delete armed[key];
    var b = null;
    try {
      b = document.querySelector('button[data-k="' + key + '"]');
    } catch (err) { /* stubbed DOM env: the next repaint clears it anyway */ }
    if (b && b.classList.contains('armed')) {
      b.classList.remove('armed');
      b.textContent = OP_LABEL[name] || name;
    }
  }

  function opClick(e) {
    var btn = e && e.target;
    if (!btn || !btn.getAttribute) return;
    var name = btn.getAttribute('data-op');
    if (!name || String(btn.className || '').indexOf('opbtn') < 0) return;
    if (btn.disabled) return;
    var hostId = btn.getAttribute('data-host') || '';
    var op = findOp(name, hostId);
    if (!op) return;
    var key = op.name + '|' + hostId;
    if (op.destructive) {
      var nowMs = Date.now();
      if (!armed[key] || armed[key] <= nowMs) {
        // ARM: first tap of the double-tap. Nothing is sent. Expiry = silent inert —
        // the button simply repaints unarmed on the next 2 s render (or the timer
        // below for an offline board); no request ever rides an expired arm.
        var armAt = nowMs + ARM_MS;
        armed[key] = armAt;
        btn.classList.add('armed');
        btn.textContent = 'Confirm';
        try {
          setTimeout(function () {
            if (armed[key] === armAt) disarmKey(key, op.name, hostId);
          }, ARM_MS);
        } catch (err) { /* no timers in the harness: the timestamp check still holds */ }
        return;
      }
      // CONFIRM: second tap inside the 3 s window. The arm is consumed, not renewed —
      // two taps can never fire twice.
      delete armed[key];
    }
    fireOp(op, hostId);
  }

  function loadOps() {
    apiFetch('/api/op', 4000).then(function (d) {
      opsList = (d && Array.isArray(d.ops)) ? d.ops : null;  // absent = unknown: the gate at tick() retries; [] settles
      renderOps();
    }, function (err) {
      if (authFail(err)) return;
      // No ops surface (older server) or a miss: honest absence — no buttons.
      // tick() retries while opsList stays null, so a boot race self-heals.
    });
  }

  // ---- STORE LIFECYCLE (P14-4) ---------------------------------------------
  // The operator surface for the memory store, on the routes that ALREADY exist:
  // GET /api/memory/claims (control_server.cpp:912) lists the claims, and
  // POST /api/memory/op (control_server.cpp:918 -> route_memory_op :536-570)
  // carries {claim_id, action, reason} to memoryd's POST /api/lifecycle
  // (memory_proxy.cpp:212-217). The page adds no route and no second credential
  // path: every call rides apiFetch/apiPost and the ONE token header (the call-site
  // fleetAuth.token() read); the token bytes never render. Feedback is the events ring
  // — one mem-<action> row per ATTEMPTED action (control_server.cpp:555-561) —
  // the same law the ops surface follows (fireOp, above). Every control is ARM
  // then CONFIRM (two clicks, ruled); drop is terminal (memoryd_svc.cpp:2530-2531,
  // it rides the existing retire op) and wears the destructive mark. Buttons are
  // gated by the server's OWN accept matrix (memoryd_svc.cpp:2569-2589): drop
  // lives only on a live claim — no Drop on a DISABLED row, enable-then-drop is
  // the path. reason is mandatory and non-blank at the server
  // (memoryd_svc.cpp:2533-2548), so a blank input rides the ruled default
  // wording instead — the page never sends a reason the store would refuse.
  // G15: labels <= 3 words, no prose. G17: ts columns render via showTs only.
  // Honesty: a claims fetch that did not answer renders 'down', never a zero;
  // rows that did not arrive never fabricate a table.

  var lcArmed = {};
  // F1 pin: the typed reason lives in STATE (lcReason, keyed by claim_id), not only
  // in the DOM. A re-fetch rebuilds the table (renderClaims) and must not be able
  // to silently drop a typed justification: lcRow restores it, fireLifecycle reads
  // the state, and only a SUCCESSFUL op clears it (a refused op keeps the text for
  // the retry). A justification silently replaced by the default would land in the
  // durable record as source.quote (memoryd_svc.cpp:2430-2431, :2611) — that is the
  // lie this state exists to prevent. Not testable from this side (no JS harness in
  // the suite — notes.md:236; G1 forbids adding one); the repro sequence is pinned
  // in the lead's report instead.
  var lcReason = {};
  var LC_LABEL = {
    enable: 'Enable',
    disable: 'Disable',
    flag: 'Flag',
    unflag: 'Unflag',
    drop: 'Drop'
  };
  var LC_ORDER = ['enable', 'disable', 'flag', 'unflag', 'drop'];
  // The ruled default when the reason input is blank. It becomes the lifecycle
  // event's text and source.quote (memoryd_svc.cpp:2430-2431, :2611), so it must
  // read as "no justification was given" — never like a justification the
  // operator never made.
  var LC_DEFAULT_REASON = 'no reason given';
  var $storedot = document.getElementById('storedot');
  var $storestate = document.getElementById('storestate');
  var $storebody = document.getElementById('storebody');
  var $storerefresh = document.getElementById('storerefresh');

  function lcLive(row) {
    var st = String(row.state == null ? '' : row.state);
    return st === 'enabled' || st === 'review';
  }

  // The server's accept matrix, mirrored (memoryd_svc.cpp:2569-2589): a button
  // the server would certainly refuse never renders enabled. enable only from
  // disabled; disable/flag/unflag/drop only on a live claim (enabled|review).
  function lcAllowed(row, action) {
    var st = String(row.state == null ? '' : row.state);
    if (action === 'enable') return st === 'disabled';
    return lcLive(row);
  }

  function lcStateCls(st) {
    if (st === 'enabled') return 'v-green';
    if (st === 'review') return 'v-amber';
    if (st === 'disabled') return 'v-gray';
    if (st === 'dropped') return 'v-red';
    return '';
  }

  function lcBtn(row, action) {
    var key = String(row.claim_id) + '|' + action;
    // F7: the armed mark and the Confirm label are computed from the SAME fact as
    // the disabled state — a control never asserts a fact it does not hold. If the
    // state changed inside the arm window so the action is no longer allowed, the
    // button is disabled and renders plain: no .armed, no 'Confirm'.
    var dis = !lcAllowed(row, action);
    var armedNow = !dis && lcArmed[key] && lcArmed[key] > Date.now();
    var cls = 'opbtn lcbtn' + (armedNow ? ' armed' : '') +
      (action === 'drop' ? ' destructive' : '');
    return '<button type="button" class="' + cls + '" data-lckey="' + esc(key) +
      '" data-lcact="' + esc(action) + '" data-lccid="' + esc(row.claim_id) + '"' +
      (dis ? ' disabled' : '') + '>' + esc(armedNow ? 'Confirm' : LC_LABEL[action]) + '</button>';
  }

  function lcRow(r) {
    var st = String(r.state == null ? '' : r.state);
    var ts = (r.ts_lifecycle == null || r.ts_lifecycle === '') ? '--' : showTs(r.ts_lifecycle);
    var h = '<tr>' +
      '<td class="t">' + esc(trunc(r.claim_id, 12)) + '</td>' +
      '<td class="' + lcStateCls(st) + '">' + esc(st === '' ? '--' : trunc(st, 10)) + '</td>' +
      '<td>' + esc(trunc(r.tier, 4)) + '</td>' +
      '<td>' + esc(trunc(r.scope, 16)) + '</td>' +
      '<td>' + esc(trunc(r.text, 60)) + '</td>' +
      '<td class="t">' + esc(ts) + '</td>' +
      '<td class="lcops">';
    for (var i = 0; i < LC_ORDER.length; i++) h += lcBtn(r, LC_ORDER[i]);
    // Trace is a READ toggle, not a lifecycle action: it rides its own class and
    // listener (traceClick) so lcClick's action gate never sees it. Always enabled:
    // memoryd answers trace for every claim in the store, dropped included
    // (memoryd_svc.cpp:2363-2367).
    h += '<button type="button" class="opbtn tracebtn" data-trccid="' + esc(r.claim_id) + '">Trace</button>';
    // The reason field: a plain textarea (no editor, nothing downloaded), revealed
    // by the ARM and read by the CONFIRM. Blank at CONFIRM -> the ruled default.
    // DEFERRED (reason cap): the server bound is schema.max_ref_bytes — default
    // 2048 BYTES (store.hpp:87), config-loaded (store.cpp:1592) and never exposed
    // to the page. maxlength counts UTF-16 units, so 512 units can never exceed
    // 2048 UTF-8 bytes (worst case 3 bytes/unit for BMP); a real per-schema cap
    // belongs to a future read of the server's own number, not to a guess here.
    // F1: the reason is restored from state, so a re-render never blanks a typed
    // justification (the esc() keeps store-derived text out of markup — G16).
    h += '<textarea class="lcreason" id="lcreason-' + esc(r.claim_id) + '" maxlength="512" hidden>' +
      esc(lcReason[r.claim_id] || '') + '</textarea>';
    h += '</td></tr>';
    return h;
  }

  function setStoreState(kind, word) {
    if (!$storedot) return;
    $storedot.className = 'dot ' + kind;
    $storestate.textContent = word;
  }

  function renderClaims(d) {
    if (!$storebody) return;
    closeTrace();  // the table is new; a trace snapshot must not outlive the claims it described
    var rows = (d && Array.isArray(d.rows)) ? d.rows : null;
    if (!rows) {
      // Answered, but not the shape asked for: honest absence, never a fake table.
      setStoreState('unk', '--');
      $storebody.innerHTML = '';
      return;
    }
    var total = num(d.total);
    // F2: total absent is NOT a page slice. The card prints the store's own count
    // when the server published it, and '--' when it did not — never rows.length,
    // which would print a page slice as if it were the whole store.
    setStoreState('ok', total === null ? '--' : String(total));
    var out = [], i, r;
    for (i = 0; i < rows.length; i++) {
      r = rows[i];
      if (!r || typeof r !== 'object' || r.claim_id == null) continue;
      out.push(lcRow(r));
    }
    $storebody.innerHTML = '<table class="rt2 lctab"><thead><tr>' +
      '<th>Claim</th><th>State</th><th>Tier</th><th>Scope</th><th>Text</th>' +
      '<th>Changed</th><th class="lcopsh">Actions</th>' +
      '</tr></thead><tbody>' + out.join('') + '</tbody></table>';
  }

  function loadClaims() {
    if (!$storebody) return;
    // Rule 1 on the running page: a Refresh click (or any refetch) while the
    // module says locked issues nothing — the re-unlock repaint comes through
    // bootCb, not from a call made with a dead bearer.
    if (typeof window !== 'undefined' && window.fleetAuth && window.fleetAuth.status() !== 'ok') { window.fleetAuth.sayLocked(); return; }
    apiFetch('/api/memory/claims', 4000).then(function (d) {
      renderClaims(d);
    }, function (err) {
      if (authFail(err)) {
        // F3: the 401 path clears the body like 'down' does — rows must not stay
        // painted as current when the store answered nothing this round.
        setStoreState('warn', 'auth');
        $storebody.innerHTML = '';
        closeTrace();  // the panel died with the rows it described
        return;
      }
      // memoryd down or a miss: the word is the honest answer — never a fake
      // zero, never a stale table dressed as fresh. Refresh re-asks when the
      // store returns.
      setStoreState('bad', 'down');
      $storebody.innerHTML = '';
      closeTrace();  // same law: no snapshot beside an absent table
    });
  }

  function fireLifecycle(cid, action) {
    // Rule 1: a lifecycle POST while locked issues nothing — the arm would fire
    // with a dead bearer. The re-unlock repaint (bootCb → loadClaims) restores
    // the table; the typed reason stays in lcReason for the retry (F1).
    if (typeof window !== 'undefined' && window.fleetAuth && window.fleetAuth.status() !== 'ok') { window.fleetAuth.sayLocked(); return; }
    // F1: the reason is read from STATE, never from the DOM — a re-fetch cannot
    // swap the justification out from under the click. Blank stays the ruled
    // default; a non-blank reason is the operator's own words and nothing else.
    var reason = lcReason[cid] == null ? '' : String(lcReason[cid]).replace(/^\s+|\s+$/g, '');
    if (!reason) reason = LC_DEFAULT_REASON;  // ruled default when the input is blank
    apiPost('/api/memory/op', { claim_id: cid, action: action, reason: reason }, 8000).then(function () {
      // the ring carries the truth (mem-<action> row); refetch so the board
      // shows the state the store now says it holds
      delete lcReason[cid];  // F1: only a SUCCESSFUL op clears the typed reason —
                             // the claim it justified is now in the store's hands
      loadClaims();
    }, function (err) {
      // 401 rides the pill; every other refusal is already in the ring —
      // the page never paraphrases it (the honesty quartet is the server's).
      if (authFail(err)) setStoreState('warn', 'auth');
      // F4-gap2: refetch after ANY op-POST failure. A lost response (timeout after
      // the op may have landed) is the one path where nothing else corrects the
      // page; the ring may or may not carry the attempt, and the table must always
      // end up showing what the store now says. A refused op keeps the typed
      // reason in lcReason for the retry (F1).
      loadClaims();
    });
  }

  function disarmLc(key, cid, action) {
    delete lcArmed[key];
    var b = null;
    try {
      b = document.querySelector('button[data-lckey="' + key + '"]');
    } catch (err) { /* stubbed DOM env: the next repaint clears it anyway */ }
    if (b && b.classList.contains('armed')) {
      b.classList.remove('armed');
      b.textContent = LC_LABEL[action] || action;
    }
    var ta = null;
    try {
      ta = document.getElementById('lcreason-' + cid);
    } catch (err) { /* stubbed DOM env */ }
    if (ta) ta.hidden = true;
  }

  // The residual (lead-witnessed ~13:5xZ): in a throttled or frozen tab the
  // per-arm setTimeout (:921-923) can go undelivered, and a dead arm would keep
  // painting 'Confirm' — a control asserting a fact it does not hold. The board's
  // 2 s tick is a second, already-running expiry driver: sweepLc clears every arm
  // whose window has closed by the same DOM surgery disarmLc uses, so the visual
  // state converges on the next delivered tick instead of depending solely on the
  // arm timer. The decision point (lcClick) keeps the law safe either way.
  function sweepLc() {
    var nowMs = Date.now(), k, i;
    for (k in lcArmed) {
      if (!Object.prototype.hasOwnProperty.call(lcArmed, k)) continue;
      if (lcArmed[k] > nowMs) continue;
      delete lcArmed[k];
      i = k.indexOf('|');
      disarmLc(k, i > 0 ? k.slice(0, i) : '', i > 0 ? k.slice(i + 1) : '');
    }
  }

  function lcClick(e) {
    var btn = e && e.target;
    if (!btn || !btn.getAttribute) return;
    if (String(btn.className || '').indexOf('lcbtn') < 0) return;
    if (btn.disabled) return;
    var key = btn.getAttribute('data-lckey');
    var action = btn.getAttribute('data-lcact');
    var cid = btn.getAttribute('data-lccid');
    if (!key || !action || !cid) return;
    var nowMs = Date.now();
    if (!lcArmed[key] || lcArmed[key] <= nowMs) {
      // ARM: first tap of the double-tap. Nothing is sent; the reason field
      // reveals with the arm. Expiry = silent inert, same law as opClick.
      var armAt = nowMs + ARM_MS;
      lcArmed[key] = armAt;
      btn.classList.add('armed');
      btn.textContent = 'Confirm';
      var ta = null;
      try {
        ta = document.getElementById('lcreason-' + cid);
        if (ta) { ta.hidden = false; ta.focus(); }
      } catch (err) { /* no DOM: the timestamp check still holds */ }
      try {
        setTimeout(function () {
          if (lcArmed[key] === armAt) disarmLc(key, cid, action);
        }, ARM_MS);
      } catch (err) { /* no timers in the harness: the timestamp check still holds */ }
      return;
    }
    // CONFIRM: second tap inside the 3 s window. The arm is consumed, not
    // renewed — two taps can never fire twice. The reason comes from STATE
    // (lcReason), not the DOM (F1).
    delete lcArmed[key];
    fireLifecycle(cid, action);
  }

  // F1: the state follows the field as it is typed — typing and paste both fire
  // 'input', so lcReason can never lag what the operator sees. One delegated
  // listener, the same law as opClick/lcClick.
  try {
    document.addEventListener('input', function (e) {
      var t = e && e.target;
      if (!t || !t.getAttribute) return;
      if (String(t.className || '').indexOf('lcreason') < 0) return;
      var id = String(t.id || '');
      if (id.indexOf('lcreason-') !== 0) return;
      lcReason[id.slice(9)] = String(t.value || '');
    });
  } catch (err) { /* no DOM: the state stays as the field was at CONFIRM */ }

  // ---- TRACE (P14-4) ---------------------------------------------------------
  // The read leg of the store surface, on the route that ALREADY exists:
  // GET /api/memory/trace?claim_id=… (control_server.cpp:915 -> route_memory_trace
  // :526-534 -> memory_proxy.cpp:132-141 forwards the query byte-verbatim) ->
  // memoryd Service::browse_trace (memoryd_svc.cpp:2340-2460). The response IS the
  // events: evidence {kind,ref,quote}, the lineage chain in fold order (ts,id),
  // refs, and the RESERVED provenance slot (§4c/§8-4).
  // §8-4 BINDING LAW: provenance renders '--' while the slot is unstamped — never
  // fabricated. The server's provenance_note (memoryd_svc.cpp:2456-2458) is prose
  // and NEVER rides the page (G15); it lives in this comment, not in the DOM.
  // READ-only: no ARM (nothing mutates), no ring row (the ring is for ATTEMPTED
  // actions, control_server.cpp:490-496) — the panel IS the feedback.
  // Honesty: a trace that did not answer renders the card's own words ('auth' on
  // 401, 'down' otherwise — the claims-card law, loadClaims), never a fabricated
  // panel; a stale response is discarded by request id, never rendered under a
  // newer header; the quote renders through esc() (G16 display law). A malformed
  // claim_id cannot arise from this page (ids come from the claims table's own
  // server-issued data attributes); if one ever did, the server's BadArgs refusal
  // stands and this page never paraphrases it (fireOp law).
  // A claims re-render closes the panel: the table is new, and a trace snapshot
  // beside it must not outlive the claims it described (no stale-as-current).

  var traceOpen = null;   // cid of the open panel; null = closed
  var traceSeq = 0;       // request id; a late response for an old id is discarded
  var $storetrace = document.getElementById('storetrace');

  function closeTrace() {
    traceOpen = null;
    traceSeq++;  // any in-flight response for the closed cid is stale on arrival
    if (!$storetrace) return;
    try {
      $storetrace.hidden = true;
      $storetrace.innerHTML = '';
    } catch (err) { /* no DOM */ }
  }

  function traceHead(cid) {
    return '<div class="sh"><span>trace  \u00b7  ' + esc(cid) + '</span>' +
      '<button type="button" class="opbtn" data-trcclose="1">Close</button></div>';
  }

  function traceCell(label, v) {
    var s = (v === null || v === undefined || v === '') ? null : String(v);
    return '<div class="cell"><div class="lb">' + esc(label) + '</div>' +
      '<div class="vl ' + (s === null ? 'tnull' : 't-cyan') + '">' +
      (s === null ? '--' : esc(trunc(s, 24))) + '</div></div>';
  }

  function traceTxt(v, n) {
    return (v === null || v === undefined || v === '') ? '<span class="tnull">--</span>' : esc(trunc(v, n));
  }

  function traceWord(kind, word) {
    if (!$storetrace) return;
    $storetrace.hidden = false;
    $storetrace.innerHTML = traceHead(traceOpen) +
      '<div class="sb"><span class="dot ' + esc(kind) + '"></span> ' + esc(word) + '</div>';
  }

  function traceRender(d) {
    if (!$storetrace) return;
    if (!d || typeof d !== 'object') {
      // Answered 200 but not the shape asked for: honest absence, never a panel of
      // dashes pretending to be evidence (renderClaims law).
      traceWord('unk', '--');
      return;
    }
    var cid = d.claim_id == null ? '' : String(d.claim_id);
    var src = (d.source && typeof d.source === 'object') ? d.source : {};
    var prov = (d.provenance && typeof d.provenance === 'object') ? d.provenance : null;
    var h = traceHead(cid);
    // Evidence: what the store holds for this claim — kind/ref + the claim's own ts.
    h += '<div class="grid">';
    h += traceCell('Kind', src.kind);
    h += traceCell('Ref', src.ref);
    h += traceCell('Claim UTC', d.claim_ts);
    h += '</div>';
    // The quote IS evidence (transcript-shaped fuel), so it renders in full through
    // esc() — truncating it would hide the very bytes the source law demands.
    var quote = (src.quote === null || src.quote === undefined) ? '' : String(src.quote);
    if (quote !== '') h += '<div class="lcquote">' + esc(quote) + '</div>';
    // Lineage: the events themselves, fold order (ts,id) — memoryd_svc.cpp:2370-2434.
    // A lifecycle event's reason IS the operator's text (memoryd_svc.cpp:2429-2431).
    var lin = Array.isArray(d.lineage) ? d.lineage : [];
    if (lin.length) {
      h += '<div class="reqtbl"><table class="rt2"><thead><tr>' +
        '<th>Time UTC</th><th>Op</th><th>Actor</th><th>Reason</th><th>Via</th>' +
        '</tr></thead><tbody>';
      for (var i = 0; i < lin.length; i++) {
        var e = lin[i] || {};
        var ets = (e.ts === null || e.ts === undefined || e.ts === '') ? null : e.ts;
        h += '<tr>' +
          '<td class="t">' + esc(showTs(ets)) + '</td>' +
          '<td>' + traceTxt(e.op, 10) + '</td>' +
          '<td>' + traceTxt(e.actor, 12) + '</td>' +
          '<td>' + traceTxt(e.reason, 40) + '</td>' +
          '<td>' + traceTxt(e.via_claim_id, 12) + '</td>' +
          '</tr>';
      }
      h += '</tbody></table></div>';
    }
    // Refs: claim ids or URLs the claim points at (memoryd_svc.cpp:2390-2396).
    var refs = Array.isArray(d.refs) ? d.refs : [];
    if (refs.length) {
      h += '<div class="lcrefs">';
      for (var j = 0; j < refs.length; j++) h += esc(trunc(refs[j], 40)) + '<br>';
      h += '</div>';
    }
    // Origin: the RESERVED slot (§8-4). Null today, '--' until P4/P9 stamps it —
    // a rendered value here would be a fabrication; the note never rides the page.
    h += '<div class="grid">';
    h += traceCell('Session', prov ? prov.session : null);
    h += traceCell('Turn', prov ? prov.turn : null);
    h += traceCell('Env Sha', prov ? prov.env_sha : null);
    h += '</div>';
    $storetrace.hidden = false;
    $storetrace.innerHTML = h;
  }

  function loadTrace(cid) {
    if (!$storetrace) return;
    // Rule 1: a Trace click while locked issues nothing (see tick's gate comment).
    if (typeof window !== 'undefined' && window.fleetAuth && window.fleetAuth.status() !== 'ok') { window.fleetAuth.sayLocked(); return; }
    traceOpen = cid;
    var my = ++traceSeq;
    apiFetch('/api/memory/trace?claim_id=' + encodeURIComponent(cid), 4000).then(function (d) {
      if (my !== traceSeq || traceOpen !== cid) return;  // superseded by a newer click/close
      traceRender(d);
    }, function (err) {
      if (my !== traceSeq || traceOpen !== cid) return;
      if (authFail(err)) { traceWord('warn', 'auth'); return; }
      // The claims card's own word for "did not answer" (loadClaims law).
      traceWord('bad', 'down');
    });
  }

  function traceClick(e) {
    var btn = e && e.target;
    if (!btn || !btn.getAttribute) return;
    if (btn.getAttribute('data-trcclose')) { closeTrace(); return; }
    if (String(btn.className || '').indexOf('tracebtn') < 0) return;
    var cid = btn.getAttribute('data-trccid');
    if (!cid) return;
    if (traceOpen === cid) { closeTrace(); return; }  // same claim again = close
    loadTrace(cid);
  }

  function evCls(st) {
    st = String(st == null ? '' : st).toLowerCase();
    if (OK_TXT[st]) return 'ok';
    if (BAD_TXT[st]) return 'bad';
    if (WARN_TXT[st]) return 'warn';
    return 'unk';
  }

  // G17 (the data edge carries full ISO-8601 UTC seconds): the page SHORTENS that
  // string for render only — it never builds a clock from a number, a date, or a
  // guess. A twenty-character ISO stamp renders as its "HH:MM:SS" tail (the columns
  // are a day-scoped table; the date is in the data, not needed to read a row); a
  // value that is not that shape is shown VERBATIM — a server predating this rollout
  // already answers the short form, so nothing has to change; an absent value stays
  // the gray dash. Nothing here ever reformats a number into a time: that belongs to
  // fmtClock, whose input is a published epoch-seconds NUMBER, a different field.
  function showTs(v) {
    if (v === null || v === undefined) return '--';
    var s = typeof v === 'string' ? v : String(v);
    if (/^[0-9]{4}-[0-9]{2}-[0-9]{2}T[0-9]{2}:[0-9]{2}:[0-9]{2}Z$/.test(s)) return s.slice(11, 19);
    return trunc(s, 12);  // the OLD display bound for everything else: a pre-rollout
                          // short form passes through untouched, garbage stays bounded
  }

  function evRow(e) {
    var cls = evCls(e.status);
    var dur = num(e.dur_ms);
    return '<tr>' +
      '<td class="t">' + esc(e.ts == null ? '--' : showTs(e.ts)) + '</td>' +
      '<td class="s-' + cls + '"><span class="dot ' + cls + '"></span>' + esc(trunc(e.status, 16)) + '</td>' +  // enum set is the contract; >16 still truncates
      '<td>' + esc(trunc(e.host, 12)) + '</td>' +
      '<td>' + esc(trunc(e.verb, 40)) + '</td>' +
      '<td class="d">' + (dur === null ? '--' : fnum(dur) + ' ms') + '</td>' +
      '</tr>';
  }

  function renderEvents() {
    var out = [], i;
    for (i = 0; i < events.length && i < EVENT_CAP; i++) out.push(evRow(events[i]));
    $evbody.innerHTML = out.join('');
  }

  function addEvents(rows) {
    if (!Array.isArray(rows)) return;
    var i, e, ts, sq, k, added = false;
    for (i = 0; i < rows.length; i++) {
      e = rows[i];
      if (!e || typeof e !== 'object') continue;
      ts = e.ts == null ? '' : String(e.ts);
      sq = num(e.seq);
      // seq = collector-boot monotonic (PLAN.md §2 "control-server surface: A0 board"): dedupe on seq when present.
      // DEFENSIVE FALLBACK: events without seq (server predates the rollout) keep the
      // legacy ts|host|verb key unchanged — same behavior, same limits, no guessing.
      k = sq === null
        ? ts + '|' + (e.host == null ? '' : String(e.host)) + '|' + (e.verb == null ? '' : String(e.verb))
        : 's' + sq;
      if (seen[k]) continue;
      seen[k] = 1;
      e._k = k;
      e._ts = ts;
      e._seq = sq;
      events.unshift(e);
      if (ts > newestTs) newestTs = ts;
      if (sq !== null && (newestSeq === null || sq > newestSeq)) newestSeq = sq;
      added = true;
    }
    if (events.length > EVENT_CAP) {
      var drop = events.splice(EVENT_CAP);
      for (i = 0; i < drop.length; i++) delete seen[drop[i]._k];
    }
    if (added) {
      events.sort(function (a, b) {
        var na = typeof a._seq === 'number', nb = typeof b._seq === 'number';
        if (na && nb) return b._seq - a._seq;
        // DEFENSIVE FALLBACK: seq-bearing rows first, then legacy ts-desc (rollout window).
        if (na !== nb) return na ? -1 : 1;
        return a._ts < b._ts ? 1 : (a._ts > b._ts ? -1 : 0);
      });
      renderEvents();
    }
  }

  function renderBoard(d) {
    var hosts = Array.isArray(d.hosts) ? d.hosts : [];
    var out = [], i, keep = Object.create(null);
    for (i = 0; i < hosts.length; i++) {
      var h = hosts[i] || {};
      keep[hid(h, i)] = 1;
      sampleHost(h, i);
      out.push(renderHost(h, i));
    }
    pruneHist(keep);
    $hosts.innerHTML = out.join('');

    var meta = d.meta || {};
    var stale = num(meta.hosts_stale);
    if (d.status === 'ok' && stale && stale > 0) setPill('warn', 'Hosts Stale');
    else if (d.status === 'ok') setPill('ok', 'Board Live');
    else if (d.status === 'degraded') setPill('warn', 'Board Degraded');  // the producer's word, not a rename
    else setPill('warn', 'Board Unknown');  // absent or unexpected: never claimed

    addEvents(d.events);
  }

  // The ONE credential path (ruling a). There is no page-level token, no TOKEN_KEY,
  // and no storage read in this file: each call site reads the credential from
  // fleetAuth.token() — the module that validated it with the probe — and rides the
  // Bearer header only when it holds one. The secret itself lives ONLY in
  // sessionStorage['fleet_token'] (auth.js's domain; never the DOM, never a URL).
  // Without auth.js (stubbed harness env) there is no fleetAuth, the call-site guard
  // yields '' and the request goes headerless; that harness supplies its own stub.

  // Single entry point for every /api call: same timeout/abort machinery as before,
  // plus the Bearer header ONLY when a token is held (unauthenticated requests stay
  // byte-identical to the pre-token trio). The status rides on the error so callers
  // can tell 401 from a network miss without parsing prose.
  function apiFetch(url, ms) {
    var ctl = null, t = null;
    try {
      ctl = new AbortController();
      t = setTimeout(function () { ctl.abort(); }, ms);
    } catch (err) { ctl = null; }
    function done() { if (t) { clearTimeout(t); t = null; } }
    var opts = { cache: 'no-store', signal: ctl ? ctl.signal : undefined };
    var tok = (window.fleetAuth && fleetAuth.token) ? fleetAuth.token() : '';
    if (tok) opts.headers = { Authorization: 'Bearer ' + tok };
    return fetch(url, opts)
      .then(function (r) {
        done();
        if (!r.ok) { var e = new Error(String(r.status)); e.status = r.status; throw e; }
        return r.json();
      }, function (err) {
        done();
        throw err;
      });
  }

  // POST sibling of apiFetch: the SAME token header the /api/board trio already uses —
  // one credential path for the whole page (drift law: no second auth plumbing).
  function apiPost(url, bodyObj, ms) {
    var ctl = null, t = null;
    try {
      ctl = new AbortController();
      t = setTimeout(function () { ctl.abort(); }, ms);
    } catch (err) { ctl = null; }
    function done() { if (t) { clearTimeout(t); t = null; } }
    var opts = {
      method: 'POST',
      cache: 'no-store',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify(bodyObj),
      signal: ctl ? ctl.signal : undefined
    };
    var tok = (window.fleetAuth && fleetAuth.token) ? fleetAuth.token() : '';
    if (tok) opts.headers.Authorization = 'Bearer ' + tok;
    return fetch(url, opts)
      .then(function (r) {
        done();
        if (!r.ok) { var e = new Error(String(r.status)); e.status = r.status; throw e; }
        return r.json();
      }, function (err) {
        done();
        throw err;
      });
  }

  // 401 — the pinned reachability word 'auth' (PLAN.md §2 "control-server surface"): no new word,
  // no prose, no alert, no redirect. Both poll paths keep their own schedules, so a
  // later good tick overwrites the word by itself (self-heal law).
  function authFail(err) {
    if (err && err.status === 401) {
      setPill('warn', 'auth');
      // The held secret is dead: hand it to the module so the card returns and
      // status() stops claiming 'ok' (OQ-A1 relock convention — one unlock surface
      // for every page; no page keeps a dead token painted as live). Idempotent:
      // a dead token still on the wire re-401s and relocks again harmlessly.
      if (typeof window !== 'undefined' && window.fleetAuth && window.fleetAuth.relock) {
        window.fleetAuth.relock();
        // Re-arm the boot callback: flush() emptied the queue when it first fired,
        // so a fired callback is GONE (auth.js ready() contract, comment (b)) —
        // without this re-registration the next successful unlock has nothing to
        // fire and the claims table stays empty after the F3 clear. Once per
        // cycle: bootParked keeps duplicates out (they would all fire together).
        if (!bootParked) {
          bootParked = true;
          window.fleetAuth.ready(bootCb);
        }
      }
      return true;
    }
    return false;
  }

  function pollEvents() {
    // Cursor: numeric max seq once any event carries seq (PLAN.md §2 "control-server surface: A0 board", after= compares seq
    // numerically, so a midnight ts wrap cannot drop events).
    // DEFENSIVE FALLBACK: newestSeq stays null while events carry no seq, so the
    // request keeps the legacy after=<HH:MM:SS> cursor — behavior unchanged.
    var cur = newestSeq;
    apiFetch('/api/events?after=' + encodeURIComponent(cur === null ? newestTs : String(cur)), 4000)
      .then(function (d) {
        var rows = (d && Array.isArray(d.events)) ? d.events : null;
        if (!rows) return;
        // SELF-HEAL (FIX 1b): seq is collector-boot monotonic, so a non-empty response
        // whose highest seq is BELOW our numeric cursor is contract-impossible — the
        // collector came up with a lower seq (NTP step, manual reset). Recover instead of
        // stranding the table: drop cursor + dedupe set + stale rows, then refetch fresh.
        // Strictly below, not <=: equality is a benign ring re-send, so <= would re-arm
        // this branch on every poll and loop. Server-side boot-epoch seeding is the
        // primary defense (PLAN.md §2 "control-server surface: A0 board"); this covers clock jumps and manual resets.
        if (cur !== null && cur > 0) {
          var hi = null, j, sq;
          for (j = 0; j < rows.length; j++) {
            sq = rows[j] ? num(rows[j].seq) : null;
            if (sq !== null && (hi === null || sq > hi)) hi = sq;
          }
          if (hi !== null && hi < cur) {
            console.warn('events seq rewind: cursor ' + cur + ' > max ' + hi + ' - refetching');
            newestSeq = null;
            newestTs = '';
            events = [];
            seen = {};
            renderEvents();
            pollEvents();
            return;
          }
        }
        addEvents(rows);
      }, function (err) { authFail(err); });
  }

  function schedule(ms) { timer = setTimeout(tick, ms); }

  function tick() {
    // The boot gate's rule 1 applies to the RUNNING page too, not just at parse:
    // between a relock and the next successful unlock the page is LOCKED, so it
    // issues ZERO API calls — no dead-bearer spray on the tick cadence (each ask
    // would 401 and drive authFail/relock on a timer, the very spray the boot gate
    // exists to stop). The chain stays alive: the gate reschedules, and the next
    // tick after a re-unlock fetches again. There is no page-level token to go
    // stale: each call reads fleetAuth.token() live at the call site, and the gate
    // keeps any such call off the wire while locked.
    if (typeof window !== 'undefined' && window.fleetAuth && window.fleetAuth.status() !== 'ok') {
      sweepLc();
      schedule(2000);
      return;
    }
    apiFetch('/api/board', 4000).then(function (d) {
      backoff = 0;
      renderBoard(d || {});
      sweepLc();   // the 2 s tick doubles as the arm-expiry driver (residual, above)
      // Ops descriptors are boot-static: fetch until the first success, never again.
      if (opsList === null) loadOps();
      pollEvents();
      schedule(2000);
    }, function (err) {
      if (!authFail(err)) {  // 401 already set the pinned 'auth' pill
        if (err && err.status) setPill('bad', 'Board Error');    // server answered badly (REMOTE_ERROR class)
        else setPill('bad', 'Board Offline');                    // network miss (HOST_UNREACHABLE class)
      }
      sweepLc();  // the residual driver runs on the failure path too
      schedule(BACK_S[Math.min(backoff, BACK_S.length - 1)] * 1000);
      if (backoff < BACK_S.length - 1) backoff++;
    });
  }

  function pad(x) { return x < 10 ? '0' + x : String(x); }

  // The header clock is the BROWSER's local time; the columns beside it are UTC
  // (showTs, fmtClock — both deliberate, G17). Two zones on one page is fine, two
  // zones with no label is how a fleet page turns into a rumour, so the clock
  // carries its abbreviation. The abbreviation is asked of Intl once and is NEVER
  // assumed: no Intl means no label, and a wrong label would be worse than none.
  var zoneTag = (function () {
    try {
      var parts = new Intl.DateTimeFormat(undefined, { timeZoneName: 'short' }).formatToParts(new Date());
      for (var i = 0; i < parts.length; i++) {
        if (parts[i].type === 'timeZoneName' && parts[i].value) return String(parts[i].value);
      }
    } catch (err) { /* no Intl: the clock runs unlabelled, which is honest, not broken */ }
    return '';
  })();

  function tickClock() {
    var d = new Date();
    $clock.textContent = pad(d.getHours()) + ':' + pad(d.getMinutes()) + ':' + pad(d.getSeconds()) +
      (zoneTag ? ' ' + zoneTag : '');
  }

  tickClock();
  setInterval(tickClock, 1000);
  // One delegated listener for every op button, present and future (cards repaint every
  // 2 s with innerHTML — per-button binds would leak; the delegation survives repaints).
  try { document.addEventListener('click', opClick); } catch (err) { /* no DOM: no ops */ }
  // The same delegation law for the lifecycle buttons (the store card does not repaint
  // on the 2 s tick, but the rule is one listener, not a bind per button).
  try { document.addEventListener('click', lcClick); } catch (err) { /* no DOM: no lifecycle */ }
  // Same delegation law for the trace toggle (read-only: no arm, no ring row).
  try { document.addEventListener('click', traceClick); } catch (err) { /* no DOM: no trace */ }
  try {
    if ($storerefresh) $storerefresh.addEventListener('click', function () { loadClaims(); });
  } catch (err) { /* no DOM: no refresh */ }

  // AUTH GATE (web/auth.js, OQ-A1 rule 1): the page script never fetches on parse.
  // Locked => the unlock card and ZERO API calls (no 401 spray across the ring);
  // unlocked => the board boots exactly as before. Without auth.js (stubbed harness
  // env) the page boots as before — one gate, no second auth plumbing.
  var boardStarted = false;
  function startBoard() {
    if (boardStarted) return;  // relock + re-unlock refreshes the token, not a second boot
    boardStarted = true;
    renderOps();
    loadClaims();
    tick();
  }
  // The boot callback is NAMED so authFail can re-register it per lock cycle:
  // flush() empties the queue, so a FIRED callback is gone — a page that wants to
  // repaint after a mid-session 401 must register again (auth.js ready() contract
  // comment (b)). bootParked tracks whether a registration is still parked, so
  // the re-arm never duplicates within a cycle.
  var bootParked = false;
  function bootCb() {
    bootParked = false;  // this registration has fired; the cycle ends here
    // First unlock boots the board; every later unlock (after a relock) refreshes
    // the claims data — the 401 that relocked cleared the body (F3) — without a
    // second boot: renderOps/tick are already running and read the current
    // credential from fleetAuth.token() on their next call.
    if (boardStarted) { loadClaims(); return; }
    startBoard();
  }
  if (typeof window !== 'undefined' && window.fleetAuth) {
    bootParked = true;
    window.fleetAuth.ready(bootCb);
  } else {
    startBoard();
  }

})();
