# H2a: the plug-in under test (stage H2 items 0 to 3)

Builder plan, round 1. Scope: plans/host-robustness.md H2 items 0, 1, 2, 3. The engine is untouched.

0. Scaffolding: CMake option `PETRICHOR_PLUGIN_TESTS` (default OFF) builds `PetrichorPluginTests` (Tests/PluginTests.cpp,
   a `juce_add_console_app` that compiles the plug-in's processor and editor sources next to the test). `Tools/host/
   check_h2.sh` (one PASS / FAIL line per item) and `Tools/host/run_pluginval.sh` (pluginval path from an argument or
   `PETRICHOR_PLUGINVAL`; strictness 10 under `xvfb-run -a`; log in out/pluginval/). pluginval's findings are
   information here; fixing them is H2b.
1. State: fixture Tests/fixtures/state_v0.bin saved from the unchanged code first (27 params at fmod(0.137 + 0.311 i, 1)).
   Root PETRICHOR + `stateVersion="1"` + `pluginVersion`. Load: header and length checked first (empty, truncated,
   random, wrong root change nothing), then each of the 27 ids set explicitly (missing, NaN, inf, text -> default;
   out of range -> clamped; unknown ids and newer versions ignored).
2. Hygiene: `reset()` -> `engine.reset()`, `setLatencySamples (0)`, tail = max(66, 58 x Sustain) + Rumble Decay (measured:
   59.5 s floor, 64 / 115 / 170 s at Sustain 1 / 2 / 3), asserted against a render; processBlock with 0 samples, 8192
   after 512, mono, zero channels: finite and allocation-free (a counting `operator new`).
3. MIDI: MidiBuffers through the processor compared bit for bit with the engine driven directly by the expected calls
   (written from the message bytes, as in testHostMidi); keyboardState merge; the editor's `uiNoteOn / uiNoteOff`
   (the native functions call them) and its destructor releasing held keys.
