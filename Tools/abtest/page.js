/* Petrichor listening test: logic and UI. Assembled into the page by build_abtest.py.
   The first half is pure (no DOM) and is exported as globalThis.__abtest, so check_abtest.py runs the shipped code. */
(function (root) {
  'use strict';

  // ---- randomness: FNV-1a seed hash and mulberry32, identical to the key scrambler in build_abtest.py ----
  function hash32(str) {
    var h = 0x811c9dc5;
    for (var i = 0; i < str.length; i++) { h ^= str.charCodeAt(i); h = Math.imul(h, 0x01000193) >>> 0; }
    return h >>> 0;
  }
  function mulberry32(a) {
    return function () {
      a = (a + 0x6D2B79F5) | 0;
      var t = Math.imul(a ^ (a >>> 15), 1 | a);
      t = (t + Math.imul(t ^ (t >>> 7), 61 | t)) ^ t;
      return ((t ^ (t >>> 14)) >>> 0) / 4294967296;
    };
  }

  // ---- a session: trial order and the A/B position of every pair, from the seed alone ----
  function makeSession(seed, manifest) {
    var rng = mulberry32(hash32('session:' + seed));
    var order = manifest.trials.slice();
    for (var i = order.length - 1; i > 0; i--) {
      var j = Math.floor(rng() * (i + 1));
      var t = order[i]; order[i] = order[j]; order[j] = t;
    }
    return order.map(function (pi) {
      var p = manifest.pairs[pi];
      var swap = rng() < 0.5;
      return { pair: pi, first: swap ? p.y : p.x, second: swap ? p.x : p.y };
    });
  }

  // ---- the answer key, unscrambled only when results are computed ----
  function decodeKey(manifest, atobFn) {
    var raw = (atobFn || root.atob)(manifest.key);
    var rng = mulberry32(hash32('key:' + manifest.token));
    var s = '';
    for (var i = 0; i < raw.length; i++) s += String.fromCharCode(raw.charCodeAt(i) ^ Math.floor(rng() * 256));
    return JSON.parse(s);
  }

  // ---- statistics ----
  function binomUpper(k, n) {            // P(X >= k), X ~ Binomial(n, 1/2), exact
    if (n <= 0) return 1;
    var term = Math.pow(0.5, n), cdf = 0, sum = 0;
    for (var i = 0; i <= n; i++) {
      if (i >= k) sum += term;
      term = term * (n - i) / (i + 1);
    }
    return Math.min(1, sum);
  }
  function wilson(k, n) {
    if (n === 0) return [0, 1];
    var z = 1.96, p = k / n, d = 1 + z * z / n;
    var c = (p + z * z / (2 * n)) / d, h = z * Math.sqrt(p * (1 - p) / n + z * z / (4 * n * n)) / d;
    return [Math.max(0, c - h), Math.min(1, c + h)];
  }
  function summarize(trials, key) {
    var cats = [0, 1, 2].map(function () { return { n: 0, k: 0, first: 0 }; });
    trials.forEach(function (t) {
      var info = key.pairs[t.pair], c = cats[info.c];
      c.n++;
      if (info.c === 2) { if (t.choice === 0) c.k++; } else if (t.chosenId === info.r) c.k++;
    });
    var real = cats[0], det = cats[1], same = cats[2];
    var realP = binomUpper(real.k, real.n);
    var detRate = det.n ? det.k / det.n : 0;
    var verdict;
    if (det.n && detRate < 0.8) verdict = 'inconclusive';
    else verdict = realP > 0.05 ? 'pass' : 'fail';
    return { cats: cats, realP: realP, detRate: detRate, verdict: verdict };
  }

  root.__abtest = { hash32: hash32, mulberry32: mulberry32, makeSession: makeSession, decodeKey: decodeKey,
                    binomUpper: binomUpper, wilson: wilson, summarize: summarize };
  if (typeof document === 'undefined') return;

  // ================================================== UI ==================================================
  var $ = function (id) { return document.getElementById(id); };
  var manifest = JSON.parse($('manifest').textContent);
  var byId = {};
  manifest.stimuli.forEach(function (s) { byId[s.id] = s; });
  $('build').textContent = manifest.build;

  var ctx = null, buffers = {};
  var session = [], results = [], idx = 0, current = null, playing = null, raf = 0, seed = '';

  function newSeed() {
    var a = new Uint32Array(1);
    try { crypto.getRandomValues(a); } catch (e) { a[0] = (Math.random() * 4294967296) >>> 0; }
    return ('00000000' + a[0].toString(16)).slice(-8);
  }
  var q = new URLSearchParams(location.search);
  $('seed').value = q.get('seed') || newSeed();

  function b64bytes(b64) {
    var bin = atob(b64.trim()), out = new Uint8Array(bin.length);
    for (var i = 0; i < bin.length; i++) out[i] = bin.charCodeAt(i);
    return out.buffer;
  }
  function bytesOf(id) {
    var inline = document.getElementById('a-' + id);
    if (inline) return Promise.resolve(b64bytes(inline.textContent));
    return fetch(byId[id].src).then(function (r) {
      if (!r.ok) throw new Error('HTTP ' + r.status);
      return r.arrayBuffer();
    });
  }
  function bufferOf(id) {
    if (!buffers[id]) buffers[id] = bytesOf(id).then(function (ab) { return ctx.decodeAudioData(ab); });
    return buffers[id];
  }
  function prefetch(i) {
    if (i < session.length) { bufferOf(session[i].first).catch(function () {}); bufferOf(session[i].second).catch(function () {}); }
  }

  // ---- playback: one clip at a time ----
  function stop() {
    if (playing) { try { playing.src.onended = null; playing.src.stop(); } catch (e) {} playing = null; }
    cancelAnimationFrame(raf);
    ['A', 'B'].forEach(function (s) { $('play' + s).setAttribute('aria-pressed', 'false'); $('play' + s).querySelector('.bar i').style.width = '0'; });
  }
  function play(slot) {
    var t = current;
    if (!t) return;
    var id = slot === 0 ? t.first : t.second;
    var btn = $(slot === 0 ? 'playA' : 'playB');
    stop();
    bufferOf(id).then(function (buf) {
      if (current !== t) return;
      stop();
      var src = ctx.createBufferSource();
      src.buffer = buf; src.connect(ctx.destination);
      var started = ctx.currentTime;
      src.onended = function () { if (playing && playing.src === src) stop(); };
      src.start();
      playing = { src: src, slot: slot };
      t.plays[slot]++;
      if (!t.tFirstPlay) t.tFirstPlay = performance.now();
      btn.setAttribute('aria-pressed', 'true');
      btn.querySelector('.tick').textContent = 'played ' + t.plays[slot] + '×';
      var bar = btn.querySelector('.bar i');
      (function tick() {
        if (!playing || playing.src !== src) return;
        bar.style.width = Math.min(100, 100 * (ctx.currentTime - started) / buf.duration) + '%';
        raf = requestAnimationFrame(tick);
      })();
      updateChoice();
    }).catch(function (e) { fail('Could not load the clip (' + e.message + ').'); });
  }
  function updateChoice() {
    var ok = current && current.plays[0] > 0 && current.plays[1] > 0;
    $('chooseA').disabled = $('chooseB').disabled = !ok;
    $('hint').textContent = ok ? 'Choose with the buttons or the keys 1 and 2.' : 'Play both clips to enable your choice. Space stops.';
  }
  function fail(msg) { var e = $('trialerr'); e.textContent = msg; e.hidden = false; }

  // ---- trials ----
  function showTrial() {
    var s = session[idx];
    current = { pair: s.pair, first: s.first, second: s.second, plays: [0, 0], tShown: performance.now(), tFirstPlay: 0 };
    $('count').textContent = 'Trial ' + (idx + 1) + ' of ' + session.length;
    $('prog').style.width = (100 * idx / session.length) + '%';
    ['A', 'B'].forEach(function (x) { $('play' + x).querySelector('.tick').textContent = 'played 0×'; });
    $('trialerr').hidden = true;
    updateChoice();
    prefetch(idx + 1);
    bufferOf(s.first).catch(function (e) { fail('Could not load the clips (' + e.message + '). If this page was opened from a file, serve its folder over http or use the inline build.'); });
    bufferOf(s.second).catch(function () {});
    $('playA').focus();
  }
  function choose(slot) {
    if (!current || $('chooseA').disabled) return;
    stop();
    var t = current;
    results.push({ trial: idx + 1, pair: t.pair, first: t.first, second: t.second, choice: slot,
                   chosenId: slot === 0 ? t.first : t.second, plays: t.plays.slice(),
                   msToFirstPlay: Math.round(t.tFirstPlay - t.tShown), msToChoice: Math.round(performance.now() - t.tShown) });
    current = null; idx++;
    if (idx < session.length) showTrial(); else finish();
  }

  function pct(x) { return (100 * x).toFixed(0) + '\u00a0%'; }
  function finish() {
    $('trial').hidden = true; $('results').hidden = false;
    var key = decodeKey(manifest);
    results.forEach(function (r) { var info = key.pairs[r.pair]; r.category = info.c; r.correct = info.c === 2 ? null : r.chosenId === info.r; });
    var s = summarize(results, key);
    var body = $('tbl').querySelector('tbody'); body.textContent = '';
    key.labels.forEach(function (label, c) {
      var d = s.cats[c], ci = wilson(d.k, d.n), tr = document.createElement('tr');
      var p = c === 0 ? s.realP.toFixed(3) : (c === 1 ? binomUpper(d.k, d.n).toFixed(3) : '');
      var cells = [label + ', ' + d.n + ' trials', c === 2 ? d.k + ' chose A' : d.k, d.n ? pct(d.k / d.n) : '-',
                   (100 * ci[0]).toFixed(0) + '\u2013' + pct(ci[1]), p];
      cells.forEach(function (txt, i) { var td = document.createElement('td'); if (i) td.className = 'num'; td.textContent = txt; tr.appendChild(td); });
      body.appendChild(tr);
    });
    var v = $('verdict');
    var text = { pass: 'Pass: the controls were heard and the real pairs are not told apart (p = ' + s.realP.toFixed(3) + ').',
                 fail: 'Not passed: the real pairs were told apart (p = ' + s.realP.toFixed(3) + ' against chance).',
                 inconclusive: 'Inconclusive: the control that should be heard was identified in only ' + pct(s.detRate) + ' of its trials (needs 80 %), so this session cannot show that the real pairs are indistinguishable.' }[s.verdict];
    v.textContent = text; v.className = 'verdict ' + (s.verdict === 'pass' ? 'pass' : s.verdict === 'fail' ? 'fail' : 'hold');
    $('notes').textContent = 'Pass rule: control detected in at least 80 % of its trials and a one-sided binomial p above 0.05 on the real pairs. ' +
      'Repeated presentations of the same pair count as separate trials. Chance control: the identical clip twice has no right answer; about half should choose A.';
    window.__result = { summary: s, results: results };
    $('export').focus();
  }
  function exportJson() {
    var key = decodeKey(manifest), s = summarize(results, key);
    var out = { page: 'petrichor-abtest', build: manifest.build, seed: seed, finished: new Date().toISOString(),
                summary: { realTrials: s.cats[0].n, realCorrect: s.cats[0].k, realP: s.realP,
                           detectControlTrials: s.cats[1].n, detectControlCorrect: s.cats[1].k, chanceControlTrials: s.cats[2].n,
                           chanceControlChoseA: s.cats[2].k, verdict: s.verdict },
                trials: results };
    var text = JSON.stringify(out, null, 1), name = 'petrichor-abtest-' + seed + '.json', msg = $('exportmsg');
    msg.hidden = true;
    if (saver) {   // inside the claude.ai viewer: its downloads capability (a plain link is blocked there)
      saver.save({ filename: name, data: text }).then(function () {
        msg.textContent = 'Saved ' + name + '.'; msg.hidden = false;
      }, function (e) {
        msg.textContent = e && e.code === 'declined' ? 'Not saved.' : 'Saving a file is not available in this view.';
        msg.hidden = false;
      });
      return;
    }
    var blob = new Blob([text], { type: 'application/json' });
    var a = document.createElement('a');
    a.href = URL.createObjectURL(blob); a.download = name;
    document.body.appendChild(a); a.click(); a.remove();
    setTimeout(function () { URL.revokeObjectURL(a.href); }, 1000);
  }

  function start() {
    seed = $('seed').value.trim() || newSeed();
    try { ctx = ctx || new (window.AudioContext || window.webkitAudioContext)({ sampleRate: manifest.fs }); if (ctx.state === 'suspended') ctx.resume(); }
    catch (e) { var m = $('loaderr'); m.textContent = 'Web Audio is not available in this browser.'; m.hidden = false; return; }
    buffers = {}; results = []; idx = 0;
    session = makeSession(seed, manifest);
    $('seedshow').textContent = 'seed ' + seed;
    $('intro').hidden = true; $('results').hidden = true; $('trial').hidden = false;
    showTrial();
  }

  $('start').addEventListener('click', start);
  $('playA').addEventListener('click', function () { play(0); });
  $('playB').addEventListener('click', function () { play(1); });
  $('chooseA').addEventListener('click', function () { choose(0); });
  $('chooseB').addEventListener('click', function () { choose(1); });
  // The claude.ai viewer's downloads capability, when the page runs there (null elsewhere: the plain link is used).
  var saver = null;
  if (window.claude && typeof window.claude.use === 'function')
    window.claude.use('downloads').then(function (d) { saver = d; }, function () {});
  $('export').addEventListener('click', exportJson);
  $('stop').addEventListener('click', stop);
  $('again').addEventListener('click', function () {
    stop(); $('seed').value = newSeed(); $('results').hidden = true; $('intro').hidden = false; $('start').focus();
  });
  document.addEventListener('keydown', function (e) {
    if (e.ctrlKey || e.metaKey || e.altKey || $('trial').hidden) return;
    if (e.target && e.target.tagName === 'INPUT') return;
    var k = e.key.toLowerCase();
    if (k === 'a') play(0); else if (k === 'b') play(1); else if (k === ' ' && e.target.tagName !== 'BUTTON') { e.preventDefault(); stop(); }
    else if (k === '1') choose(0); else if (k === '2') choose(1);
  });
})(typeof globalThis !== 'undefined' ? globalThis : this);
