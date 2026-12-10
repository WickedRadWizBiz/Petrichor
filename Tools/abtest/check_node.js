#!/usr/bin/env node
/* Node helper for check_abtest.py (node 22, Playwright preinstalled; no `playwright install`).
 *
 *   node Tools/abtest/check_node.js sim <page.html> [sessions=10000]
 *       runs the page's own script (extracted from the built HTML, no DOM) for N simulated sessions and prints
 *       JSON: how often the recording is played first, per category and overall, plus trial-multiset checks.
 *   node Tools/abtest/check_node.js browser <page.html> [--shots DIR]
 *       opens the page in headless Chromium (file:// when the clips are inline, a local http server otherwise),
 *       decodes every stimulus with decodeAudioData, then clicks through a whole session, exports the JSON and
 *       lists every network request. Prints JSON. With --shots it saves phone and desktop screenshots.
 */
'use strict';
const fs = require('fs');
const path = require('path');
const vm = require('vm');
const http = require('http');

function load(htmlPath) {
  const html = fs.readFileSync(htmlPath, 'utf8');
  const manifest = JSON.parse(/<script type="application\/json" id="manifest">([\s\S]*?)<\/script>/.exec(html)[1]);
  const scripts = [...html.matchAll(/<script>\n([\s\S]*?)\n<\/script>/g)];
  return { html, manifest, code: scripts[scripts.length - 1][1] };
}

function sim(htmlPath, sessions) {
  const { manifest, code } = load(htmlPath);
  const ctx = vm.createContext({ atob: (s) => Buffer.from(s, 'base64').toString('latin1') });
  vm.runInContext(code, ctx);
  const A = ctx.__abtest;
  const key = A.decodeKey(manifest, ctx.atob);
  const expectMulti = JSON.stringify(manifest.trials.slice().sort((a, b) => a - b));
  const n = [0, 0, 0], first = [0, 0, 0];
  let badMulti = 0, trialsPer = 0;
  const perPair = manifest.pairs.map(() => ({ n: 0, first: 0 }));
  for (let s = 0; s < sessions; s++) {
    const sess = A.makeSession('sim-' + s, manifest);
    trialsPer = sess.length;
    if (JSON.stringify(sess.map((t) => t.pair).sort((a, b) => a - b)) !== expectMulti) badMulti++;
    for (const t of sess) {
      const info = key.pairs[t.pair];
      if (info.c === 2) continue;
      n[info.c]++;
      perPair[t.pair].n++;
      if (t.first === info.r) { first[info.c]++; perPair[t.pair].first++; }
    }
  }
  const rate = (a, b) => (b ? a / b : null);
  const pp = perPair.filter((p) => p.n).map((p) => p.first / p.n);
  console.log(JSON.stringify({
    sessions, trialsPerSession: trialsPer, badTrialMultiset: badMulti,
    recFirstRate: rate(first[0] + first[1], n[0] + n[1]), realRate: rate(first[0], n[0]), controlRate: rate(first[1], n[1]),
    perPairMin: Math.min(...pp), perPairMax: Math.max(...pp), samples: n[0] + n[1],
    stats: { p5of10: A.binomUpper(5, 10), p9of10: A.binomUpper(9, 10), p31of48: A.binomUpper(31, 48) }
  }));
}

async function browser(htmlPath, shots) {
  const { chromium } = require('playwright');
  const { manifest } = load(htmlPath);
  const dir = path.dirname(htmlPath), inline = manifest.stimuli.every((s) => !s.src);
  let server = null, url;
  if (inline) url = 'file://' + path.resolve(htmlPath);
  else {
    server = http.createServer((req, res) => {
      const f = path.join(dir, decodeURIComponent(req.url.split('?')[0]));
      if (!f.startsWith(path.resolve(dir)) || !fs.existsSync(f) || fs.statSync(f).isDirectory()) { res.writeHead(404); res.end(); return; }
      res.writeHead(200, { 'content-type': f.endsWith('.html') ? 'text/html' : 'audio/flac' });
      fs.createReadStream(f).pipe(res);
    });
    await new Promise((r) => server.listen(0, '127.0.0.1', r));
    url = `http://127.0.0.1:${server.address().port}/${path.basename(htmlPath)}`;
  }
  const b = await chromium.launch();
  const out = { mode: inline ? 'file-inline' : 'http', requests: [], consoleErrors: [] };
  try {
    const page = await b.newPage({ viewport: { width: 1000, height: 800 }, deviceScaleFactor: 1, acceptDownloads: true });
    page.on('request', (r) => out.requests.push(r.url().slice(0, 80)));
    page.on('console', (m) => { if (m.type() === 'error') out.consoleErrors.push(m.text()); });
    page.on('pageerror', (e) => out.consoleErrors.push(String(e)));
    await page.goto(url + '?seed=smoke');
    // 1) decode every stimulus with decodeAudioData
    out.decode = await page.evaluate(async () => {
      const m = JSON.parse(document.getElementById('manifest').textContent);
      const ctx = new (window.AudioContext || window.webkitAudioContext)({ sampleRate: m.fs });
      const res = [];
      for (const s of m.stimuli) {
        let ab;
        const inl = document.getElementById('a-' + s.id);
        if (inl) { const bin = atob(inl.textContent.trim()); const u = new Uint8Array(bin.length); for (let i = 0; i < bin.length; i++) u[i] = bin.charCodeAt(i); ab = u.buffer; }
        else ab = await (await fetch(s.src)).arrayBuffer();
        try { const buf = await ctx.decodeAudioData(ab); res.push({ id: s.id, ok: true, length: buf.length, channels: buf.numberOfChannels, rate: buf.sampleRate, expect: s.n }); }
        catch (e) { res.push({ id: s.id, ok: false, err: String(e) }); }
      }
      return res;
    });
    // 2) click through a whole session
    if (shots) {
      fs.mkdirSync(shots, { recursive: true });
      await page.setViewportSize({ width: 390, height: 844 });
      await page.screenshot({ path: path.join(shots, 'phone-intro.png'), fullPage: true });
      await page.setViewportSize({ width: 1280, height: 800 });
      await page.screenshot({ path: path.join(shots, 'desktop-intro.png'), fullPage: true });
    }
    await page.click('#start');
    const total = manifest.trials.length;
    for (let i = 0; i < total; i++) {
      await page.waitForFunction(() => document.getElementById('playA'));
      await page.keyboard.press('a');
      await page.waitForFunction((n) => /played 1/.test(document.querySelector('#playA .tick').textContent), null, { timeout: 15000 });
      await page.keyboard.press('b');
      await page.waitForFunction(() => !document.getElementById('chooseA').disabled, null, { timeout: 15000 });
      if (shots && i === 2) {
        await page.setViewportSize({ width: 390, height: 844 });
        await page.screenshot({ path: path.join(shots, 'phone-trial.png') });
        await page.setViewportSize({ width: 1280, height: 800 });
        await page.screenshot({ path: path.join(shots, 'desktop-trial.png') });
      }
      await page.keyboard.press(i % 2 ? '1' : '2');
    }
    await page.waitForSelector('#results:not([hidden])');
    out.session = await page.evaluate(() => ({ n: window.__result.results.length, summary: window.__result.summary,
      verdict: document.getElementById('verdict').textContent }));
    if (shots) {
      await page.setViewportSize({ width: 390, height: 844 });
      await page.screenshot({ path: path.join(shots, 'phone-results.png'), fullPage: true });
      await page.setViewportSize({ width: 1280, height: 800 });
      await page.screenshot({ path: path.join(shots, 'desktop-results.png'), fullPage: true });
    }
    const [dl] = await Promise.all([page.waitForEvent('download'), page.click('#export')]);
    const f = await dl.path();
    const j = JSON.parse(fs.readFileSync(f, 'utf8'));
    out.export = { name: dl.suggestedFilename(), trials: j.trials.length, keys: Object.keys(j.trials[0]), seed: j.seed, summaryKeys: Object.keys(j.summary) };
  } finally {
    await b.close();
    if (server) server.close();
  }
  console.log(JSON.stringify(out));
}

const [cmd, file, extra] = process.argv.slice(2);
if (cmd === 'sim') sim(file, parseInt(extra || '10000', 10));
else if (cmd === 'browser') {
  const si = process.argv.indexOf('--shots');
  browser(file, si > 0 ? process.argv[si + 1] : null).catch((e) => { console.error(e); process.exit(1); });
} else { console.error('usage: check_node.js sim|browser <page.html> [...]'); process.exit(2); }
