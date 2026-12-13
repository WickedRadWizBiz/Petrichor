# S1: the storm follows the playing (`storm_follow`)

> **Builder's note (deviations, 2026-12-13).**
> 1. §3.1 item 9 (K1, dense playing): the 10/s run cycles over keys 48–72 **without C4**, then plays a fresh held C4.
>    As planned, the run re-strikes C4 at 3.7 s and the held C4 at 4.0 s lands on that voice while its damper still
>    sounds; that case misses K1 already at follow 0 (D 3.66 dB, M 1.90 dB; the fused wind pitch alone −2.1 dB and the
>    fused rain alone −2.9 dB, sustained after 5.7 s), a pre-existing property of the fused storm on a re-struck damped
>    voice, not of S1. Without C4 in the run: D 0.17 / 0.30 dB, M 0.32 / 0.55 dB (follow 0 / on), limits unchanged.
> 2. R2 applied to the parameter-jump tests (host `runParamJumps`, plug-in `runHostAutomation`): every context sets
>    `storm_follow` 0 except for its own jump (0 ↔ 1), so the 27 earlier parameters jump in exactly their old scenario.
>    At the default 0.5 the host test failed 6 jumps (turbulence, gust_length ×2, rain_coupling ×2, rain_blend): the
>    weather's own level beside the chord is measured on the weather-alone renders, where no note raises the storm,
>    while the chord had raised it (wind 8 → ~9.6 m/s, rain 8 → ~22 mm/h): a mismatch of the allowance, not a click.
>    No `chance` entry was added. Likewise the CC120 "weather keeps sounding" check (compared with the weather alone)
>    runs at follow 0, plus a new check at the default that CC120 keeps the raised weather.
> 3. Demo 08's arc ends at A ≈ 0.1 at 22 s (the soft chord at 16 s adds to it), not 0.05; its comment says so.
> 4. `updateActivity()` returns at once when the deposit, the rate and A are all 0 (the same result, no `exp` at rest).

User decision 2026-12-13: "the rain and wind are also supposed to pick up in intensity if you play either harder or
faster". Director's decisions 1–7 (task brief) bind this plan; where one needs a call it is in §6 (needs_director).
Planner: Opus 5.5. Builder: one Opus-class builder, tasks in order. Line numbers are from commit 1bdf5d4.

## 0. Summary

- New parameter `storm_follow` ("Storm Follow", 0–1, default 0.5, linear, centre 0), **appended last** in
  `Parameters.h` (after `master`) so every existing parameter keeps its index (host automation by index, the web
  build's `pw_set_param(index)`, the v0/v1 fixtures' index-based test values).
- A playing-activity measure $A \in [0, 1]$ from note-ons only (velocity and rate; open-loop, never audio).
- Effective mean wind and rain rate, multiplied (a knob at 0 stays 0), capped at the parameter maxima:
  $\bar U_\mathrm{eff} = \min(\bar U(1 + \varphi_s g_W A),\ \max(\bar U, 30\ \mathrm{m/s}))$, $g_W = 1$;
  $R_\mathrm{eff} = \min(R(1 + \varphi_s g_R A),\ \max(R, 150\ \mathrm{mm/h}))$, $g_R = 9$; $\varphi_s$ = `storm_follow`.
- They enter the engine at the only two places the wind speed and rain rate are read
  (`PetrichorEngine.cpp:571` `wind.setParameters (params.windSpeedMs, ...)` and `:593` `rs.baseRateMMh =
  params.rainRateMMh`), so every downstream consumer follows: wind roar, Aeolian wires, gust tempo (von Kármán corner
  ∝ Ū), fused pitch depth and timbre, rain grain rate, bed, drop sizes, impact speed and the fused kicks.
- State v2 (v0 and v1 load `storm_follow` = 0), fixture `Tests/fixtures/state_v2.bin`. No new telemetry field.

## 1. The activity law

### 1.1 Definition (all per control tick, dt = 32 / fs s)

| Symbol | Meaning | Value / unit |
|---|---|---|
| $w(V)$ | weight of one note-on, $(V/127)^2$ (∝ the hammer's kinetic energy at a fixed speed law; a soft note counts little) | dimensionless, 0–1 |
| $\rho$ | velocity-weighted note rate: a leaky counter, $\rho \leftarrow \rho\,e^{-dt/\tau_\rho} + P$, $P = \sum w(V_k)/\tau_\rho$ over the note-ons since the last tick | weighted notes/s; $\tau_\rho$ = **1.0 s** |
| $a^*$ | target activity, $1 - e^{-\rho/\rho_0}$ (saturates at 1) | $\rho_0$ = **2.3 notes/s** (4 notes/s at V80 → $\rho$ = 1.59 → 0.50) |
| $A$ | activity, one-pole toward $a^*$: rise $\tau_\uparrow$ **0.5 s**, fall $\tau_\downarrow$ **3.0 s** (weather, not a wobble) | 0–1 |
| $g_W$, $g_R$ | storm gains | **1.0** (wind), **9.0** (rain) |
| caps | the parameters' own maxima | 30 m/s, 150 mm/h |

Steady state under $n$ notes/s at velocity $V$: $\rho = n\,w(V)$, $A \to 1 - e^{-n w/\rho_0}$ (plus a ±0.01 ripple at the
note rate). Snap $\rho$ and $A$ to exactly 0 once below 1e-7 (no denormal tail; telemetry reads 0 again).

Why these numbers: $\tau_\rho$ = 1 s is the shortest counter whose per-note ripple the 0.5 s rise smooths below ±0.02
at 2–4 notes/s; 0.5 s rise gives the "1–2 s build" (63 % of the 4/s plateau at 1.4 s, 0.92 of fortissimo at 2 s);
3 s fall plus the counter's 1 s gives a calm-down of several seconds (fortissimo → 0.5 four seconds after the last note,
→ 0.05 after eleven). $w = v^2$ makes one V40 note move A by 0.02 and one V110 by 0.15. Wind gain 1 doubles the wind at
full follow and full activity: the default 8 m/s reaches exactly 16 m/s, where the fused pitch depth's
$\min(\bar U/8, 2)$ saturates, and the roar ($\propto U^2$, `WindAir.h:38`) rises 12 dB; at default follow and moderate
playing +3.9 dB, clearly audible, not overbearing. Rain needs the larger gain because its sound grows slowly with R
(bed $\propto\sqrt{\lambda_g}\sqrt{\bar v}$; scratch `rain.py`): 8 → 26 mm/h (default follow, 4 notes/s V80) gives
+1.7 dB bed, 1.45× drops, mean drop 0.57 → 0.69 mm; 8 → 80 mm/h (full, fortissimo) +3.6 dB, 2.1× drops, 0.88 mm,
"violent rain" by the usual > 50 mm/h class: a real storm. Both gains are the builder's to confirm by ear on demo 08
(§2 T9) within ±50 %; any change is re-simulated with `law.py` and the README/AGENTS numbers updated.

### 1.2 Worked examples (scratch simulation `/tmp/claude-0/s/240610958331/scratchpad/s1/law.py`, float64, 48 kHz ticks)

Base wind 8 m/s, rain 8 mm/h. Columns: A; at follow 0.5: Ū_eff, R_eff; at follow 1: Ū_eff, R_eff.

| Case | t | A | Ū / R @ 0.5 | Ū / R @ 1 |
|---|---|---|---|---|
| single V40 at 0 | peak 0.70 s | 0.021 | 8.08 / 8.8 | 8.17 / 9.5 |
| | 8 s | 0.003 | 8.01 / 8.1 | 8.02 / 8.2 |
| 4 notes/s V80 for 6 s, then silence | 1 s | 0.256 | 9.03 / 17.2 | 10.05 / 26.5 |
| | 2 s | 0.406 | 9.62 / 22.6 | 11.25 / 37.2 |
| | 6 s (plateau 0.515 if it goes on) | 0.509 | 10.04 / 26.3 | 12.08 / 44.7 |
| | 10 s (4 s after) | 0.200 | 8.80 / 15.2 | 9.60 / 22.4 |
| | 15 s | 0.039 | 8.16 / 9.4 | 8.31 / 10.8 |
| 12 notes/s V110 for 4 s, then silence | 1 s | 0.705 | 10.82 / 33.4 | 13.64 / 58.8 |
| | 2 s | 0.923 | 11.69 / 41.2 | 15.38 / 74.4 |
| | 4 s | 0.976 | 11.91 / 43.1 | 15.81 / 78.3 |
| | 8 s (4 s after) | 0.512 | 10.05 / 26.4 | 12.10 / 44.9 |
| | 12 s | 0.143 | 8.57 / 13.2 | 9.15 / 18.3 |
| 4-note chord V90 at 0, held, then nothing | 1 s (peak 0.330 at 0.78 s) | 0.328 | 9.31 / 19.8 | 10.63 / 31.6 |
| | 5 s | 0.123 | 8.49 / 12.4 | 8.99 / 16.9 |
| | 10 s | 0.024 | 8.10 / 8.9 | 8.19 / 9.7 |

Others (`activity.py`): 2/s V60 → 0.19; 8/s V100 → 0.89; 16/s V127 → 0.999. A sounding (held) chord does not keep the
storm up: the law counts strikes, not sound (open-loop).

### 1.3 Where it lives (AGENTS directive 3) and timing (decision 4)

- **Law and constants:** `Source/DSP/Atmosphere.h`, new section "Storm follows the playing" after
  `velocityToDistance` (line ~179), with units in the comments:
  `kFollowRateSeconds = 1.0f` (s), `kFollowRateRef = 2.3f` (weighted notes/s), `kFollowRiseSeconds = 0.5f`,
  `kFollowFallSeconds = 3.0f` (s), `kFollowWindGain = 1.0f`, `kFollowRainGain = 9.0f`, `kFollowMaxWindMs = 30.0f`,
  `kFollowMaxRainMMh = 150.0f`; functions `playingWeight (float velocity01)` = v², `playingActivityTarget (float
  rate)` = 1 − exp(−rate / ref), `stormFollowWind (float meanMs, float follow, float activity)` and
  `stormFollowRain (float rateMMh, float follow, float activity)`. The two follow functions return their input
  unchanged unless `follow * gain * activity > 0.0f` (write it as `if (! (raise > 0.0f)) return x;` – no `==` on
  floats: the plug-in build compiles DSP headers with `-Wfloat-equal`, check_h2 item 0, task_state 2026-12-12 lesson),
  else `std::min (x * (1 + raise), std::max (x, cap))`. That makes follow 0 (and A 0) exact identity.
- **State:** private members of `PetrichorEngine` (`PetrichorEngine.h` near `followEnergy`, line ~239):
  `float activityPending = 0.0f, noteRate = 0.0f, activity = 0.0f;` plus a public test getter
  `float getPlayingActivity() const noexcept { return activity; }` beside `getSetupPeak()` (line 99).
- **Deposit:** `PetrichorEngine::noteOn()` (`PetrichorEngine.cpp:362`), right after the `midiVelocity <= 0` early
  return (a V0 note-on is a note-off and deposits nothing), before the fade check:
  `activityPending += atmos::playingWeight (velocity01) / atmos::kFollowRateSeconds;` (compute `velocity01` first).
  A note-on lands between `process()` calls at its sample; the deposit is consumed by the next tick, which starts at
  the first multiple of 32 samples at or after it, whatever the host's blocks (the plug-in splits at MIDI timestamps),
  so the result is block-size invariant and deterministic. UI keyboard notes arrive in `processBlock` as channel-1
  note-ons through `engine.noteOn` (`PluginProcessor.cpp:104`) and count with no extra code (decision 7). Stand-ins,
  pending steals and re-strikes change nothing: the deposit is made per note-on event, never per strike.
- **Update:** `PetrichorEngine::controlTick()` (`:568`), right after `advanceSmoothing (dt)` and before
  `wind.setParameters`: a private `updateActivity (float dt) noexcept` that applies §1.1 and zeroes
  `activityPending` (3 `std::exp` per tick; no allocation, `noexcept`).
- **Use:** `wind.setParameters (atmos::stormFollowWind (params.windSpeedMs, live.stormFollow, activity), ...)` and
  `rs.baseRateMMh = atmos::stormFollowRain (params.rainRateMMh, live.stormFollow, activity);`. The wind's own
  0.35 s mean glide (`StormWind.h:48`) and the rain's 0.25 s rate glide (`RainTexture.cpp:61`) smooth the rest.
- **Reset:** `prepare()` sets all three to 0 (beside `pianoFollow = PianoFollow{}`, `:56`). `reset()`,
  `allSoundOff()`, `allNotesOff()`, `fadeSoundOff()` (CC120) and `setSustainPedal()` leave them alone: the weather is
  not a note (the wind keeps its state across them too). CC123/120 do not calm the storm; only time does.
- **SmoothedParams: yes.** `storm_follow` acts continuously, so by AGENTS §2 it goes into `SmoothedParams`
  (`PetrichorEngine.h:182-185`, `smoothedFrom()` `:105`, `advanceSmoothing()` glide `:136`, snap 1e-6); the strike
  path never reads it. Its effect is already glided downstream (0.35 s / 0.25 s), so the 20 ms glide costs nothing,
  keeps the convention and the README glide list honest, and at a constant 0 it sits exactly on 0 (bit-identity).

### 1.4 Clamps and ranges the raised values meet

| Range / clamp | Where | What happens | Plan |
|---|---|---|---|
| wind 0–30 m/s (UI) | `Parameters.h:46` | Ū_eff ≤ max(Ū, 30): never beyond what a user can set | cap in `stormFollowWind`; test |
| fused pitch depth $\min(\bar U/8, 2)$ | `PianoVoice.cpp:1919` | saturates at 16 m/s, as for a user setting; ±3 % total bend kept by `applyPitchRatio` | nothing; K1 test at max |
| timbre strength clamp 1.5, tilt ±0.6 | `PianoVoice.cpp:1981-1986` | unchanged clamps; level-held by the existing mid/side gains | K1 test (follow 1, dense) |
| Strouhal LFO 0.02–16 Hz, wires 0.4 fs | `PianoVoice.cpp:1911`, `WindAir.h:45` | already clamped for U up to 30 m/s (+gusts) | nothing |
| roar `min(u/20, 1.6)` | `WindAir.h:38` | already reached by user settings | nothing |
| rain–wind coupling `min(Ū/8, 1)` | `RainTexture.cpp:58` | saturated from 8 m/s; raised wind only adds impact speed | nothing |
| rain 0–150 mm/h (UI) | `Parameters.h:55` | R_eff ≤ max(R, 150) | cap in `stormFollowRain`; test |
| Marshall-Palmer λ, flux | `Atmosphere.h:28,66` | defined for any R > 0; at 150 mm/h λ 1.43 /mm, 276 drops/s | nothing |
| `kMaxEvents` 64 per tick | `RainTexture.h:60` | ≤ 0.2 drops per tick at 150 mm/h (48 kHz) | nothing |
| `kMaxGrains` 512 | `RainTexture.h:59` | ~276 drops/s × ≤ 0.1 s life ≈ 30 live | nothing |
| fused kick ≤ 20 cents, density ≤ 2, detune clamp ±2 % | `RainTexture.cpp:110`, `PianoVoice` | more, smaller kicks: RMS detune ∝ √min(density, 2) rises ≤ 1.37× (default 1.06 → 1.97 at 80 mm/h, 16 m/s); kick rate ×2.1 | measured in test; see N3 |
| K1 level-neutral (1 dB default, 2 dB max) | AGENTS §2 | fused effects stay pole rotations / level-held reweights | new K1 test with follow 1 + dense playing |
| master knee, stability peak ≤ 1.0 | `testStabilityAndSilence` (`EngineTests.cpp:1942`) | caps keep every value inside the extremes already tested (wind 30, rain 150) | add `p.stormFollow = 1` to its extremes |

## 2. Tasks (in order)

**T1. Atmosphere.h law.** Add the §1.3 constants and four functions (`noexcept`, `inline`, doc comment with the formula
and units). No other engine file includes anything new.

**T2. Engine state and wiring** (`Source/DSP/PetrichorEngine.h/.cpp`).
1. `EngineParams` (`PetrichorEngine.h:16-54`): `float stormFollow = 0.5f; // 0..1, how much the wind and rain follow the
   playing (note-on velocity and rate)` in a new "// Storm" block after Rain.
2. `SmoothedParams` (`:182-185`) `stormFollow = 0.5f`; `smoothedFrom()` (`.cpp:105`); `advanceSmoothing()` glide
   (`.cpp:136`, snap 1e-6).
3. Members + getter + `updateActivity()` (§1.3). `prepare()` zeroes them.
4. `noteOn()` deposit; `controlTick()` update and the two call sites (`:571`, `:593`).
5. Nothing else reads `windSpeedMs` / `rainRateMMh` (grep-verified: only `:571`, `:593`). Telemetry `windSpeed`
   (`ws.speed`) and `rainRate` (`rain.getRainRate()`) then show the raised values (decision 6) with no change.

**T3. Parameter table** (`Source/Plugin/Parameters.h`). `std::array<Spec, 28>` (both at `:25` and `:27`); append after
`master` under a comment `// Storm (appended in state v2, so the earlier parameters keep their index)`:
`{ "storm_follow", "Storm Follow", "", 0.0f, 1.0f, 0.5f, 0.0f, &EngineParams::stormFollow },`.
Add, below `all()` (inside the namespace, outside `#if !PETRICHOR_SPECS_ONLY`):
`struct LegacyValue { const char* id; int sinceVersion; float before; };` and
`inline constexpr LegacyValue kLegacyValues[] = { { "storm_follow", 2, 0.0f } };` — the value a state older than
`sinceVersion` loads (one string per row, so `check_docs.py`'s Spec regex does not match it).

**T4. Saved state v2** (`Source/Plugin/PluginProcessor.h:167-169`, `PluginProcessor.cpp:262-295`).
- `kStateVersion = 2`; comment: "2: adds `storm_follow`; states before 2 load it as 0 (the storm did not follow the
  playing then)".
- In `setStateInformation`, after the defaults loop: `const int version = juce::jmax (0, xml->getIntAttribute
  ("stateVersion", 0));` (missing, "abc", "", "0", "-3" → 0 as today); for each `kLegacyValues` row with
  `version < sinceVersion`, set that id's starting value to `before`. The PARAM loop then runs as now (an explicit
  valid value in the state still wins; a missing / NaN one keeps the version's value). Update the comment block.
- `getStateInformation` unchanged (writes `stateVersion` 2 and 28 PARAMs).

**T5. Engine tests** (`Tests/EngineTests.cpp`): new `testStormFollow()` registered after `testRainOverlayAndFuse`
in `main()` (`:2830`); §3.1. Add `p.stormFollow = 1.0f;` to `testStabilityAndSilence`'s extremes (`:1960`).

**T6. Host tests** (`Tests/HostTests.cpp`, `HostTests.h`): new `runStormFollow()` called from `testHostBlockSizes()`
(`:1620`, so `PetrichorTests host` runs it) and a follow case in `runPrepareReset()` (`:1356`); §3.2.
`testHostParamJumps` picks `storm_follow` up from `params::all()` with no edit.

**T7. Plug-in tests and fixture** (`Tests/PluginTests.cpp`, `Tests/fixtures/state_v2.bin`); §3.3. Write the fixture once:
`PETRICHOR_WRITE_STATE_V2=$PWD/Tests/fixtures/state_v2.bin xvfb-run -a build/.../PetrichorPluginTests state`, then
re-run without the variable; commit the `.bin`.

**T8. `Tools/host/check_h2.sh`** lines 72 and 75: "v0, v1 and v2 fixtures", "28-parameter", "28 parameters".

**T9. Renderer** (`Tools/RenderDemo.cpp`).
- `renderScore()` (`:83`): read `PETRICHOR_STORM_FOLLOW` (a float; unset = no override) once and apply it to `base`
  and to each automated `p` (`:102`), so `PETRICHOR_STORM_FOLLOW=0 PetrichorRender dir` renders today's demos.
  Document it in the header comment (`:22-26`) and the README renderer section.
- Demos 01–07 keep their intent and render the factory default (0.5): no edit. (Their sound changes where the weather
  is on: 02, 03, 04 rise a little with their playing — that is the product; 05–07 have the weather off, 01 has wind
  4 m/s and default rain, a small rise.)
- New demo `08_storm_follows_playing.wav`, `stormFollowsPlaying()` appended in `main()`: wind 8, rain 8, blends at
  defaults, follow 1; 0–6 s a calm phrase (2 notes/s, V50), 6–12 s accelerating to 12 notes/s at V110 (D minor runs
  and octaves), 12–22 s silence with one soft chord at 16 s; 22 s total. Its header comment states the expected arc
  (A ≈ 0.1 → 0.97 → 0.05).

**T10. Frontend** (`frontend/src`).
- `params.js`: append after `master` (same order as Parameters.h): `{ id: "storm_follow", name: "Storm Follow", short:
  "Storm", unit: "", min: 0, max: 1, def: 0.5, centre: 0, group: "rain", desc: "How much the storm follows your
  playing: harder and faster playing raises the wind (up to ×2) and the rain (up to ×10) over a second or two, and
  they calm over several seconds when you stop. Acts on Overlay and Fuse alike. 0: the storm ignores the playing." }`.
  No `mode` (both sides). UI place: the Rain panel's free sixth slot (wind has 6 knobs, rain 5 in 3 columns; group
  filtering keeps array order, so it lands last in Rain). Rain `long` text (`params.js:~99`): add "Storm Follow raises
  the wind and rain with your playing."
- `components/Header.jsx:110,116` readout titles: "... raised by gusts and by your playing (Storm Follow)".
- `storm/atmos.js`: JS mirror of the four law functions and constants (comment: "mirror of Atmosphere.h"); 
  `storm/mockBackend.js`: `noteOn` deposits, `tick()` updates the activity with its `dt` and feeds `stormFollowWind`
  into the `meanU` target (`:46`) and `stormFollowRain` into the rain target (`:64`), so the dev mock's readouts move.
- `npm run build` in `frontend/` must pass.

**T11. Docs.**
- README: new "### Storm follows the playing" after "### Wind" (before "### Thunder", line ~288) with §1.1's law, the
  caps, the worked 4/s and 12/s rows and "Code:" pointers; the "Overlay and Fuse" table (line ~22) one clause each for
  wind and rain; the glide list (`:537`: add `storm_follow`, "each of the 28 parameters"); "All 28 parameters" (`:581`);
  parameter table row after `master` (`:~612`): `| storm_follow | Storm Follow | 0 – 1 | 0.5 | | Wind and rain rise
  with the playing (note-on velocity and rate): mean wind × (1 + φA) ≤ 30 m/s, rain rate × (1 + 9φA) ≤ 150 mm/h; A
  builds over 1–2 s, calms over several. 0 = off. States saved before v2 load 0. |`; plug-in tests paragraph (`:750`:
  v2 fixture, 28 ×3); Saved state (`:752`: `stateVersion="2"`, 28 PARAMs, v0/v1 load `storm_follow` 0); telemetry
  rows `windSpeed` and `rainRate` (`:~770-790`): "including Storm Follow"; the renderer's `PETRICHOR_STORM_FOLLOW` and
  demo 08 where demos are listed.
- AGENTS.md: §1 Wind and Rain bullets: "both follow the playing (`storm_follow`)"; §2 Parameter smoothing list add
  "storm follow", "jumps all 28"; §3 formula table new row after "Rain–wind coupling":
  `| Storm follow | $\rho \leftarrow \rho e^{-dt/1\,\mathrm s} + \sum w/1\,\mathrm s$, $w=(V/127)^2$; $A \to 1-e^{-\rho/2.3}$ (rise 0.5 s, fall 3 s); $\bar U' = \min(\bar U(1+\varphi_s A), \max(\bar U, 30))$, $R' = \min(R(1+9\varphi_s A), \max(R, 150))$ | from note-ons only (open-loop); deposit in `noteOn`, update once per tick; 0 after `prepare()`, kept by CC120 / reset | `atmos::playingWeight/playingActivityTarget/stormFollowWind/stormFollowRain`, `PetrichorEngine::noteOn/updateActivity/controlTick` |`.
- `Tools/check_docs.py:13,124-125`: 27 → 28.
- Run `python3 Tools/check_docs.py` (ALL PASS).

**T12. Web.** No code change (`Tools/web/PetrichorWeb.cpp` includes `Parameters.h` with `PETRICHOR_SPECS_ONLY` and
sets every Spec default; `shell.js` posts params by id; appended index keeps `pw_set_param` indices). Rebuild with
`build_web.py` and run `check_wasm.py`.

## 3. Tests

### 3.1 `testStormFollow()` (EngineTests; 48 kHz, engine `render()` helper `:135`, notes at exact samples)

1. **Law against the simulation.** Settings: wind 8, turbulence 0, rain 8, coupling 0, follow 1 (any weather). Read
   `getPlayingActivity()` at the §1.2 times for the four cases. Pass: |A − table| ≤ 0.005 at every listed time
   (float32 vs float64 and tick quantisation; the notes in `law.py` land on tick boundaries, use the same samples).
2. **Velocity and rate.** 4/s for 4 s at V80 vs V110 (V110 higher by ≥ 0.15); V80 at 4/s vs 8/s (8/s higher by
   ≥ 0.2); single V40 peak < 0.03; V0 note-on deposits nothing (A stays exactly 0).
3. **Decay.** After the 12/s V110 run: A(stop + 4 s) < 0.6 A(stop); A(stop + 15 s) < 0.03; monotone non-increasing
   while silent.
4. **prepare / CC120.** Mid-run `prepare()` → A exactly 0 and the next tick's telemetry wind = a fresh engine's
   (bit-equal render of 1 s, notes off); `fadeSoundOff()` and `allSoundOff()` mid-run leave A bit-equal to a run
   without them over the next 2 s.
5. **Telemetry factors.** Turbulence 0 (gust factor exactly 1), coupling 0, rain level 0.35: 16/s V127 for 6 s; at
   6 s, `telemetry.windSpeed` within 1 % of `stormFollowWind (8, φ, A)` and `rainRate` within 1 % of
   `stormFollowRain (8, φ, A)` for φ = 0.5 and 1 (A from the getter; expect ≈ 12.0 / 44 and ≈ 16.0 / 80); at φ = 0
   the telemetry equals bit for bit a run with no notes.
6. **Caps.** Wind 25, rain 100, φ 1, same run: max windSpeed over the run ≤ 30.0 and ≥ 29.5 at 6 s; rainRate ≤ 150
   and ≥ 148.
7. **Weather off is untouched.** Wind 0, rain level 0 (air level default): an 8 s phrase of 40 notes at V30–V127 at
   φ 0 and φ 1, Piano I and II (character 0 and 1): left and right bit-identical (`==` on the vectors).
8. **Fuse follows.** Rain blend 1, wind blend 1, turbulence 0, coupling 0, level 0.35: after a 4 s 12/s V110 run
   (A ≈ 0.976), `telemetry.grainRate` (the fused drops landing on the strings, `landDrops()`) ≥ 1.8× the φ 0 run
   (expect 2.1×) and `telemetry.windSpeed` (which sets the fused pitch depth and the timbre strength) ≥ 1.8× (expect
   1.98×) at φ 1.
9. **K1 with dense playing** (AGENTS §2). Events: 10 notes/s V100 for 4 s over keys 48–72 (cycling), then a held
   C4 V80 for 4 s; reference = the same events with the weather off (wind 0, rain level 0). Variant D (defaults):
   blends 1, air 0, every other weather control at default, φ 0.5. Variant M (max): φ 1, wind 15 (→ capped 30),
   turbulence 1, timbre 1, pitch 0, rain 150 (stays 150), coupling 1, level 1, surface 1 (as the existing extremes
   test, `EngineTests.cpp:~1858`). Pass: `worstFrameDb (mono ref, mono variant)` ≤ 1.0 dB for D, ≤ 2.0 dB for M; also
   run D and M at φ 0 first and print them (the baseline must pass at φ 0; if it does not, the test design is wrong,
   not the feature — report, do not loosen).

### 3.2 Host tests (`PetrichorTests host`)

1. **`runStormFollow` (block-size invariance).** φ 1, wind 12, rain 30, blends 0.5, turbulence 0.5: 40 note-ons at
   samples `4000 + 1237 k` (off tick boundaries, some two in one tick), V40–V127, note-offs 0.3 s later, 4 s at
   44.1, 48, 96 kHz. Blocks {32} (reference) vs {1}, {7}, {31, 33, 64}, {512}, {4096}: pass = output bit-identical
   (and `getPlayingActivity()` equal at the end); the existing −90 dB null is the fallback limit only if the suite's
   other scenes use it.
2. **Prepare chain.** In `runPrepareReset`: the same event list with φ 1 rendered after a mid-run `prepare()` equals a
   fresh engine bit for bit.
3. **Parameter jumps.** Automatic: `storm_follow` 0 ↔ 1 in both contexts at blocks 512 and 1, all jump times. Context
   0's chord (7 notes V96 at 50 ms) gives A ≈ 0.4 at 1 s, so the jump is real (wind 8 → ~11 m/s over 0.35 s, rain
   8 → ~37 mm/h over 0.25 s). Pass: the existing click limits, no change to them (see N4).
4. Existing block-size scenes run with the default φ 0.5 and weather on, so they now cover the law too; they must
   stay bit-identical.

### 3.3 Plug-in tests (`PetrichorPluginTests state` / `automation`)

Expected-number changes only because there are now 28 parameters or state version 2 (listed by name):
- "27 parameters (%zu)" → 28 (`PluginTests.cpp:547`); "27 PARAM children" → 28 (`:565`); "stateVersion 1" → 2 and
  `kStateVersion == 2` (`:561`); "a v0 state is saved as v1" → v2 (`:586`); printf texts "all 27 ids" (`:582`,
  `:612`); automation printouts of the count.
Test adjustments that keep the old checks intact (not weaker):
- A helper `legacyIndex (id)` = the id's position among `all()` without `storm_follow` (it is last, so = its index
  for the 27 old ids). The v0 (`:581`), v1 (`:611`, `:619`) and v99 (`:641`) loops compare the 27 old ids exactly as
  now and then check `storm_follow`: v0 → 0, v1 → 0 (also when the processor held 0.7 before loading), v99 → 0.5 (a
  newer version without the id: its default). `fixtureNormalised (all().size() - 1)` for "master" (`:650`, `:670`)
  → `fixtureNormalised (legacyIndex ("master"))`.
- Garbage versions "abc", "-3", "0", "" (`:645`): also check `storm_follow` = 0 (treated as v0).
- NaN / inf / text / clamp (`:680-715`): build the base state from a fresh `Proc` (a v2 state with every PARAM) instead
  of the v0 fixture, so `findParam` finds `storm_follow` and all 28 are checked against their spec defaults and
  ranges; plus one v0-based case: `storm_follow` added with "nan" → loads 0.
New:
- v2 fixture: `fixtureV2Normalised (i) = fmod (0.613 + 0.191 i, 1)` for the 28 ids, written by
  `PETRICHOR_WRITE_STATE_V2`; the file is present, says `stateVersion` 2, loads to ≤ 1e-6, saves and loads again ≤ 1e-6.
- Round trip: the existing 40-patch round trip covers 28 parameters (≤ 1e-6).
- Fresh instance: `storm_follow` plain value 0.5.
- Automation section: `storm_follow` is jumped with the others (no edit).

## 4. Verification commands (in order; pin as in `scratchpad/b16/final.sh`)

```sh
B=<base worktree at 1bdf5d4, built with -DPETRICHOR_ENGINE_ONLY=ON>      # old renderer RB=$B/build-engine/PetrichorRender
cmake -S . -B build-engine -DPETRICHOR_ENGINE_ONLY=ON && cmake --build build-engine --parallel    # 0 warnings
./build-engine/PetrichorTests                     # 0 failures (and every pre-existing check still present)
./build-engine/PetrichorTests host                # 0 failures
taskset -c 3 ./build-engine/PetrichorTests cpu    # 0 failures; spike ratios as before (law adds 3 exp per tick)
# follow 0 is today's engine:
PETRICHOR_STORM_FOLLOW=0 ./build-engine/PetrichorRender /tmp/dn; $RB /tmp/db; diff -rq <01..07> # identical
# weather off: the 180 singles (--note: wind 0, rain 0) and both calibrations, new vs base: identical
for c in 0 1; do for v in 30 80 127; do for k in $(seq 21 3 108); do ... cmp; done; done; done   # 180, 0 differ
./build-engine/PetrichorRender --calibrate 0 1; ... --calibrate 1 1   # identical to base (mean -31.91 dB)
python3 Tools/hybrid/check_calibration.py         # PASS, unchanged
./build-engine/PetrichorRender renders && listen to 08_storm_follows_playing.wav (and 02-04)
python3 Tools/check_docs.py                       # ALL PASS
(cd frontend && npm ci --include=dev && npm run build)
Tools/host/check_h2.sh                            # items 0-6 PASS (0 warnings: no float ==)
python3 Tools/web/build_web.py out/petrichor-web.html --wasm-out out/petrichor.wasm && python3 Tools/web/check_wasm.py   # 0 failures
```
The gate scripts (`compare_to_recordings.py`, strict velocity, D1, abtest) render with the weather off: run them once
to show unchanged numbers; do not edit them or their limits.

## 5. Risks

- **R1 Host jump "chance" draws.** A follow jump changes the rain's grain rate, so later drops differ from both
  constant renders (as `rain_follow` at 1.504 s, `HostTests.cpp:508-514`). If a jump time fails only by a new drop,
  first prove it is a draw (the same drop with the follow glide on and off, as the existing note does). See N4.
- **R2 Default 0.5 moves existing engine tests.** Tests that play through the engine with weather at defaults now see
  a small storm rise (one note moves A ≤ 0.15). Expect no failures (limits are loose); any test whose number moves is
  listed in the report with before/after. A test that pins another law (rain fuse depth "~1.3 cents RMS at defaults",
  Strouhal rate, rain–wind coupling) may set `p.stormFollow = 0` to keep its scenario exactly as before — this restores
  its old input, it does not loosen a limit; list each.
- **R3 Demos change.** Demos 01–04 render the factory 0.5, so they differ from base; the follow-0 diff is the gate.
- **R4 Parallel L1 merge.** L1 (Piano II loudness) edits `PianoVoice.cpp`, README and AGENTS: merge the README/AGENTS
  hunks by hand; no code overlap (S1 does not touch `PianoVoice`).
- **R5 -Wfloat-equal.** Any `x == 0.0f` in `Source/DSP` breaks check_h2 item 0: use `> 0.0f` tests.
- **R6 Sample-rate dependence.** The law runs per tick with the true dt; tick quantisation (≤ 0.7 ms) makes 44.1 vs
  48 kHz differ by < 0.002 in A: by design, not a block-size effect.

## 6. needs_director (each with the planner's recommendation)

- **N1 Gains.** gW = 1 (×2 wind at full), gR = 9 (×10 rain at full; rain's sound grows only ~R^0.2). Recommend
  accept, with the builder allowed ±50 % by ear on demo 08 and the user's ear afterwards.
- **N2 UI placement.** The Rain panel's free sixth slot (no layout change) vs a new "Storm" panel or the Master
  column. Recommend the Rain slot; its description says it moves the wind too.
- **N3 Fused rain follows weakly by design.** Rain rate raises the kick *rate* (×2.1) but the existing law keeps the
  shimmer's RMS ∝ √min(density, 2) ("more rain, more, smaller kicks"), so the fused shimmer deepens only ≤ 1.37×
  (+2.7 dB). Decision 3 says fused kicks must follow: recommend accept (it follows, level-neutral, no new law); the
  alternative (scale the kick by $1+\varphi_s A$) would be a second, non-rate path — not planned.
- **N4 Carve-outs.** If a storm_follow jump trips the host or plug-in click metric only through a random drop (R1),
  adding a `chance` entry like `rain_follow`'s is a new exemption, not a weakened test. Recommend allow it only with
  the same evidence written beside it; anything else is a real bug.
- **N5 `reset()` keeps the activity.** Host `reset()` / CC120 silence the piano but not the weather (as today for the
  wind), so the storm calms over its own seconds. Recommend keep; only `prepare()` zeroes it.
- **N6 EngineParams default 0.5.** Mirrors the Spec (single source of truth) at the cost of R2/R3. The alternative
  (EngineParams 0, plug-in 0.5) would hide the feature from the renderer and the web build. Recommend 0.5.
- **N7 No new telemetry.** The header readouts and the scene already draw from `windSpeed` / `rainRate` /
  `grainRate`. Recommend no `stormActivity` field unless the user asks for a meter.
