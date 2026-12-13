# S1 round 2: fixes from the critics (2026-12-13)

Base: worktree branch `worktree-agent-ad887416a0994ebef` at 7247d10. Round 1 passed the spec critic (no blockers) and
got `fix_needed` from the correctness critic (1 blocker, 1 major, minors). The engine, the law and the state loader
were found correct (160 fuzzed scenes bit-identical across block sizes, follow 0 and weather-off bit-identical to the
base, the law within 4.3e-5 of a float64 simulation). This round fixes what was found; it changes no sound.
Ordered tasks (P1 list written by the director; builder: one Sonnet-class builder).

## F1 (blocker) Audio Unit parameter order
JUCE sorts AU parameters by version hint, then by a hash of the id (`juce_AudioProcessorParameter.h:70-97`,
`juce_audio_plugin_client_AU_1.mm` around 2295). With every hint 1, `storm_follow` lands at AU index 7 of 28 and
shifts 20 existing parameters in Logic and GarageBand. Fix in `Source/Plugin/Parameters.h` (the layout, line ~115):
the 27 original ids keep hint 1; a parameter added later takes the state version it arrived in, read from
`kLegacyValues[].sinceVersion` (`storm_follow`: 2). One helper `versionHintFor (id)`; no second table.
- Plug-in test (`Tests/PluginTests.cpp`, state section): every parameter's `getVersionHint()` is 1 except
  `storm_follow` = 2 (check how JUCE 8.0.9 exposes the hint on `AudioProcessorParameter`); and a comment why.
- Docs: `AGENTS.md` directive 5 ("`ParameterID{id, 1}`") and the README's saved-state text say: the original 27 have
  hint 1, a later parameter takes its state version as hint, and why (AU order in Logic/GarageBand).

## F2 Parameter-jump click tests run at the default follow again
Round 1 set `stormFollow = 0` in `runParamJumps` (`Tests/HostTests.cpp`) and `runHostAutomation`
(`Tests/PluginTests.cpp`) for every case but the `storm_follow` jump, because the click allowance is measured from
weather-alone renders that play no notes, while the test chord raises the rain (the critic reproduced it:
"turbulence max -> min, jump at 1.216 s: ch 0 frame +89 ms: 0.0135 > 2 x 0.00623", a rain drop; passes with rain
level 0). That hides the other 27 jumps from the raised storm. Fix: keep the scenario at the default follow (0.5) and
give the weather-alone reference the same storm: render it with `stormFollow = 0` and with its wind speed and rain
rate (whatever values that render uses, including the jumped ones) passed through `atmos::stormFollowWind/Rain` with
the test's follow and the activity A at the jump time, read with `getPlayingActivity()` from a probe engine that
plays the same notes up to that time. Remove the `stormFollow = 0` lines added in round 1 from these two tests. The
click limits themselves do not change. If a jump still fails, report it with its numbers (which frame, which bus);
do not add an exemption without the drop-draw evidence the existing `rain_follow` note has.

## F3 CC120 check against a control
The round-1 check `raised > rain - 1.0` would pass if CC120 dropped the raised weather back to calm. Replace it: two
runs with the same notes, one with CC120 mid-run and one without; after the CC120, `telemetry.windSpeed` and
`rainRate` (and `getPlayingActivity()` where the test has the engine) are equal in both (bit-equal if the engine
allows, else within 1e-6 relative), over the next 2 s. Keep the original "weather keeps sounding" check, and run it
at the default follow again if F2's approach makes that possible (else say why not).

## F4 On-screen keyboard notes raise the storm
Plug-in test: eight `queueUiNoteOn` notes (V100) read in one block raise the telemetry wind speed and rain rate
against a no-note control, and render bit-identically to the same eight notes sent as MIDI at sample 0 of that block.

## F5 K1 and repeated notes
The dense K1 run leaves out C4 because a re-struck sounding key interferes with its own ring. The director measured
(probe `scratchpad/s1d/rep.cpp`, keys 36/48/60/72/84, an 8/s tremolo and 2/s repeats, 300 ms frames against the calm
render): fused wind at follow 0 and 0.5 moves single frames by 1.6–8.5 dB (rms 0.9–3.8), and so does a calm piano
retuned by 2 or 4 cents with no storm at all (0.9–11.8 dB, rms 0.4–4.2); the whole passage's level stays within
+0.9 / −0.5 dB (one case +2.5 dB: C4 tremolo at follow 0.5), the retuned calm piano within ±1.1 dB. So it is the
phase at which the new strike meets the ring, not a level change by the storm; K1 is a single-strike guarantee.
- `Tests/EngineTests.cpp`, in the new storm-follow test: a comment at the dense run saying why C4 is left out, and a
  new check "repeated notes do not swell": the 8/s V100 tremolo (0.1 s holds, 4 s, rendered 6 s) on keys 36, 48,
  60, 72, 84 with the wind fused (wind blend 1, rain level 0, air 0) at follow 0 and 0.5: the whole passage's energy
  within 4 dB of the calm render (wind speed 0), and print the worst single frame as information.
- README "Known limits": one bullet with the numbers above ("Repeated notes under fused wind").

## F6 Text
- `frontend/src/params.js`: `storm_follow` short label "Storm Follow" (it sits beside Piano Follow's "Follow");
  description: "at full" before the ×2 / ×10 figures; the Wind group's `long` text gets a clause that Storm Follow
  (in the Rain panel) raises the wind with the playing. Keep `params.js` equal to `Parameters.h`.
- README: the `windSpeed` / `rainRate` telemetry rows say the readout includes gusts and the rain–wind coupling, so
  single readings can pass 30 m/s and 150 mm/h (the caps apply to the mean values); the `wind_speed` and `rain_rate`
  parameter rows say Storm Follow raises them with the playing.
- `python3 Tools/check_docs.py` ALL PASS.

## Verification (in order; cores 0,1)
```sh
cmake --build build-engine --parallel 2                      # 0 warnings
./build-engine/PetrichorTests                                # 0 failures (run alone: it has a wall-clock check)
./build-engine/PetrichorTests host                           # 0 failures, jumps at the default follow
# follow 0 demos, the 180 weather-off singles and both calibrations: still identical to the base (as in round 1)
python3 Tools/check_docs.py                                  # ALL PASS
(cd frontend && npm run build)
PETRICHOR_JUCE_DIR=... PETRICHOR_PLUGINVAL=... JOBS=2 CPUS=0,1 bash Tools/host/check_h2.sh   # items 0-6 PASS, 0 warnings
python3 Tools/web/build_web.py ... && python3 Tools/web/check_wasm.py                        # 0 failures
```
No engine source changes in this round (only `Source/Plugin/Parameters.h`, tests, docs, frontend text): if one turns
out to be needed, stop and report first.
