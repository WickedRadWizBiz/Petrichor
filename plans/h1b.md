# H1b: denormals, MIDI, prepare() and reset() (stage H1 items 4, 6, 7)

Builder plan, round 1. Scope: plans/host-robustness.md items 4, 6 and 7; director decisions on item 6 keep today's behaviour.

1. Tests (Tests/HostTests.cpp, filter `PetrichorTests host`): testHostDenormals, testHostMidi, testHostPrepareReset.
   A Rig (engine + output) calls the engine as PluginProcessor::handleMidi does (CC64 / 67 at >= 64, 120, 121, 123).
   A test operator new counts allocations only while a flag is set (around process()).
2. Item 4: FTZ / DAZ cleared outside process(); 120 s tail at 44.1 kHz, weather off and on: no FP_SUBNORMAL sample, idle
   and exact zeros within 60 s (weather off), late block <= 1.5 x an idle engine's. arm64: FPCR.FZ in DenormalGuard
   (compile-checked with clang --target=aarch64; nothing here runs arm64).
3. Item 6 (keys 0-20 and 109-127 keep their true pitch; CC64 binary at 64; CC123 as today; weather survives CC120):
   - CC120: `PetrichorEngine::fadeSoundOff()` (the processor calls it): raised-cosine fade of the piano bus (voices, body,
     combs; not the weather) over 3 ms, per sample, ending on its own sample whatever the host's blocks, then allSoundOff().
     allSoundOff() stays the immediate clear (reset(), the existing test); a note-on inside the fade ends it at once.
   - Nyquist guard: no mode above 0.45 fs (was 0.49) in PianoVoice::strikeModel and the body's strike modes.
   - allSoundOff must silence the combs: SympatheticResonance::clear() also clears the input high-pass.
   - the rest of item 6 as the plan words it (CC64 values and jitter, CC67, CC121, V0, repeats, 64-voice stealing with 200 notes).
4. Item 7: prepare() restores the power-on state (pedals, noteCounter, dropRng, queued drops, fade; voice `uncorrected`,
   wind (mean, intensity, scale, state), rain (every field, the hiss high-pass)). Bit-identity of a mid-note prepare chain
   against a fresh prepare, character 0 and 1; allocation count in process() across 192k -> 44.1k -> 96k; reset() mid-chord.
5. README MIDI rows, AGENTS.md section 2 line. Verify: 0 failures, renders bit-identical to 9476374 (named exceptions), CPU.

Listed, not built: half-pedalling (continuous CC64), a MIDI channel filter, pitch bend, ignoring keys outside 21-108,
a CC123 that leaves sustained notes ringing.
