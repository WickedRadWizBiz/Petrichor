#!/usr/bin/env node
// Renders a note, or a passage, through the WebAssembly engine to a 24-bit stereo WAV, with the same bare settings and
// arguments as PetrichorRender --note / --events (Tools/RenderDemo.cpp): factory defaults with wind, rain, crack, air
// absorption and rumble off, resonance 0, master 0 dB. For listening tests (B15) and the native null (check_wasm.py).
//   python3 Tools/web/build_web.py --wasm-out out/petrichor.wasm
//   node Tools/web/render_note.mjs out/petrichor.wasm --note <key> <velocity> <seconds> <out.wav> [character] [resonance] [width] [settled] [masterDb]
//   node Tools/web/render_note.mjs out/petrichor.wasm --events <events.txt> <seconds> <out.wav> [character]
// (add `--rate <Hz>` or `--block <samples>` anywhere; the default is 48000, the native renderer's). Events: one per line `time_s key velocity
// duration_s` (# comments allowed) and `pedal time_s 1|0`.
import { readFileSync, writeFileSync } from "node:fs";
import { loadEngine, setParams } from "./engine_node.mjs";

const args = process.argv.slice(2);
let rate = 48000;
const r = args.indexOf("--rate");
if (r >= 0) { rate = Number(args[r + 1]); args.splice(r, 2); }
let chunkMax = 64;                   // render block size (the native renderer's 64; --block N changes it, <= 128)
const b = args.indexOf("--block");
if (b >= 0) { chunkMax = Math.min(128, Math.max(1, Number(args[b + 1]))); args.splice(b, 2); }
const usage = () => { console.error(readFileSync(new URL(import.meta.url), "utf8").split("\n").slice(1, 10).join("\n").replace(/^\/\/ ?/gm, "")); process.exit(2); };
const [wasm, mode] = args;
if (!wasm || (mode !== "--note" && mode !== "--events")) usage();

const preroll = 0.010;               // s of silence before a bare note's note-on (--note)
const withWeather = args.includes("--weather");   // keep the default weather (wind, rain, ...) instead of the bare settings
if (withWeather) args.splice(args.indexOf("--weather"), 1);
const bare = withWeather ? {} : { wind_speed: 0, wind_air: 0, rain_level: 0, rumble_mix: 0, crack_level: 0, air_absorption: 0, master: 0 };

function writeWav24(path, left, right) {
  const frames = Math.min(left.length, right.length), dataBytes = frames * 6;
  const buf = Buffer.alloc(44 + dataBytes);
  buf.write("RIFF", 0); buf.writeUInt32LE(36 + dataBytes, 4); buf.write("WAVE", 8);
  buf.write("fmt ", 12); buf.writeUInt32LE(16, 16); buf.writeUInt16LE(1, 20); buf.writeUInt16LE(2, 22);
  buf.writeUInt32LE(rate, 24); buf.writeUInt32LE(rate * 6, 28); buf.writeUInt16LE(6, 32); buf.writeUInt16LE(24, 34);
  buf.write("data", 36); buf.writeUInt32LE(dataBytes, 40);
  let p = 44;
  for (let i = 0; i < frames; i++)
    for (const s of [left[i], right[i]]) {
      const v = Math.round(Math.max(-1, Math.min(1, s)) * 8388607);
      buf[p++] = v & 255; buf[p++] = (v >> 8) & 255; buf[p++] = (v >> 16) & 255;
    }
  writeFileSync(path, buf);
}

if (mode === "--note") {
  if (args.length < 6) usage();
  const [key, velocity, seconds] = [Number(args[2]), Number(args[3]), Number(args[4])];
  const out = args[5];
  const character = Number(args[6] ?? 0), resonance = Number(args[7] ?? 0);
  const width = args[8] !== undefined ? Number(args[8]) : 0.7;      // the factory stereo width
  const settled = Number(args[9] ?? 0) !== 0, masterDb = Number(args[10] ?? 0);
  const { engine, exports } = loadEngine(wasm, rate);
  setParams(engine, { ...bare, piano_character: character, resonance, stereo_width: width, master: masterDb });
  if (settled) exports.pw_reprepare(rate);
  const n = Math.floor(seconds * rate);
  const left = new Float32Array(n), right = new Float32Array(n);
  const onAt = Math.min(n, Math.round(preroll * rate));   // the engine is not run during the lead-in
  engine.handle({ type: "noteOn", key, velocity });
  for (let pos = onAt; pos < n; pos += chunkMax) {
    const c = Math.min(chunkMax, n - pos);
    engine.render(left.subarray(pos, pos + c), right.subarray(pos, pos + c));
  }
  writeWav24(out, left, right);
} else {
  if (args.length < 5) usage();
  const [file, seconds, out] = [args[2], Number(args[3]), args[4]];
  const character = Number(args[5] ?? 0);
  const evs = [];   // order: 0 off, 1 on, 2 pedal
  for (const line of readFileSync(file, "utf8").split("\n")) {
    let m = line.match(/^\s*pedal\s+(\S+)\s+(-?\d+)/);
    if (m) { evs.push({ sample: Math.round(Number(m[1]) * rate), order: 2, key: Number(m[2]) !== 0 ? 1 : 0, velocity: 0 }); continue; }
    if (line.startsWith("#")) continue;
    m = line.trim().split(/\s+/);
    if (m.length < 4 || m.slice(0, 4).some((x) => x === "" || Number.isNaN(Number(x)))) continue;
    const [t, key, vel, dur] = m.slice(0, 4).map(Number);
    evs.push({ sample: Math.round(t * rate), order: 1, key, velocity: vel });
    evs.push({ sample: Math.round((t + dur) * rate), order: 0, key, velocity: 0 });
  }
  evs.sort((a, b) => a.sample - b.sample || a.order - b.order);   // stable: note-offs before note-ons on one sample
  const { engine } = loadEngine(wasm, rate);
  setParams(engine, { ...bare, piano_character: character, resonance: 0 });
  const n = Math.floor(seconds * rate);
  const left = new Float32Array(n), right = new Float32Array(n);
  let pos = 0, next = 0;
  while (pos < n) {
    while (next < evs.length && evs[next].sample <= pos) {
      const e = evs[next++];
      if (e.order === 2) engine.handle({ type: "sustain", down: e.key !== 0 });
      else if (e.order === 1) engine.handle({ type: "noteOn", key: e.key, velocity: e.velocity });
      else engine.handle({ type: "noteOff", key: e.key });
    }
    let chunk = Math.min(chunkMax, n - pos);
    if (next < evs.length) chunk = Math.min(chunk, Math.max(1, evs[next].sample - pos));
    engine.render(left.subarray(pos, pos + chunk), right.subarray(pos, pos + chunk));
    pos += chunk;
  }
  writeWav24(out, left, right);
}
