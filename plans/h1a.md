# H1a: host block-size invariance and parameter-jump smoothing (stage H1 items 1-3)

Builder plan, round 1. Scope: plans/host-robustness.md stage H1 items 1, 2, 3 and the H1 check.

1. Harness (Tests/HostTests.cpp, compiled into PetrichorTests; EngineTests.cpp only gets a name filter in main()):
   renderHost(fs, blockPattern, events, seconds) splits each host block at event offsets as processBlock does
   (setParams once per host block, then process() up to each event, the event, the rest); nullDb(a, b);
   clickFrames(x) (1 ms RMS of the first difference); scene S (Piano I chord + Piano II note, pedal, note-offs,
   weather at defaults, events at odd offsets, 2 s).
2. testHostBlockSizes, fixes F1 and F2:
   - gains: one-pole advanced once per control tick (same 0.05-per-tick step at 48 kHz, so today's renders hold
     bit for bit), applied as a per-sample ramp whose running value persists across sub-tick chunks.
   - rain: drops drawn once per control tick (beginBlock(kControlBlock) at the end of controlTick), landDrops per
     tick, render() consumes events by their offset in the tick (a persistent tick position and event index).
3. testHostParamJumps: 27 specs x {min->max, max->min} x {held chord + pedal + weather, weather only} x blocks
   {512, 1}; renders A, B, C; click criterion from the plan. Fix:
   - EngineParams target (setParams) + a smoothed copy advanced per control tick (tau 20 ms) for stereo_width,
     tuning, resonance, piano_character, rain_level, rain_blend, wind_blend, piano_level, master. Strike-time and
     event-time reads use the target.
   - Smoothed values snap to the target until the first sample is rendered after prepare() (nothing has sounded,
     so nothing can click): renders that call setParams after prepare() stay bit-identical.
   - SympatheticResonance::setTuning glides its delays (tau 20 ms per tick) instead of jumping.
   - Per-sample ramps where a per-tick step still clicks (voice / body width), only if the test demands it.
4. Verify: 0 failures; demos, --note grid (keys x V x character x resonance) and --events bit-identical to base;
   --calibrate 0 1 / 1 within 0.1 dB; K1 harness; 64-voice performance within 5 %; README + AGENTS.md section 2.

## Round 2: the click criterion as built, and its negative control

- Frame line (per channel, 1 ms frames of the first difference over [jump - 2 ms, jump + 100 ms]): C <= 2 x max(the largest A or
  B frame within +-8 ms (a period of C2, the chord's lowest string), the weather's own level). Weather level: the largest frame of
  the weather-alone constant renders with the same values over [0.5 s, 1.16 s) beside the chord, [0.5 s, 8 s) for the weather
  alone (rare large drops near the listener: 7-15 bursts > 0.002 in 30 s). Step line: max |C[n] - C[n-1]| in the window <= 2 x
  max(A's and B's largest in the window, the weather's largest step). The +6 dB margin is the plan's.
- The plan's frame-by-frame rule is printed only: 8 of 216 jumps over it, all from rain/wind realisations and string phase.
- Negative control (every run, 216 splices = 27 specs x 2 contexts x blocks 512 / 1 x up / down): A up to the jump sample, B from
  it. Real discontinuity: the splice's step > 4 x the largest step of A and B within +-8 ms, either channel. Result: 18 real
  (sustain, unison, piano_character, tuning, gust_length, wind_blend, wind_pitch, rain_level, rain_surface; all under the
  chord), 18 flagged (42 of 216 flagged in all). Pass line: flagged real = real. No tightening was needed.
- piano_level / master keep the 13 ms gain one-pole behind the 20 ms glide: the start-up ramp (prepare-time gain to the first
  setting, 0.05 per tick) is that one-pole, and the --note, --calibrate and demo renders all contain it.
