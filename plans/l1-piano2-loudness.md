# L1: Piano II matches Piano I in perceived loudness

User decision 2026-12-13: "make sure piano i and ii match in perceived volume currently piano ii especially at lower
notes is much quieter". Director's decisions 1–5 (task brief) bind this plan; where one needs a call it is in §5
(`needs_director`). Planner: Opus 5.5. Builder: one Sonnet-class builder, tasks in order. Line numbers are from
commit 0992944 (the S1 builder works in `PetrichorEngine.cpp` / `Parameters.h`, not in `PianoVoice.cpp`; re-find
anchors by the quoted code if lines moved).

Scratch measurement (planning, reproducible): `/tmp/claude-0/s/240610958331/scratchpad/l1/`
- `loud.py` render (`PetrichorRender --note`, pinned `taskset -c 2`) + ISO 532-1 (mosqito) + BS.1770 momentary
- `smooth.py` the key smoother; `run.py` the measurement grid (→ `meas.json`); `analyze.py` smoothing, gain solve,
  calibration sensitivity, morph (→ `analysis.json`); `table.py` (→ `table_measured.txt`)
- `iimodel.py` a Python copy of II's tine laws (validated against the engine: 18 key×velocity points, loudness within
  0.1 phon, peak within 4 %, `validate.py`); `explore*.py` the design search; `design2.py` the chosen design
  (→ `design2.json`, `table_design.txt`); `md_tables.txt` the tables below.
The builder turns `loud.py` + `smooth.py` + the solve of `analyze.py` into `Tools/loudness.py`,
`Tools/check_loudness.py` and `Tools/fit_tine_level.py` (task T5).


## Director amendments (2026-12-13; these override the text below where they differ)

Measured by the director on today's engine (`--events`, the chord C3 E3 G3 C4 E4 G4, master 0 dB, factory width):
Piano I peaks 0.85 (V100) and 0.99 (V127, already in the master's tanh knee above 0.8); Piano II 0.58 and 0.77, and its
RMS over 0.5–1.0 s is within 1.5 dB of Piano I's. The single-note Zwicker match would add +9 to +12 dB to II in that
range: a V127 chord would then peak near 2.7 before the knee and sit in the knee for about a second (a static tanh on
sustained tones: audible distortion). A chord's partials already spread over many critical bands, so the single-note
match overstates the gap for played music, and BS.1770 says so too (N1). Therefore:

- **A1 Shape from single notes, overall level from played passages.** The per-key, per-velocity targets are
  `smoothed I + T` with one global offset T (phon, the tool's `--offset`, stored in the generated header and printed).
  The gates L1/L2 judge the gap against `smoothed I + T` (limits unchanged: ±1 phon at V80, ±2 elsewhere).
  T is set from three standard passages defined as event lists in `Tools/loudness.py` (each 8–12 s, no long silences,
  V60–V110, rendered at `character` 0 and 1 with the bare settings): (P1) bass: a left-hand line and fifths over A0–A2;
  (P2) middle: 4–6-note chords and a line over C3–C5; (P3) treble: a melody with thirds over C5–C7.
  For each passage and instrument compute Z = ISO 532-1 N5 loudness level (phon) over the whole passage and
  B = BS.1770 K-weighted mean-square loudness over the whole passage (LUFS, ungated; say so). With the table fitted at
  T = 0, let dZ and dB be the means over the three passages of II − I. Set **T = −(dZ + dB) / 2** (the midpoint of the
  two standard models; expected a few phon below 0), refit with `--offset T`, re-measure, and confirm the passage gaps
  are then within 0.7 of ±(dZ − dB)/2 (one more iteration if not). Print dZ, dB, T and the per-passage gaps.
  New gate **L6**: after the refit, |mean Z gap + mean B gap| ≤ 1.0 (i.e. T is the midpoint); the two residuals are
  printed and stated in the README as the models' disagreement. `--events` gets an optional trailing `[masterDb]`
  argument (default 0, as `--note`) so passages can be rendered below the knee (use −18).
- **A2 Chord headroom gate L7** (tool) and in `testPianoIILevel` (f): the chord C3 E3 G3 C4 E4 G4 struck together at
  V110 and V127, factory width 0.7, rendered below the knee and rescaled to the factory master (−2 dB): II's peak ≤
  Piano I's peak for the same chord and velocity, and the time II spends above 0.8 (the knee) within the first 2 s is
  ≤ max (Piano I's, 30 ms). If the loudness-derived T breaks it, lower T until it holds, print "headroom-limited" and
  the residual; never raise the knee or change the master stage.
- **A3 Answers to §5:** N1 as amended by A1 (both models, midpoint; BS.1770 no longer information only). N2 accepted
  (single-note cap: Piano I's own 1.19 per channel at width 0.7). N3 accepted (the bass timbre changes; state it in
  the README). N4 accepted (report per key). N5 accepted. N6 accepted (late loudness: information only). N7
  confirmed: the 180 singles are Piano I's 30 keys × V30/50/80/100/110/127 at `character` 0.
- **A4 Size and builder.** Reclassified large (spectral change in both strike paths, a generated table, three tools,
  passages): the builder is Opus-class. The cabinet corner stays 100 Hz; do not retune design constants by taste.
- **A5 One-number retune.** `fit_tine_level.py --offset T --write` must be the only step needed to move II's overall
  level later (the user's ear has the last word); document that in the README beside the tool.

## 0. Summary

- Measured (ISO 532-1 Zwicker, N5 over the first second, phon, 100 dB SPL at full scale): Piano II is quieter than
  the smoothed Piano I curve at **every** key, not only the bass: at V = 80 −24.1 phon at A0, −16.1 at A1, −13.1 at
  A2, −11.6 at C4, −9.3 at C6, −3.4 at C8 (range −24.1 … −1.7). The `--calibrate` meter hid most of it: it removes the
  bass fundamentals and averages 0.5 s of RMS, while I's loudness is in its broadband attack (spectral loudness
  summation) and II's energy sits in two or three partials.
- A pure gain would need +22.5 dB at A0 (+19 dB at V127), which puts II's A0 peak at V127 near 4.6 per channel
  (Piano I's loudest single note: 1.19). So II's bass gets the loudness from partials the ear hears:
  **(a)** below C4 the bark and the partial decay are counted in frequency, not in partial number
  ($b^{(n-1)e_k}$, $\sigma_1(1 + 0.9(n-1)e_k)$, $e_k = \min(1, 2^{(k-60)/12})$; from C4 up exactly today's law);
  **(b)** a 100 Hz second-order "cabinet" high-pass on II's partials; **(c)** hashed partial phases (crest factor);
  **(d)** II's level moves from the voice's output gain into its drive, as a fitted table
  `PianoVoice::tineLevelDb (key, velocity)` (30 key anchors at V80 + a 16 × 4 velocity correction, generated by
  `Tools/fit_tine_level.py` from the loudness measurement). Then the gains left are +2 dB (A0) to +13 dB (D♯4),
  II's V127 peaks stay ≤ 0.81 per channel, and the velocity law follows I's (V30 −5 dB mid-keyboard).
- Piano I is untouched: every change is multiplied by `c` or lives in II-only code; `--calibrate 0 1` and the 180
  Piano I singles stay bit-identical.

## 1. Metric, calibration, statistic, smoothing, measurement

### 1.1 Metric and statistic
- **Primary:** ISO 532-1:2017 time-varying loudness (Zwicker), `mosqito.sq_metrics.loudness_zwtv(signal_Pa, 48000,
  field_type="free")` (mosqito 1.2.1; it imports matplotlib at import time, so the requirement is
  `mosqito==1.2.1 matplotlib`; checked here with numpy 2.5 / scipy 1.18, runs). N(t) in sone at 2 ms steps.
- **Statistic:** N5 = the 95th percentile of N(t) over the first 1.0 s after note-on (500 frames), converted to
  loudness level in phon ($L_N = 40 + 33.22\log_{10}N$ for N ≥ 1, ISO 532-1's relation below 1 sone otherwise).
  Why: ISO 532-1 recommends N5 for time-varying sounds; it is the attack-and-early-decay loudness by which a single
  struck note is judged, robust to a single-frame spike (N5 and Nmax differ by < 0.2 phon here); one second covers I's
  whole fast decay (C4: 85.7 phon at 0.1 s, 68.8 at 1.0 s). **Information:** "late" = phon of the mean N over 1–2 s
  (II sustains differently), printed, never gated.
- **Secondary cross-check:** ITU-R BS.1770-4 momentary loudness, self-implemented (K-weighting with the standard's
  48 kHz biquads, 400 ms rectangular window, 10 ms hop, both channels, −0.691 dB); statistic: max momentary over
  windows ending ≤ 1.4 s, in LUFS (calibration-free). It disagrees with Zwicker systematically (see 1.5 and N1).

### 1.2 Playback calibration
Engine output units at `master` 0 dB (pre-knee) with **0 dBFS RMS = 100 dB SPL** (a full-scale sine 97 dB SPL;
sample x → x · 2 Pa). Rendered with `masterDb` −12 (`PetrichorRender --note k v 2.2 out.wav c 0 0 1 -12`: weather,
crack, air absorption, resonance off, `settled` 1) and multiplied back by +12 dB (the master is linear below the
knee: −12 vs −24 dB renders agree to 1.2e-6). Why 100 dB: Piano I's C4 at V80 then reads 79 dB SPL RMS over its first
50 ms and 86 phon, the level of a grand at the player's bench at mezzo-forte; the factory master (−2 dB) puts the
loudest single notes near 95–98 dB SPL peak.
**Sensitivity** (today's II, V80, every 6th key, gap II − I at 90 / 100 / 110 dB): A0 −25.9 / −24.2 / −23.1;
D♯1 −23.3 / −21.7 / −20.3; A1 −16.5 / −15.2 / −14.4; from D♯2 up within ±0.6 phon of the 100 dB value (A4
−9.4 / −9.1 / −8.8, D♯7 −1.6 / −1.9 / −1.9). So the treble and middle are insensitive; the deep bass moves
≈ ±1.5 phon per ±10 dB because today's II there is a near-threshold fundamental. Handling: the fit is done at 100 dB;
`check_loudness.py` re-measures V80 every 6th key at 90 and 110 dB and gates |gap| ≤ 2 phon there (after the
redesign II's bass energy sits at partials 3–8, like I's, so the sensitivity should drop; the tool reports it).

### 1.3 Stereo width
Loudness is measured on the mono sum (L + R)/2 at **width 0**. Why: Piano I's mono sum is width-invariant (the engine
holds its level on the mid: 79.4 / 79.4 phon at A0, 85.9 / 85.9 at C4, width 0 vs 0.7), II's key pan and mode-pair
side at 0.7 would otherwise make the result depend on the pan law (a per-ear average at 0.7 moves I by +0.7…+3.7
phon and II by −0.1…−2.1, `widthcheck.py`). **Peaks** are measured per channel at the factory width 0.7 (what a
listener gets; I's loudest single note is E6 V127 at 1.19 per channel there, 0.61 at width 0).

### 1.4 Smoothing of Piano I
Local-linear regression over keys with tricube weights $w = (1 - (|\Delta k|/7)^3)^3$, |Δk| ≤ 6 (a one-octave,
13-key window, `smooth.py`). Local-linear keeps A0 and C8 unbiased (a plain moving mean bends the ends). I's
key-to-key scatter about it at V80: std 1.37 phon, max 3.45 (C4 85.9 vs smoothed 82.8; A3 78.7 vs 81.6). At the other
velocities the same smoother runs on the keys measured there.

### 1.5 Measured table, V = 80 (every 3rd key; every key was measured)
"Gain to close" is solved exactly on II's own render (II alone scales with the playback level, so the solve evaluates
Zwicker at 100 + g dB; secant, ≤ 0.1 phon). "Design" columns: the proposed spectrum (§2.1) in the validated Python
model, gain solved the same way.

| key | I | smoothed I | II | gap II − sI | gain to close, today's spectrum (dB) | late 1–2 s: I / II | BS.1770 Mmax II − I (LU) | design: gain (dB) | design: BS.1770 II − I | design: late II − I |
|---|---|---|---|---|---|---|---|---|---|---|
| 21 A0 | 81.5 | 81.3 | 57.3 | -24.1 | +22.5 | 75.1 / 33.4 | -3.9 | +2.1 | +4.5 | -7.1 |
| 24 C1 | 79.4 | 80.6 | 58.1 | -22.5 | +20.5 | 73.2 / 37.3 | -2.8 | +2.2 | +4.3 | -6.5 |
| 27 D#1 | 81.6 | 80.2 | 59.9 | -20.2 | +17.9 | 76.0 / 42.7 | -2.9 | +2.2 | +2.9 | -9.6 |
| 30 F#1 | 78.9 | 79.7 | 61.7 | -18.0 | +15.5 | 74.0 / 47.2 | -2.1 | +3.0 | +3.4 | -8.6 |
| 33 A1 | 78.5 | 79.4 | 63.3 | -16.1 | +14.8 | 68.8 / 47.5 | -0.6 | +4.2 | +5.4 | -4.4 |
| 36 C2 | 80.2 | 80.0 | 65.4 | -14.6 | +14.2 | 67.7 / 50.3 | -0.7 | +4.7 | +5.1 | -2.7 |
| 39 D#2 | 81.3 | 80.5 | 66.7 | -13.8 | +13.6 | 70.8 / 53.3 | -1.4 | +5.6 | +4.8 | -5.0 |
| 42 F#2 | 80.1 | 80.3 | 68.0 | -12.4 | +12.0 | 71.2 / 55.2 | -1.9 | +6.5 | +4.8 | -6.1 |
| 45 A2 | 79.7 | 79.9 | 66.8 | -13.1 | +12.5 | 67.4 / 53.1 | -1.7 | +8.8 | +7.2 | -3.3 |
| 48 C3 | 79.1 | 80.7 | 68.4 | -12.2 | +11.9 | 66.1 / 55.1 | -2.6 | +9.3 | +6.7 | -1.1 |
| 51 D#3 | 83.8 | 81.0 | 69.9 | -11.1 | +11.6 | 69.1 / 55.5 | -4.2 | +9.2 | +5.0 | -3.3 |
| 54 F#3 | 80.0 | 81.0 | 70.8 | -10.2 | +10.2 | 65.6 / 56.8 | +0.5 | +9.0 | +9.5 | +0.4 |
| 57 A3 | 78.7 | 81.6 | 69.7 | -11.9 | +11.9 | 62.9 / 54.1 | +1.5 | +11.4 | +12.9 | +3.2 |
| 60 C4 | 85.9 | 82.8 | 71.3 | -11.6 | +12.1 | 63.0 / 54.4 | -6.6 | +12.1 | +5.5 | +3.9 |
| 63 D#4 | 82.8 | 83.3 | 71.4 | -11.9 | +12.4 | 62.3 / 53.7 | -3.2 | +12.4 | +9.3 | +4.4 |
| 66 F#4 | 83.0 | 81.9 | 72.1 | -9.7 | +10.1 | 62.0 / 54.6 | -4.6 | +10.1 | +5.5 | +2.9 |
| 69 A4 | 79.7 | 80.3 | 70.6 | -9.7 | +10.3 | 50.4 / 52.4 | -2.5 | +10.3 | +7.8 | +12.1 |
| 72 C5 | 78.0 | 79.0 | 70.8 | -8.2 | +8.4 | 53.8 / 51.1 | +1.3 | +8.4 | +9.7 | +5.7 |
| 75 D#5 | 78.5 | 78.2 | 71.3 | -6.9 | +7.2 | 56.6 / 51.2 | -1.4 | +7.3 | +5.8 | +1.5 |
| 78 F#5 | 78.2 | 77.6 | 71.8 | -5.8 | +6.0 | 46.3 / 51.3 | -4.4 | +6.1 | +1.7 | +10.6 |
| 81 A5 | 75.3 | 78.0 | 70.1 | -7.9 | +8.4 | 44.5 / 49.0 | -1.4 | +8.5 | +7.0 | +12.0 |
| 84 C6 | 79.8 | 78.4 | 69.2 | -9.3 | +9.5 | 35.3 / 44.6 | -2.7 | +9.6 | +6.8 | +18.9 |
| 87 D#6 | 77.3 | 78.0 | 69.3 | -8.7 | +8.9 | 45.2 / 42.7 | -2.5 | +9.0 | +6.4 | +6.9 |
| 90 F#6 | 76.1 | 75.9 | 71.1 | -4.8 | +5.1 | 49.9 / 43.2 | -0.3 | +5.2 | +4.8 | -1.2 |
| 93 A6 | 73.4 | 74.1 | 70.0 | -4.1 | +4.4 | 29.2 / 41.7 | +1.6 | +4.4 | +6.0 | +17.0 |
| 96 C7 | 71.5 | 73.1 | 68.3 | -4.8 | +5.0 | 20.6 / 39.8 | +0.3 | +5.0 | +5.4 | +23.6 |
| 99 D#7 | 70.7 | 73.0 | 68.8 | -4.2 | +4.4 | 23.0 / 40.5 | +6.0 | +4.3 | +10.3 | +22.0 |
| 102 F#7 | 72.4 | 73.2 | 71.3 | -1.9 | +1.9 | 25.6 / 42.2 | +5.1 | +1.9 | +6.9 | +20.7 |
| 105 A7 | 73.0 | 73.1 | 70.4 | -2.7 | +2.7 | 19.8 / 42.5 | +3.2 | +2.8 | +6.0 | +26.3 |

Reading: II is short by 10–16 phon from A1 to D♯4 and by 20–24 phon at A0–D♯1; 2–9 phon above F♯6. BS.1770 says
the opposite in the treble (+5…+8 LU) and almost no gap in the bass: K-weighting has no spectral-loudness summation
(I's attack spreads over many critical bands; II's is two or three partials) and no low-frequency threshold (II's
27.5 Hz fundamental counts in full), and its 400 ms window favours II's sustain. Zwicker is the right model for this
question; BS.1770 stays information (N1).

### 1.6 Other velocities (every 3rd key): smoothed I / II / gap / gain (dB), and II's V127 peak


| key | V30 sI / II / gap / gain | V50 sI / II / gap / gain | V110 sI / II / gap / gain | V127 sI / II / gap / gain | V127 II peak w0 today → design (w0.7 est.) |
|---|---|---|---|---|---|
| 21 A0 | 68.9 / 43.2 / -25.7 / +23.2 | 77.3 / 50.1 / -27.2 / +24.9 | 85.0 / 63.2 / -21.8 / +20.3 | 87.7 / 67.0 / -20.7 / +19.4 | 0.282 → 0.429 (0.74) |
| 24 C1 | 70.3 / 43.9 / -26.4 / +23.5 | 76.7 / 50.9 / -25.8 / +22.9 | 84.6 / 64.5 / -20.2 / +18.3 | 87.0 / 68.0 / -19.0 / +17.6 | 0.253 → 0.469 (0.80) |
| 27 D#1 | 69.8 / 45.0 / -24.7 / +20.0 | 76.2 / 52.3 / -23.9 / +19.9 | 84.2 / 66.0 / -18.2 / +16.7 | 86.5 / 69.6 / -16.9 / +16.2 | 0.234 → 0.469 (0.80) |
| 30 F#1 | 68.1 / 48.1 / -19.9 / +16.6 | 76.0 / 54.6 / -21.4 / +17.6 | 83.9 / 66.7 / -17.2 / +15.3 | 86.4 / 70.0 / -16.3 / +15.5 | 0.215 → 0.330 (0.56) |
| 33 A1 | 67.0 / 50.3 / -16.6 / +14.4 | 75.7 / 56.9 / -18.8 / +17.2 | 83.7 / 67.7 / -16.1 / +14.8 | 86.2 / 70.5 / -15.7 / +15.2 | 0.198 → 0.431 (0.72) |
| 36 C2 | 68.2 / 53.0 / -15.2 / +13.4 | 76.7 / 59.6 / -17.1 / +16.2 | 84.5 / 69.9 / -14.6 / +14.4 | 86.9 / 72.4 / -14.5 / +14.3 | 0.181 → 0.398 (0.65) |
| 39 D#2 | 68.9 / 55.4 / -13.5 / +12.6 | 77.2 / 61.0 / -16.1 / +15.2 | 84.8 / 71.2 / -13.6 / +14.1 | 87.2 / 73.7 / -13.5 / +14.2 | 0.166 → 0.419 (0.68) |
| 42 F#2 | 68.8 / 57.2 / -11.6 / +10.4 | 77.0 / 62.3 / -14.6 / +12.8 | 85.0 / 72.1 / -12.8 / +12.8 | 87.6 / 74.3 / -13.3 / +13.8 | 0.153 → 0.431 (0.69) |
| 45 A2 | 67.7 / 56.3 / -11.4 / +10.7 | 75.7 / 61.1 / -14.6 / +12.5 | 84.5 / 71.0 / -13.5 / +13.6 | 87.3 / 73.1 / -14.1 / +14.8 | 0.140 → 0.516 (0.81) |
| 48 C3 | 69.0 / 57.8 / -11.1 / +9.9 | 76.8 / 62.9 / -14.0 / +12.4 | 85.0 / 72.8 / -12.2 / +13.0 | 87.9 / 75.0 / -13.0 / +14.2 | 0.130 → 0.504 (0.78) |
| 51 D#3 | 69.0 / 59.3 / -9.7 / +9.7 | 77.5 / 64.5 / -13.0 / +13.0 | 85.1 / 74.1 / -10.9 / +11.8 | 88.1 / 76.3 / -11.9 / +13.0 | 0.120 → 0.425 (0.65) |
| 54 F#3 | 66.5 / 60.8 / -5.7 / +5.7 | 76.7 / 65.7 / -11.0 / +10.3 | 85.1 / 75.0 / -10.1 / +10.9 | 88.2 / 77.0 / -11.2 / +12.3 | 0.115 → 0.532 (0.79) |
| 57 A3 | 65.7 / 59.3 / -6.4 / +6.2 | 76.3 / 64.4 / -11.8 / +11.2 | 86.0 / 73.9 / -12.2 / +12.7 | 88.2 / 76.2 / -12.0 / +13.1 | 0.109 → 0.514 (0.75) |
| 60 C4 | 67.9 / 60.6 / -7.3 / +7.3 | 77.5 / 65.9 / -11.6 / +11.8 | 87.2 / 75.5 / -11.8 / +12.7 | 88.6 / 77.5 / -11.1 / +12.1 | 0.104 → 0.441 (0.63) |
| 63 D#4 | 69.9 / 60.9 / -9.0 / +9.0 | 79.1 / 66.1 / -13.0 / +13.1 | 87.8 / 75.6 / -12.3 / +13.2 | 89.6 / 77.6 / -12.0 / +13.0 | 0.099 → 0.529 (0.74) |
| 66 F#4 | 67.3 / 62.0 / -5.3 / +5.3 | 77.8 / 66.9 / -10.9 / +11.2 | 86.1 / 76.1 / -10.0 / +10.6 | 88.6 / 78.0 / -10.6 / +11.4 | 0.094 → 0.385 (0.52) |
| 69 A4 | 64.4 / 60.2 / -4.2 / +4.2 | 76.0 / 65.4 / -10.7 / +11.1 | 84.8 / 74.8 / -10.0 / +10.9 | 87.5 / 76.9 / -10.6 / +11.7 | 0.090 → 0.430 (0.57) |
| 72 C5 | 64.2 / 60.0 / -4.2 / +4.2 | 74.2 / 65.3 / -9.0 / +9.0 | 84.0 / 75.0 / -8.9 / +9.2 | 86.8 / 77.2 / -9.6 / +10.2 | 0.086 → 0.301 (0.39) |
| 75 D#5 | 65.0 / 60.5 / -4.4 / +4.4 | 73.6 / 65.8 / -7.7 / +7.8 | 83.7 / 75.3 / -8.4 / +8.7 | 86.9 / 77.4 / -9.6 / +10.1 | 0.084 → 0.281 (0.35) |
| 78 F#5 | 64.1 / 61.4 / -2.8 / +2.8 | 72.6 / 66.6 / -6.0 / +6.2 | 82.7 / 75.7 / -7.0 / +7.3 | 86.0 / 77.7 / -8.3 / +8.8 | 0.081 → 0.246 (0.30) |
| 81 A5 | 62.8 / 59.6 / -3.2 / +3.2 | 71.6 / 64.8 / -6.8 / +7.0 | 82.2 / 74.1 / -8.1 / +8.7 | 85.2 / 76.2 / -9.0 / +9.9 | 0.080 → 0.245 (0.29) |
| 84 C6 | 61.9 / 57.8 / -4.1 / +3.9 | 71.4 / 63.4 / -8.1 / +8.1 | 82.3 / 73.4 / -8.8 / +9.1 | 85.0 / 75.5 / -9.5 / +9.8 | 0.078 → 0.263 (0.30) |
| 87 D#6 | 62.8 / 58.0 / -4.8 / +4.7 | 71.8 / 63.7 / -8.1 / +8.2 | 82.3 / 73.7 / -8.6 / +8.9 | 84.9 / 75.8 / -9.1 / +9.5 | 0.077 → 0.250 (0.28) |
| 90 F#6 | 62.4 / 59.7 / -2.8 / +2.8 | 70.7 / 65.5 / -5.2 / +5.4 | 80.8 / 75.1 / -5.6 / +5.9 | 83.5 / 77.1 / -6.5 / +6.8 | 0.076 → 0.162 (0.18) |
| 93 A6 | 60.6 / 58.5 / -2.1 / +2.1 | 68.6 / 64.1 / -4.4 / +4.4 | 79.0 / 74.2 / -4.8 / +5.2 | 81.9 / 76.2 / -5.7 / +6.3 | 0.076 → 0.163 (0.18) |
| 96 C7 | 58.6 / 56.4 / -2.2 / +2.2 | 66.4 / 62.2 / -4.2 / +4.2 | 77.4 / 72.8 / -4.6 / +4.7 | 80.5 / 75.0 / -5.5 / +5.7 | 0.076 → 0.144 (0.15) |
| 99 D#7 | 58.8 / 56.8 / -2.0 / +2.0 | 66.4 / 62.7 / -3.8 / +3.8 | 76.6 / 73.4 / -3.2 / +3.3 | 79.9 / 75.6 / -4.2 / +4.4 | 0.076 → 0.124 (0.13) |
| 102 F#7 | 58.9 / 59.6 / +0.7 / -0.7 | 66.7 / 65.4 / -1.3 / +1.3 | 77.2 / 75.8 / -1.4 / +1.4 | 81.0 / 77.9 / -3.1 / +3.1 | 0.074 → 0.107 (0.11) |
| 105 A7 | 59.1 / 58.5 / -0.6 / +0.6 | 67.5 / 64.4 / -3.1 / +3.2 | 77.8 / 74.8 / -2.9 / +3.1 | 81.4 / 76.9 / -4.4 / +4.6 | 0.074 → 0.123 (0.12) |

Peak column: II's per-sample peak at width 0 (mono, master 0) today → with the design gains; in brackets the estimated
per-channel peak at width 0.7 (×1.7 in the bass from the key pan and the mode-pair side, measured at A0/A1/A2/C4/C6/C8:
+4.8/+4.4/+4.0/+3.1/+1.2/−0.3 dB). Limit: Piano I's loudest single-note peak at V127, 1.19 (E6, width 0.7).

Velocity law, design gains relative to V80 (dB, keys 21, 24, …, 108):
```
V30  -1.5 +0.7 +0.3 -1.0 -1.5 -0.9 -1.2 -0.6 -1.3 -1.0 -1.9 -4.4 -5.6 -4.7 -3.4 -4.7 -6.0 -4.1 -2.7 -3.2 -5.1 -5.5 -4.2 -2.5 -2.4 -2.8 -2.1 -2.4 -2.3 +0.9
V50  +1.9 +1.8 +1.7 +1.9 +2.0 +2.2 +2.1 +2.2 +1.5 +1.5 +1.6 +0.7 -0.5 -0.3 +0.8 +1.1 +0.9 +0.6 +0.7 +0.2 -1.4 -1.4 -0.7 +0.3 -0.1 -0.9 -0.5 -0.4 +0.5 +1.5
V110 -1.2 -0.7 -0.7 -0.6 -0.3 +0.1 +0.0 +0.4 +0.0 +0.2 -0.0 +0.5 +0.8 +0.6 +0.7 +0.5 +0.6 +0.9 +1.5 +1.2 +0.3 -0.4 +0.0 +0.8 +0.9 -0.2 -1.1 -0.5 +0.2 -0.1
V127 -1.1 -1.0 -0.9 -0.7 -0.5 +0.1 +0.1 +0.8 +0.5 +0.8 +1.0 +1.8 +1.0 -0.0 +0.6 +1.3 +1.4 +1.8 +2.9 +2.7 +1.4 +0.3 +0.6 +1.7 +1.9 +0.9 +0.2 +1.1 +1.7 +0.3
```
I has the wider dynamic range from the middle up (C4: I 67.9 → 88.6 phon from V30 to V127, II 60.6 → 77.5), so II
needs about −5 dB at V30 there; V50 sits 1–2 dB above the V80 line in the bass (I's velocity-layer structure).
A least-squares piecewise-linear fit with key anchors every 6 keys leaves ≤ 1.5 dB at every velocity; with anchors
every 12 keys up to 3.1 dB (too coarse for ±2 phon). V80 with anchors every 6 keys leaves 1.38 dB (too coarse for
±1 phon), so V80 gets an anchor every 3 keys.

### 1.7 Morph today (V80 every 6th key; V30 and V127 every 12th): phon minus the straight line between the ends
At c = 0.25 / 0.5 / 0.75: bumps up to +4.4 in the bass (A0 +2.3/+4.3/+4.2, D♯1 +3.2/+4.4/+4.2), dips to −5.2 at A5
(−0.8/−5.1/−5.2) and D♯7 (−0.9/−4.2/−5.2), the rest within ±2.6 (V30: A0 +5.1 at 0.5, A7 −4.4 at 0.75; V127: A6
+4.0). These are measured with ends 3–24 phon apart and II's level growing as $10^{c\,\mathrm{trim}/20}$; they must be
re-measured after the change (T7).

## 2. Design

### 2.1 II's spectrum (both strike paths: `strikeLegacy`, c = 1 and the no-model fallback; `strikeModel`, 0 < c < 1)
With $k$ the clamped key (21–108) and $e_k = \min(1,\ 2^{(k-60)/12})$ (1 from C4 up, 0.105 at A0):
- **Bark in frequency below C4:** $\hat g_n \propto b^{(n-1)e_k}/\sqrt n \cdot (1+(nf_1/2\,\mathrm{kHz})^2)^{-1/2}\cdot H_\mathrm{cab}(nf_1)$.
  Today $b^{n-1}$: a tine's pickup harmonics fall per partial, so at A0 nothing reaches 200 Hz. Counting the bark per
  262 Hz of frequency makes a low tine's bark reach the same frequencies as C4's (a Rhodes bass "growl"). From C4 up
  $e_k$ = 1 exactly and the term is today's. `bark` itself (v, k_n) is unchanged, so "the tine barks when struck hard"
  holds at every key.
- **Cabinet high-pass:** $H_\mathrm{cab}(f) = (f/100)^2/\sqrt{1+(f/100)^4}$ (second order, 100 Hz) multiplies
  `tineTone`. −26 dB on A0's fundamental, −4.3 dB at A2 (110 Hz), −0.09 dB at C4: a speaker cabinet's low cut;
  it keeps the bass's added energy out of the sub-audio where it would only cost headroom.
- **Decay in frequency below C4:** $\sigma_n = \sigma_1(1 + 0.9(n-1)e_k)$ (today $\sigma_1(1 + 0.9(n-1))$): an upper
  partial of a low note rings as long as the same frequency does at C4 (without it the growl dies in 0.3 s and II's
  bass is −20 phon under I by 1 s; with it −3 … −10 phon, `late` column).
- **Partial phases:** $\varphi_1 = 0$, $\varphi_n = 2\pi\,\mathrm{hash01}(k, 700 + n)$ for n ≥ 2 (salt 700 is unused:
  7, 100+n, 300+n are taken; the builder greps), the same $\varphi_n$ for the prompt and aftersound modes of partial
  n, the bell (partial 7's prompt) takes $\varphi_7$. A phase-aligned harmonic series is a pulse train: with the growl
  it peaked at 1.67 (A0 V127, width 0) against 0.81 with hashed phases at the same loudness (`explore5.py`). Phase is
  not heard on resolved partials; on A0's unresolved upper partials it removes a buzz. Every key gets it (one law).
- Unchanged: bark `b`, bell (6.9 f1, T60 0.35 s, level), tine T60, tip, order, onset swell, aftersound (0.18, ×0.75),
  stereo pair, II's dampers.

Partial levels at V80 in dB re today's fundamental (design gain included; `report_design.py`):

| key | partial | 1 | 2 | 3 | 4 | 6 | 8 | 12 | 16 | 24 | 32 | 48 |
|---|---|---|---|---|---|---|---|---|---|---|---|---|
| A0 | before | 0 | −8.5 | −15.8 | −22.6 | −35.6 | −48.0 | −72.2 | −96.1 | −143 | −191 | −285 |
| A0 | after (+2.1 dB) | −17.9 | −9.8 | −6.4 | −5.5 | −6.8 | −9.0 | −13.4 | −17.5 | −25.4 | −33.2 | −48.6 |
| A1 | before | 0 | −9.4 | −17.6 | −25.3 | −40.2 | −54.6 | −83.1 | −111 | −168 | −224 | −335 |
| A1 | after (+4.2 dB) | −4.4 | −0.3 | −1.8 | −4.1 | −8.8 | −13.1 | −21.6 | −29.8 | −46.1 | −62.2 | −93.0 |
| A2 | before | 0 | −10.4 | −19.7 | −28.6 | −46.0 | −63.1 | −97.3 | −131 | −198 | −264 | −391 |
| A2 | after (+8.8 dB) | +7.2 | +3.1 | −1.9 | −6.6 | −15.5 | −24.3 | −41.7 | −58.9 | −92.4 | −124 | −185 |

From C4 up only the phases and the (≤ 0.1 dB) cabinet term change; the level change is the gain.

### 2.2 II's level law: in the drive, fitted
- `static float PianoVoice::tineLevelDb (int midiKey, float velocity01) noexcept` (dB):
  $L(k, V) = L_{80}(k) + \Delta(k, V)$. $L_{80}$: piecewise linear in key over anchors 21, 24, …, 105, 108 (30
  values). $\Delta$: bilinear over key anchors 21, 27, …, 105, 108 (16) × velocity anchors 30, 50, 80, 110, 127 with
  $\Delta(k, 80) = 0$ (16 × 4 stored values), linear in $\ln V$ between velocity anchors, held at its V30 value below
  V30. Clamped key 21–108 (keys 0–20 / 109–127 use the ends). 94 numbers, **generated** into
  `Source/DSP/TineLevelTable.h` (`constexpr float` arrays, a header comment naming the tool, date, metric, calibration
  and the fit's residuals) by `Tools/fit_tine_level.py`; never hand-edited.
  Expected $L_{80}$ (dB; the old trim plus the design gain): A0 +11.1, D♯1 +9.8, A1 +10.4, D♯2 +10.5, A2 +12.3,
  D♯3 +11.3, A3 +12.7, D♯4 +13.0, A4 +10.3, D♯5 +6.6, A5 +7.2, D♯6 +7.1, A6 +1.9, D♯7 +1.1, A7 −1.0, C8 −0.6. The
  fit tool sets the real values from the engine.
- **Where it acts:** $g_\mathrm{II} = 10^{L/20}$ multiplies II's drive amplitude (prompt `aII`, aftersound, bell),
  II's crack share (`shareII` / II's part of `participation`) and II's knock (so II's crack-to-note and knock-to-note
  balance stay as today). It is velocity-dependent, so it must be in the drive, not in `outputGain`: a re-strike of
  a ringing key adds a new drive and must not rescale the old ring.
- **`outputGain`** loses II's trims: `strikeModel` path `outputGain = 0.1f` (at c = 0 that is today's
  `0.1f * dbToGain (0 * …)` = 0.1f exactly); `strikeLegacy` path `outputGain = 0.1f * dbToGain ((1.0f - c) * trimI)`
  (the no-model fallback I at c = 0 unchanged). `keyLoudnessTrim()` stays for the fallback I; the `tineTrimDb`
  expression goes. In `strikeModel` the I part is in state units divided by `outputGain` (`unitsI`), so I's level
  does not depend on it; the knock at the fallback I (c = 0, `strikeLegacy`, factor 1) gets $10^{cL/20}$ = 1.
- **Velocity:** `impulse` (= v) still drives the tine linearly and the bark/corner as today; $\Delta(k, V)$ is the
  correction that makes II's level-vs-velocity curve follow I's (−5 dB at V30 mid-keyboard, +1…+2 at V50 in the
  bass). The output stays monotone in velocity at every key (test T8 (c)).
- **Peak cap** (fit tool): if a key's V127 per-channel peak at width 0.7 would exceed Piano I's loudest V127 single
  note (1.19, measured by the tool from I's renders), $\Delta(k, 127)$ is lowered until it fits and the tool prints
  "peak-limited" with the residual phon. The design estimate needs no cap (max ≈ 0.81 at C1/D♯1/A2).

### 2.3 The morph
With the level in the drive, II's share at any 0 < c ≤ 1 is $c\,a^{\mathrm{II}}_n 10^{L/20}$ (today it is
$c\,a^{\mathrm{II}}_n 10^{c\,\mathrm{trim}/20}$, which is why the bass bumped and the treble dipped mid-morph), and the
paired partials blend in phase (`strikeModel` sets I's state in phase with II's, `PianoVoice.cpp:1028-1033`). What
can still sag is the part of each instrument that has no partner (I's body bank G and strike modes K at $1-c$, II's
unpaired partials at $c$): two uncorrelated halves at −6 dB each sum to −3 dB. T7 measures it. **Only if** any
|deviation| > 1.5 phon: a morph weight $m(c) = 1 + \mu\,4c(1-c)$ multiplies both shares, i.e. every place that
weighs I by $(1-c)$ for the note (`PianoVoice.cpp:970` `ms.gainI`, `:683` `bodyStrike.gain`, the K strike modes'
gain wherever the strike stages them with $(1-c)$, `:960` the crack share) and II by $c$ (its drive, `:906`, `:912`;
legacy `:525-537`). $m(0) = 1$ exactly (`1.0f + mu * 4.0f * 0.0f * 1.0f`), so I stays bit-identical; $\mu$ is
fitted by the tool from the c = 0.5 deviations (median over keys, ≤ 0.5), with a comment giving the measurement. If a
single μ cannot bring every key within 1.5 phon, report the residual per key (N4).

## 3. Tasks (in order; each small)

**T0. Base.** `git worktree add ../petrichor-base HEAD` and build it engine-only (`-DPETRICHOR_ENGINE_ONLY=ON`); its
renderer `RB=../petrichor-base/build-engine/PetrichorRender` is the bit-identity reference.

**T1. The level table and its reader** (`Source/DSP/TineLevelTable.h` new, `PianoVoice.h:191-192` area,
`PianoVoice.cpp` after `promptT60` at `:170`).
- Header: `namespace petrichor::tine { constexpr int kKeyAnchors80 = 30; constexpr float kLevel80Db[30]; constexpr
  int kVelKeyAnchors = 16; constexpr int kVelKeys[16] = {21,27,…,105,108}; constexpr float kVelAnchors[5] =
  {30,50,80,110,127}; constexpr float kDeltaDb[16][5]; }` (the V80 column 0). Initial contents: written by
  `fit_tine_level.py --init` = today's trims at the anchors, `gainToDb (keyLoudnessTrim (kNorm)) + tineTrimDb`
  (`PianoVoice.cpp:122-127, 310-311`), Δ = 0.
- `static float tineLevelDb (int midiKey, float velocity01) noexcept;` declared beside `promptT60`, defined with the
  interpolation of §2.2. Pure function, no allocation.

**T2. II's spectrum law, one helper for both paths** (`PianoVoice.cpp` anonymous namespace near `:117-135`).
- `struct TineSpectrum { float e; ... }` or free functions: `tineExponent (int k)` = `std::min (1.0f, std::exp2
  ((float) (k - 60) / 12.0f))`; `cabinet (float hz)`; `tinePartialShape (int n, float bark, float e, float fHz)` =
  `(n == 1 ? 1 : pow (bark, (n - 1) * e) / sqrt (n)) * lp2k (fHz) * cabinet (fHz)`; `tineSigma (sigma1, n, e)`;
  `tinePhase (int k, int n)`. Use them in all five places that now spell the law out:
  `strikeLegacy` `:450` (energy loop), `:467-468` (`refTine` loop), `:498-499` (`tineShape`), `:516` (`sigmaII`);
  `strikeModel` `:860` (energy loop), `:866-871` (`tineShapeOf`), `:902` (`sigmaII`). From C4 up `e` = 1.0f, so
  `pow (bark, (float) (n - 1) * 1.0f)` equals today's.
- Phases: `strikeLegacy` `:525-537`: add `c * aII * cos φ` to `ampRe` and `c * aII * sin φ` to `ampIm` for both
  slots (the aftersound with `tineAfterLevel`), and the bell's `ampRe[0]` likewise; I's terms unchanged.
  `strikeModel` `:938-939`: `dIIr = ampII * cos φ * absorption / delivered`, `dIIi = ampII * sin φ * …`, and `:1004`
  `pII` from `cfloat (dIIr[i], dIIi[i])` (today it drops `dIIi`; at c = 0 `pII` is 0 either way). Check the stand-in
  copy at `:2206` carries both (it does).

**T3. Level into the drive** (`PianoVoice.cpp:307-321`, `:373-383`, legacy `:500, :515, :525-537`, model `:903-912,
:957-960`).
- `const float tineGain = dbToGain (tineLevelDb (midiKey, v));` computed once in `strike()` and passed to both paths
  (add it to `HammerSetup` or a parameter).
- Multiply `aII`, the bell amplitude and II's crack share by `tineGain` (`participation = (1 - c) * acousticShape +
  c * tineShape * tineGain`; model `shareII *= tineGain`). Knock: `* (modelStrike ? c * tineGain : dbToGain (c *
  tineLevelDb))` so the fallback I (c = 0) keeps factor 1.
- `outputGain` per §2.2; delete `tineTrimDb`; update the comment block at `:307-309` (the "trimmed by ear" text) to
  "II's level is in its drive (`tineLevelDb`, fitted to Piano I's ISO 532-1 loudness)".
- Build engine-only, `PetrichorTests` (expect only level-sensitive prints to move), then T4's bit-identity check.

**T4. Piano I bit-identity gate** (before going on): `--calibrate 0 1` new vs `$RB`: identical text; the 180 I
singles `for v in 30 50 80 100 110 127; for k in 21 24 … 108: --note k v 3 out.wav 0` new vs base: `cmp`, 0 differ;
plus 6 renders at c = 0 with the factory crack (`--events` one note each at keys 21, 60, 108, V80/127) identical.

**T5. Tools** (new; stdlib + numpy + scipy + mosqito).
- `Tools/requirements-loudness.txt`: `mosqito==1.2.1`, `matplotlib` (mosqito imports it), with a comment.
- `Tools/loudness.py` (module, from `loud.py` + `smooth.py`): `render_note(...)` (uses `build-engine/PetrichorRender`,
  `--note k v 2.2 f c 0 0 1 -12`, cached in a temp dir), `zwicker_phon(x, lfs=100)`, `n5_phon`, `late_phon`,
  `bs1770_momentary_max`, `smooth_keys`, `solve_gain(x, target)` (the lfs secant), `peak_w07`. On `ImportError` of
  mosqito/matplotlib: print `check_loudness: FAIL: needs mosqito 1.2.1 and matplotlib (pip install -r
  Tools/requirements-loudness.txt)` to stderr and `sys.exit(2)`; warn and exit 2 if `mosqito.__version__` is not
  1.2.1 (results are pinned to it).
- `Tools/data/piano1_loudness.json`: Piano I's reference (every key at V30/50/80/110/127: N5 phon, late phon, BS.1770,
  per-channel V127 peak at width 0.7; V80 every 6th key at 90/110 dB; the smoothed curves), written by
  `check_loudness.py --reference` (~5 min on 4 cores). Normal runs re-render 3 I spot keys (21, 60, 108 at V80) and
  FAIL "stale reference" if they differ by > 0.05 phon.
- `Tools/check_loudness.py [--jobs N] [--reference] [--offset dB]`: renders II (c = 1) at every key at V80, every 3rd
  key at V30/50/110/127, the morph grid (c 0.25/0.5/0.75 at V80 every 6th key, V30/V127 every 12th, plus its c = 0
  and c = 1 ends), V80 every 6th key at 90/110 dB, and II's V127 peaks at width 0.7; prints one table per section
  (key, I, smoothed I, II, gap, dB to close; morph deviation; peak) and PASS/FAIL per section and overall (exit 0/1):
  L1 V80 |gap| ≤ 1.0 phon at every key; L2 other velocities ≤ 2.0 phon (peak-limited keys listed with their residual
  and must sit at the cap); L3 morph |deviation| ≤ 1.5 phon; L4 calibration 90/110 dB |gap| ≤ 2.0 phon at V80;
  L5 every II V127 per-channel peak ≤ I's max. Information only: BS.1770 gap, late gap. `--offset` shifts the target
  (for N1; default 0). Runtime ≈ 3 min on 4 cores (`--jobs`, renders pinned with `taskset -c 2` when available).
- `Tools/fit_tine_level.py [--init] [--write]`: `--init` writes the initial header (today's trims). Otherwise it reads
  the current `TineLevelTable.h`, renders II (c = 1) at keys 21, 24, …, 108 × V30/50/80/110/127, solves the gain to the
  smoothed-I target for each (exact, by the lfs secant), adds it to the current table value (V80 anchors take theirs
  directly; Δ anchors by least squares over the 3-key points, piecewise-linear basis), applies the peak cap, prints the
  new table with residuals, and with `--write` rewrites the header (header comment: date, tool, metric, calibration,
  max residuals).

**T6. Fit.** `fit_tine_level.py --init --write`; build; `fit_tine_level.py --write`; build; `check_loudness.py`.
Repeat the fit once if L1/L2 fail (the solve is exact at the anchors; a second pass corrects the interpolation). If L1
still fails between anchors at V80, change V80's anchors to every key (88 generated values) and say so in the header.

**T7. Morph.** Read L3. If it passes, done. If not, implement §2.3's $m(c)$ (one constant `kMorphLift` μ with a
comment: "fitted by check_loudness.py, median c = 0.5 deviation …"), rebuild, re-run T4 (I must stay identical) and
`check_loudness.py`.

**T8. Engine test `testPianoIILevel()`** (`Tests/EngineTests.cpp`, after `testPianoCharacter()` `:1876-1940`,
`RUN (testPianoIILevel);` after `:2836`). Engine renders, dry params (weather/crack/absorption/resonance 0, master 0),
c = 1, width 0 unless stated:
- (a) Pinned curve: the `--calibrate` meter (two one-pole HP at 100 Hz, RMS of 0.5 s, mono; copy of
  `RenderDemo.cpp:388-425`'s measure) at keys 21, 27, …, 105, 108 at V80 and at 21, 45, 60, 84, 108 at V30 and V127:
  each within ±0.3 dB of the values the test prints after T6 (paste them; comment: "pinned after L1, ISO 532-1 match
  checked by Tools/check_loudness.py").
- (b) `tineLevelDb` sanity: finite at keys 0–127 × V 1–127; adjacent keys at V80 differ ≤ 2 dB.
- (c) Dynamics: at each pinned key the meter rises with velocity (V30 < V80 < V127).
- (d) Headroom: II's V127 per-channel peak at width 0.7 over keys 21, 24, …, 108 ≤ Piano I's (same renders at c = 0
  over keys 83–88, the loudest region, max taken in-test).
- (e) Bass spectrum: at A0 V80 the 4th partial stands ≥ 8 dB above the fundamental (design +12.4); at C4 V80 the
  2nd/1st ratio is within 0.5 dB of the same ratio computed from today's law (`b/√2`, the bark unchanged from C4 up).
No existing test or limit encodes the old Piano II trim (grep below), so none changes.

**T9. Docs.**
- `README.md:418` (Spectrum bullet): II's spectrum with $b^{(n-1)e_k}$, $e_k$, the cabinet term and the phases;
  replace "both at the same mezzo-forte reference so loudness holds through the morph" with the level-in-the-drive
  sentence (and μ if T7 needed it).
- `README.md:419` (Decay bullet): $\sigma_1^{\mathrm{II}}(1 + 0.9(n-1)e_k)$.
- `README.md:423` (Level bullet): replace the "+9 dB … −10 dB at C8 … by ear … `--calibrate 1` reads about −32 dB at
  C4 and −38 dB at C8" text with: II's level is `PianoVoice::tineLevelDb()`, a table fitted by
  `Tools/fit_tine_level.py` so that II's ISO 532-1 loudness (N5 over 1 s, 100 dB SPL full scale) equals Piano I's
  smoothed curve (±6-key local-linear), ±1 phon at V80 and ±2 at V30–127; the new `--calibrate 1` readings at C4/C8.
- `README.md:523` (Loudness calibration): replace "The tine (II) uses $10^{9\max(0,k_n-0.35)/20}$ plus its own trim."
- `README.md:680` (`--calibrate`): replace "Piano II's curve is trimmed by ear" with the check_loudness sentence;
  add `Tools/check_loudness.py`, `Tools/fit_tine_level.py` and the requirements file to the tools/verification list
  (near `:723`), with the dependency and its exit-2 behaviour.
- `AGENTS.md:27` directive 8: replace the Piano II sentence with "Piano II matches Piano I's smoothed ISO 532-1
  loudness (`python3 Tools/check_loudness.py`: ±1 phon at V80, ±2 at V30/50/110/127, morph ±1.5; needs
  `Tools/requirements-loudness.txt`); its level is `PianoVoice::tineLevelDb()`, generated by
  `Tools/fit_tine_level.py` into `TineLevelTable.h`, never hand-edited."
- `AGENTS.md:90` (Piano I ↔ II row): $b^{(n-1)e_k}$, $e_k=\min(1,2^{(k-60)/12})$, cabinet HP2 100 Hz, hashed phases,
  $\sigma$ with $e_k$, and "trim +9 → −10 dB" → "level `tineLevelDb` (fitted, in the drive)"; Where column adds
  `TineLevelTable.h`, `Tools/fit_tine_level.py`.
- `Tools/RenderDemo.cpp:3` comment: "(a crude RMS meter; Piano II's loudness is checked by Tools/check_loudness.py)".
- `python3 Tools/check_docs.py` ALL PASS.

Existing tests/docs grepped for II's calibration (`grep -n "tine\|keyLoudness\|calibrat\|Piano II\|character" Tests/
README.md AGENTS.md Tools/hybrid/check_calibration.py Tools/RenderDemo.cpp`): **tests: none encode II's level**
(`EngineTests.cpp:685` key 33 II "level within 1 dB" is relative; `:1904/:1910/:1921` centroid, harmonicity, bark;
`:1106/:1204/:1213/:2268` body idle); `check_calibration.py`: Piano I only; **docs:** README 418, 419, 423, 523, 680;
AGENTS 27, 90; RenderDemo.cpp 3.

## 4. Tests, tools, limits; verification in order

Tests that render Piano II (must stay 0 failures, limits unchanged): `testThunderRumbleModulates` (`:586`, c = 1 at
key 60: rumble controls change nothing; key 33: modulated, level within 1 dB), `testPianoBody` (`:1106, :1164-1213`,
II leaves the body idle), `testPianoCharacter` (`:1876`, C4 V90: centroid II < 0.7 I, harmonic, bark +6 dB),
`testStabilityAndSilence` (`:1961`, c = 0.5, resonance 1, random notes up to V127: finite, peak ≤ 1.0 — the knee
bounds it), `testRelease` (`:2260`, II body idle). Host: `runBlockSizes` (`HostTests.cpp:220-268`, II at 48 kHz,
−90 dB null), `runParamJumps` (`:481`, character 0.3), `runMidi` (`:1310-1320`), `runPrepareReset` (`:1362`). K1
(`testWindFuse` `:1660-1700`) renders Piano I only.

```sh
B=../petrichor-base; RB=$B/build-engine/PetrichorRender
cmake -S . -B build-engine -DPETRICHOR_ENGINE_ONLY=ON && cmake --build build-engine --parallel    # 0 warnings
./build-engine/PetrichorTests                     # 0 failures, testPianoIILevel included; stability peak <= 1.0
./build-engine/PetrichorTests host                # 0 failures
taskset -c 3 ./build-engine/PetrichorTests cpu    # 0 failures (II's strike adds <= 96 sincos)
diff <(./build-engine/PetrichorRender --calibrate 0 1) <($RB --calibrate 0 1)                     # identical (mean -31.91)
for v in 30 50 80 100 110 127; do for k in $(seq 21 3 108); do
  taskset -c 2 ./build-engine/PetrichorRender --note $k $v 3 /tmp/n.wav 0; $RB --note $k $v 3 /tmp/b.wav 0; cmp /tmp/n.wav /tmp/b.wav
done; done                                        # 180 Piano I singles, 0 differ
python3 Tools/hybrid/check_calibration.py         # PASS, unchanged
pip install -r Tools/requirements-loudness.txt    # once
python3 Tools/check_loudness.py                   # L1-L5 PASS (prints the per-key tables)
./build-engine/PetrichorRender --calibrate 1 1    # new II readings, quoted in README 423
mkdir -p renders && ./build-engine/PetrichorRender renders   # listen: a passage at character 1 and 0.5
python3 Tools/check_docs.py                       # ALL PASS
python3 Tools/web/build_web.py out/petrichor-web.html --wasm-out out/petrichor.wasm && python3 Tools/web/check_wasm.py   # 0 failures
```
`Source/Plugin/` is untouched, so `PetrichorPluginTests` need not run; no parameter, state or telemetry change.

## 5. Risks and needs_director

Risks:
- **R1 Model vs engine.** The design numbers come from `iimodel.py`; the fit runs on the engine, so the table is exact
  wherever the model drifted. If the engine's bass peaks exceed the model's (> 1.19 at V127), the cap engages and the
  residual is printed (expected none: design max ≈ 0.81).
- **R2 Interpolation between anchors** at V80 (3-key anchors; worst seen 1.38 dB with 6-key anchors). Fallback: anchors
  at every key (T6).
- **R3 Morph sag** from the unpaired classes (I's G and K, II's extra partials); handled by §2.3's μ, measured first.
- **R4 Louder II elsewhere:** `PianoVoice::level` (`:2045`, the key meters / rain follow) and voice-steal energies
  rise with II's level (they read the state). At c = 1 the overlaid rain follows a louder piano (by design of
  `rain_follow`); no test gates it. Mixed-character stealing (notes struck at different `character`) now ranks II
  voices by their true level.
- **R5 Phases** change II's waveform at every key; harmless to the tests above (they read magnitude spectra), but
  `check_wasm` must be rebuilt (native and Wasm share the code, so they still null).
- **R6 mosqito** is slow (≈ 1.3 s per second of audio) and pulls matplotlib; the tool caches renders and runs in
  parallel; versions pinned.
- **R7 Concurrent S1 build** moves line numbers in `PetrichorEngine.cpp`, not in `PianoVoice.cpp`; rebase onto it.

needs_director (each with the recommended answer):
- **N1 BS.1770 disagrees.** After matching Zwicker, BS.1770 momentary reads II +5.9 LU above I (median; +2.9 … +12.9),
  today it reads II −0.6 … −6.6 LU in the bass/middle and +5 … +8 in the top octave. Cause: K-weighting has no
  spectral-loudness summation and no low-frequency threshold, and its 400 ms window favours II's sustain.
  *Recommend:* gate on ISO 532-1 only, print BS.1770 as information; one blind A/B listen (`Tools/abtest`, keys A0,
  A1, A2, C4, C6, C8 at V80) before closing, and if the ear says II is now louder, apply one global `--offset`
  (not per key).
- **N2 The peak reference.** Piano I's own loudest single note (E6 V127) peaks at 1.19 per channel at factory width
  pre-master (0.61 at width 0): above 1.0 before the factory −2 dB master and the knee. *Recommend:* cap II at I's own
  1.19 at the same width (the director's rule taken literally); the design needs no cap.
- **N3 The bass timbre changes** (growl in frequency below C4, cabinet HP, decay in frequency, hashed phases): II's
  low notes get audible harmonics up to ~1–2 kHz and a fundamental ~18 dB lower at A0 (relative); from C4 up only the
  phases (inaudible on resolved partials) and ≤ 0.1 dB. *Recommend:* accept; it is the decision-4 route (a pure gain
  would need +22 dB and peak ≈ 4.6).
- **N4 Morph rule.** If after T7 some key still deviates > 1.5 phon with one μ, *recommend:* report per key rather
  than a key-dependent μ (keeps the morph law one line).
- **N5 Velocity law not monotone in dB** (V50 needs +1.5–2 dB over the V80 line in the bass, from I's layers).
  *Recommend:* accept; the output stays monotone in velocity (T8 (c)).
- **N6 Late loudness** (1–2 s) stays apart: II −3 … −10 phon in the bass, +3 … +36 phon above A3 (a tine sustains, a
  grand's treble does not). *Recommend:* information only, as decision 1 says.
- **N7 "The 180 single-note renders"** read here as Piano I's 30 keys (21, 24, …, 108) × V30/50/80/100/110/127 at
  c = 0. *Recommend:* confirm (the S1 plan's 180 were c 0 and 1 × V30/80/127; II's 90 now change by design).
