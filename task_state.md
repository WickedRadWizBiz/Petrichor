# Task state — Piano I resynthesis, thunder, lightning (work-intake job)

## Objective
Piano I fully synthesized yet indistinguishable from the Salamander C5 recordings; thunder only shapes the
first hammer hit plus a subtle rumble "aftertouch"; lightning visuals reworked.

## User decisions
- 2026-12-10: Piano I fully synthesized — no sample playback; reference = Salamander Grand Piano V3 recordings.
- 2026-12-10: Thunder = the first hit (thunder-like strike) + a rumble "aftertouch" on the hammer; not overbearing by default.
- 2026-12-10: Lightning "can be random though it should be off in the distance and striking the ground up front".
- 2026-12-10: Brief approved (done = blind A/B page + 1/3-oct <= 2 dB, partial envelopes <= 1.5 dB, tests 0 failures,
  thunder rumble >= 20 dB under the note at defaults, C4+ hear only the strike); process files committed with the work.
- 2026-12-12: B13 onward in loops "until this behaves more like a flagship VST product from a major company"; brief
  (rewriter Opus 5.5 high): B13 as planned, then engine host robustness (every sample rate and block size, no clicks
  on parameter jumps, denormals, CPU spikes, MIDI edge cases), then the plug-in (state round trip with a version tag,
  pluginval strictness 10 headless), then B14-B16. User: no new product features for now (no presets, bypass
  parameter or pitch bend).

## Classes (logged before round 1)
- R1 research (methods, sources): non-code, normal, check judgment. Generator Sonnet 5.5 medium, judge Opus 5.5 medium.
- U1 lightning visuals: code, normal, check visual. Builder Sonnet 5.5 medium, judge Opus 5.5 medium.
- P1 plan (Piano I resynthesis + thunder): planner P4 Fable 5.2 high (open problem: "indistinguishable" synthesis).
- B* build items: from the plan.

## Environment notes
- No ~/.claude/agents files and no Codex: generic subagents with models set per call (effort not settable); final
  second opinion = Opus 5.5 high instead of Codex.

## Done
- Audit measurements (see research/audit-2026-12-10.md).

## Log
- R1 round 1 (Sonnet 5.5): fix_needed from judge Opus 5.5 (no blockers; 3 majors: two unquoted "findings", coverage gaps
  — release/damper/pedal noise, undamped-string sympathetic ringing, body/room ring-down, unsampled keys; thin JNDs,
  stereo, piano noise model). Critic named plan_tier P2 -> P2 planner (Opus 5.5) scopes round 2 before fixing.
- U1 round 1 (Sonnet 5.5): fix_needed from judge Opus 5.5 (1 major: Keyboard.jsx "thunder after X s" readout; minors:
  dead code, stale comments, strong-wind interval 2.4-8 s, forced straight-bolt screenshot). Critic named plan_tier P1
  -> P1 planner (Haiku 5.5) writes plans/u1-round2.md, then builder round 2 at the same tier (fewer blockers).
- Committed 05f4325 (audit, research round 1, compare tool, --note render, UI round 1) per the stop hook.

- R1 round 2: pass (minors only: undamped strings near F#6 per region.txt ampeg_release; re-measure with sympathetic combs on;
  small quote/number fixes). Done; minors handed to the planner as notes. Literature gaps (JNDs, stereo, piano noise model)
  remain because the session network blocks arxiv/doi/pubmed/aes/dafx — environment limit, not re-run.

- U1 round 2: pass (judge Opus 5.5; minors only: unused SPEED_OF_SOUND export, dead stormDistance read). Both carried
  into the next commit. U1 done.
- Prototype saved under research/prototype/ (ESPRIT multi-component fit: low/mid works, attack, late tail and treble do not).
- P4 planner (Fable 5.2) launched: writes plans/piano-i-resynthesis.md from the audit, research and prototype.

- P4 plan received (Fable 5.2, 16 build items B1-B16), saved by the director to plans/piano-i-resynthesis.md (the
  planner's tools were read-only). Director review: accepted. Two decisions carried in it, reported to the user:
  everything gated is deterministic modes (a noise model cannot pass the 2 dB cell metric), and Piano I takes the
  recorded tuning and key balance (AGENTS directive 8 changes at B13/B16). Baseline = commit 38186b9 by hash (no tag push).
- Re-measured with the combs on (resonance 0.5): all 15.66 dB, partials 7.13, spread 4.7 (audit file). Combs barely help.
- Classes: B1 code, normal, script (no model judge; director verifies). B2 code, normal, script (tests; director verifies).

- B2 round 1 (Sonnet 5.5 medium): done. Director verified: build clean, 69 checks 0 failures, no roll names left,
  test change replaces only the removed behaviour (bit-identical renders with rumble controls 0 / 0.5 / 1 and decays
  0.5 / 3.5 / 12 on keys 21-72; pitch independent of rumble, no sag). Calibrate unchanged (builder's before/after).
  Note: the builder ran git stash/pop mid-run; B1's files survived (checked).

- B1 round 1 (Sonnet 5.5 medium): done. Director verified: the refactored gate's output is byte-identical to the
  pre-refactor gate (cmp, resonance 0.5, build-baseline); score_all on the 8 gate keys reproduces the gate means exactly.
  Numbers: gate res 0 = 15.91 / 7.10 / 4.7 (audit reproduced); res 0.5 = 15.66 / 7.13 / 4.7; score_all 30x4 = 22.1 /
  7.9 / 6.9; floor 1 (recording noise) 0.21 / 0.04 dB; floor 2 (ideal noise model) 5.00 / 8.59 dB -> Fact 1 holds.
  The gate runs in about 10 s.
- Critic policy for the analysis items (director decision): B3-B6 checks are scripted (Python gate, final authority);
  one Sonnet 5.5 high critic reviews the analysis code after B6 (correctness, "no recorded audio" rule) instead of a
  model judge each round; the Opus 5.5 high second opinion runs at B16.

- B3 started (Opus 5.5 high, builder-heavy): strings analysis A0-D#5, reference renderer. Class: code, large, script.
- B15 page part started early (Sonnet 5.5 medium; depends only on B1): page, pipeline, checks with today's engine as
  placeholder synthesis; final stimuli after B11/B14. Class: code, normal, script + user judgment.

- B15 page round 1 (Sonnet 5.5 medium): done; check_abtest 27/27 (director re-ran: pass), tests 69/0. Director polish
  (self-check, trivial): the phone results table overflowed its card and broke numbers; now wrapped, percentages
  unbroken, interval "34-66 %"; subtitle "Lite build." Re-checked 14/14 and looked at the phone screenshot.
  Final stimuli and the user's judgment come after B11/B14.

- B3 round 1 (Opus 5.5 high): pass. Director re-ran score_all (render_model.py, 6 keys, res 0.5): partials 0.61 dB
  (target <= 2.0, worst note 1.52), third-octave 9.31 (baseline 15.66; body not modelled yet), spread 0.3 dB.
  Model files hold only poles/amplitudes (npz arrays listed); the renderer loads only build-analysis/model.
  Builder: 2 s-end residual C2 -20.7/-14.9, C4 -17.8/-22.1 dB (target <= -8); 19 anchors partials 0.56 dB;
  171 s for 19 keys; deterministic. Plan departures logged in the builder's lessons (weighting saturates 75 dB below
  peak, per-segment order selection, time-domain layer alignment, integer layer centres; ESTER unused).
  Open for later items: A0 soft-layer onsets (B12), bass near the 320 cap, attack 0-50 ms (B6), v1->v2 6 dB step (B12).

- B4 started (Opus 5.5 high; code, large, script) and B7 started (Sonnet 5.5 medium; code, normal, script). B7 reads a
  frozen model snapshot (scratchpad/model-snapshot, 19 anchors) so B4's regeneration cannot change its input; B7 adds
  PianoModel beside PianoHybrid (engine unchanged until B8).

- B7 round 1 (Sonnet 5.5 medium): pass after a director fix. Director verified: build clean, 1149 checks 0 failures,
  audit PASS (0.55 MB, 19 anchors), --calibrate 0 and 1 byte-identical to the baseline build. The builder could not run
  the web build (wasm32 libc++ missing in this container); the director installed the Ubuntu packages (wasi-libc,
  libc++-18-dev-wasm32, libc++abi-18-dev-wasm32, libclang-rt-18-dev-wasm32) and found a real defect: PianoModel.cpp
  used try/catch, which the web build (-fno-exceptions) rejects. Removed (it only guarded the one-time load's
  allocation, as PianoHybrid does not); web build now passes (2.6 MB page).

- B8 started early (Opus 5.5 high; code, large, script): its dependencies B2 and B7 are done; it uses the committed
  19-anchor blob and the frozen snapshot for the Python null test, so it does not wait for B4. After B4, the blob is
  regenerated and B8's null test re-run with the treble.

- B8 round 1 (Opus 5.5 high): pass. Director verified: build clean; 1157 checks 0 failures; perf 2.6x real time
  (64 voices, all weather); null_test.py PASS (engine vs Python snapshot worst -63.3 dB; Piano II vs baseline
  -123.6..-127.6 dB); engine score_all 6 keys partials 0.65 (Python 0.61); the gate's output on the baseline
  renderer is byte-identical after B8 trimmed analyse_salamander.py; all importers load; note-on to sound 0.33 ms
  (the null test's 5-12 ms lags are the Python renderer's onset pre-roll, not engine latency); web build passes.
  Deviation accepted: the strike is the fitted state at the onset sample plus a drive by (force - measured pulse),
  regularised (eps = 0.2 x smooth gamma spectrum); identical at defaults, avoids blow-ups in the pulse's nulls.
  Also fixed by B8: sympathetic combs were 4-15 cents flat (loss-filter delay understated).
  Follow-ups: B13 - demos 2-10 dB louder (03/04 reach the soft knee), fused rain 2-5 dB louder vs the dry note,
  mid-morph level dip (A1 -8 dB at c = 0.5), hardness revoicing can boost a partial up to x14.5 in pulse nulls
  (check a hardness sweep is smooth); B11 - very slow weak modes keep undamped voices alive (CPU, stealing);
  B16 - stale docs listed by B8 (residual/250 ms/mu-law, two-mode, kMeasuredTrimDb, PianoHybrid, directives 8-9,
  formula rows, damper, key pan, --note args, comb comment). Key balance: recorded (decision in the plan; user told).

- B10 started (Opus 5.5 high; code, normal-large, script): rumble aftertouch through the voice's force path.

- B4 round 1 (Opus 5.5 high): pass on its own checks. Director re-ran with render_model.py: gate keys partials 0.60
  (<= 1.4), worst A7 1.58 (<= 2.5); all 30 partials 1.62 (<= 1.8; 0.75 without C8); B3's six 0.34 (<= 0.8).
  Third-octave on the gate keys 17.6 (strings only; treble lacks body energy -> B5). 30-key build 604 s.
  Known gate limitation (not changed): for C8 and the v4 layers of D#7/F#7 the gate's level gain is set by room noise
  (39-125 Hz) - information keys only; revisit only if it reaches a gate key.
- Integration B4 x B8 (director): with the 30-anchor blob (0.86 MB, audit PASS) the engine fails one test (crack
  "heard through the string" onPartials/total > 0.8) and null_test (C2 v124 -40.0, D#5 v124 -34.6 dB). Reproduced in
  an isolated worktree build (so not B10). Diagnosis so far: residual only in the first 20 ms (-27 dB; after -50 dB);
  not the soft knee (peaks <= 0.58), not modes > 14 kHz (none), no growing modes, gain fitted; the failing keys are the
  ones with a strong fast mode (decay > 100/s) that is loud at v16 but near-silent at v8 (C2 3395 Hz, D#5 7295 Hz) -
  suspect a voice-side rule that judges modes by a soft-layer or v10 reference (trimming/energy). Perf with the 30-key
  blob: 1.9x real time (more keys at the 320 cap). The committed blob stays 19-anchor until a fix round (after B10,
  which owns PianoVoice now). B10 was told the working-tree blob was swapped for ~15 min.

- B5 started (Opus 5.5 high; code, large, script): body bank analysis, Python only (blob written to scratch, not to
  Source/, while B10 builds).

- B10 round 1 (Opus 5.5 high): checks pass per the builder; director verified 1233 checks 0 failures, null_test PASS
  vs the matching 19-key snapshot (-63.3 dB), perf 2.2x. Accepted departures: per-partial tones (random phase,
  HP1/LP2-shaped) instead of white noise (noise scattered the open-loop level by ~16 dB strike to strike); only modes
  within 40 dB of the strongest. Rejected: key gain 0.75 + 0.25w (nearly flat A0-B3) - the user asked for influence
  that grows toward the lowest keys; the plan's check 1 wrongly demanded presence at A3. Round 2: pure w, check 1
  revised (<= -20 dB below C4; present at A0/E1; monotone fall from A0 to A3).
- Integration fix (B4 x B8) handed to the same Opus agent after its round 2 (it knows the voice code); frozen inputs:
  scratchpad/piano_model_30.bin and scratchpad/model30-snapshot (verified to reproduce the blob byte for byte).

- B10 round 2 + integration (same Opus agent): pass. Director verified with the 30-key blob installed: 1623 checks
  0 failures; null_test (8 gate keys x V60/V124, model30-snapshot) worst -67.0 dB, Piano II pass; engine gate:
  partials 0.67, third-octave 16.22 (attack 17.15 early 15.54 late 15.98), spread 0.1; perf 1.9x (>= 1.3x).
  Rumble (pure w): rumble vs note at V80 A0 -28.3, E1 -31.4, A1 -33.3, E2 -36.5, A2 -40.9, E3 -49.5, A3 -61.5 dB;
  <= -26.9 dB everywhere below C4; bit-identical from C4 up. Root causes: the null failures were the Python
  reference's WAV writer clipping at 1.0 (the model's V124 attack overshoots full scale: C2 1.20, D#5 1.23, A7 2.48
  unclipped = 3.7-9.4 dB above the recordings) -> in-process float reference + -12 dB master headroom; the crack test
  checked energy against a harmonic grid, which real inharmonic partials break -> now against the voice's own mode
  frequencies (>= 95 % within 0.5 %, windows <= 25 % of the spectrum; stricter, not weaker). null_test.py waits for
  B5's commit (it calls render(..., body=False), which only B5's model.py has).
  For B6: the model's attack overshoots the recordings at high velocity (+9.4 dB at A7 V124): strings fitted from
  ~20 ms extrapolate back to the onset; treble partials really build up over 20-25 ms. B6 must model the build-up.
  For B13: --calibrate 0 spans -48.8 to -24.6 dB with the recorded balance (24 dB) - check how it is measured and
  bring the spread to the user if it stays that wide.

- B5 round 1 (Opus 5.5 high): class G built - 965 pooled-ESPRIT body poles + 59 confirmed undamped-string seeds
  (1024 counted) + 25 "noise-floor" poles; velocity rank-1 (free4 only 0.09 dB better: rank-1 kept by the plan's rule);
  blob 1.13 MB, audit PASS (scratch only, not installed). Director re-ran: Python gate 8 keys with all poles = attack
  3.72 early 1.81 late 1.72 (all 2.42), partials 0.60, spread 0.1 (reproduces the builder's run); null_test PASS
  (model30-snapshot, worst as before; Piano II -123.6..-127.6 dB).
  Director REJECTED the 25 floor poles: they are undamped cosines placed on the gate's own STFT bins (multiples of
  46.875 Hz), one per gate band - they score the room-noise-only cells by construction and would sound as a faint
  steady chord, not as room hiss. Without them: attack 3.78 early 2.33 late 5.62 (all 3.91) - late fails <= 3.5, and the
  loss sits where the recording holds only its room hiss (C6 late 2 -> 10-18 dB, A7 -> 6-8, A4/D#5/F#3 soft layers
  -> 6-10; A0, C2 unchanged). Room hiss is about -68..-79 dBFS (peaks -8..-12 dBFS). This is the plan's "gate floor"
  risk: the score is reported beside the floor and the user decides (instrument clean vs a sampler-like per-voice room
  hiss, which the gate scores 5-9 dB off by construction, Fact 1). Default meanwhile: clean (no room tone).
  Check 2 (C6 v8 79-800 Hz at 0.64 s within 3 dB): FAIL as written (single frame 7.5 dB; the recording itself jitters
  2-5 dB frame to frame); 0.2 s power means 18/20 cells within 3 dB, worst -3.9 dB. Carried to B6's joint re-solve.
  Accepted forward to B6 with: refit without floor poles; per-cell diagnostic splitting the late error into
  room-noise-only cells vs cells where the piano is >= 6 dB above the room; inspect/cap the 6 poles with T60 > 20 s
  (63.9/66.6/72.6/120.5/144.8 Hz look like room hum excited per strike; 9166 Hz at 138 s is unphysical).

- B6 round 1 (Opus 5.5 high): class K strike modes (ESPRIT + build-up companions, band-domain weighted LS, 16 stored
  layers, <= 64 per key, 128 from F#5), G refit without floor poles (room lines removed, T60 cap per band from the
  strings' late T60, 9166 Hz pole clipped), free4 G velocity form (measured better than rank-1: attack 1.89 vs 2.17),
  block-coordinate joint step, STRK blob section (2.15 MB, audit PASS). Director re-ran: gate8 attack 1.86 early 1.89
  late 6.04 (all 3.26), partials 0.56, spread 0.2 (reproduces); C4 9/16 (reproduces: A7 v12 RMS +3.7/+4.1 dB, A4 v12/16
  +1.9/+2.0, C6, C2 v12 peaks); budgets and caps OK; audit PASS.
  Director diagnosis of the late window (band levels over time, model vs recording, A4/C6/A7 v8): every band that holds
  a partial matches within about 1 dB to 4 s; the misses are bands without partials, where the recording sits flat at
  its room level (e.g. C6 v8 79-200 Hz at -70..-80 dB from 1.2 to 5 s, then the fade-out drops it 10-15 dB, which is
  where the gate's 5th-percentile floor lands). So late-window and C5 failures are room noise, not piano. C5 retired
  (it chases room noise). B6's piano/hiss split uses a minimum-statistic hiss level, which counts noise as piano in
  narrow low bands: to be redone with a mean room level.
  Verdict: C1, C6 pass; C2/C3 late = room (verified); C4 is a real miss (attack level in the first 50 ms) and A7
  early/attack (between-partial bands 3-7 dB hot at 0.5 s) is a real miss -> round 2 on those. The official gate
  <= 2.0 cannot be reached by any honest model (clean: room cells ~11 dB off; seeded hiss: ~5 dB off, 2.18 on gate8)
  -> acceptance criterion goes to the user with the room-tone decision.

- USER DECISION (2026-12-10): room tone option A - Piano I stays clean. Acceptance (a) becomes the gate's third-octave
  metric over piano cells (recording >= mean room level + 6 dB, diag_cells v2) <= 2.0, official number reported beside
  it; partials <= 1.5 and spread <= 1.0 unchanged; the blind A/B stays the final judge. Plan section 0 updated.

- B9 round 1 (Opus 5.5 high, own worktree): PianoBody (G bank, 1024 poles x L/R; K pool, 1024 slots; delayed
  onsets; absorption, hardness, re-contact taps, never the crack; skipped at c = 1), PianoModel reads GLOB/STRK, the
  B6 blob installed. Director verified from a clean build: 0 warnings; 1659 checks 0 failures; null S+G+K vs Python
  worst -57.8 dB (A7 V124), strings-only still passes; Piano II -123.6..-127.6 dB; L/R correlation A0 and C5 within
  0.010 of the recordings; web build OK (3.6 MB). Perf 1.8x real time (builder; GCC needed `#pragma GCC unroll 1`).
  The perf test failed once while three heavy jobs shared the 4 cores (passes otherwise): B14 measures on an idle box.
  Director found and fixed a measurement bug: PetrichorRender --note started the sound at sample 0, so the gate's
  "3 ms before onset" trim was clipped and every engine render sat ~2.6 ms late against the recording (A0 v8 attack
  1.43 -> 0.64 dB with a lead-in). --note now writes 10 ms of silence first (the engine is not run during it, so its
  output is unchanged); null_test.py drops it. Engine gate now equals the Python gate: resonance 0 attack 1.88 early
  1.89 late 5.91 partials 0.56 spread 0.2 (Python 1.86/1.89/6.04/0.56/0.2); resonance 0.5: 1.91/1.94/6.00/0.61/0.2.
  All earlier engine-gate numbers (B8, B10, audit) carried this ~2.6 ms offset.
  Verdict: pass. Carried: K not transposed off-anchor (B12 listens); body ignores the damper (B11); per-strike body
  cost could halve (B14); the voice's own 8-lane loop has the same GCC unroll problem, 2.6x faster with the pragma (B14);
  --calibrate 0 now -24.8..-43.8 dB (B13).

- USER REPORT + DECISION (2026-12-10): "the note swells a lot in volume"; wants the storm to shift other
  characteristics slightly instead; rumble: "Modulate, add nothing". Director measured the cause: fused rain (drops +
  hiss re-excite the modes: +15-25 dB over the natural decay within 1-2 s) and wind fuse timbre (+-2-6 dB in the bass);
  the rumble force is < 0.2 dB. New item B17 (plan 2.10): every fused storm effect becomes level-neutral modulation.

- B17 (Opus 5.5 high, own worktree), 2 rounds. Round 1: rumble force removed (sag 20 cents and darkening 0.45 x
  D m(t), D = mix (0.6 + 0.4 d) w); rain drops/hiss/patter AM removed (40 ms detune kicks per drop, in band); wind
  timbre and darkening held to open-loop predicted cluster power. Director's independent harness (2 s of weather
  first, gust length 2 in the max set) failed K1: 1.25 dB defaults, 2.99 dB max, all from the wind timbre. Round 2:
  the hold was on 0.5(L^2 + R^2), not the mono sum; now separate mid/side gains (side clamped to mid x [0.5, 2]);
  wind bend onset a 250 ms smoothstep. Director re-ran from a clean build: 0 warnings; 1547 checks 0 failures;
  K1 (director k1v, 14 keys x 3 vel, 300 ms frames) defaults 0.84 / 0.86 dB (strike off/on), max 1.05 / 1.08 dB;
  K2 rumble A1 v80 sag 4.2 cents (partial 1 5.0), > 8 f1 -3.5 dB, mix 1 x2.00/x2.12, keys 60/72/84 bit-identical
  to mix 0; rain 1.35/1.24/0.63 cents RMS (A1/A2/A3); wind pitch 9.17 vs 9.18 cents RMS; K3 24 bare WAVs (I and II)
  byte-identical; ids/ranges/defaults unchanged (params.js desc/long only); web build OK, played headless.
  Swell harness before -> after (A1 / C4 v80): rain fuse +24.7 / +27.3 dB -> 0.4 / 0.1 dB; wind +-4.4 / +-1.8 ->
  +-0.6 / +-0.4 dB. Verdict: pass, merged (de9fb4e). Carried: the overlay layers (audible rain/wind; rain "Piano
  Follow" rises with each note) still make the tail louder at defaults (by design, not the note); referenceEnergy
  has no reader (B16 cleanup); rain kicks against the unbent K modes cost A6 v120 -0.66 dB in its first frame at max.

- B6 round 2 (Opus 5.5 high, main tree). Causes found: (1) the layers' onsets (the gate's 1 % crossing) sit 1-17 ms
  before the hammer's strike, so S and G, fitted from 20 ms / 5 ms and extrapolated back, rang at full level before
  the strike (fix: time-domain LS over K's first 50 ms, td_weight 4, and build-up companions for the 16 strongest G
  poles); (2) G "junk": gate gains compounded across body and joint stages, up to +91 dB in unscored treble cells
  (fix: one-sided excess term for unscored cells, joint refit on plain LS amplitudes, excess_hold 3). Also fixed:
  strike_hash ignored G amplitudes, so round 1's post-joint strike pass never ran. v2 room split (room2.py) done.
  Director verified on the final model: gate8 (Python) attack 1.70 early 1.93 late 6.03 partials 0.59 spread 0.2
  (round 1: 1.86/1.89/6.04/0.56/0.2); piano cells (v2) attack 1.65 early 1.36 late 1.25 (pass line 2.0; room cells
  5.61/5.07/10.92); first 50 ms 16/16 within 1.5 dB (worst 1.16; round 1 9/16); budgets 0 over, G 1024 poles (965/59)
  max T60 23.97 s; blob 2.15 MB audit PASS, verify 0.005 dB, layout identical. Installed; engine clean build 0
  warnings, 1547 checks 0 failures; engine null vs Python worst -57.0 dB, Piano II -123.6..-127.6 dB; engine gate
  attack 1.74 early 1.93 late 5.89 partials 0.59 spread 0.2.
  Verdict: pass. Carried: A7 piano cells attack 2.7-3.2 / early 3.1-3.9 (limit 2.5; the shared G pole set cannot
  follow A7's decay, three attempts; next lever a treble pole-register pass) -> listen in the A/B, revisit in B12 if
  audible; the 30 x 16 piano-cell scan (diag2 --keys all --layers all) not yet run (needs ~5 h of 2 cores; run when
  B11 is done); option to move KEYS onsets to the strike times (changes engine timing) not taken.

- B11 round 1 (Opus 5.5 high, own worktree from b241ddc): dampers (two rates per key, fitted), first undamped key 90
  (F#6, from rel70's own f1 and the tails of 90-94), release noise on G poles + local modes, pedal noise as modes,
  RELS/PEDL sections (blob 2.70 MB). Builder: R1 release 1.85 dB mean (pass), R2 pedal 3.30 (limit 3.0), R3 harm*
  15.2 (limit 3.0), R4/R5 pass, perf 1.2x. Director: R3 was mis-specified. The SFZ plays harm* under trigger=release
  (Data/str_res.txt, "Release string resonances"), so they are release string resonance (damper landing + the
  undamped top strings ringing in sympathy + residual bass partials), not pedal-down resonance. New item B18 for it
  after B11 merges. Round 2 sent: merge main (B17 + B6r2 model), rerun release/pedal against model_final, pedal-up
  budget 256, release tables within the audit's 2 % rule (audit to fail on breach), absolute release level vs the
  SFZ rule (+-2 dB; explain key 96's +15.5 dB), measure the 128-sample staircase re-injection for sidebands (<= -60 dB),
  keep the storm check.
- Started: Sonnet 5.5 high critic on the analysis code (read-only); B12 (Sonnet 5.5 medium, own worktree from febae81).

- Critic (Sonnet 5.5 high, read-only) on the analysis code: 7 findings (plan item B19). Director confirmed the worst
  in the engine: soft A1 v1-v26 ~20 dB louder than v30 (peaks clip), A7 v14-v26 and v102-v112 8-20 dB hot, F#6 v14
  +10 dB; present since the round-1 model (web build versions 2-4), not in the old engine. Gate scores layers
  4/8/12/16 only, so it never saw them. B19 (Opus 5.5 high, own worktree from ea2b126) started; B12 told to leave the
  velocity blend rule to B19 and add an all-anchor velocity scan script.

- B12 (Sonnet 5.5 medium, own worktree). Off-anchor keys: partials vs the SFZ-resampled reference A#0 0.38, C#2 0.38,
  G3 0.39, C#4 0.33, A#4 0.35, B6 0.78 dB (limit 2.0; third-octave 0.99-7.35, no worse than the anchors', room noise);
  K untransposed measured better than transposed (first 50 ms 1.39 vs 1.91 dB): stays. Velocity test as specified
  fails on the current tree (8 failures; 6.02 dB at V1->2 from the plan's own taper; K-G rotation swings +-7 dB per
  step); not committed; moved to B19 with the scan tool, the strict test and the spec change below layer 1 (follow
  the SFZ's amp_veltrack 73 % relative to the layer-1 centre). Verdict: checks 1 and 3 pass; check 2 transferred.
  Merged the two tools (e319ad0).

- B19 question (velocity test feasibility): the recordings themselves force steps above the strict test's 1.5 dB band
  limit. A0 L3->4 (V36->40) moves one band 7.4 dB over 4 steps (>= 1.86 dB per step). C4 L5->6 moves one band
  7.4 dB over 3 steps (>= 2.47 dB per step). C4's level falls 0.15 / 0.40 dB at L14->15->16. The B6r2 model at
  its centres forces 1.78 dB (key 21) and 1.90 dB (key 60). Director decision: the limits are relative to the
  forced minimum, computed in the test from the engine's own layer-centre renders, with no recordings in the tests.
  Band step <= max(1.5, forced + 0.5) dB. Level is monotone in the direction the centres move, and a decrease is
  allowed only where the centres decrease (<= centre fall + 0.1 dB). Level steps <= 1 dB, exact centres and the
  below-layer-1 SFZ rule are unchanged. Self-check: the test must fail on the B6r2 blob and pass on the fixed one.

- B11 round 2 (Opus 5.5 high, own worktree). Merged main at febae81, refit the release against model_final, and
  held every table to 2 % of its recording (the audit now fails over it). Release decays are exact (each atom with
  extra decay is its own mode; sidebands -71 to -77 dB). Per-key release noise (KeyRelease) plays at the key's
  release even after its note died or its voice was stolen, as the SFZ does. Director, independently: clean build,
  0 warnings; 1572 checks, 0 failures; audit PASS (largest share key 108 1.99 %, pedalU1 2.00 %); R1 2.75 dB (worst
  key 45 3.33), R2 2.93 dB (limit 3.0), R3 15.3 dB (information, B18); k1v 0.72 / 1.06 dB; held notes bit-identical
  to main (Piano I and II, 32 renders); Piano II bit-identical through releases, pedal, re-strikes and resonance
  (own harness: main's --events ignores pedal lines, so the builder's renderer comparison was not like for like).
  A re-strike after release matches a fresh strike's level in both builds. Decisions: keep the 2 % cap (pedal-up
  148 / 118 modes, R2 passes), accept R1 2.75 dB, accept KeyRelease. Carried: C7's note fades faster than the
  recording (6.1 dB at 1 s, 14 dB at 3 s) to B19/B13; --calibrate 0 spread -45.5 to -24.8 dB to B13. Merged
  (958b8e3). B19 to merge main; if its refit changes G, re-splice RELS/PEDL (pole indices) and re-run R1/R2.

- B18 (Opus 5.5 high, own worktree from fcbb825) started. Plan item written: the reference is the SFZ's release
  protocol (the note's 1 s ampeg_release, or 4-5 s from key 89, plus rel<n> plus harm* by rule), not harmL alone.
  Model: harm* as modal tables in a HARM blob section under the 2 % rule, injected through KeyRelease; the damper
  rates are re-measured if they double-count harm. Pass: R3 mean <= 3.0 dB, worst <= 4.5 dB. Runs beside B19 at one
  heavy job.

- B19 (Opus 5.5 high, own worktree) stopped at the round cap. Fixed: bounded soft-layer fits (A1 layer 1 +56 ->
  -0.2 dB), one velocity rule for S, G and K with the SFZ gain below layer 1, no exact-zero G gains, room lines kept
  out of S and a T60 cap (V3 pass), freshness and empty-section asserts, deterministic reduction (V4 pass), a wider
  null test. Open: between-centre K cancellation, off-anchor K (G#7 / A#7 peaks +7.5 dB), F#7 / C8 layer-1 centres,
  soft-layer piano-cell attack 2.06, and the strict velocity test cannot pass its 1 dB level rule on A7. Director,
  independently: clean build, 0 warnings; 1573 checks, 0 failures; audit PASS; gate 1.71 / 1.90 / 0.57 / 0.2
  (B6r2 1.70 / 1.93 / 0.59); R1 2.75, R2 2.93 dB; k1v 0.67 / 0.68 dB; Piano II bit-identical (own harness); CPU
  8.56 s vs 8.53 s back to back; every velocity on 8 keys against main: the blow-ups are gone and nothing is worse.
  A7's recorded L3->4 slope is 1.41 dB per velocity step (from the FLACs). Decisions: merge as a net gain
  (f1e63a5); the level rule takes a forced limit max(1.0, forced + 0.5) dB; the remainder is B20. Web test build
  to be republished with B19.

- B18 (Opus 5.5 high, own worktree) passed. The harm* recordings as 69 measured tables (23 zones x harmL / harmS /
  harmV3) in a HARM section, each <= 2 % of its recording, played by the SFZ's rule through KeyRelease; the damper
  follows the SFZ's release fade (9/T: 8.99 /s, 2.25 /s from key 89; B11's harm-measured rates would count the harm
  energy twice); release tables end with their recordings; the rel noise starts at the sampler's lead-in. Merged main
  (B19) itself; GLOB unchanged, so RELS and HARM were spliced onto B19's blob. Director, independently: clean build,
  0 warnings; 1585 checks, 0 failures; audit PASS (3.03 MB, largest HARM 2.000 %); R1 2.75, R2 2.93, R3 2.87 mean /
  4.36 worst (main 8.51 / 11.16, builder's figure); 44 held notes bit-identical to main (I and II, keys 21-108,
  V30 / 100, 4 s); Piano II bit-identical through the passage at resonance 0 / 0.5; k1v 0.67 / 0.70 dB (main the
  same); CPU 8.95 / 8.54 s vs main 8.99 / 8.81 s back to back; the worst block when 64 keys release or the pedal
  lifts over 64 keys is no worse than main's (both 1.4-2.3 ms per 64 samples on a loaded machine: a B14 item).
  Decisions: accept the protocol damper, R1's lead-in cut (unchanged 2.75), the env switches. Carried: key 84's held
  level and C7's decay to B21 (new); research/b18-harm/r3_resid.py and r3_scan.py import removed constants, fix or
  retire in B16. Merged (see the merge commit after 776806f).

- B20 round 2 (Opus 5.5 high, own worktree; merged B18 itself). Between centres the voice crossfades the two layers'
  whole models (S, G and K, each from its own onset) with a weight per third-octave band; off the anchors K is
  resampled with S (except 245 of 2624 modes on body poles), both parts about one pivot. Blob unchanged. Strict
  velocity test still fails band steps on A0 1, A1 1, G#7 11, A7 7 (levels, direction, below-layer-1, centres all
  pass): it renders at unison 0, which shifts band ratios up to 11 dB, and the weights come from incoherent energies.
  Director, independently: clean build, 0 warnings; 1871 checks, 0 failures; gate 1.71 / 1.90 / 0.57 / 0.2
  (unchanged); R1 2.75, R2 2.93, R3 2.87 / 4.36 (unchanged); Piano II bit-identical (passage at resonance 0 / 0.5 and
  70 held notes, 14 keys x 5 velocities); k1v 0.67 / 0.70 dB; CPU 7.40 / 7.48 s vs main 7.31 / 7.76 s back to back.
  Every velocity on 12 keys against main: C6's step 2.54 / drop 3.57 dB -> 0.76 / 0.08; F#6 2.48 / 2.36 -> 0.56 / 0;
  C7 1.92 -> 0.96; G#7 / A#7 peak -1.0 / -0.9 -> -8.0 / -7.9 dBFS and their level now within 0.3 dB of A7's; anchors
  and other keys within 0.3 dB. Merged (fbef9f4). Decisions: (1) the strict test renders at the default (recorded)
  unison, the sound the player hears; (2) null_test's centre peak ceiling takes V1's +1.0 dB margin (the fit's own
  overshoot 0.1-0.6 dB); (3) V1's drop rule allows the recordings' own fall + 0.1 dB, as the strict test does;
  (4) round 3 authorised: band weights from coherent energies; (5) F#7 / C8 layer-1 levels (-2.55 / -3.08 dB) move to
  B21 (a strike-mode refit fixes C8 only); (6) the 16-layer attack 2.06 is accepted as information: the gate's level
  gain on room-dominated soft layers (C6 v1-v3, A7 v1) is 7-11 dB high; with their own gain the mean is 1.87.

- B20 round 3 (Opus 5.5 high, own worktree) passed. Each band's weight comes from the layers' coherent powers and
  cross power as the strict test measures them (Hann 0.5 s, both channels), precomputed by resynth/xfade.py into a new
  XFAD section (146 kB; blob 3,174,255 bytes, md5 c0af2f9d...; every other section byte-identical); w_b is the point
  at fraction a along the band's path (level dB, kappa w), kappa = 0.5 dB x the centres' distance; the sound starts
  between the two parts' onsets, at the dominant one's. The strict velocity test is in the suite at the default unison
  1.2 ct and width 0.7. Director, independently: clean build, 0 warnings; 1971 checks, 0 failures; audit PASS; gate
  1.71 / 1.90 / 0.57 / 0.2 (unchanged); R1 2.75, R2 2.93, R3 2.87 / 4.36 (unchanged); Piano II bit-identical (passage at
  resonance 0 / 0.5, 70 held notes); k1v 0.67 / 0.70 dB; CPU 7.65 / 7.41 s vs main 7.73 / 6.93 s back to back (+2.7 %
  mean). Every velocity on 12 keys against round 2: largest step lower on 7 keys (C8 1.55 -> 1.20, A7 1.32 -> 1.22,
  G#7 1.27 -> 1.15 dB), higher by 0.001-0.020 dB on 5 (A0, 22, A1, C4, C6); C8's drop 0.46 -> 0.23 dB; peaks
  unchanged; levels within 0.7 dB of round 2. Decisions: (1) accept the 0.02 dB excess (far below audibility; the
  top keys gained up to 0.34 dB); (2) accept width 0.7 in the strict test as part of decision 1 (the recorded width,
  what the player hears); at width 0 (mono) four band steps miss by 0.03-0.23 dB (C4 397 Hz, C7 50 Hz, G#7 31 / 39
  Hz): information for B16's notes; (3) null_test's +1.0 dB centre ceiling at off-anchor keys G#1 / G#7 V124 is
  accepted. Carried: F#7 / C8 layer-1 levels to B21; blob.py verify's RELS check reads B11's model_final/release/
  (fails the same on round 2's blob): fix in B16. Merged (1c84b21).

- B21 rounds 1-2 (2026-12-11, not merged). Round 1 (hybrid-floor fix, floor bounds on S and G, check_decay.py D1):
  D1 1822 -> 1846 / 1895 but the gate's partials 0.63 and late window 6.36, V1 (C6 drop, F#7 / C8 layer 1) and the
  strict test (104 / 105) failed. Round 2 (candidate x1, blob cd5a865f: strings floor bound v2, G bound dropped,
  layer-group K refit at C6 / F#7 / C8, null_test harness fix): gate 1.70 / 1.91 / 0.58 / 0.2, D1 1851, V1, null,
  offkeys, R1-R3, Piano II, k1v, audit, CPU all pass; the strict test still fails on G#7 (9 steps, worst 2.44 dB)
  and A7 (4, 2.46 dB). Causes: A7's 50-62 Hz band holds only room hum, fitted by K at per-layer phases (adjacent
  layers r -0.6 to -0.77), and G at 198 Hz is anti-correlated between layers 4 / 5; the crossfade's weights sum to 1,
  so it walks through the dip (the base passed by luck, 1.31 vs 1.5). And A7's layers 13-15 at 5.3-6.7 kHz fell
  3.7-6.5 dB since the hybrid-floor fix (6-7 dB under the recording). Director: round 3 (the last) fixes that
  regression at its root, makes the crossfade robust to anti-correlated or incoherent band content (engine and
  model.py together; bands that do not dip keep today's weights; a late-window check bounds any later swell), adds a
  band regression scan per anchor and layer, and must pass the strict test on the base blob and a failing round-2
  variant too. WIP kept on the worktree branch (e878223, 4f5ec64).

- B21 round 3 (the last; 2026-12-11). The crossfade is now robust to layers that cancel (Grams per played
  transposition, split into sustained and strike modes, only the strike modes lifted, h <= 2): the strict test
  passes on the base, x1 and x2 models, the late check finds no band over, and every other pass line held on x1. But
  the new band regression scan (every anchor and layer, bands within 40 dB and 10 dB over the room floor) finds 65
  bands more than 3 dB worse than the base, all from rounds 1-2's model: F#7 layer 1 at 2-4 kHz (+11 dB at 3.2 kHz),
  D#7 layers 12-16 at 3.2 kHz (-13 dB), F#5 39 Hz late (-11 dB), A7 layers 13-15 at 5.3-6.7 kHz (2-4 dB). Director,
  own windowing, base vs x1v2: F#7 L1 3.2-4 kHz -3.4 -> +14.6 dB, 2-2.5 kHz +4.9 -> +12.2; F#5 L11 39 Hz late
  -1.0 -> -11.6; C8 L1 794 Hz +11.1 -> +17.2; A7 L15 5.3-6.7 kHz +2.4 -> -2.5; D#7 L14 3.2 kHz -7.3 -> -10.5:
  confirmed. Stopped at the cap; no plan fallback covers it. Merged as a net gain, no change to the sound:
  check_decay.py (D1, base 1822 / 1895), scan_band_regression.py, check_crossfade_late.py, null_test.py's alignment
  fix (on the base: PASS, worst -43.7 dB). Parked, not merged: the model changes and crossfade v2 (5682f37 on the
  worktree branch). Taken to the user: close B21 or more rounds.

- B21b round 1 (2026-12-11, not merged; WIP 4f41db8 on its worktree branch). Attribution, each change alone on the
  current model (pipeline reproducible: D#6 rebuilt exactly; strings x 1.001 at 5 anchors moves nothing): (A) the
  hybrid-floor fix splits into a1 (a decaying layer's bound only from flat tracks near the noise: F#5's 9 losses; D1
  F#6 16, F#5 v1) and a2 (flat tracks far above the noise get a floor 20 dB under their minimum: A4, C7, D#6, D#7 and
  A7's rule; loses C6 v4-v7 at 3 s); (B) the strings floor bound v2 fires at 27 of 30 anchors (A2, A5 losses):
  dropped; (C) the per-layer strike refit at F#7 / C8: F#5-free but 28 losses, 13 when run in the final strike pass
  only (that version passes V1, F#7 / C8 layer 1 within 0.45 / 0.47 dB; base fails V1 there, -2.55 / -3.08). Kept
  a1 alone (N: strings change at C5, D#5, F#5, A5, F#6): D1 1822 -> 1839 (+17, -0), gate, tests, late check, null,
  offkeys, R1-R3, Piano II, k1v, CPU, determinism, audit all pass; the scan fails on 9 bands (F#5 layers 5-11 at
  39 Hz late, -0.8..-5.9 -> -11.1..-11.9 dB, against the piano's part -1.0..+1.3 -> -6.4..-9.0; F#6 layers 7-8 at
  2-2.5 kHz in the first 100 ms, 3.5 dB). Builder's hypothesis (measured, not yet tested by a fix): a refit partial's
  onset step (x(0) != 0) leaks into far bands, and the body and strike fits re-cancel it. Builder's finding: the
  scan's level gain (the gate's, a median over 2 s) is inflated at soft treble layers by room-rumble late frames
  (F#7 layer 1 +17.7 dB against +7.8 over 0.5 s), so C's hole fills there (2.0 / 3.2 kHz -12.3 / -15.4 -> -1.5 /
  -0.6 dB absolute) read as losses; C8's flags are partly real (157-198 Hz +4-5 dB on layers 2, 5-7; 8 kHz layer
  13 +5 dB). Director's check (base, N, C and B21's x1v2 rendered together, each under the gate's gain and under a
  gain over the piano's frames, whose loudest band is 10 dB over its room floor): the gains differ by more than 1 dB
  at 13 of 480 note-layers, all soft treble (F#7 / D#7 L1-L6, C7 L1, D#6 L1; at most +5.4 dB); C still fails 7
  bands (C8's six and F#7 L1 2 kHz -2.3 -> +6.5) and x1v2 still 62 and the A7 rule. The scan stays unchanged; C
  stays dropped; V1 at F#7 / C8 layer 1 stays carried. Round 2: make N lossless (refit partials keep the base's
  onset value first, then a narrower N, the global x(0) = 0 refit last).

- B21b round 2: pass; merged (7ada9de, blob f1011a71, 3,173,565 bytes). The onset hold: the partials whose floors
  the noise rule changes (C5 n2, D#5 n2 / n9, F#5 n1, A5 n2, F#6 n1) are refitted on their new poles with their
  amplitudes' complex sum held to the current model's per layer and channel, so a partial's onset step, which the
  body and strike fits are built around, is unchanged. Director, from a clean extract and build of ad3d0be: 0
  warnings; blob = the builder's model (blob.py verify); tests 1963 checks, 0 failures (strict test included); scan
  PASS (0 of 16,386 bands worse, A7's rule ok); D1 1822 -> 1839 of 1895, engine and Python, +17 / -0 (F#6 v1 at 0.5 s
  +12.9 -> +0.1 dB, F#5 v1 at 3 s -4.4 -> 0.0); gate 1.71 / 1.90 / 0.57 / 0.2 unchanged, late per key worst +0.000 dB;
  V1 as the base (F#7 / C8 layer 1 only); null, late check, offkeys PASS; R1-R3 2.75 / 2.93 / 2.87; Piano II and demos
  bit-identical; k1v 0.67 / 0.93 dB (C5 V30 at max); audit PASS; CPU within noise; --calibrate 0 keys 72 / 78 / 90
  -0.3 / +0.1 / +0.4 dB (B13 recalibrates). Own spot check (Welch): F#5 L5 / L8 / L11 39-50 Hz late -6.1 / -4.0 /
  -1.0 -> -5.6 / -3.3 / -0.8 dB; F#6 L7 / L8 2-2.5 kHz first 100 ms -9.1 / -9.2 -> -9.8 / -8.8; F#6 L4 at 2 s +7.0 ->
  -2.2. Kept out: the strings floor bound and the strike refit (V1 at F#7 / C8 layer 1 carried to B16's notes).

- B13 class: code, normal, script (routing_stats: B1, B2 finished at Sonnet 5.5 medium in 1 round; < 10 items, start
  tier unchanged). Builder Sonnet 5.5 medium in its own worktree; no model judge; director re-runs. Planner P3 (Opus
  5.5 high, multi-stage) writes plans/host-robustness.md for the host-robustness and plug-in stages beside it.

- Host robustness plan (P3 Opus 5.5 high): plans/host-robustness.md (H1 engine items 1-7, H2 plug-in items 0-6).
  Director: accepted. Grouping: H1a = items 1-3 (harness, block-size and rate null, parameter smoothing; Opus 5.5
  high, cross-module control-rate design: the plan's Sonnet for item 1 folded into it, logged), then H1b = items 4,
  6, 7 (Sonnet 5.5 medium) and H1c = item 5 (Opus 5.5 high), then H2. Planner's user items kept at today's behaviour
  by the director (no-change defaults; told to the user): keys 0-20 / 109-127 keep playing at true pitch (with a
  Nyquist guard), CC64 binary, CC123 also lifts the pedals (a panic), the weather keeps sounding after CC120 or a
  transport stop. Half-pedalling, sample-accurate automation and a channel filter: new features, not done (user).
  H1a runs beside B13 in its own worktree (tests in a new file to limit merge conflicts).

- B13 round 1 (Sonnet 5.5 medium; WIP c0a0584 on its worktree branch): check_calibration.py (30 anchors at V80 vs the
  recordings interpolated, V1's measure), --calibrate prints the mean (-31.91 dB over 88 keys, global gain unchanged),
  testAbsorptionOnClasses (S, G, K within 0.3 dB of atmos::absorptionGain), AGENTS directive 8 and README calibration
  text rewritten; every other pass line as the base (builder's numbers). Miss: A3 +0.57, C5 -0.59 dB at V80 (> 0.5).
  Cause: the model's layer-centre level residual (main's V1: worst per anchor mostly 0.05-0.38 dB; A3 0.75, C5 0.98,
  F#6 0.57, F#7 2.55, C8 3.08). Director: round 2 (same tier, fewer blockers) adds a measured per-(anchor, layer)
  level calibration to the analysis (gain to the recorded level at each layer centre on S, G and K; XFAD recomputed),
  which should also close V1's carried F#7 / C8 layer-1 item; D1 must lose no cell.

- H1a round 1 (Opus 5.5 high; WIP 92e00fc on its worktree branch): Tests/HostTests.cpp (harness, block sizes,
  parameter jumps; `PetrichorTests host` filter); engine: gain smoothing per control tick (F1), rain drawn per tick
  (F2), Piano I pole corrections at tick ends (block 1 had -63 dB), 20 ms per-tick glide on the F3 list + piano_level,
  master, turbulence (the one real click); combs glide per sample. Builder's numbers: 2234 checks, 0 failures; block
  sizes worst -127 dB (Piano II exact); 144 --note renders, both --events and demos 01/04/05/07 bit-identical, 02/03/06
  differ only from their automation on; calibrate identical; K1 0.67 / 0.93. Jump test passes only on an envelope
  rule (A/B +-8 ms envelope + the weather's level); the plan's frame-by-frame rule fails 8 of 216 on random weather
  draws and string phase. Director: the plan's rule is ill-posed for stochastic content; round 2 adds a negative
  control (hard A|B splices must all be flagged) before the envelope rule is accepted.

- H1a round 2: pass; merged. Negative control in testHostParamJumps: hard A|B splices at the jump, 18 with a real
  discontinuity (step > 4x local), 18 flagged (42 of 216 in all); the frame-by-frame count is information (8 of 216).
  The 13 ms one-pole on piano_level / master stays (it is the start-up ramp). Director, clean build of 8b56b9e: 0
  warnings; 2451 checks, 0 failures; 146 --note / --events renders bit-identical to main; demos 01 / 04 / 05 / 07
  identical, 02 / 03 / 06 differ only from their automation on (8.0 / 8.0 / 9.0 s; 1 s levels within 0.04 / 0.48 /
  0.00 dB; 03 is new rain draws, residual -7.4 dB; 06 -140 dB); calibrate 0 and 1 identical; K1 0.67 / 0.93; CPU
  7.71 / 7.41 s against 7.56 / 6.91 (shared machine). Own negative control: HostTests.cpp built against main's engine
  (no smoothing) fails testHostParamJumps on stereo_width at block 1 only (2 failures), its splices 19 of 19 flagged.

- H2 environment prepared by the director (container only): the README's Linux packages installed (webkit2gtk-4.1
  2.52.6, gtk+-3.0 3.24.41, alsa 1.2.11); JUCE 8.0.9 cloned to scratchpad/host/JUCE-8.0.9 (pass
  -DFETCHCONTENT_SOURCE_DIR_JUCE); pluginval 1.0.4 at scratchpad/host/pluginval/pluginval. H1b (Sonnet 5.5 medium,
  items 4 / 6 / 7) running; H1c (CPU spikes, Opus 5.5 high) waits for a quieter machine (after B13).

- H1b round 1 (Sonnet 5.5 medium): pass; merged. testHostDenormals / testHostMidi / testHostPrepareReset; CC120 =
  PetrichorEngine::fadeSoundOff (3 ms piano-bus fade, then allSoundOff; the weather keeps sounding; the combs' input
  high-pass now cleared too); Nyquist guard 0.45 fs; prepare() restores the full power-on state (pedals, noteCounter,
  dropRng, queued drops, fade, wind and rain state); arm64 FPCR.FZ (compile-checked only). Director, clean build of
  48e83d9: 0 warnings; 3015 checks, 0 failures; 146 renders and the 7 demos bit-identical; calibrate identical; K1
  0.67 / 0.93; CPU within noise; weather off: 0 subnormals, idle and exact zeros at 14.8 s; CC120 last sample 3.00 ms.

- B13 round 2 (Sonnet 5.5 medium, baa13f3): pass; merged (03fb462, trial merge onto H1a + H1b). level_cal.py scales
  S, K and G per (anchor, layer) to the recorded level, only at anchors whose worst layer is > 0.4 dB (A3, C5, F#6,
  F#7, C8; all 30 raised the spread to 0.253 and broke the strict test at key 33); F#7's top layers stay ~0.44 dB under
  (peak cap); gains in plans/b13_level_cal_gains.json. Director, clean build of the merge: 0 warnings; blob verify
  exact; 3033 checks, 0 failures; scan PASS (0 of 16,386 bands worse); gate as base (1.71 / 1.90 / 5.89 / 0.57 /
  0.2); V1 PASS at every anchor (the carried F#7 / C8 layer-1 item is closed); check_calibration PASS (max 0.14 dB,
  mean -0.009 dB); null, late check, offkeys PASS; R1 / R2 / R3 2.75 / 2.93 / 2.87 (as base); Piano II identical;
  demos deterministic; K1 0.68 / 0.94; audit PASS; calibrate 0 moves keys 57 / 72 / 90 / 102 / 108 by -0.6 / +0.6 /
  -0.4 / +0.4 / +0.2 dB; CPU within noise. D1 1839 -> 1845 (+7, -1): the one loss is F#7 layer 2 at 0.5 s, +1.30 ->
  +1.96 dB. Director accepts it: before the calibration that layer started ~2.5 dB too quiet and was still +1.3 dB at
  0.5 s, so its early decay is ~4 dB too slow; the level was masking a decay-shape error. Carried to B16 (F#7 soft
  layers' early decay).

- H2a round 1 (Sonnet 5.5 medium, 57d7844): PETRICHOR_PLUGIN_TESTS + Tests/PluginTests.cpp (state / hygiene / midi),
  Tools/host/check_h2.sh and run_pluginval.sh; state v1 (stateVersion, pluginVersion; v0 fixture saved from the old
  code; header length checked first; each id set explicitly: missing / NaN / text -> default, out of range ->
  clamped); reset() -> engine.reset(); latency 0; tail max(66, 58 x Sustain) + Rumble Decay (measured 59.5 / 64 / 115
  / 170 s at Sustain <=0.5 / 1 / 2 / 3; the old 30 s was too short); editor uiNoteOn / uiNoteOff. Builder: 166
  plug-in checks, 0 failures; pluginval strictness 10 SUCCESS. Director review: reset() can be called off the audio
  thread (the AU wrapper's Reset takes no lock), so round 2 defers it to the next processBlock through an atomic flag.
- H2a round 2 (20cea32): reset() only raises the flag; processBlock clears before MIDI; prepareToPlay clears the flag;
  a thread test (1000 resets against 1000 blocks: finite, 0 allocations). Builder: 168 checks, 0 failures; pluginval
  10 SUCCESS. Director verification running (merge onto main, clean plug-in build).
- H2a: pass; merged (2030365). Director, merge onto main (9341c4f) from a clean build: engine 0 warnings, 3033
  checks, 0 failures; check_h2 PASS items 0-3 (0 warnings in Source/ and Tests/; state 41, hygiene 40, midi 87 checks,
  0 failures); pluginval strictness 10 SUCCESS (25 test groups); Standalone runs under Xvfb; dist is one index.html.
  Own check: the allocation counter counts operator new only (JUCE's HeapBlock uses malloc / realloc) and has no
  self-check; gdb on processBlock (all threads) saw 7 allocations in 6247 blocks, every sample on JUCE's timer
  thread, none on the audio thread, but the run timed out in the tail render. To H2b: intercept malloc / calloc /
  realloc too, add a self-check, and look at keyboardState.processNextMidiBuffer growing the host's MidiBuffer (and
  taking MidiKeyboardState's lock) on the audio thread.
- Web test build 11 (B13) published to the same link. H1c class: code, large, script (start Opus 5.5 high as
  planned; H1a finished there in 2 rounds); builder started with a deterministic work gate in the default suite and
  the wall-clock pass behind `PetrichorTests cpu` (the machine is a shared VM).
- H2b round 1 (Opus 5.5 high, b42f707): UiNoteQueue (SPSC AbstractFifo, 128 slots reserved for note-offs, stale
  note-ons > 500 ms dropped) replaces MidiKeyboardState; the counter on malloc / calloc / realloc / aligned (glibc) +
  new, with a self-check per section; automation (27 parameters min <-> max, blocks 32 / 4096, at 1.0 s and racing
  processBlock: 0 clicks, bit-identical to the offline jump, 0 allocations; 27 relays with gestures); lifecycle in
  Debug (20 cycles, leak detector + its positive control). Before the fix: 180 audio-thread allocations in 40 blocks
  (MidiKeyboardState grew the host's MidiBuffer via realloc). Open: JUCE 8.0.9 BadAtom on Xvfb without a window
  manager (test avoids it; upstream report suggested); H1's negative control misses a real wind_speed splice at
  1.024 s (block 4096): a metric limit away from 1.0 s, carried to B16; malloc counted on glibc only.
- H2b: pass; merged (ba98d4d, fast-forward of the director's merge onto f55746d). Director, from a clean build:
  engine 0 warnings, 3033 checks, 0 failures; `PetrichorTests host` identical to main's but for 2 timing lines;
  check_h2 PASS items 0-6 (0 warnings in Source/ and Tests/; state 41, hygiene 45, midi 119, automation 524,
  lifecycle Debug 8 checks, 0 leak lines with the control reporting 19, 0 assertions, 0 WebKitWebProcess left, RSS
  growth 0.0 MB; pluginval strictness 10 SUCCESS, 25 test groups); all sections 737 checks, 0 failures; Standalone
  runs; dist one index.html. Own mutation: a malloc + free planted in processBlock fails hygiene (5 failures, 0 -> 1
  allocation per block), so the counter sees the audio path's malloc.
- H1c round 1 (Opus 5.5 high, a340fca): max / median at blocks 256 / 32: (a) pedal up 8.4-10.2 / 63-67 -> 1.29 /
  1.89; (b) 16 steals 2.3 / 11.5-15 -> 2.18 / 2.73; (c) CC123 8.4-9.0 / 63-68 -> 1.31 / 1.89. A tick's first 2
  releases exact, the rest streamed (dampers' body share up to 2 ms late); steals struck early on stand-ins during
  the fade; bit-identical speed-ups (decoded tables, precomputed poles, vectorised crack deposit, SSE / AVX).
  Builder: 3045 checks, 0 failures; cpu 18 / 0; 528 single notes and calibrate identical to main; the 7 demos
  differ from their first pedal change with 3+ releases in a tick (-62 to -75 dB re peak; demo 04 -21 dB after
  39 s: its rain overlay follows the piano and takes other drops). needs_user (builder): accept the demo
  differences. Director: H1c's brief allowed deterministic delays <= 2 ms, and the difference is a later
  realisation of the same rain, so the director accepts it and tells the user (who may overrule). Critic (Sonnet
  5.5 high: steals bit-identical to main, allocation counter, edge cases, stand-in copy) and director verification
  (merge onto ba98d4d) running.
- H1c critic (Sonnet 5.5 high): pass, one minor. ~100 scenes (44.1 / 48 / 192 kHz, blocks 1-256, character 0 / 0.5 /
  1): steals bit-identical to main wherever <= 2 releases fall in a tick (16 / 40 / 64 steals, 14 parameter changes
  in the fade, note-off / re-note of a pending note, CC120, prepare / reset mid-fade); with every release exact the
  early-strike path equals main with 192 slots; 0 allocations in every engine call (self-checked counter); valgrind
  0 errors; SSE / AVX / plain identical bits; 78-scene runs repeat bit for bit. Minor: 3+ releases in a tick deviate
  from main from the event sample: -63 dB re peak (3), -46 (10), -40 (20), -28 (64-voice pedal up / CC123), mostly
  the 1024-slot pool's saturation, which main has too; H1c is nearer an unlimited-pool reference than main (streaming
  alone, unlimited pool: -71 to -94 dB for 3-20, -46 for 64). Accepted.
- H1c director (merge onto 6b24680, clean builds): engine 0 warnings; tests 3045 checks, 1 failure: testHostDenormals'
  late-block ratio x1.65 (x1.21 in a second run) under the critic's concurrent build; back to back on one core main
  gave x1.01 / x1.00 / x1.37 and H1c x0.67 / x0.98 / x1.00 (late block 30.0-30.2 us vs main 29.1-29.3): load, not
  H1c. Fixed the measurement on main (790e7f5: the idle engine timed block for block beside the late blocks, order
  alternating; criterion x1.5 unchanged; under load both sides moved to 45 us, x1.00). host 1064 / 0 (worst null
  -128.5 dB, 216 jumps 0 clicks); 528 single notes identical to main; calibrate 0 1 / 1 1 identical; demos
  deterministic, differ as the builder said (01 -68.4, 02 -72.1, 03 -65.7, 04 -21.0, 05 -75.4, 06 -62.2, 07 -73.4 dB
  re peak); k1v 0.68 / 0.94; R1-R3 mean 2.87, worst 4.36 (PASS); `cpu` on core 3 twice 18 / 0 (worst block-32 steal
  x2.71 / x2.79); 64 voices 7.08 / 5.81 / 6.41 s vs main 6.56 / 6.44 / 6.57 s (noise); Wasm page builds (5.0 MB).
- H1c: pass; merged (fc7c782). Final run on main: engine 0 warnings, 3045 / 0 (denormal ratio x1.01 / x1.00);
  check_h2 items 0-5 PASS from clean Release + Debug builds; item 6 found check_h2 passing pluginval the default
  build/ path whatever BUILD said (fixed in 96d84be; re-run with SKIP_BUILD on the final builds: items 0-6 PASS,
  pluginval strictness 10 SUCCESS, 25 test groups). Web build: the fragment had no charset, so a local file:// open
  showed mojibake (24f2591: meta charset). Web test build 12 (H1c) published to the same link.
- B14 started (Sonnet 5.5 medium; class code, normal, script: tooling first, engine speed only if a gate fails;
  routing: the last code-normal-script items finished at Sonnet in <= 2 rounds): --wasm-out, bench.mjs (16 voices
  >= 2x real time in node), render_note.mjs (B15's stimuli), Wasm vs native null <= -60 dB, the 7.5 s gate in `cpu`.
- B14 round 1 (54a4412): the Wasm engine ran at 1.65x real time: no flush-to-zero in Wasm, decayed modes crawled
  through subnormals (cost per second 0.2 -> 1.4 s). Wasm-only flush (|re|+|im| <= 1e-20) per render chunk; bench
  16 voices 8.15x; nulls -110 to -125 dB; native cpu best of 5 6.02 s; singles + demos identical. Director review:
  the flush ran once per chunk (AGENTS section 2: per tick, never per chunk; block-size invariance) -> round 2.
- B14 round 2 (b340acb): the flush at the top of PianoVoice::controlTick; check_wasm.py adds Wasm blocks 37 and 1
  vs 128 (limit -90 dB): -330.7 dB before and after (a flushed mode is under -400 dB; the move satisfies the rule).
- B14: pass; merged (c610763). Director, merge onto c35ebb1 from clean builds: engine 0 warnings, 3045 / 0; `cpu`
  on core 3 20 / 0, testPerformance best of 5 6.33 s (1.58x); 120 singles and 7 demos identical to main;
  check_wasm 0 failures (nulls -109.6 to -129.6 dB, blocks 37 / 1 -330.7 dB); bench 16 voices 8.02x (gate 2x),
  64 voices 1.97x; page 5.0 MB loads (errors none); render_note Piano II OK. Round 2 had committed 69 MB of demo
  and note renders under renders/new/: the director squashed B14 onto main without them (tree = the verified merge
  minus renders/) and git-ignored renders/. Web test build 13 (B14) published to the same link. Open: only node's
  V8 measured (not Chrome / Firefox / Safari): to the manual checklist.

- B16 docs round 1 (Sonnet 5.5 medium): b8c5d0a on its worktree branch. Director: check_docs 5/5 PASS on a detached copy; mutations caught (stale terms in README / AGENTS / docs / Source, params.js default / max / centre / order, a Parameters.h name, the credit, a missing path: each exit 1); blob.py verify exact on b13/m_lc3 (every section named, 0.005 dB, 0.003 deg). blob.py verify already read <model-dir>/release/ (the stale model_final path was in this log, not the code). Judge: Opus 5.5 medium (accuracy of every rewritten fact against the code, commands, AGENTS rules kept).

- B16 docs: judge (Opus 5.5 medium) round 1 fix_needed (1 blocker: an unclosed README code fence that check_docs could not see; 2 majors: components per partial, the I <-> II morph text; 7 minors); round 2 (same builder) fixed all, added check f (even ``` fences; fails on round 1's README); judge round 2 found the component count newly wrong and one untested claim; the director decoded STRG itself (below A4 1-11 components per partial, 106 partials over 6; from A4 2-75) and fixed both lines (83341e6). Merged 3b942e5 (docs, Python and check script only; the engine is untouched). check_docs a-f ALL PASS on main.

- H1d round 1 (Sonnet 5.5 medium, dd77d8e): ClickMetric's step line made local (+-8 ms of each frame, floored by the weather's step); the negative control at 12 times 1.0-1.9 s: real splices flagged 16/18 -> 18/18 (1.1 s), 18/19 -> 19/19 (1.2105), 15/21 -> 19/21 (1.4); 7 of 212 under the weather's own largest step counted 'hidden'; smoothed jumps at 1.0 / 1.024 / 1.2105 / 1.7 s, 864, 0 clicks (worst step/line 0.58 -> 0.66 etc.). Director review: the control's check became !real || flagged || hidden, a formal loosening at 1.0 s -> round 2 keeps the old condition at 1.0 / 1.024 s. ENGINE FINDING: wind_timbre is not smoothed (raw params.windTimbre into the voices' weights); a jump at 1.504 s (block 512, a weight-refresh tick) steps 5-8 x the local step = an automation click. Round 2 (same builder): windTimbre into SmoothedParams (+ any other raw continuous read that steps), 1.504 s joins the smoothed times, constant renders bit-identical to main.

- H1d round 2 (5bad3db): the control is exactly `!real || flagged` at 1.0 / 1.024 s again; windTimbre in SmoothedParams (live.windTimbre into the voices); 1.504 s a smoothed time (rain_follow weather-alone not judged there: one rain drop, the same bit for bit with a glided follow). Director: engine diff reviewed (3 lines); mutation (params.windTimbre raw again) -> host 4 failures, exactly wind_timbre at 1.504 s (blocks 512 / 1, both directions); check_docs ALL PASS after the merge. Merged 0437faa, pushed before the final run (work in progress until it passes): scratchpad/b16/final.sh 0437faa 2faeec5 running; second opinion (Opus 5.5 high, read-only, Source/ 7ada9de..0437faa) running.

- Second opinion (Opus 5.5 high, read-only, Source/ 7ada9de..0437faa; Codex absent): fix_needed, 2 blockers, 1 major, 6 minors (scratchpad/b16/second_opinion.md, probes in b16/so/). Blocker 1 (H1c): release pool modes staged inside controlTick (a stolen-voice note released at commit, third release of a tick on) start at the next process() call: split-dependent. Blocker 2 (left by H1a): full-pool admissions mid-render rank by chunk-start state: block 7 vs 32 -41.8 dB re peak for two Piano I notes (21, 22, V90) released before their contacts (director re-ran probe11: confirmed; Piano II bit-identical). Major 1 (H1c): strikeEarly budgets 1 contact per stand-in (2 parts x K taps real); a failed prepareStrike repeats the whole strike every tick: set-up peak 925 at 16 steals V80 default (x4.4 wall at V40). Minors: chords on free voices not spread; stale UI note-on keeps `held`; no state_v1 fixture; staged capacity unasserted; sameSettings on live.stereoWidth; CC120 fade cut by a note-on. H1e builder (Opus 5.5 high, class code, large, script: hard engine bookkeeping across PianoBody / PetrichorEngine) launched for all but minors 1 and 6 (docs only). The final run on 0437faa continues meanwhile (a baseline; it is repeated after H1e).

- Final run on 0437faa (B16 + H1d; base 2faeec5), scratchpad/b16/final.log: engine 0 warnings; tests 7573 / 0; host 5592 / 0 (7 hidden splices, none at 1.0 / 1.024 s); cpu (core 3) 20 / 0, 6.34-6.87 s; check_docs a-f ALL PASS; blob verify exact; 180 singles, 7 demos, calibrate 0 / 1 identical to base (mean -31.91 dB); gate 1.71 / 1.90 / 5.89, partials 0.57 (unchanged); D1 1845 / 1895 (known); V1, scan, late, null, offkeys PASS; R1-R3 mean 2.87 worst 4.36 PASS; k1v 0.68 / 0.94; audit 3.03 MB PASS; check_calibration max 0.14 dB PASS; check_wasm 0 failures, bench 8.16x; page errors none; check_abtest 27 PASS; check_h2 items 0-6 PASS (automation 524 checks with the local line; pluginval 10 SUCCESS). H1d verified. Web test build 14 (H1d: wind timbre glides) published, Version 6, same link.

- H1e round 1 (Opus 5.5 high, a28247c): flushStaged at the end of controlTick (Blocker 1); the pool renders up to any mid-chunk event that acts on it (eventsTouchPool, Blocker 2); new host scenes failed on main (28 failures, -55 to -74 dB) and are bit-identical across blocks now; stand-ins budgeted at parts x taps, room checked before striking (no repeated strikes); minors 2-5 fixed, 1 and 6 documented; note grid + calibrate identical, demos -124 to -138 dB; 7664 / 0; check_h2 0-6 PASS. Open: 16 steals at V80 / V40 still x3.38 / x3.62 wall (gate 3, unchanged) -> cpu filter 3 failures. Round 2 (same builder): profile a steal (~330 us), make the stand-in copy an O(1) exchange, remove repeated work; if a floor stays, report it (no fade or limit change).

- H1e round 2 (532d6a1): stand-in copy 32 -> 11 us (skips the strike's buffers), contact reuse on equal inputs, two per-pole values precomputed; wall max / median at block 32, 16 steals: V100 2.3-2.4, V80 2.96-3.00, V40 3.09-3.10 (block 256 all < 3); cpu filter 1-2 failures; bit-identical. Round 3 (last, same builder): line-level profile of the strike (~100 us) and staging (~38 us); target 5 consecutive cpu runs 0 failures; else stop and report the floor. Correctness critic (Sonnet 5.5 high, Opus made the work) on 532d6a1 in parallel: new block-size cases, reuse correctness, RT safety, bookkeeping, tests not weakened.

- H1e round 3 (fb7e573): exact lookup tables in PianoModel built at the first prepare() (strings' amplitudes 1.65 MB, strike modes at layer centres 0.67 MB, crossfade per anchor x integer velocity 0.95 MB; 3.3 MB), hammer pulse and z^-1 once per strike: V80 strike 100 -> 76-80 us, staging 37 -> 24 us; bit-identical (180 notes, calibrate, host 5683 / 0, suite 7664 / 0). cpu block 32, 5 runs: V100 2.24-2.30, V80 2.63-2.69, V40 2.96 / 3.10 / 3.00 / 3.06 / 2.99 (2 runs with 1 failure). Floor: V40's two contacts, 70-76 us each. Round cap reached (large: 3). Director decision pending the critic: the V40 scene is new in H1e (main never had it; main's V40 is x4.44): gate it at block 256 (< 3) and print block 32 as information + a README known limit, rather than ship a flaky gate.

- H1e round 3 cost (director probe, core 3): first prepare() 33 -> 104 ms once per process (the tables are built in PianoModel::instance()'s function-local static: thread-safe init, shared by every engine), later prepares 15-18 -> 17-21 ms; RSS +6 MB for two engines. Acceptable for plug-in load.

- H1e critic (Sonnet 5.5 high, on 532d6a1): fix_needed 0 blockers, 1 major, 2 minors. ~850 fuzzed scenes (10 types, 44.1-192 kHz, blocks 1-4096 vs 32, tick boundaries +-1, full pool + pedal mid-chunk, CC64 storms, steals with same-tick releases, automation) bit-identical (base fails the steal / full-pool types at -65 to -78 dB); reuse paths disabled = head; reverting the fixes = base bit for bit; mid-note prepare() = fresh. Major: 16 steals at default crack peak 1165 units at 29 velocities in V15-V47 (director re-ran peak2 on round 3: confirmed; 8 steals max 590). Minors: the v1 fixture is written by the same commit (the format is H2a's; accepted), the capacity assert compiles out in release (accepted: prepare() only). Director: round 3 vs round 2 cross-build fuzz, 120 random scenes (strike parameters, keys 0-127, all velocities, soft pedal, 44.1 / 48 / 96 / 192 kHz): 0 differ, 120 distinct hashes. Director polish (7f861f6; round cap reached): V40's wall clock gated at block 256 only (its set-up work at both; a new H1e scene, main's V40 was x4.44), README CPU text + Known limits state the V15-V47 band and V40's x3.0, an information scene at V25. cpu 5 runs on core 3: 39 / 0 each (V100 x2.21-2.37, V80 x2.57-2.68, V40 block 32 x2.94-3.09 information). Suite 7664 / 0, 0 warnings. Merged f246fbf; final run (final.sh f246fbf 76d2124) running.

- Final run on f246fbf (H1e; base 76d2124), scratchpad/b16/final2.log: engine 0 warnings; suite 7664 / 0; host 5683 / 0; cpu 39 / 0; check_docs ALL PASS; blob verify exact; 180 singles identical, calibrate 0 / 1 identical (mean -31.91 dB); demos 01-06 -124.1 to -138.5 dB re peak (table ends at their own sample), 07 identical; gate 1.71 / 1.90 / 5.89, partials 0.57; D1 1845 / 1895 (known); V1, scan, late, null, offkeys PASS; R1-R3 2.87 / 4.36 PASS; k1v 0.68 / 0.94; audit PASS; check_calibration 0.14 dB PASS; check_wasm 0 failures, bench 8.06x; page errors none; check_abtest 27; check_h2 items 1-6 PASS (state 45 with the v1 fixture, MIDI 125, automation 524, lifecycle, pluginval 10 SUCCESS) but item 0 FAIL: 10 warnings, all -Wfloat-equal at PianoBody.h:343 (H1e round 3's inline hasTapPulse; the plug-in compiles its sources with JUCE's warnings, the engine-only build does not, and round 3 did not re-run check_h2). Fixed on main (0387013: defined in the .cpp); recheck.sh running. Lesson: any change to a Source/DSP header needs check_h2 item 0.

- Re-check on 0387013 (scratchpad/b16/recheck.log): engine 0 warnings; suite 7664 / 0; 180 singles identical to f246fbf; cpu 39 / 0; check_h2 items 0-6 PASS (0 warnings; pluginval 10 SUCCESS). H1e verified. Web test build 15 (H1e) published, Version 7, same link (page errors none). Follow-up second opinion (the same Opus 5.5 high reviewer: its 9 findings on 0387013, H1e's new code, the V40 gate decision) running.

- Follow-up second opinion on 0387013 (Opus 5.5 high, same reviewer): pass. B1, B2 resolved (126 probe scenes bit-identical), M1 partly resolved and the rest documented, minors 2-5 resolved, 1 and 6 documented; the V40 block-256 gate judged honest. Open minors, fixed by the director in-session (small; self-check, no separate critic: the scripted checks and a mutation are the evidence), a3ab61f:
  N1: two pointers on one UI key, the second note-on going stale (host stalled), then the keyboard's one note-off: the stale on marked the key dropped, so the note-off was swallowed and the first note stuck. UiNoteQueue now keeps a reader-side `delivered` bitset: a stale note-on drops the key only when no note-on of it reached the engine; discardPending() (prepareToPlay) turns delivered keys into dropped ones. New PluginTests midi case (two processors: stale second on + off == plain on + off, 1 strike). Mutation: the test on 0387013's code FAILS (max diff 0.135, the note stuck), passes with the fix.
  D1: AGENTS.md set-up bullet names the 16-steals-at-V40 exception (blocks of 256 only). D2: README CPU text gives the 1165 / 8-within figures at the default crack (0.3) and adds crack 1 (director's peak3 probe: 16 steals up to 1565 units, 8 up to 830, 4 within).
  Checks on a3ab61f: check_h2 items 0-6 PASS (0 warnings; MIDI 129 / 0; pluginval 10 SUCCESS), engine 0 warnings, suite 7664 / 0, check_docs ALL PASS. Engine unchanged, so no renders, calibration or web build change (the web build has no UI note queue).

- 2026-12-13 user: "the rain and wind are also supposed to pick up in intensity if you play either harder or faster" -> director answered from the code (only the overlay rain follows piano loudness via rain_follow; fused rain and wind do not respond; note rate is not measured) and proposed a storm-follows-playing control; user: "yes and make sure piano i and ii match in perceived volume currently piano ii especially at lower notes is much quieter". Crude meter now (--calibrate c 1, RMS 0.5 s >100 Hz, V80): II - I = -11.5 dB A0, -7.7 F1, -5.4 A1, -3.4 F2, -2.7 C#3, about -2 mid, +2 to +3.6 top octave.
  Intake (director): two jobs, both pass (clear). S1 storm follow: code, large (engine + plug-in state v2 + UI + docs + Wasm), script; L1 Piano II loudness match: code, normal, script (ISO 532-1 via mosqito 1.2.1, downloadable) + the user's ear. Both multi-file -> one P2 planner (Opus 5.5 medium) writes both plans (plans/s1-storm-follow.md, plans/l1-piano2-loudness.md); builders then run in parallel worktrees (S1 Opus 5.5 high, L1 Sonnet 5.5 medium; start tiers per routing_stats, unchanged). The user's "yes" is the approval stop.
  Director decisions (user may overrule): storm_follow 0-1, default 0.5, from note-on velocity and rate only (open-loop), multiplies mean wind and rain rate (a knob at 0 stays 0); v0/v1 states load storm_follow = 0 (kStateVersion 2 + fixture); Piano II matched to a smoothed Piano I loudness curve (not the recordings' key-to-key jumps), Piano I bit-identical. The standing rule "Piano II stays bit-identical" gives way for L1 (user decision 2026-12-13).

- S1 plan (Opus 5.5 medium planner, P2; plans/s1-storm-follow.md, e4c9a95): w = (V/127)^2; rho <- rho e^(-dt/1 s) + sum w / 1 s; A -> 1 - e^(-rho/2.3), rise 0.5 s, fall 3 s; wind x (1 + phi A) <= 30 m/s, rain x (1 + 9 phi A) <= 150 mm/h; law in Atmosphere.h, deposit in noteOn, update per tick, zeroed only by prepare(); storm_follow appended last (index-stable), in SmoothedParams; state v2 (v0/v1 load 0) + fixture. Director accepted N1-N7 (gains 1 / 9 fixed, no retune by the builder; Rain panel slot; fused rain follows by drop rate; a chance exemption only with drop-draw evidence; reset/CC120 keep the activity; EngineParams default 0.5; no new telemetry). S1 builder launched (Opus 5.5 high, worktree; cores 0,1). L1 planner (Opus 5.5 medium) still measuring.

- L1 plan (Opus 5.5 medium planner, P2; plans/l1-piano2-loudness.md). Measured (ISO 532-1 N5 over 1 s, 100 dB SPL full scale, mono, V80; II minus smoothed I): -24.1 phon A0, -16.1 A1, -13.1 A2, -11.6 C4, -9.3 C6, -3.4 C8 (II short at every key; the --calibrate meter hid it: spectral loudness summation). A pure gain needs +22.5 dB at A0 (V127 peak ~4.6 vs Piano I's loudest single note 1.19). Design: below C4 the bark and partial decay counted per frequency (exponent e_k = min(1, 2^((k-60)/12))), a 100 Hz cabinet high-pass, hashed partial phases, II's level moved into the drive as a generated table tineLevelDb(key, v) (Tools/fit_tine_level.py -> TineLevelTable.h); tools check_loudness.py / loudness.py (mosqito 1.2.1); engine test pins the curve. BS.1770 disagrees by ~6 LU (says II louder once Zwicker matches).
  Director review found the plan would overload chords: today's 6-note chord C3-G4 at master 0 peaks I 0.85 / 0.99 (V100 / V127), II 0.58 / 0.77 with 0.5-1 s RMS within 1.5 dB of I; +9..+12 dB on II -> ~2.7 before the tanh knee for about a second. Amendments A1-A5 in the plan: per-key shape from the single-note Zwicker match, overall offset T from three played passages as the midpoint of ISO 532-1 and BS.1770 (gate L6), a chord headroom gate L7 (II's chord peak <= I's, time above the knee <= max(I's, 30 ms)), N2-N7 accepted, one-number retune (--offset). L1 reclassified large (spectral change in both strike paths + generated table + tools): builder Opus 5.5 high (start tier for large; reason logged), core 2.

- 2026-12-13 16:20 UTC: the L1 builder (Opus 5.5 high) was cut off by the weekly Opus limit (resets Dec 16, 2am UTC); the session itself was moved to another model by the user. Its uncommitted work is in .claude/worktrees/agent-a7dd85e9c17c01ae7 (T0-T3 done: spectrum law, level in the drive, TineLevelTable.h at --init, tools written untested). Tier change logged: Opus unavailable -> a Sonnet 5.5 medium builder continues in the same worktree (the planner's original tier; first action a WIP commit). The S1 builder (Opus) was still running its verification at that time (all edits made, fixture written, uncommitted); if it is cut off too, the director finishes its verification and commit.

- S1 round 1 (builder Opus 5.5 high; worktree agent-ad887416a0994ebef, 7247d10, not pushed). Builder's numbers: engine 0 warnings; suite 7891 / 0 (base 7664); host 5887 / 0 (storm-follow scenes 5 of 5 block patterns bit-identical at 44.1 / 48 / 96 kHz; prepare chain identical); K1 dense D 0.17 dB (follow 0) / 0.30 (0.5), M 0.32 / 0.55 (1); follow-0 demos 7 of 7 identical; 180 weather-off singles + both calibrations identical; check_docs ALL PASS; frontend build; check_h2 0-6 PASS (0 warnings, pluginval SUCCESS); check_wasm 0 failures. cpu: the 7.5 s speed check FAILS on base (8.00 s) and new (8.23 s) alike on today's loaded machine (two other jobs running); spike ratios as before. To verify by the director on a quiet machine.
  Open points for the critics / director: (1) host + plug-in parameter-jump tests run at stormFollow 0 except the storm_follow jump (six old jumps failed at 0.5: the click allowance comes from weather-alone renders without notes); (2) the K1 dense run leaves out C4: re-striking C4 while its damper sounds misses K1 already at follow 0 on the base (3.66 dB) -> a possible pre-existing fused-level bug, to investigate separately; (3) demo: the storm is +10 dB in the gap after a dense run but masked while the piano plays; (4) storm_follow has ParameterID version hint 1: JUCE sorts AU parameters by hint then id hash, a parameter added later needs a higher hint (director confirmed in juce_AudioProcessorParameter.h:70-97) -> hint 2 in the fix round.
  Critics launched (Sonnet 5.5 high, the judge tier for Opus's work): correctness (fuzz, tests diff, state, the three points above) and spec + usability (audibility measured, docs vs code, UI). Second opinion for the large item: Codex absent and Opus out of quota until Dec 16 -> the director's own review of the diff stands in (a different model from worker and critics); logged.

- S1 critics (Sonnet 5.5 high). Spec + usability: pass, 0 blockers; decisions 1-8 all met with file:line; docs match the code; audibility measured (pure overlay, dB re follow 0, follow 0.5 / 1): soft slow +0.9 / +1.9, moderate (4/s V80) +4.4 wind +3.9 rain / +6.5 +6.0, hard fast (11/s V110) +6.6 +8.0 / +10.6 +9.8; the default overlay weather sits near -60 dBFS (piano -19 to -38), so the rise is masked while playing and heard in pauses; full fuse: rain shimmer RMS 4.0 -> 9.4 -> 18.0 cents at follow 0 / 0.5 / 1 after a dense run. Director: default stays 0.5 (user approved a moderate amount), the numbers go to the user. Minors: label, telemetry sentence, table rows, "at full", a UI-notes test.
  Correctness: fix_needed. Blocker: AU order (all 28 hints 1 -> storm_follow lands at AU index 7 of 28, shifting 20 parameters in Logic / GarageBand; needs hint 2). Major: same-key repeats miss K1 (8/s tremolo, fused wind: 5.97 dB at follow 0 on the base, 8.54 at 0.5) and the K1 test leaves C4 out. Minors: the jump tests at follow 0 are a weakening (stronger design: a weather-alone reference with the raised wind / rain); the CC120 check is weak; a forged v1 state with a storm_follow PARAM loads it (harmless). Verified clean: 160 fuzzed scenes bit-identical across blocks, 20 prepare chains, 48 base comparisons, the law within 4.3e-5, state paths, RT safety.
  Director probe on the major (scratchpad/s1d/rep.cpp, keys 36-84, tremolo 8/s and 2/s repeats): fused wind moves single 300 ms frames by 1.6-8.5 dB, but a calm piano retuned 2 or 4 cents (no storm) moves them by 0.9-11.8 dB; whole-passage level fused vs calm +0.9 / -0.5 dB (one case +2.5), retuned calm +-1.1 dB. So it is re-strike interference, not a level change by the storm: K1 stays a single-strike guarantee; documented as a known limit + a "repeated notes do not swell" check (passage within 4 dB).
  Round 2 (plans/s1-round2.md, F1-F6; P1 list written by the director): AU hint 2 from kLegacyValues.sinceVersion + test; jump tests back at follow 0.5 with a raised weather-alone reference; CC120 against a control; UI-notes test; K1 repeat check + known limit; texts. Builder Sonnet 5.5 medium (Opus out of quota; tier change logged), same worktree.

- L1 round 1 (two builders: Opus 5.5 high until the weekly limit, then Sonnet 5.5 medium; worktree agent-a7dd85e9c17c01ae7, 730315e, not pushed). Builder's numbers: T = -5.8 phon, headroom-limited by the chord gate L7 (the two models' midpoint would be -3.0); passages II - I: ISO 532-1 -5.93 / -5.02 / -5.85 phon (bass / middle / treble), BS.1770 -1.68 / +1.90 / -0.63 LU; gates L1 0.70, L2 0.96, L4 0.77 phon PASS, L5 0.454 vs 1.193 PASS, L7 0.726 vs 0.743 and 0.878 vs 0.934 PASS, L6 "PASS (headroom-limited)", L3 morph FAIL (5.57 phon at A7 V30 c 0.75; 25 of 93 points beyond 1.5); --calibrate 1 1 mean -31.55 dB (was -34.27): A0 -30.0 (-40.1), A1 -30.7 (-35.5), C4 -25.6 (-31.6), C8 -40.4 (-38.0); suite 7671 / 0; Piano I identical (180 singles, 6 event renders, --calibrate 0 1, check_calibration 0.14).
  Director review (scratchpad l1d/): (1) the per-key table copies ISO 532-1's third-octave band edges into the instrument: II's own level curve (--calibrate minus the table) has rms second difference 0.11 dB and largest adjacent step 0.29 dB, the table 0.54 / 1.63 dB, its two largest steps on the band edges at 355 Hz (keys 65-66) and 1413 Hz (keys 88-90). (2) L3's scatter is older than L1: deviation from the line at c 0.5, RMS of 1 s, A5 V80 -12.5 dB on the base c562b19 and -13.5 dB now (I's and II's partials add as complex amplitudes); a phase-aligned morph is a separate job, to be offered to the user. (3) L6's headroom branch is a real condition (the chord peak within 4 % of Piano I's and L7 passing), accepted.
  Round 2 (plans/l1-round2.md, R1-R4; P1 list by the director; same Sonnet builder resumed): smooth level law (smoothed gains, L1/L2 smoothed on both sides with the raw residual bounded at 3 phon, test: adjacent step <= 1.0 dB, rms second difference <= 0.2 dB), L3 as a known limit with regression bounds, T re-derived by L7, documents. Engine correctness critic (Sonnet 5.5 high, the judge tier for Opus's engine edits) runs on a separate checkout of 730315e. Tools and documents were Sonnet's work: their judge would be Opus 5.5 medium, out of quota until Dec 16, so a Haiku 5.5 high checklist critic plus the director's own verification stand in (logged as such).

- L1 engine critic (Sonnet 5.5 high, own checkout of 730315e, scratchpad l1c/report.md): pass, 0 blockers, 0 majors. Verified: Piano I at c 0 byte-identical to c562b19 (8 keys x 4 velocities x 3 weather sets, pedal / re-strike / release scenes, a 90-note steal scene, --calibrate 0 1 mean -31.91 dB, demos 01-05 and 07, --note and --events); every use of dIIr carries dIIi; K1 at c 1 worst 0.18 dB, at c 0.5 0.28 dB (limits 1 / 2; base 0.13 / 0.47); a Character change while notes ring is bit-identical; suite 7671 / 0; block-size null -300 dB at c 0.3 / 0.5 / 1; no NaN for keys 0-127; two mutations (table removed, bass law reverted) fail the new test. Minors: (M1) a re-strike of a sounding key at another velocity rescales the old ring at 0 < c < 1 (c 0.5, keys 36 / 60 / 84: base 0.96 / 0.12 / 0.24, new 0.68 / -0.005 / 1.08; on the base too; not at c 0 or 1) -> goes with the intermediate-Character follow-up; (M2) the pins need re-pinning after the refit (in R1); (M3) strikeLegacy at 0 < c < 1 lacks morphWeight (unreachable with the model; strikeLegacy is the path at exactly c 1).

- S1 round 2 (Sonnet 5.5 medium, d964388 on the worktree branch, no Source/DSP change). Builder's numbers: suite 7889 / 0, host 5875 / 0, follow-0 identity 7 of 7 demos + 180 singles + both calibrations, check_docs ALL PASS, check_h2 0-6 PASS 0 warnings, wasm 0 failures. F1 versionHintFor (27 at hint 1, storm_follow 2, tested); F2 jump tests at follow 0.5 with the reference's wind and rain through atmos at the chord's activity (A 0.520 at 1.0 s, 0.476 at 1.9 s): plug-in 543 / 0 with no exemption, host 7 of 1116 chord jumps exempted by name (chordDrops); F3 CC120 against a control, 40 of 40 host and 8 of 8 plug-in readings bit-equal; F4 eight UI notes raise wind 5.66 -> 6.77 m/s and rain 6.0 -> 16.9 mm/h and render bit-identically to MIDI; F5 repeated notes: passage energy within +-0.8 dB at keys 36 / 48 / 72 / 84, C4 +0.70 / +2.51 dB (follow 0 / 0.5; limit 4); F6 texts.
  Director review of the diff: accepted except the seven exemptions. Their evidence holds (frames 24-98 ms after the jump, steps of 0.030 against weather steps of 0.04-0.12 elsewhere, at most 2.3 x the line, 0 failures with Rain Level 0), but the seven were judged in no configuration, and before S1 every chord jump was judged. Round 3 (F7, same builder): each of the seven is also run and judged at Storm Follow 0 with the unchanged limits. Director's verification of d964388 (engine suite, follow-0 identity, calibrations, check_docs, check_h2) runs in scratchpad s1v/ on core 3; host tests follow on the final commit.

- S1 merged and verified (2026-12-13): merge 6e2aca8 (branch tip b0b7446) + review fixes 3e0f04a on claude/eager-babbage-l07usy. Round 3 (F7): the seven chordDrops cases are judged at Storm Follow 0: 7 of 7 pass, worst frame -4.5 dB against its line, worst step 0.68 of its line. Director's own runs: engine build 0 warnings; suite 7889 / 0 (d964388); host 5882 / 0 (b0b7446) and 5890 / 0 on the merged code (1109 jumps 0 click at the default follow); demos at PETRICHOR_STORM_FOLLOW=0 7 of 7 byte-identical to c562b19; --calibrate 0 / 1 identical (-31.91 / -34.27 dB); check_docs ALL PASS; check_h2 items 0-6 PASS, 0 warnings (state 116 / 0, hygiene 45 / 0, MIDI 142 / 0, automation 543 / 0, lifecycle 8 / 0, pluginval 10 SUCCESS).
  Check-the-check (Haiku 5.5 high, Sonnet made rounds 2-3): fix_needed on texts: 1 major (the F7 comment called the follow-0 reference "exact"; rain_follow still acts there) and 4 minors (README `ParameterID{id, 1}`; the F7 block lacked the landing-sample check; the CC120 control did not show its storm above calm; AGENTS.md "Adding a parameter" had no kLegacyValues step). All five fixed by the director in 3e0f04a (self-check: host re-run 5890 / 0, check_docs ALL PASS). Second opinion for the large item: Codex absent, Opus out of quota until Dec 16: the director's diff review stands in.
  Still open for S1: `PetrichorTests cpu` on a quiet machine (its speed check fails under load on the base too), the Wasm check and the web test build (with L1's final run).

- Web test build 16 (S1) published 2026-12-13, Version 8, same link https://claude.ai/artifact/SPXgyHpQhAN8x4WK51iJFp (built at 851cbb0: frontend build, build_web.py, check_wasm 0 failures: nulls -109.6 to -129.6 dB against native, blocks 37 and 1 against 128 at -330.8 dB, engine 3.49 MB, page 5.02 MB). Browser check (Playwright, scratchpad web/check16.js): no page errors; 40 fast notes in 4 s raise the readouts from wind 10.5 m/s and rain 14.1 mm/h to 13.7 m/s and 50.6 mm/h, back to 9.6 m/s and 12.8 mm/h 8 s later. The knob's short label "Storm Follow" was cut off in its slot ("STORM FOLL..."): now "Storm Fol." (851cbb0), like "Gust Len." and "Air Abs.". The published copy gets a claude:search tag (not in the repository's tool).

- L1 merged and verified (2026-12-13): merge 626ed2f (branch tip e2bd510; the director tightened the raw per-key bound to 2 phon in check_loudness.py, README, AGENTS.md). Director's own runs on the merged code (S1 + L1; scripts and logs in scratchpad fin2/): engine build 0 warnings; suite 7912 / 0 (pinned --calibrate 1 curve worst 0.005 dB over 26 points; table step 0.95 dB, V80 rms second difference 0.091 dB); host 5890 / 0 (1109 jumps, 0 click; the 7 chord drops at Storm Follow 0: 7 pass); check_loudness exit 0: L1 smoothed 0.47 / raw 1.55, L2 0.85 / 1.23, L3 median +0.10, worst 5.72, rms 1.72, L4 1.10, L5 0.480 vs 1.193, L6 headroom-limited (T -5.60, midpoint -2.92, mean passage gaps ISO -5.42 phon, BS.1770 +0.05 LU), L7 pass; identity against the base c562b19: demos 01-05 and 07 at Storm Follow 0, 48 of 48 Piano I singles and --calibrate 0 1 (mean -31.91 dB) byte-identical; --calibrate 1 1 mean -31.34 dB (was -34.27; II new - old: A0 +10.1, A1 +4.6, A2 +3.4, C4 +6.3, C5 +2.0, C6 +3.4, C7 -2.3, C8 -2.9 dB); check_calibration PASS; check_docs ALL PASS; check_h2 items 0-6 PASS (state 116 / 0, hygiene 45 / 0, MIDI 142 / 0, automation 543 / 0, lifecycle 8 / 0, pluginval strictness 10 SUCCESS), 0 warnings.
  Checklist critic (Haiku 5.5 high; Sonnet made the tools, tests and documents): fix_needed, 0 blockers, 2 majors, 2 minors; C1-C5 and C8 pass (limits in code = documents, zero removed test lines, the table is generated, constants agree, no gate-metric or fixture file touched). Major 1 (L6 passes through its headroom clause, T is 2.7 phon off the two models' midpoint): by design (plan amendment: the chord gate L7 limits T), disclosed in README and AGENTS.md, goes to the user as a known limit; no change. Major 2 (README has no one-number retune) and one minor (README omits the midpoint and the passage gaps): not so, README's Level paragraph ends with `fit_tine_level.py --offset T --write`, rebuild, `check_loudness.py` and carries both numbers (the critic missed the end of a long line). Minor (requirements-loudness.txt lacked numpy and scipy, imported directly): added by the director (self-check).
  Second opinion: Codex absent, Opus out of quota; the director's review stands in (logged; an Opus second opinion can follow after Dec 16).
- CPU gate, open (2026-12-13): `PetrichorTests cpu` alone on the quiet machine, merged code: 39 checks, 1 failure, the absolute speed check (best of 5 <= 7.5 s): 7.95 s, and 7.74 s pinned to core 3; the 38 spike checks pass. The base (c562b19 engine) the same hour: 7.47 s, 39 / 0. The same base code read 6.02 and 6.33 s on this VM earlier (B14), so the VM is about 20 % slower today and the limit's headroom is gone; the merged build is 4-6 % above the base in the same hour. Attribution (scratchpad cpu/bench.cpp: the test's scene with Storm Follow, rain and wind as arguments, blocks of 128, core 3): base 6.71-6.78 s; merged at Storm Follow 0 6.53-6.78 s (no cost from S1's or L1's code); merged at 0.5 6.79-7.18 s; Storm Follow 0 with the wind at 12 m/s by hand 6.95 s, with the rain at 44 mm/h by hand 6.79 s. The scene plays 29 V100 notes a second, so its activity saturates and the wind rises from 8 to 12 m/s; gprof: updateWeights 0.30 -> 0.66 s (378k -> 487k calls: the wind-timbre centre moves faster and crosses its refresh thresholds more often). A user could always set that wind by hand; what is new is the cost at the default settings under dense, hard playing. Not changed: the test, its scene, its limit (never weaken tests). README's performance line now states the cost (about 5 %). For the user to decide: leave it (the gate passes at the reference speed by estimate: 6.0 x 1.05 = 6.3 s), gate the old workload at Storm Follow 0 and add a relative bound for the default, or optimise the wind-timbre refresh (changes Piano I's output under wind, needs the full re-validation).
- Web test build 17 (S1 + L1) published 2026-12-13, Version 9, same link https://claude.ai/artifact/SPXgyHpQhAN8x4WK51iJFp (built at 626ed2f: frontend build, build_web.py, engine 3.49 MB, page 5.02 MB; check_wasm 0 failures: nulls -109.6 to -131.6 dB against native at character 0 and 1, blocks 37 and 1 against 128 at -330.8 dB). Browser check (Playwright, scratchpad web/check16.js, shot17.png): no page errors; 40 fast notes in 4 s raise the readouts from wind 9.4 m/s, rain 12.7 mm/h to 13.4 m/s, 50.2 mm/h; 8 s later 8.7 m/s, 12.0 mm/h.
- Follow-ups to offer the user (pre-existing, not part of L1): at 0 < Character < 1 Piano I's and II's partials add as complex amplitudes, so single keys cancel or reinforce (A5 V80 at c 0.5 about 12 dB under the line, on the base too; L3 bounds it: worst 5.72 phon); a re-strike of a sounding key at another velocity rescales the old ring at 0 < c < 1 (engine critic M1).

## Next action
- 2026-12-13: S1 and L1 are merged and verified, web build 17 is published. Open for the user: the strict CPU gate (`PetrichorTests cpu`, 7.74-7.95 s against 7.5 s on today's slower VM; base 7.47 s; see the Log's "CPU gate, open"), whether II's overall level should go above the headroom-limited T = -5.6 phon, and the two intermediate-Character follow-ups.
- All engineering items closed (B13, H1, H2, B14, B16, H1d, H1e, the second opinion and its follow-up). Open: B15 acceptance, the user's listening test at https://claude.ai/artifact/583cmCi8UqrwtW89qwsEV7; the manual checklist (docs/manual-checklist.md) for what the container cannot run.
- B15 final stimuli (director, self-check: running the existing pipeline): build_abtest.py --inline (full, 8.78 MB,
  46 trials) and --lite with today's engine (build-engine at f4f4835; native, which nulls the Wasm engine at
  -110 to -130 dB, so render_note.mjs was not needed) and build-baseline as the detect control; check_abtest 27/27 on
  both pages (loudness max 0.0000 dB, onset max 0.042 ms, 10,000 sessions 50.057 %, no leak, 26 clips decode in
  Chromium, keyboard session to JSON, no external requests, lite 2.51 MB). For the artifact viewer: page.html
  follows data-theme as well as prefers-color-scheme and has a claude:search tag; page.js exports the JSON through
  the viewer's downloads capability when it is there (a plain link elsewhere). Published as a fragment (document
  wrapper stripped) with capabilities {downloads}: https://claude.ai/artifact/583cmCi8UqrwtW89qwsEV7. Waiting on the
  user's listening (acceptance b): the exported JSON names the trials.
- B16 running (2026-12-12): two builders in parallel worktrees. B16 docs (Sonnet 5.5 medium; class docs, normal, checklist + judgment: script check_docs.py first, then an Opus 5.5 medium judge; final second opinion Opus 5.5 high, Codex absent): README/AGENTS.md to the current model, Tools/check_docs.py, blob.py verify's RELS source, the B18 research scripts, docs/manual-checklist.md, a Known limits section. H1d (Sonnet 5.5 medium; code, normal, script): the click negative control at several jump times, a local step line if needed, no limit loosened. Final run script: scratchpad/b16/final.sh (every gate, clean builds, check_h2 0-6). Carried into B16:
  (docs and final run; README's PianoHybrid text, B18 research scripts, blob.py verify's RELS source; carried: F#7
  soft layers' early decay ~4 dB too slow (D1 F#7 layer 2 at 0.5 s +1.96 dB); H1's click negative control away
  from 1.0 s (H2b); a manual checklist of what the container
  cannot verify). Web test build republished after each verified merge (13: B14; https://claude.ai/artifact/SPXgyHpQhAN8x4WK51iJFp; 8 stays at its old link).
