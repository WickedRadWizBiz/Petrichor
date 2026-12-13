# L1 round 2: a smooth level law, the morph gate, re-derived offset (2026-12-13)

Base: worktree branch `worktree-agent-a7dd85e9c17c01ae7` at 730315e (round 1, built by two builders). This is the
director's fix list after reading the diff and measuring the build (scratchpad `l1d/`). The engine code of round 1
(the bass spectrum, the cabinet term, the hashed phases, the level in the drive) stays as it is. An engine
correctness critic runs in parallel on a separate checkout; its findings, if any, follow as a second list.

Ordered tasks (P1 list; one Sonnet-class builder).

## R1 The level law is smooth across keys (the table bakes in the loudness model's band edges)

Evidence. `PetrichorRender --calibrate 1 1` (RMS above 100 Hz) minus `kLevel80Db`, per key, is II's own level
curve: rms second difference 0.11 dB, largest step between adjacent keys 0.29 dB (the curve before L1: 0.10 / 0.40).
The table: 0.54 / 1.63 dB, and II's level now has the same roughness (0.55 / 1.60). The two largest steps sit on
ISO 532-1's third-octave band edges: keys 65 -> 66 (349 -> 370 Hz, edge 355 Hz) -1.4 dB, keys 88 -> 89 -> 90
(1319 -> 1397 -> 1480 Hz, edge 1413 Hz) -1.6 and -1.5 dB. A near-sine fundamental crossing a band edge steps in the
model, not in the ear: the per-key fit copied the model's staircase into the instrument as uneven neighbouring keys.
Piano I's side is already smoothed over keys (+-6, local-linear); II's side must be treated the same way.

Change (`Tools/fit_tine_level.py`, `Tools/check_loudness.py`, the generated header, the test):
1. Fit: solve the exact per-point gains as now, then smooth them across keys with the same `loudness.smooth_keys`
   (half 6) before they enter the table. V80: `L80(k)` = the smoothed gain curve at every key (88 values; the table
   layout can stay). Other velocities: `Delta_raw(k, V) = g(k, V) - g(k, 80)` at the keys measured (same key, so most
   of the staircase cancels), smoothed across keys, then sampled at the 16 key anchors. Because phon per dB is not
   exactly 1, refine: with the smooth table, measure the residual (target - II's N5), smooth it across keys, add it,
   repeat until the smoothed residual is within 0.1 phon everywhere (the solve works on third-octave powers, so this
   needs no new renders). Drop `regularise()` and its limits; `--every-key` may go if nothing needs it.
2. Gate L1 (V80, every key) compares like with like: `smooth_keys (II's N5)` against Piano I's smoothed N5 + T,
   limit 1.0 phon at every key. The raw per-key residual is printed (worst, rms, the keys of the three largest) and
   bounded at 3.0 phon: it is the model's staircase and must not hide a real hole. Gate L2 (the other velocities):
   the same, smoothed across the keys it measures, limit 1.0 phon, raw printed and bounded at 3.0. Say in the tool's
   header text why (two lines: the evidence above).
3. `Tests/EngineTests.cpp` `testPianoIILevel` (b): the largest step of `tineLevelDb` between adjacent keys is checked
   at V30 / 50 / 80 / 110 / 127, limit 1.0 dB (today 2.0, V80 only), plus the rms second difference of the V80 curve
   over keys 21-108, limit 0.2 dB. If the smooth fit cannot meet these, report the numbers; do not loosen them.
   Re-pin (a) after the refit (same 26 points, same 0.3 dB tolerance).
4. Report: the new table's largest adjacent step and rms second difference, and `--calibrate 1 1` before / after at
   A0, A1, A2, C4, C6, C8 with the mean.

## R2 The morph gate L3 measures an older defect; make it say so

Evidence (RMS of the first second, mono, deviation from the straight line between c = 0 and c = 1, at c = 0.5):
A5 V80 -12.5 dB on the base c562b19 and -13.5 dB now; D#7 V80 -7.4 / -3.2; A7 V30 -4.6 / -3.4; A6 V80 +1.5 / +3.1.
Between I and II a partial's two amplitudes add as complex numbers, so single keys cancel or reinforce by their
relative phase; it was there before L1 and L1 neither causes nor fixes it. A phase-aligned morph is a separate job
(logged for the user as a follow-up); do not attempt it here.
- `kMorphLift` stays (it centres the median). After R1's refit, re-centre it: the median deviation at c = 0.5 within
  +-0.3 phon; change only the constant.
- L3 enforces what the lift controls and guards the rest against regression: FAIL if the median at c = 0.5 is
  outside +-0.5 phon, or the worst single deviation exceeds 8.0 phon, or the rms over all points exceeds 2.5 phon.
  The printed line names it: "known limit: I's and II's partials interfere at intermediate Character (README Known
  limits)" with worst, rms, and the count beyond +-1.5 phon.
- README "Known limits": one bullet with the measured numbers (worst point, rms, how many of the points beyond
  1.5 phon, that it is mostly from A5 up, that the two ends are unaffected, and the cause in one clause).

## R3 Re-derive the offset T after the refit

The chord gate L7 decides T (amendment A2): the largest T, in steps of 0.1 phon and no higher than the two models'
midpoint, at which L7 holds at V110 and V127. The smooth table moves the six chord keys by up to 1.5 dB each, so the
old T = -5.8 no longer follows. Redo the search with the smooth fit, write the header with that T, rebuild, and run
the whole `check_loudness.py`. L5, L6 and L7 stay as coded. Report T, the three passages' gaps in both models, and
L7's four peaks.

## R4 Documents and hygiene

- README "Loudness calibration" and AGENTS.md directive 8 state which gates must pass and how L1 / L2 are defined
  (smoothed on both sides, raw bounded), T and that it is headroom-limited, the passages' gaps in both models, and
  the one-number retune (`fit_tine_level.py --offset T --write`, rebuild). Remove what R1 made untrue ("every key
  within 1 phon" of the raw curve, the regularisation step).
- AGENTS.md section 3: the "Piano I <-> II" row still describes II's level as "trim +9 -> -10 dB" if it was not
  updated; it must name `tineLevelDb` (generated table), the bass exponent `e_k`, the 100 Hz cabinet term and the
  hashed phases, with the constants as in the code. README's formula text the same. Run `python3 Tools/check_docs.py`.
- Engine suite `0 failures`; `PetrichorRender --calibrate 0 1` and `check_calibration.py` unchanged for Piano I
  (state the numbers); Piano I bit-identical to the base (the 180 singles and the event renders of round 1).

## Rules
- Engine sources: only `Source/DSP/TineLevelTable.h` (generated) and the `kMorphLift` constant may change. No other
  edit under `Source/`. `Tools/hybrid/compare_to_recordings.py` and the strict velocity test stay untouched.
- Never weaken a test. The L1 / L2 change above is the director's correction of the gate's definition, not a
  licence to loosen anything else; L5, L6, L7 and the engine checks keep their limits.
- Commit on the worktree branch only; do not push. Work in progress is committed as "Work in progress (L1 round 2,
  unverified)".
