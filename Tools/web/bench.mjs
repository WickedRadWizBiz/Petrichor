#!/usr/bin/env node
// Real-time factor of the engine in WebAssembly, in node (V8, the same engine as Chrome's worklet).
//   python3 Tools/web/build_web.py --wasm-out out/petrichor.wasm
//   node Tools/web/bench.mjs out/petrichor.wasm [rate=44100] [seconds=10]
// 16 sustained voices (pedal down, Sustain 3, a note per 1536 samples across the keyboard, then ringing) with the default weather,
// rendered in 128-sample blocks (the AudioWorklet quantum); then 64 voices for information. Gate: 16 voices >= 2x.
import { loadEngine, setParams } from "./engine_node.mjs";

const wasm = process.argv[2];
if (!wasm) { console.error("usage: node bench.mjs <petrichor.wasm> [rate] [seconds]"); process.exit(2); }
const rate = Number(process.argv[3] || 44100);
const seconds = Number(process.argv[4] || 10);
const gate = 2.0;

function run(voices) {
  const { engine } = loadEngine(wasm, rate);
  setParams(engine, { sustain: 3.0 });
  engine.handle({ type: "sustain", down: true });
  const left = new Float32Array(128), right = new Float32Array(128);
  const blocks = Math.floor(seconds * rate / 128);
  const strikeEvery = Math.round(1536 / 128);
  let struck = 0, peak = 0;
  const t0 = process.hrtime.bigint();
  for (let b = 0; b < blocks; b++) {
    if (b % strikeEvery === 0 && struck < voices) {
      // spread over the keyboard: 16 voices are keys 21, 27, ..., 108 (a bass note costs more modes than a treble one)
      engine.handle({ type: "noteOn", key: 21 + Math.round(struck * 87 / (voices - 1)), velocity: 100 });
      struck++;
    }
    engine.render(left, right);
    for (let i = 0; i < 128; i++) peak = Math.max(peak, Math.abs(left[i]), Math.abs(right[i]));
  }
  const secs = Number(process.hrtime.bigint() - t0) / 1e9;
  return { secs, factor: seconds / secs, peak };
}

run(2); // warm-up: tier-up of the compiled code
let ok = true;
for (const voices of [16, 64]) {
  const best = [run(voices), run(voices), run(voices)].reduce((a, b) => (a.secs < b.secs ? a : b));
  const note = voices === 16 ? `  (gate >= ${gate}x: ${best.factor >= gate ? "pass" : "FAIL"})` : "  (information)";
  console.log(`${String(voices).padStart(2)} voices, default weather, ${seconds} s at ${rate} Hz, 128-sample blocks: ` +
    `${best.secs.toFixed(2)} s, ${best.factor.toFixed(2)}x real time, peak ${best.peak.toFixed(3)}${note}`);
  if (voices === 16 && best.factor < gate) ok = false;
}
process.exit(ok ? 0 : 1);
