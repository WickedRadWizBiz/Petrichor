// Loads the engine's .wasm in node through the worklet's own wrapper (worklet.js: petrichorImports /
// petrichorEngine, the same exports and WASI stand-ins the AudioWorklet uses). No npm dependencies.
import { readFileSync } from "node:fs";
import { dirname, join } from "node:path";
import { fileURLToPath } from "node:url";

const here = dirname(fileURLToPath(import.meta.url));
const worklet = readFileSync(join(here, "worklet.js"), "utf8");
const { petrichorImports, petrichorEngine } = new Function(worklet + "\nreturn { petrichorImports, petrichorEngine };")();

/** Instantiates the engine at `rate` Hz. Returns the worklet's wrapper plus the raw exports. */
export function loadEngine(wasmPath, rate) {
  const module = new WebAssembly.Module(readFileSync(wasmPath));
  let instance = null;
  const imports = petrichorImports(module, () => instance.exports.memory);
  instance = new WebAssembly.Instance(module, imports);
  const engine = petrichorEngine(instance, rate);
  return { engine, exports: instance.exports };
}

/** Parameter settings by id, applied through the wrapper's own "param" message. */
export function setParams(engine, values) {
  for (const [id, value] of Object.entries(values)) engine.handle({ type: "param", id, value });
}
