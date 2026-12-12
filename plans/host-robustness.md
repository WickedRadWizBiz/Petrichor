# Host robustness: stages H1 (engine) and H2 (plug-in in a host)

Planner P3, 2026-12-12. After B13 (not planned here); then B14-B16 (plans/piano-i-resynthesis.md 567-573, 897-930).
Scope (user): robustness and behaviour only; no presets, bypass parameter, pitch bend or other new feature.
Loop per item: build, check, fix; 3 rounds, then the fallback, then the director takes the numbers to the user.
Every item ends with 0 test failures, demos bit-identical (unless the item says so) and `--calibrate 0 1` within 0.1 dB.

## Baseline facts (read 2026-12-12; line numbers at 3c71069)
- F1 Gain smoothing runs per `renderBlock` chunk, not per control tick (PetrichorEngine.cpp:426, 488: `+= ... * 0.05f`
  per call). Its time constant depends on host block size and MIDI split points (block 1: 20 samples; 32: 640).
- F2 Rain events are drawn per chunk (`rain.beginBlock(n)`, `landDrops()`, PetrichorEngine.cpp:415-416;
  RainTexture.cpp:112-136: a float drop clock decremented per chunk; fused kicks land at the chunk's start).
  Host blocks that are multiples of 32 already chunk exactly at control ticks, so today's demos equal the 32 render.
- F3 Applied per control tick with no glide: `stereo_width` (PianoVoice.cpp:1687 pan gains, PianoBody.cpp:140),
  `tuning` (SympatheticResonance.h:42, comb delays jump), `resonance` and `piano_character` (setState feedback and
  share), `rain_level` (RainTexture.cpp:42, 210), `rain_blend` / `wind_blend` (overlay and fuse amounts).
  Glided: `wind_air`, `wind_speed` (tau 0.35 s), `rain_rate` (0.25 s). Strike-time only: hammer_hardness, sustain,
  unison, crack_level, air_absorption, storm_distance, rumble_mix / decay. The test decides; this is the expectation.
- F4 `prepare()` keeps `sustainPedal`, `softPedal`, `noteCounter`, `dropRng`; the processor has no `reset()` override,
  no explicit `setLatencySamples(0)`, and its tail is `30 + rumble_decay` s (PluginProcessor.cpp:25-29).
- F5 `DenormalGuard` sets FTZ/DAZ only with SSE (DspCore.h:32-52): no flush on arm64. F6 State is bare APVTS XML
  (PluginProcessor.cpp:139-149), no version tag; missing ids rely on APVTS.
- F7 CC120 calls `PianoVoice::kill()` (PianoVoice.cpp:1543): a hard cut. CC123 also lifts both pedals. F8 Keys 0-20
  and 109-127 play at true pitch, models clamped to 21-108 (PianoVoice.cpp:155, 177).
- Container: x86_64, 4 cores; Xvfb, xvfb-run, valgrind, cmake 3.28, clang, ninja, node 22. Missing (apt has them):
  libwebkit2gtk-4.1-dev, libgtk-3-dev, libasound2-dev. JUCE not fetched; pluginval absent (v1.0.4 zip downloads).

## Stage H1: engine host robustness (Tests/EngineTests.cpp; one `testHost*` per item, plus the fix where it fails)

1. **Harness.** Sonnet 5.5 medium. `renderHost(engine, fs, blockPattern, events, seconds)`: splits each host block at
   event sample offsets exactly as `processBlock` does (PluginProcessor.cpp:107-112); `nullDb(a, b)` (residual energy
   over reference energy); `clickFrames(x)` (1 ms frames of RMS of the first difference); a `PetrichorTests <substr>`
   name filter in `main()` so `PetrichorTests host` runs only H1. Scene S: Piano I chord + Piano II note, pedal
   down/up, note-offs, weather at defaults, events at odd offsets (1001, 5003, ...), 2 s.
2. **testHostBlockSizes.** Opus 5.5 high (F1, F2 touch the control-rate design). For fs in {44.1, 48, 88.2, 96, 192}
   kHz and blocks {1, 7, 31, 32, 33, 513, 4096} plus a seeded random pattern (1-4096): `nullDb` vs that fs's
   32-sample render <= -90 dB, both channels. Fix: one-pole gain smoothing advanced once per control tick, applied
   as a per-sample ramp indexed by the sample's position in the tick; rain events drawn once per tick (`beginBlock
   (kControlBlock)` in `controlTick`, offsets inside the tick, an integer drop clock) and consumed by offset in
   `render`; `landDrops` per tick. Files: PetrichorEngine.h/.cpp, RainTexture.h/.cpp. Demos stay bit-identical
   (RenderDemo uses 64-sample chunks = whole ticks); if not, explain each diff before accepting.
3. **testHostParamJumps.** Opus 5.5 high. For each of the 27 specs, min -> max and max -> min at t = 1.0 s, in two
   contexts (held Piano I chord with pedal, weather on; silence with weather on), host block 512 and 1. Renders
   A (old value throughout), B (new value throughout), C (jump). Pass: every `clickFrames` frame of C in
   [jump - 2 ms, jump + 100 ms] <= max(A, B) in that frame + 6 dB, and no single |x[n] - x[n-1]| of C above
   2 x the largest of A and B in that window. Fix: `EngineParams target` in `setParams`, a smoothed copy advanced
   per control tick (tau 20 ms; gains ramp per sample) for the F3 list plus piano_level and master; strike-time
   fields read the target. Sympathetic `setTuning` glides its delays (tau 20 ms) instead of jumping. `prepare()`
   snaps smoothed = target. Files: PetrichorEngine.h/.cpp, SympatheticResonance.h, PianoVoice.cpp (width ramp),
   PianoBody.cpp (width). Blocks 1 and 512 must still null (item 2 re-run).
   H1d (plans/h1d.md): the control and the criterion are judged away from 1.0 s too. The negative control runs at 12
   jump times from 1.0 s to 1.9 s (13 with 1.504 s) (on and off block boundaries), the smoothed jumps at 1.0, 1.024, 1.2105, 1.504 and 1.7 s,
   and the step line is local (A's and B's largest step within +-8 ms of each frame, not over the whole 102 ms
   window), which a far gust could use to hide a splice. Splices no larger than the weather's own largest step
   (rare rain drops, gusts) cannot be told from it and are counted as hidden, not required. Not run at other times: the
   rain's chance drops fail the frame line there; wind_timbre had a real step at 1.504 s: fixed in round 2 (SmoothedParams), see h1d.md.
   H1a (as built): frame line = 2 x max(A/B frames within +-8 ms, the weather-alone level: 0.66 s beside the chord, 7.5 s alone),
   step line = 2 x max(A/B in window, weather); frame by frame only printed (8/216 over: rain/wind draws, string phase). Negative
   control every run: hard splices A|B at the jump, real = step > 4 x A's and B's largest within +-8 ms: 18 real, 18 flagged.
4. **testHostDenormals.** Sonnet 5.5 medium. Strike A0 V127 + C4 chord, release with pedal up, then 120 s of tail at
   44.1 kHz, weather off and on; MXCSR cleared (FTZ/DAZ off) outside `process()` before each call. Pass: no
   `FP_SUBNORMAL` sample; with weather off the engine reaches idle (activeVoices 0, `body.isIdle()`) and output is
   exactly 0 within 60 s; per-block time in the last 10 s <= 1.5 x an idle engine's block. Fix where it fails:
   idle thresholds / `+ 1e-20f`-style guards in the comb and body loops. arm64: add FPCR.FZ (bit 24) to
   `DenormalGuard` under `__aarch64__` (DspCore.h); compile-checked only (see "cannot verify").
5. **testHostCpuSpikes.** Opus 5.5 high. 44.1 kHz, host blocks 256 and 32, `steady_clock` per `process()` call.
   Scenes: 64 sustained voices then (a) pedal up releasing all 64 (the release block: 64 x body.release tables +
   damp share), (b) 16 new notes in one block stealing 16 voices, (c) CC123. Best of 3 runs. Pass: max block
   <= 3 x the median block of the same scene. Fix: amortise across control ticks (a release queue serving at most N
   voices per tick, steal work spread into the 4 ms fade), deterministic so item 2 still nulls. B14 inherits it.
   Measured (H1c, details in plans/h1c.md; `taskset -c 3`, best of 5, max / median at blocks 256 and 32): main (a)
   8.4-10.2 and 63-67, (b) 2.3-2.4 and 11.5-15, (c) 8.4-9.0 and 63-68; after (a) 1.29 and 1.89, (b) 2.18 and 2.73,
   (c) 1.31 and 1.89.
6. **testHostMidi.** Sonnet 5.5 medium (Opus if a fix crosses into PianoVoice). Engine calls in processor order;
   the processor's parsing is covered in H2 item 3. Expected behaviour (today's unless marked NEW):
   - CC64: >= 64 down, < 64 up (JUCE `isSustainPedalOn`); values 0/40/63/64/90/127; repeats of the same state make
     no pedal sound and change nothing; a 60/65/62/66 jitter toggles each crossing (binary pedal, as the MIDI spec).
   - CC67: >= 64 down; only notes struck while down change (held notes null against a no-CC67 render).
   - CC120 (NEW behaviour, not a feature): a 3 ms output fade then `kill()`; voices, body and combs silent within
     5 ms, no `clickFrames` frame above the pre-event level + 6 dB; weather keeps sounding (it is not a note).
   - CC123: every key released as a note-off, pedals lifted (today); release noise plays; no voice held after.
   - CC121: pedals up, held keys keep sounding (today). Note-on V0 = note-off. A repeated note-on re-strikes one
     voice (<= 1 per key); 20 Hz repeats for 10 s keep peak <= 1.0; one note-off after two note-ons: no stuck voice.
   - 64-voice stealing: 200 notes in 1 s with pedal: activeVoices <= 64, strikeCount = 200, finite, peak <= 1.0,
     every queued note starts, all idle within 60 s after pedal up and note-offs (weather off).
   - Keys 0-20, 109-127 at V 1/64/127, 44.1 and 192 kHz: finite, peak <= 1.0, no mode above 0.45 fs (fix: skip
     them in `strike`), release paths read no out-of-range table.
   Files: Tests, PetrichorEngine.cpp (CC120 fade), PianoVoice.cpp (Nyquist guard), README MIDI rows.
7. **testHostPrepareReset.** Sonnet 5.5 medium. E1: `prepare(48k)` then scene S. E2: `prepare(44.1k)`, notes, both
   pedals down, mid-note `prepare(48k)` (also with another maxBlockSize), then S: bit-identical to E1 (fix: prepare
   restores the full power-on state: pedals up, noteCounter, dropRng, telemetry). Chain 192k -> 44.1k -> 96k: finite,
   no allocation in `process()` (count via a test `operator new` hook during process). `reset()` mid-chord: voices
   silent within 5 ms, next note plays, weather continues.

H1 check (script): `cmake --build build-engine --parallel && ./build-engine/PetrichorTests` (0 failures; H1 adds
<= 90 s) `&& ./build-engine/PetrichorRender out/h1 && for f in renders/*.wav; do cmp "$f" out/h1/${f##*/}; done &&
./build-engine/PetrichorRender --calibrate 0 1` (0.1 dB); K1 (AGENTS.md section 2) after item 3; README synced.
`renders/` = the pre-H1 commit's demos, rendered once before item 2.

## Stage H2: the plug-in in a host
0. **Environment.** Sonnet 5.5 medium. `apt-get install` the README:570-573 packages (libwebkit2gtk-4.1-dev,
   libgtk-3-dev, libasound2-dev, ...); `cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DPETRICHOR_PLUGIN_TESTS=ON`;
   pluginval v1.0.4 unzipped into out/tools/ (git-ignored). New: Tools/host/run_pluginval.sh, Tools/host/
   check_h2.sh, Tests/PluginTests.cpp (a `juce_add_console_app` `PetrichorPluginTests` linking the PetrichorPiano
   shared-code target; option PETRICHOR_PLUGIN_TESTS, default OFF), CMakeLists.txt.
1. **State versioning.** Sonnet 5.5 medium. Before changing anything, save today's state of a non-default patch as
   Tests/fixtures/state_v0.bin. `getStateInformation`: root PETRICHOR with `stateVersion="1"` and `pluginVersion`.
   `setStateInformation`: no tag = v0 (same ids, load); a newer version loads the ids it knows and ignores the
   rest; a missing id goes to its default explicitly; NaN goes to default, out-of-range is clamped; empty, truncated,
   random or wrong-root data changes nothing. Tests: 27 params at seeded random values round-trip to 1e-6
   (normalised); fixtures v0, v99 with an unknown id, a missing id, 1 KB of random bytes. Files: PluginProcessor.cpp,
   Tests/PluginTests.cpp, Tests/fixtures/*.
2. **Processor hygiene.** Sonnet 5.5 medium. `reset()` override -> `engine.reset()`; `setLatencySamples(0)` in the
   constructor (the engine has no look-ahead; the 0-1 ms hammer jitter is the instrument, not latency); tail =
   measured: render A0 V127, sustain 3, pedal down, weather off; tail >= time to -90 dBFS, formula kept simple
   (e.g. `T0 x sustain + rumble_decay`) and asserted against the render. `processBlock` with 0 samples, with more
   samples than prepared (8192 after 512), mono bus: finite, no allocation. Tests: latency 0; note at offset k has
   no output before k (weather off); the 3 cases above.
3. **MIDI through the processor.** Sonnet 5.5 medium. PluginTests feed MidiBuffers (all 16 channels, V0 note-on,
   CC64/67/120/121/123, note-on and note-off at the same sample in both orders, 1000 events in one 4096 block) and
   compare with H1 item 6's engine expectations; keyboardState merge; the editor's destructor releases UI-held keys.
4. **Automation smoothness.** Opus 5.5 high (threads + relays). A host-like loop: audio thread `processBlock` at
   blocks 32 and 4096; message thread sets each parameter min <-> max via `setValueNotifyingHost` (the attachment's
   path); H1's click metric passes. Under Xvfb with the editor open, `webView.evaluateJavascript` emits
   `__juce__slider<id>` valueChanged / sliderDragStarted / sliderDragEnded: the parameter follows and the host sees
   gesture begin/end (an AudioProcessorListener counts them).
5. **Editor lifecycle.** Sonnet 5.5 medium. Under `xvfb-run -a -s "-screen 0 2560x1600x24"`: 20 cycles of create,
   show in a DocumentWindow, sizes 1120x740, 900x600, 2000x1400, then 800x500 and 2100x1500 through the constrainer
   (must clamp to the limits), pump 1 s each, close. Pass: no "Leaked objects" line (Debug build, JUCE leak
   detector), RSS growth after cycle 2 <= 30 MB over 18 cycles (WebKit helper processes all exit: `pgrep
   WebKitWebProcess` returns 0 after closing), no crash.
6. **pluginval.** Opus 5.5 high if it fails, else Sonnet. `xvfb-run -a out/tools/pluginval --strictness-level 10
   --verbose --timeout-ms 1800000 --output-dir out/pluginval "build/PetrichorPiano_artefacts/Release/VST3/Petrichor
   Piano.vst3"`; exit 0, log kept. Fix each failure in the processor or editor; never weaken strictness.

H2 check (script): `Tools/host/check_h2.sh`: build, `xvfb-run -a ./build/PetrichorPluginTests` (0 failures),
`Tools/host/run_pluginval.sh` (exit 0), H1's check; one PASS/FAIL line per item.

## Risks and fallbacks
- Null misses -90 dB from float summation order: make the per-tick path the only path; else report per channel.
- Constant-parameter renders change: the smoother is not snapped at prepare; fix it, never re-baseline the demos.
- Spike timings noisy (VM): best of 5, `taskset -c 3`, report p99; the 3x threshold stays.
- Release-block spike needs deep PianoBody work: a deterministic release queue; after 3 rounds hand it to B14.
- WebKit helper fails under Xvfb: pluginval `--skip-gui-tests`, keep item 5 alone, report the GUI part unverified.
- pluginval download blocked later: build it from github.com/Tracktion/pluginval source.

## Cannot be verified in this container
AU and `auval` (macOS), Windows VST3 with WebView2, arm64 flush-to-zero (compile-only), real DAWs (CC123/CC120 on
stop, project save/load, offline bounce with the tail, HiDPI and host resize), true real-time scheduling (this is a
noisy VM), pluginval on macOS/Windows. The director gives the user these as a manual checklist in B16.

## Hand-on to B14-B16
B14 keeps testHostCpuSpikes and testHostBlockSizes green; B15 unchanged; B16 adds H1/H2 checks to its final clean run
and syncs README (MIDI table, state version, tail) and AGENTS.md section 2 (control-rate smoothing).

## For the user (not planned; their call)
1. Keys 0-20 / 109-127: keep playing at true pitch (today; planned as safe) or ignore them like most sampled grands.
2. Half-pedalling (continuous CC64) is a new feature; CC64 stays binary at 64.
3. CC123 with the pedal down releases sustained notes too (today; vendors differ). Keep?
4. Sample-accurate automation inside a host block and a MIDI channel filter would be new features.
5. The weather sounds with no notes, so after CC120 or transport stop the plug-in is not silent; confirm that is wanted.
