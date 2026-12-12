# Petrichor Piano: Developer Guidelines and Physics Reference

This file is for agents working in this repo. Petrichor Piano is a modal piano inside a physically modelled storm:

- **Piano I is a real grand, resynthesised**: the Salamander Grand Piano V3 (Yamaha C5, CC-BY 3.0) fitted by `Tools/hybrid/resynth/` into poles and complex amplitudes (string modes S, a shared body bank G, strike modes K, release and pedal modes R), stored in `Source/DSP/Data/piano_model.bin`, read by `PianoModel` and played by `PianoVoice` and `PianoBody`. No recorded audio reaches the instrument. Piano II is a synthetic Rhodes-style tine. The sound always comes from the voice's modes, so the storm can act on them.
- **Thunder is the hammer strike** (always fused): velocity is distance; the crack, the hammer's soft re-contacts and the exact per-partial air absorption live in the force the string receives. Below middle C the rumble follows as a modulation that adds no sound (Rumble / Rumble Decay): during each swell of its swell train the string's pitch sags (20 D cents at full depth) and its tone darkens toward thunder's rumble spectrum, at a held level (open-loop, see below), with depth $D$ = mix × (0.6 + 0.4d) × thunder's register $w$ (mix 0 is exactly off, keys from C4 up are bit-identical). The old rumble force and its tones, the low-pass roll and body noise are gone. There is no separate thunder sound and no reverb-like rumble bus (the old one swelled).
- **Wind** has an Overlay ↔ Fuse blend: overlay is the audible wind (roar, Aeolian wires); fuse bends each note's pitch like an Aeolian tone ($f \propto U$) at its Strouhal tempo and tilts its timbre at a held level.
- **Rain** has an Overlay ↔ Fuse blend: overlay is a granular Marshall-Palmer layer that follows the wind and the piano; fuse lands every drop on every ringing string as a short detune kick on the partials in its impact band (a shimmer: no impulses, no hiss, no patter AM, no added energy).

The README has the full mathematics, the parameter and MIDI tables, and the build guide. The earlier "Iso-Storm" design (Triad, hygroscopic wood, B×100 thunder, `native.setParameter`) is obsolete. Do not reintroduce it.

## 1. Core directives

1. **Keep the engine JUCE-free.** Everything audible lives in `Source/DSP/` as plain C++17 and builds with `-DPETRICHOR_ENGINE_ONLY=ON`. Never include JUCE headers there. `Source/Plugin/` is a thin wrapper.
2. **Keep the engine real-time safe.**
   - Allocate only in `prepare()`. After that: no allocation, no locks, no I/O, no exceptions on the audio path. Use fixed-size arrays (`kMaxVoices` = 64, `kMaxGrains` = 512, `kMaxPartials` = 96); the per-voice contact buffers are `std::vector`s sized from the sample rate in `PianoVoice::prepare()`, and the voices themselves live in a heap `std::vector` (each carries its buffers).
   - Seed RNGs deterministically, so a render is bit-identical across runs.
   - Make audio-path functions `noexcept`.
3. **Route physics through `Source/DSP/Atmosphere.h`.**
   - Atmospheric formulas and constants (drop size distribution, terminal velocity, advection, flux, Minnaert, Strouhal, von Kármán, Doppler, absorption, velocity → distance) live in `petrichor::atmos`. Call those functions; never inline a copy.
   - String-model laws are static members of `PianoVoice` (`inharmonicity`, `stretchCents`, `promptT60`).
   - New physics goes into one of these places, with units in the comment.
4. **Keep the UI fully offline.** The UI ships as **one self-contained `frontend/dist/index.html`** (built by `vite-plugin-singlefile`), with scripts, styles and fonts inlined. Fonts come from npm packages such as `@fontsource/*`. The editor's resource provider serves only `/` and `/index.html`. No CDN, no network fetches, no extra files.
5. **Treat `Source/Plugin/Parameters.h` as the single source of truth for parameters.** It defines ids, names, ranges, defaults and skew centres. `frontend/src/params.js` must mirror it exactly. A parameter id is a saved-state and automation key (`ParameterID{id, 1}`), so never rename or reuse one.
6. **Run the engine tests before committing.** The suite must report `0 failures`. After touching `Source/Plugin/`, also run `PetrichorPluginTests` (`-DPETRICHOR_PLUGIN_TESTS=ON`, under `xvfb-run -a`; `Tools/host/check_h2.sh` does both). Saved state is versioned (`stateVersion`, README "Saved state"): change the state format only with a new version and a fixture in `Tests/fixtures/`.
7. **Listen and measure with `PetrichorRender`.** Render the demos before and after any change that affects sound. Renders are deterministic, so you can diff them.
8. **Keep loudness calibrated.** After any change that affects level, run `PetrichorRender --calibrate 0 1` and `python3 Tools/hybrid/check_calibration.py`. Piano I has no per-key trims: its level is the measured model's absolute one (times one global output gain), so it takes the Salamander recordings' own key balance (`--calibrate 0` reads about −25 dB at C4 down to about −46 dB at C8 at V = 80; not flat). Keep its mean over all 88 keys at −32 ± 0.5 dB (it prints the mean; −31.9 dB now), and each of the 30 anchors at V = 80 within 0.5 dB of the recordings' level interpolated at V = 80 (`check_calibration.py`, worst 0.14 dB; a layer-centre residual is fixed in the analysis by `Tools/hybrid/resynth/level_cal.py` (a per-(anchor, layer) gain), never by a per-key trim, which would move V1's layer centres). Piano II (`--calibrate 1`) is deliberately trimmed by ear toward the treble (about −32 dB at C4, −38 dB at C8): `keyLoudnessTrim()` plus its own trim in `PianoVoice.cpp`. The master stage has a soft knee above 0.8, and the stability test requires peak ≤ 1.0.
9. **Treat Piano I's data as fitted, not tuned.** `Source/DSP/Data/piano_model.bin` is written by `Tools/hybrid/resynth/blob.py` from a model directory that `Tools/hybrid/build_model.py` and the `resynth/` stages (release, pedal, harm, level_cal, xfade; the README lists the order) build from the Salamander recordings, and is embedded at build time by `Tools/BinToCpp.cpp` (a host tool; keep the engine free of resource systems). It holds parameters only, never audio: `Tools/hybrid/audit_blob.py` fails on a time series or a table above 2 % of its recording. Fix the analysis and regenerate rather than editing values in code, then run `blob.py verify` and the audit. The data is CC-BY 3.0: keep the credit to Alexander Holm in the README and in the blob's META.

## 2. Engine conventions

- **Control rate:** `PetrichorEngine::kControlBlock` = 32 samples, counted from `prepare()`. Wind, rain and per-voice modulation update in `controlTick()`; audio is rendered in chunks of at most 32 samples, never across a tick.
- **Block-size invariance:** the output must not depend on the host's block sizes or split points (`PetrichorTests host`: −90 dB null against the 32-sample render at 44.1–192 kHz; today −127 dB, Piano II exact). So anything that is not per sample happens once per tick: the rain's drops are drawn in `controlTick()` (`rain.beginBlock (kControlBlock)`, `landDrops()`) and spawned by their offset in the tick; gains advance per tick and ramp per sample with a running value; Piano I's pole corrections fall at the tick's end (`correctPoles()`). Never compute per call of `process()` or per chunk.
- **Parameter smoothing:** `setParams()` sets the target. The continuous parameters (`SmoothedParams`: stereo width, tuning, resonance, character, rain level and blend, wind blend, wind timbre, turbulence, piano level, master) glide per tick, τ 20 ms (`kSmoothSeconds`), and sit on the target until the first sample after `prepare()` (so constant settings stay bit-identical). Strike- and event-time reads use the target. A new continuous parameter goes into `SmoothedParams`; `PetrichorTests host` jumps all 27 between their extremes and must not click.
- **Sound off and power-on:** CC120 is `fadeSoundOff()` (a 3 ms per-sample fade of the piano bus, ending on its own sample, then `allSoundOff()`, which stays the instant clear that `reset()` uses); the weather is not a note. `prepare()` restores the full power-on state (`PetrichorTests host`: a mid-note prepare chain renders bit-identically to a fresh one), so anything new that carries state across calls must be reset there. No mode may sit above 0.45 $f_s$ (keys 0–20 and 109–127 play at true pitch, transposed).
- **Event timing:** the engine applies events between `process()` calls. The plug-in splits each host block at MIDI timestamps, so events land on the right sample. A note that steals a voice is queued and starts on the first control tick after the voice's 4 ms fade; its strike is computed during the fade on a stand-in voice and swapped in then (bit-identical, `strikeEarly()`).
- **Set-up per tick (H1c):** event set-up is spread over control ticks, deterministically. The first two releases of a tick (`kExactReleasesPerTick`) are exact; past them a release streams its tables' pool modes (each admitted the tick before its start, on its own sample), its tables end on the tick after their end (≤ 31 samples late), and its body-bank share is damped up to 2 ms late (`PianoBody::kDamperDelaySeconds`, `dampLater()`; the strings' dampers stay on their sample). These are the only delays: never add another, and keep any new set-up within `PetrichorEngine::kSetupBudget` units per tick (`getSetupPeak()`; `PetrichorTests cpu` checks the wall clock, max ≤ 3 × median).
- **Parameter flow:** `Parameters.h` `Spec` → member pointer into `EngineParams` (physical units) → `PetrichorEngine::setParams()` once per block.
- **Adding a parameter:**
  1. Add the field to `EngineParams`.
  2. Add a `Spec` row, and bump the `std::array` size.
  3. Wire the field into the engine.
  4. Mirror it in `frontend/src/params.js`.
  5. Add a row to the README parameter table.
- **Skew:** `rangeFor()` skews whenever `centre` is strictly inside (min, max). Use a centre ≤ min (the dB controls use −100) for a linear range that contains 0.
- **Overlay ↔ Fuse:** blends are equal-power (`overlayAmount()` / `fuseAmount()` in `PetrichorEngine.cpp`: $\cos$ / $\sin$ of $b\pi/2$). Mode-specific controls carry `mode: "overlay" | "fuse"` in `params.js` and fade in the UI as they become irrelevant.
- **Fused effects change character, not level, and never read live energy.** Fused rain once scaled by the string's live energy; drops and hiss then fed on their own energy and grew without bound (NaN at extreme settings), and even open-loop the added drops, hiss and patter made notes swell by 15–25 dB. Now the storm only rotates poles (wind pitch, rumble sag, rain kicks) and reweights modes (wind timbre, rumble darkening); a reweighting is level-held by a mid and a side gain (so mono and stereo both hold) against the open-loop predicted output power per 4 Hz cluster (`startReference()`: the strikes' states through the contact taps plus the crack's exact deposit, turned by each pole, flushed lazily in `flushReference()`; `updateClusterPower()`). Keep any new fused behaviour open-loop and level-neutral in the same way (K1: 300 ms frames of the mono sum within 1 dB of the bare note at defaults, 2 dB at max).
- **Adding telemetry:**
  1. Add the field to `EngineTelemetry`.
  2. Add an atomic to `TelemetrySnapshot` and store it in `publishTelemetry()`.
  3. Set the property in `PluginEditor::timerCallback()`.
  4. Document it in the README.
- **Voice stealing:** a free voice is used first. Otherwise the voice with the lowest kinetic energy, $\sum\lvert y\rvert^2$ over its modes, is stolen. Released and pedal-sustained voices go before held ones. Re-striking a sounding key adds to the existing voice.
- **Optimisation:** the modal bank is a structure-of-arrays laid out in 8 lanes for auto-vectorisation. The engine is compiled `-O3` even in Debug. Keep inner loops branch-free.

## 3. Formula reference

| Model | Formula | Constants in code | Where |
|-------|---------|-------------------|-------|
| Drop size distribution | $N(D)=N_0e^{-\Lambda D}$, $\Lambda=4.1R^{-0.21}$ | $N_0$ = 8000 m⁻³mm⁻¹, D from 0.1 to 6 mm | `atmos::marshallPalmerLambda/Density` |
| Terminal velocity | $v_T=\sqrt{4g\rho_wD/(3\rho_aC_d)}$ | g 9.81, ρw 1000, ρa 1.225, Cd 0.5, capped at 9.3 m/s | `atmos::terminalVelocity` |
| Advection | $v=\sqrt{v_T^2+U^2}$, $\sin\theta=U/v$ | used for grain pitch and pan | `atmos::impactSpeed`, `slantSine` |
| Drop flux → grains | $F=\int N v_T\,dD$, rate $=F\,A_c$ | Simpson's rule, 32 intervals; $A_c$ 0.015 m²; Poisson arrivals | `atmos::dropNumberFlux`, `RainTexture::controlTick/render` |
| Landing diameter | $p(D)\propto N(D)v_T(D)$ | inverse CDF plus rejection on $v_T/9.3$ | `atmos::sampleImpactDiameter` |
| Rain–wind coupling | $R=R_0(1+\min(\bar U/8,1)(g-1))^{3c}$ | smoothed, τ 0.25 s | `RainTexture::controlTick` |
| Rain overlay follow | $F=(1-\phi)+\phi\min(e,1.5)$; spectra lean to $f_\mathrm{piano}$ by $0.5\phi\min(e,1)$ | e = piano RMS / 0.04 (10/300 ms) | `PetrichorEngine::controlTick`, `RainTexture` |
| Rain fuse | per drop, every ringing string: $\Delta_m \mathrel{+}= \pm k\,s_d\lvert H_\mathrm{BP}(f_m)\rvert$ cents, decaying $e^{-t/40\,\mathrm{ms}}$; $k=40\sqrt{\varphi\ell\min(\rho,2)/\lambda_g}$ (≤ 20) | band-pass Q 0.6 at 0.3 × impact centre; sign random, sharp for a bubble (odds surface × 0.45 / 0.1 as overlay); detune clamp ±2 %; ~1.3 cents RMS on partials 4–16 at defaults | `landDrops`, `RainTexture::getFusedKickCents`, `PianoVoice::rainDrop/controlTick` |
| Grain | $r=\sqrt{r_0^2+u(r_1^2-r_0^2)}$; $A\propto[(D/2)^{1.5}v/6.5]^{0.7}\min(1,0.8/r)$; $e=A(e^{-t/\tau}-e^{-t/0.25\,\mathrm{ms}})$, $\tau$=0.8+1.8D ms | r 0.4–15 m; body SVF Q 2 at $500(1/D)^{0.4}$ Hz (0.8); tick 2× one-pole at $\min(1200v^{0.7}, 16k/(1+r/1.5))$; bubbles only r < 5 m | `RainTexture::spawnGrain` |
| Rain bed | $(0.5\,\mathrm{pink}+0.15\,\mathrm{white})$ → LP $1500\bar v^{0.65}$ Hz (Q 0.6) → HP 120 Hz | gain $0.025\sqrt{\lambda_g/200}\sqrt{\bar v/4}$; rain × $3.15\ell^{1.5}$ | `RainTexture::controlTick/render` |
| Minnaert bubble | $f=3.26/a$ | a = 0.25 to 0.6 D; P = surface × (0.45 if D > 1 mm, else 0.1) | `atmos::minnaertFrequency` |
| Kolmogorov noise | $\lvert H\rvert^2\propto f^{-5/3}$ above $f_c$ | 3 pole/zero pairs plus a pole at 12 fc; 128 steps per corner-Hz; time-warped and Hermite-interpolated | `KolmogorovNoise` |
| Storm gusts | $U(t)=\bar U(1+IG)$, corner $\bar U/(8.41L_u)$ | I = 0.6 × turbulence (glided τ 20 ms); mean glide τ 0.35 s | `atmos::vonKarmanCornerHz`, `StormWind::tick` |
| Note LFO (Strouhal) | $f=St\,U/L$, $L=c/f_0$ | St 0.2, c 343 m/s, clamped 0.02 to 16 Hz | `atmos::strouhalFrequency`, `noteObstacleLength`, `PianoVoice::controlTick` |
| Wind pitch (fuse) | $f'/f=(U_\mathrm{key}/\bar U)^{\delta\,u^2(3-2u)}$, $u=\min(t/250\,\mathrm{ms},1)$, $U_\mathrm{key}=\bar U g(1+I\ell)$ | $\delta=0.06\,\mathrm{pitch}\,\varphi_w\min(\bar U/8,2)$; total ±3 %; storm bends turn each 4 Hz cluster by its centre (beats keep their rate); onset from the voice's first strike (`kWindPitchOnset`, keeps K strike modes in phase) | `PianoVoice::controlTick`, `applyPitchRatio` |
| Wind timbre (fuse) | per-mode weight, Q 1.6, centre $4f_1\,2^{1.2s(0.55\ell+0.45G)}$, tilt $(f/f_1)^{1.5\,\mathrm{timbre}\,\varphi_w\ln(U_\mathrm{key}/\bar U)}$; mid output × $\sqrt{\sum_c P_c/\sum_c P_c w_c^2}$, side × the same from side powers (≤ ×2 apart) | tilt ±0.6; $P_c$ open-loop cluster power (refreshed every ≥ 8 ticks, weights every 16 while recoloured) | `PianoVoice::updateWeights`, `updateClusterPower` |
| Aeolian wires | $f=St\,U/D_w$ | Dw 2.5, 4.0, 6.5 mm; Q 28; fade-in from 3 to 10 m/s | `WindAir` |
| Velocity → distance | $x=x_{max}(127-V)/126$ | $x_{max}$ = `storm_distance` | `atmos::velocityToDistance` |
| Crack (in the force) | $S=Ae^{-t/\tau}n(t)$, $A=0.2(1-0.9c)\,\mathrm{crack}\,v^{2.5}/\sqrt{\tau f_s/2}$ | τ 10 → 4 ms; only II's 70–160 Hz knock ($0.3(1-0.6c)\,\mathrm{crack}\,v\cdot c$; none at Piano I) is heard directly | `PianoVoice::buildForce` |
| Re-contacts | $F=(F_\mathrm{felt}+S)*\sum_k g_k\mathrm{LP}_k\delta(t-t_k)$ | $K=1+\mathrm{round}(4\mu)$, $\mu=0.67\,d\cdot$crack; spacing $(\beta/f_1+2\,\mathrm{ms}\,\mu)U(0.6,1.4)$, ≤ 20 ms; gain ratio $0.4+0.25\mu$; the crack is a separate force driving modes by their shape | `PianoVoice::buildForce` |
| Absorption | $e^{-\alpha(f_n)xa}$ on every partial's drive, $\alpha=\alpha_{1k}(f/1k)^2$ | α1k = 4.6e-4 Np/m; a = `air_absorption` | `atmos::absorptionGain`, `PianoVoice::strike` |
| Rumble modulation | $f'/f=2^{-20Dm/1200}$; $w_n=(\lvert H_r(f_n)\rvert/\lvert H_r(f_1)\rvert)^{0.45Dm}$, level-held; $D=\mathrm{mix}(0.6+0.4d)w$, $m=\min(r,1.2)$ | $H_r$ = HP1 20 Hz × LP2 Q 0.7 at $90\cdot2^{-d}$ Hz (`atmos::thunderRumbleMagnitude`); 2–4 swells over $T=\mathrm{decay}(0.5+0.5d)$; 50 ms fade at the damper; $w$ = `thunderKeyWeight` (0 from C4); own `Rng` (voice seed × strike count × key); ~4 cents and −3.5 dB above 8 $f_1$ at A1 V80 by default | `PianoVoice::startThunder/controlTick`, `rumbleDepth`, `thunderKeyWeight`, `SwellTrain` |
| Piano I (resynthesised) | $x_c(t)=\mathrm{Re}\sum_i A_{c,i}e^{(-s_i+j\omega_i)(t-t_i)}$ in classes S strings, G body, K strike, R release; free response $A\,F_\mathrm{cur}/F_\mathrm{meas}$, drive weighted by $e^{-\alpha(f)x}$ | 30 anchors × 16 layers; S ≤ 320 modes per key (voice), G 1024 poles in 27 bands (shared bank), K 2624 modes (pool of 1024); between layer centres a crossfade of two whole layers with a weight per third-octave band (XFAD Grams), below layer 1 the SFZ gain $1+0.73((v/127)^2-1)$; unsampled key = nearest anchor × $2^{d/12}$ (strings and the K modes that are not companions of a body pole; not G); hardness re-voices by $\lvert F_h\rvert/\lvert F_{0.5}\rvert$; beats × unison/1.2; recorded tuning × a4/440, one global gain | `PianoModel`, `PianoVoice::strike`, `PianoBody`, `Tools/hybrid/build_model.py`, `Tools/hybrid/resynth/blob.py` |
| Damper | $\sigma_n \mathrel{+}= (1-c)\,d_{I}(k, f_n) + c\,6.91/T_{60}$ at the damper's landing; I's share of the body bank moves into the pool at $\sigma_p + d_I$ | I: the SFZ's release fade, $d_I = 9/T$, $T$ 1.001 s below key 89, 4 s at 89 (8.99 / 2.25 /s; `protocol_damper`; B11's rates measured on harmL/S, 5.4–12.5 / 2.5–9.3 /s, kept as evidence in `fit_damper`: with the harm tables they would count twice); the share: a per-voice ledger of its strikes' bank states, the largest ≤ 256 poles moved until all but $10^{-4}$ of the damping's benefit (past a tick's first two releases up to 2 ms late, summed per pole and rate, ≤ 512 poles: `dampLater`, `runLateDampers`); II: $T_{60}=0.6\cdot0.2^{(k-21)/68}$ s; none from F♯6 (90, from the data) | `PianoVoice::startDamper`, `PianoBody::damp/dampAt/advanceShare`, `Tools/hybrid/resynth/release.py` |
| Release noise (I) | $x=\sum$ atoms on G poles $Ae^{\lambda(t-t_s)}$, an atom with extra decay $e$ its own pool mode $Ae^{(\lambda-e)(t-t_s)}$, + ≤ 16 local modes; level $10^{-37/20}\frac{1-0.82(1-(v/127)^2)}{1-0.73(1-(v/127)^2)}10^{-2\,\mathrm{age}/20}(1-c)g_I e^{-\alpha x}$ | ≤ 120 atoms per key (the 2 % rule: table ≤ 2 % of its rel recording as 16-bit stereo; 102 / 105 for keys 96 / 101), starts on 256 samples, moved on by the recording's lead-in before the gate's trim point (`lead_steps`, 2–50 ms); $e$ 25 / 60 /s from 500 Hz; ends at its recording's length (pool modes fade at `kEndRate` 100 /s, bank atoms move into the pool at $\sigma_p$ + 100 /s; streamed past a tick's first two releases: modes admitted the tick before their start, the end on the tick after, `endStreamed`); at the damper's landing (pedal up); per key, so it plays also when the key's voice has gone idle or was stolen | `PianoBody::release/playTable/stepRelease/seekRelease/endTable`, `PianoVoice::getBodyRelease`, `PetrichorEngine::playKeyRelease`, `Tools/hybrid/resynth/release.py`, `bandfit.py`, `audit_blob.py` |
| Release resonance (I) | at each release of keys 21–88: the zone's harmL ($v \ge 45$) or harmS, + harmV3, as tables of RELS's form; each at $10^{\mathrm{vol}/20}\frac{1-t(1-(v/127)^2)}{1-0.73(1-(v/127)^2)}10^{-r\,\mathrm{age}/20}(1-c)g_I e^{-\alpha x}$ | 69 tables (23 zones × 3), atoms on G (starts on 512 samples; extra 6 / 20 / 60 /s) + 16 locals, each ≤ 2 % of its recording (harmL 859–894 atoms, harmS 574–638, V3 642–662); L −4 dB, $t$ 0.94 / 0.90, $r$ 6–9 dB/s; S 0 dB, 0.95 / 0.90, 7; V3 0 dB, 0.96, 2; L and S polished in sum with V3 at ages 0.25 / 1 / 3 s; ends with its recording, as the release noise | `PianoBody::release/playTable`, `PianoModel` (HARM), `PianoVoice::getBodyRelease`, `Tools/hybrid/resynth/harm.py`, `sfz_release.py`, `compare_release.py` (R3) |
| Pedal sound (I) | pedalD / pedalU as pool modes on CC64 edges at −20 / −19 dB × $(1-c)g_I$ | ≤ 256 modes and ≤ 2 % of the recording (pedalD 256, pedalU1/2 148 / 118); variant by seeded `Rng` | `PianoBody::pedal`, `PetrichorEngine::setSustainPedal`, `Tools/hybrid/resynth/pedal.py` |
| Stiff string (fallback, II base) | $f_n=nf_0\sqrt{1+Bn^2}$ | B 3e-4 (A0) → 1e-4 (A2) → 8e-3 (C8); Railsback stretch | `PianoVoice::inharmonicity`, `stretchCents` |
| String loss (fallback) | $\sigma_n=\sigma_1+b_3f_n^2$ | T60 = 14 s × 0.045^(k−21)/87; b3 2.6e-7; aftersound 0.22σ at level 0.32 | `PianoVoice::promptT60`, `strike` |
| Hammer | $F\propto t^{\kappa-1}e^{-t/\theta}$ | speed 0.35·17^v m/s; corner 580 Hz (C4, mf, h = 0.5) → 1.8 kHz tip at II; κ = 2.6 − 0.9v → 2.4; 0 to 1 ms jitter | `PianoVoice::strike`, `buildForce` |
| Piano I ↔ II | $f_n=f^{\mathrm I}_n(f^{\mathrm{II}}_n/f^{\mathrm I}_n)^c$, $a_n=(1-c)a^{\mathrm I}_n+c\,a^{\mathrm{II}}_n$ (aftersound complex), $\sigma_n$ geometric | II: $\hat g\propto b^{n-1}/\sqrt n\,(1+(nf_1/2\mathrm k)^2)^{-1/2}$, $b=(0.16+0.5v^{1.5}+0.12(1-k_n))(1-0.45k_n)$; bell 6.9 f1, T60 0.35 s, level $(0.1+0.22v)(1-0.75k_n)/\sqrt{1+(6.9f_1/3.5\mathrm k)^2}$; tine T60 10 s·0.25^k; tip 1.8 kHz·2^{0.15(k−60)/12}, order 2.4; onset τ $c(0.8+3.5k_n)$ ms; trim +9 → −10 dB | `PianoVoice::strike` |
| Sympathetic resonance | 24 tuned combs A1–G♯3, loss LP 2.6 kHz; delays glide per sample on a retune | RT60 0.5 s (pedal up) → 3.5 s (down); gain 0.2 × resonance × (1 − c) × lerp(0.25c, 1, pedal) (I's undamped strings are in its body bank) | `SympatheticResonance` |

## 4. IPC contract (frontend ↔ backend)

The editor is defined in `Source/Plugin/PluginEditor.h/.cpp`; the JS bridge lives in `frontend/src/juce.js`.

- **Parameters:**
  - Each parameter has a `juce::WebSliderRelay` named by its **parameter id**, attached through `WebSliderParameterAttachment`. Relay names are in `__juce__sliders`.
  - The relays use JUCE 8's slider protocol on the event `"__juce__slider" + id`:
    - **UI → plug-in:** `requestInitialUpdate`, `valueChanged` (scaled value), `sliderDragStarted` / `sliderDragEnded`.
    - **Plug-in → UI:** `valueChanged` and `propertiesChanged` (`start`, `end`, `skew`, …).
  - Never add a parameter path that bypasses the relays.
- **Native functions:**
  - `noteOn(key 0–127, velocity 1–127)` and `noteOff(key)`, called via `__juce__invoke` / `__juce__complete`.
  - Both write to the processor's lock-free `UiNoteQueue` (an SPSC `juce::AbstractFifo`; the last 128 slots are kept for note-offs). `processBlock` reads it at sample 0, after the host's sample-0 events, as channel-1 notes; it never writes the host's `MidiBuffer`, never waits on a lock and never allocates. `noteOff` releases only keys the keyboard pressed, and the editor releases its held keys when it closes.
- **Event `"telemetry"`:**
  - Sent at about 30 Hz via `emitEventIfBrowserIsVisible`.
  - Fields: `windSpeed`, `windGust`, `gustFactor`, `rainRate`, `lambda`, `grainRate`, `meanDropMM`, `impactSpeed`, `activeVoices`, `strikeCount` (increments on every note-on), `lastStrikeDistance`, `lastStrikeKey`, `lastStrikeVelocity`, and `keyLevels` (88 floats, where index 0 is A0).
  - The README lists units for each field.
- **Window:** the editor opens at 1120 × 740 and resizes from 900 × 600 to 2000 × 1400.

## 5. Build and verify

```sh
# Engine, tests and renderer: no JUCE, no npm
cmake -S . -B build-engine -DPETRICHOR_ENGINE_ONLY=ON && cmake --build build-engine --parallel
./build-engine/PetrichorTests                      # must print "0 failures"
mkdir -p renders && ./build-engine/PetrichorRender renders
./build-engine/PetrichorRender --calibrate

# Full plug-in (VST3, AU on macOS, Standalone)
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release [-DFETCHCONTENT_SOURCE_DIR_JUCE=/path/to/JUCE-8.0.9]
cmake --build build --config Release --parallel
```

- **Frontend build:** CMake builds the frontend with `npm ci --include=dev` and `npm run build` when the frontend sources change. `juce_add_binary_data(PetrichorFrontend)` then embeds `frontend/dist/index.html`. Without npm, CMake falls back to an existing `dist/index.html`. `frontend/dist`, `node_modules` and `build*/` are git-ignored.
- **Windows:** always uses WebView2 (the editor's resource provider needs it), which requires the `Microsoft.Web.WebView2` NuGet package.
- **Linux:** needs the JUCE development packages listed in the README, including `libwebkit2gtk-4.1-dev` and `libgtk-3-dev`.
- **MSVC:** `Tests/EngineTests.cpp` defines `_USE_MATH_DEFINES` for `M_PI`; keep engine code on `kPi` / `kTwoPi`.
- **README sync:** whenever you change a constant quoted in the README, update the README as well, and run `python3 Tools/check_docs.py` after touching the README, this file or `frontend/src/params.js` (no stale terms, `params.js` equal to `Parameters.h`, the credit in the README and the blob's META).
