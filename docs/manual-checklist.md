# Manual checklist before a release

What the Linux x86-64 build container cannot verify, and how a person checks it. Everything else (engine tests, host
tests, plug-in tests, pluginval at strictness 10 on the Linux VST3, the Wasm engine in node's V8) runs from the repo:
see `Tools/host/check_h2.sh`, `PetrichorTests` and `Tools/web/check_wasm.py`.

Tick each item per platform; write the build, the OS and the result next to it.

## 1. AU and `auval` (macOS)

Not built or run here: AU is built only on macOS.

1. Build on a Mac: `cmake -S . -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build --config Release --parallel`.
   The AU is `build/PetrichorPiano_artefacts/Release/AU/Petrichor Piano.component`; `COPY_PLUGIN_AFTER_BUILD` is off, so
   copy it to `~/Library/Audio/Plug-Ins/Components/` yourself.
2. Validate: `auval -v aumu PtPn PetL` (type `aumu` for `kAudioUnitType_MusicDevice`, subtype `PtPn`, manufacturer
   `PetL`, from `CMakeLists.txt`). It must end with `AU VALIDATION SUCCEEDED`. If it does not see the new build, run
   `killall -9 AudioComponentRegistrar` and retry.
3. Open it in Logic Pro and in GarageBand, play, save and reload the project.
4. Apple Silicon and Intel: build both (or a universal binary) and repeat step 2 on each. The CMake file sets no
   architecture, signing or notarisation: a build copied to another Mac is quarantined until it is signed and notarised,
   which is a release step outside the repo.

## 2. The Windows build

Not built here (MSVC, WebView2 and the NuGet package are Windows-only).

1. Visual Studio 2022, the `Microsoft.Web.WebView2` NuGet package (README, "Windows and WebView2"), then the README's
   full plug-in build. It should compile without warnings in `Source/DSP/` (the engine is warning-free under GCC here; MSVC is
   never run here, so portability slips such as `M_PI` show up only there).
2. Run `PetrichorTests` from the same build: `0 failures`. (`Tests/EngineTests.cpp` defines `_USE_MATH_DEFINES`.)
3. Run `PetrichorPluginTests` (`-DPETRICHOR_PLUGIN_TESTS=ON`); on Windows it needs no Xvfb.
4. On a machine without the Edge WebView2 Runtime, note what the plug-in does (it is not tested here); with it, the
   editor must load from memory (the resource provider serves `/` and `/index.html`).
5. Load the VST3 in a DAW (section 4) and in `pluginval` strictness 10 (`Tools/host/run_pluginval.sh` is the Linux
   recipe; run the same binary by hand).

## 3. arm64 and denormals

Nothing in the container runs arm64; the arm64 path is compile-checked only (`Source/DSP/DspCore.h`).

What `DenormalGuard` does today:

- **x86 with SSE** (`__SSE__`, `_M_X64`): sets FTZ and DAZ in MXCSR for its lifetime and restores it.
- **arm64 with GCC or Clang** (`__aarch64__`, which includes Apple Silicon and Linux arm64): sets `FPCR.FZ` (bit 24) with
  `mrs` / `msr` for its lifetime and restores the saved value. That flushes subnormal results to zero.
- **Anything else is a no-op**, notably MSVC on Windows on ARM (it defines `_M_ARM64`, not `__aarch64__`) and 32-bit ARM.
  There the engine runs with the CPU's default denormal handling.
- **WebAssembly** has no flush mode at all; `PianoVoice::controlTick` zeroes any mode whose state is under 1e-20 once
  per control tick instead (`#if defined (__wasm__)`).
- The guard wraps `PetrichorEngine::process()` and the engine's event set-up paths. The plug-in's `processBlock` also
  holds `juce::ScopedNoDenormals`, JUCE's own guard, which this repo does not test on arm64.

To check on an arm64 machine (an Apple Silicon Mac, a Linux arm64 box, a Windows-on-ARM laptop):

1. Build the engine only (`-DPETRICHOR_ENGINE_ONLY=ON`) and run `./build-engine/PetrichorTests host`. The section "Host
   denormals" must report `subnormal samples 0` for weather off and on, and the late block's cost within a few percent
   of the idle engine's (the x86 numbers are x1.00 to x1.01). A ratio far above 1 means the guard did nothing there:
   on Windows on ARM this is the expected failure, and the fix is an MSVC branch in `DenormalGuard`.
2. Run the whole `PetrichorTests` (`0 failures`) and `PetrichorTests cpu` (pin to an idle core): the arm64 numbers are
   new, and the x86 limits (`kSetupBudget`, 7.5 s for 64 voices) may need their own reading.
3. Render the same notes on x86 and arm64 (`PetrichorRender --note <key> <velocity> <seconds> <out.wav>`) and compare
   them: they should agree closely and sound the same; the engine promises a bit-identical render only on one machine.

## 4. Real DAWs

Ableton Live, Logic Pro (AU), Reaper, Cubase, Bitwig Studio, FL Studio. For each, with the VST3 (and the AU in Logic):

1. **Load** as an instrument on a MIDI track; the editor opens at 1120 x 740 and plays from the on-screen keyboard and
   from MIDI.
2. **Automate** a few parameters (a 0 to 1 blend such as `rain_blend`, a dB control such as `master`, a skewed one such
   as `storm_distance`) from the host: the knobs follow, there are no clicks (the parameters glide with a 20 ms time
   constant), the host's display shows the values and units of `Parameters.h`.
3. **Save and reload** the project: the sound and every parameter come back (state version 1; a project saved before
   state versioning must load as it did), including after closing and reopening the editor.
4. **Offline bounce** (export): the bounce matches a real-time recording of the same project (the engine's output does
   not depend on block sizes), and two bounces are identical, because the engine is deterministic. The plug-in reports a tail of `max(66, 58 x Sustain) + Rumble Decay`
   seconds: check that the DAW's "include tail" option renders the held-pedal decay, and that Live's and Cubase's
   freeze work.
5. **Sample rate change**: switch the project between 44.1, 48, 88.2 and 96 kHz (and 192 where the interface allows) with
   the plug-in loaded: it must not click, crash or change pitch, and the notes must sound the same (the engine's tests null
   block sizes and rates against the 32-sample render).
6. **Buffer sizes** from 32 to 1024, and a tempo-synced MIDI loop with the sustain pedal (CC64) and the soft pedal (CC67).
7. **Several instances** (4 to 8) on one project, and the editor open on two of them at once.

Also note per host: whether it sends MIDI on all channels (the plug-in treats them alike), how it handles the 66 s tail on
the last note, and whether it grabs the computer keyboard while the editor has focus.

## 5. HiDPI and display scaling

The editor is a web view (WebView2 on Windows, WKWebView on macOS, WebKitGTK on Linux); the container renders it only
under Xvfb at 1x.

- Windows at 100 %, 125 %, 150 % and 200 % scaling, and with the window dragged between two monitors of different
  scale; macOS on a Retina display, an external 1x display and between them; Linux with `GDK_SCALE=2`.
- At each: the text is sharp, the knobs and the keyboard hit-test where they are drawn, the window opens at 1120 x 740 and
  resizes from 900 x 600 to 2000 x 1400 without clipping or a horizontal scroll bar, and the 30 Hz telemetry animation
  stays smooth.
- Open and close the editor 20 times (the Linux lifecycle test does this under a Debug build): no growth in memory, no
  leftover web-view processes.

## 6. Real-time scheduling under load

The container's checks are wall-clock best-of-5 on a pinned core (`taskset -c 3 PetrichorTests cpu`), not a real audio
callback. On the target machines:

1. A project with the plug-in at 44.1 kHz and the smallest stable buffer (32 and 64 samples), 64 sustained voices (hold
   a cluster with the sustain pedal), the default weather, and a second heavy plug-in or a browser playing video.
2. Watch the DAW's CPU meter and its xrun / dropout counter for 5 minutes, including the pedal lifting under the full 64
   notes and a CC123 (all notes off): the busiest block of these is the one to watch (the engine counts it in
   `getSetupPeak()`, limit `kSetupBudget`).
3. Pass: no xruns at 64 samples on a recent laptop CPU; at 32 samples record what happens. The reference on the x86 build
   machine: 64 sustained voices take about 6 s of CPU for 10 s of audio at 48 kHz (best of 5).
4. Repeat on arm64 and on a laptop on battery power, where the clock drops.

## 7. The web build in Chrome, Firefox and Safari

The Wasm engine is measured in node's V8 only (16 voices about 8x real time, 64 voices about 2x; renders null against
the native ones at -110 to -130 dB).

1. Build: `python3 Tools/web/build_web.py out/petrichor-web.html` (needs the wasm32-wasi toolchain, README "In a
   browser"), wrap the fragment in a document, open it from a local server.
2. In each of Chrome, Firefox and Safari (desktop, current release): the page loads without network requests, the
   computer keyboard plays, sound starts after the first click or key (autoplay policy), and the sustain pedal (Space)
   works. Note whether the AudioWorklet or the main-thread fallback runs, and whether Web MIDI exists.
3. Play a held pedal chord for 60 s at the default weather: no crackle, and the CPU does not climb (the symptom of
   subnormals in Wasm was a cost rising from 0.2 s to 1.4 s per second of audio within 20 s; the flush in
   `PianoVoice::controlTick` stops it, and V8 is the only engine that has been checked).
4. Compare one rendered note against `PetrichorRender --note` by ear and on a spectrogram.
5. Mobile Safari and Chrome on a phone, if the page is to be offered there: the same, with the output on speakers.

## 8. The blind listening test

Only a person can judge it: whether a listener can tell the instrument from the Salamander recordings it was fitted to.

1. Open the page: https://claude.ai/artifact/583cmCi8UqrwtW89qwsEV7 (built by `Tools/abtest/build_abtest.py`; it plays
   recordings and renders side by side, and the instrument itself never plays a recording). Use good headphones in a
   quiet room, and do at least 40 scored trials.
2. The page runs two-alternative forced choice ("which is the recording?") with hidden controls: the recording against
   the previous engine (which should be detected) and the recording against the recording (chance). The pass rule
   (`plans/piano-i-resynthesis.md`, B15): the recording against the previous engine is detected at 80 % or better (the recording against itself is chance by construction), and the real pairs are not
   distinguished (binomial p above 0.05).
3. Export the JSON the page offers and keep it with the release notes: it names every trial, so a failure can be traced to
   a key, a layer or a passage.
4. Repeat with a second listener if possible; the page's count, p-value and controls are the result, not a verdict.
