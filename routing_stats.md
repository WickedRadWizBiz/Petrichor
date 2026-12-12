# Routing stats (one line per finished item)
| item | class | start tier | final tier | rounds | spot-check |
|------|-------|-----------|------------|--------|------------|
| R1 research piano resynthesis | research, normal, judgment | Sonnet 5.5 medium | Sonnet 5.5 medium | 2 | pass (Opus 5.5 judge); network blocks deferred to section 8 |
| U1 lightning visuals | code, normal, visual | Sonnet 5.5 medium | Sonnet 5.5 medium | 2 | pass (Opus 5.5 judge); 2 optional minors fixed |
| B2 remove the thunder roll | code, normal, script | Sonnet 5.5 medium | Sonnet 5.5 medium | 1 | director verified (tests, grep, diff) |
| B1 baseline and harness | code, normal, script | Sonnet 5.5 medium | Sonnet 5.5 medium | 1 | director verified (cmp identical, score_all = gate) |
| B15 A/B page (page part) | code, normal, script + visual | Sonnet 5.5 medium | Sonnet 5.5 medium | 1 | director re-ran checks; trivial layout polish by director |
| B3 strings analysis + reference renderer | code, large, script | Opus 5.5 high | Opus 5.5 high | 1 | director re-ran the check (partials 0.61 dB) |
| B7 blob v2 + C++ loader | code, normal, script | Sonnet 5.5 medium | Sonnet 5.5 medium | 1 | director found a web-build defect (try/catch) and fixed it |
| B8 stereo string voice | code, large, script | Opus 5.5 high | Opus 5.5 high | 1 | director re-ran null test, tests, gate identity, latency |
| B4 treble + late tail analysis | code, large, script | Opus 5.5 high | Opus 5.5 high | 1 | director re-ran checks; engine integration found 2 failures (separate fix round) |
| B10 rumble aftertouch (+ B4xB8 integration) | code, large, script | Opus 5.5 high | Opus 5.5 high | 2 | director verified; round 2 for key scaling (user intent) |
| B5 global body bank | code, large, script | Opus 5.5 high | Opus 5.5 high | 1 | director re-ran gate + null test; rejected metric-shaped floor poles; check 2 carried to B6 |
| B6 strike modes + joint refit | code, large, script | Opus 5.5 high | Opus 5.5 high | 1 | director re-ran gate, C4, budgets, audit; diagnosed late misses as room noise; round 2 for C4 + A7 |
| B9 engine body (G) + strike pool (K) | code, large, script | Opus 5.5 high | Opus 5.5 high | 1 | director clean-built and re-ran null, tests, gate, correlation, web; found and fixed the gate render offset |
| B17 storm fuse: character, not level | code, large, script | Opus 5.5 high | Opus 5.5 high | 2 | director independent K1 harness caught the mono-sum miss; round 2 fixed it at the cause |
| B6 round 2 strike onset + G junk | code, large, script | Opus 5.5 high | Opus 5.5 high | 2 | director ran blob, null, engine gate; A7 carried |
| Critic: analysis code review | review, large, read-only | Sonnet 5.5 high | Sonnet 5.5 high | 1 | found soft-layer blow-ups the gate cannot see; director confirmed in the engine |
| B12 off-anchor keys + velocity | code, medium, script | Sonnet 5.5 medium | Sonnet 5.5 medium | 1 | off-anchor pass; velocity check moved to B19 |
| B11 release, dampers, pedal | code, large, script | Opus 5.5 high | Opus 5.5 high | 2 | R3 rescoped to B18 in round 1; director re-ran build, tests, audit, R1-R3, k1v, Piano II passages; merged |
| B19 every velocity holds | code, large, script | Opus 5.5 high | Opus 5.5 high | 3 | stopped at the cap; director re-ran build, tests, gate, R1/R2, k1v, Piano II, full velocity scans vs main; merged as net gain, rest to B20 |
| B18 release string resonance | code, large, script | Opus 5.5 high | Opus 5.5 high | 1 | director re-ran build, tests, audit, R1-R3, held notes, Piano II passage, k1v, CPU and release-block timing; merged |
| B20 between layers, off anchors | code, large, script | Opus 5.5 high | Opus 5.5 high | 3 | director re-ran build, tests, gate, R1-R3, Piano II, k1v, CPU, 12-key velocity scans vs main and vs round 2; merged both rounds; strict test in the suite |
| B21 note decay vs recordings | code, large, script | Opus 5.5 high | Opus 5.5 high | 3 | stopped at the cap: the director's new band regression scan caught 65 band losses the gate and D1 missed; director spot-checked them independently; merged the tools only, model parked; taken to the user |
| B21b decay without losses | code, large, script | Opus 5.5 high | Opus 5.5 high | 2 | round 1 attributed B21's losses change by change, kept one (strings noise rule) with 9 losses; director scored the scan under a second gain (no verdict changed, scan kept); round 2's onset hold removed the losses; director re-ran every pass line from a clean build plus own spot check; merged |
| H1a host block sizes, smoothing | code, large, script | Opus 5.5 high | Opus 5.5 high | 2 | round 2 added a negative control (hard splices must be flagged: 18 of 18); director re-ran tests, 146 renders, demos, calibrate, K1, CPU, and ran the new jump test against main's unsmoothed engine (fails on stereo_width only); merged |
| H1b denormals, MIDI, prepare | code, normal, script | Sonnet 5.5 medium | Sonnet 5.5 medium | 1 | director re-ran tests, 146 renders, demos, calibrate, K1, CPU; merged |
| B13 calibration, per-layer levels | code, normal, script | Sonnet 5.5 medium | Sonnet 5.5 medium | 2 | round 1 missed two anchors by 0.1 dB; round 2 added a measured per-layer level calibration; director trial-merged onto H1a + H1b and re-ran every pass line from a clean build; one D1 cell lost (a decay-shape error the level had masked), accepted and carried; merged |
| H2a plug-in state, hygiene, MIDI | code, normal, script | Sonnet 5.5 medium | Sonnet 5.5 medium | 2 | director review: reset() deferred to the audio thread (round 2); director re-ran a clean plug-in build, plug-in tests, pluginval 10, Standalone; found the allocation counter blind to malloc (to H2b); merged |
| H2b plug-in automation, editor, alloc | code, large, script | Opus 5.5 high | Opus 5.5 high | 1 | director re-ran a clean Release + Debug plug-in build, check_h2 items 0-6, all sections (737 checks), pluginval 10, Standalone; own mutation (malloc in processBlock) caught by the counter; merged |
| H1c CPU spikes | code, large, script | Opus 5.5 high | Opus 5.5 high | 1 | Sonnet 5.5 high critic (100 scenes vs main, alloc counter, valgrind): pass, one minor (accepted); director re-ran tests, host, 528 singles, calibrate, demos, k1v, R1-R3, cpu on core 3, CPU, Wasm build; a load-sensitive denormal timing fixed on main; merged |
