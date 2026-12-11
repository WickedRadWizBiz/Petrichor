# Plan P1: Piano I fully synthesized (Salamander-indistinguishable) and the thunder rework

Planner: P4 (Fable 5.2), 2026-12-10. Inputs: task_state.md, research/audit-2026-12-10.md, research/piano-resynthesis.md
(section 6, section 8, judge notes), research/prototype/*, the engine sources at HEAD 38186b9.
Out of scope: UI lightning (U1, done).
Saved by the director from the planner's reply (the planner's tools were read-only). Director notes are marked
"[director]".

## 0. Acceptance (the brief, restated as checks)

(a) `python3 Tools/hybrid/compare_to_recordings.py <Salamander>/Samples build-engine/PetrichorRender` prints
    third-octave (all) <= 2.0 dB, partials <= 1.5 dB, velocity-curve spread <= 1.0 dB (the brief says "small"; this plan
    fixes it at 1.0). The tool is the final authority and its metric code is not changed by any item.
    User decision 2026-12-10 (option A): the instrument stays clean (no room tone). The tool also scores cells where
    the recording holds only its room noise, which no honest model reaches, so the third-octave pass line is the
    same metric counted over piano cells (recording >= the band's mean room level + 6 dB; diag_cells v2, information
    beside the unchanged tool); the official number is always reported beside it. Partials and spread are as above.
    The blind A/B (b) stays the final judge.
(b) A blind A/B page (recording vs synthesis, randomized, loudness-matched) that the user judges.
(c) `./build-engine/PetrichorTests` prints `0 failures`.
(d) Thunder: at defaults the rumble aftertouch is >= 20 dB under the note; keys from C4 up hear only the strike.
    Superseded 2026-12-10 by the user's decision "Modulate, add nothing" (section 2.10): the rumble adds no sound and
    moves the note's level <= 1 dB; keys from C4 up are bit-identical to no thunder.

## 1. Facts the design rests on (measured or read in the repo)

1. The gate compares band levels in 46 ms frames, cell by cell (cells within 50 dB of the frame's loudest band and
   10 dB above the band's floor). For a noise-like band with bandwidth B and frame T, a level estimate has about 2BT
   degrees of freedom; two independent noise realisations with the same statistics differ by about 2 dB mean |dB| at
   1 kHz (230 Hz wide) and 5 dB or more below 200 Hz. CONSEQUENCE: a statistical noise model (banded noise bursts,
   noise tails) cannot reach 2 dB by construction. Everything that carries gated energy must be deterministic: damped
   sinusoids with fixed complex amplitudes, fitted to the recordings. This is the central architecture decision.
2. Prototype (hrfit): 3-4 ESPRIT components per partial give -17 dB track error for A0-A4, which is about 1.2 dB in
   amplitude terms (C2: -12 dB, about 2.2 dB). The first 50 ms and everything between and after the partials is not
   partials (residual -2 to -5 dB, and -3 to 0 dB after 2 s). The treble fit fails.
3. Audit: the largest error (20-50 dB from A4 up) is the body and the undamped strings ringing on. For C6 the 79-800 Hz
   bands still ring at -70 to -89 dB at 0.64 s. These are below the undamped strings' range (F#6 = 1480 Hz and up),
   so they are soundboard/case modes: a few hundred poles, which is a tractable number.
   [director] Re-measured 2026-12-10 with the sympathetic combs at their default (resonance 0.5): third-octave attack
   6.91, early 19.28, late 20.78 (all 15.66) dB, partials 7.13 dB, spread 4.7 dB, against 15.9 / 7.1 / 4.7 with the
   combs off. The combs supply almost none of the missing body tail.
4. The SFZ (Data/notes.txt, region.txt, hammer.txt, str_res.txt, pedal.txt, read 2026-12-10):
   - each sampled key serves itself and +-1 semitone (lokey/hikey, pitch_keycenter); tune_nat is all 0;
   - keys 89-94 have ampeg_release=3, keys 95-108 have 4 ("Notes without dampers" starts at key 89, so F#6's zone);
   - rel1..rel88 (0.46 s each, one per key, volume -37, rt_decay 2);
   - harmL (lovel 45) / harmS (hivel 44) / harmV3 release string resonances (rt_decay 2-9), 23 keys each;
   - pedalD1/2 (6.4 s) and pedalU1/2 (0.7 s) at volume -20 / -19;
   - velocity tracking inside a layer is 27 % (CC99 = 0.73).
5. The engine has no -march flags (baseline SSE2, 4 floats); the Wasm build uses -msimd128. Today's worst case
   (64 voices, all weather) is about 2.7x real time. `tickModes()` sweeps every mode array once per sample: a loop
   interchange (lane group outer, samples inner) is the available CPU lever.
6. `compare_to_recordings.py` imports `LAYER_RANGES, estimate_partials, note_key` from `analyse_salamander.py` and calls
   the renderer as `<renderer> --note key velocity seconds out.wav character resonance`. Any executable with that
   command line can be scored, including a Python reference renderer.

## 2. Architecture decisions

### 2.1 One model: resonators excited by the synthesized strike

Piano I's sound is the sum of exponentially damped sinusoids x_ch(t) = Re sum_i A_ch,i exp((-s_i + j w_i)(t - t0)),
ch = L, R, in four classes. No class stores a waveform; the blob holds only pole and amplitude tables.

| Class | What it is | Poles shared across | Amplitudes | Where it runs | Budget |
|---|---|---|---|---|---|
| S strings | partials of the struck strings, 1-4 components each (up to 6 for strong low partials); also phantom/longitudinal lines found as free poles with T60 > 0.3 s | 16 layers, 2 channels (per anchor key) | complex, per layer (16), per channel | the voice | <= 320 per key |
| G global | soundboard, case and room modes; the undamped treble strings (keys 90-108) and other fixed string segments | every key, layer, channel (instrument property) | complex, per anchor key, per channel, with velocity dependence (2.3) | one engine-level bank | <= 1024 poles |
| K strike | what G cannot explain in the first 300 ms: hammer/felt, action and key-bottom transients (T60 3-600 ms) | layers, channels (per anchor key) | complex, 4 layers (v4, v8, v12, v16), per channel; onset delay per mode (0.25 ms steps) | engine-level transient pool | <= 64 per key |
| R release/pedal | damper thump (rel*), pedal noise (pedalD/U), pedal-down string resonance (harm*) | channels | complex per channel | G (projection) + transient pool | rel <= 16 local per key; pedal <= 256 + 96; harm <= 48 per file |

Why global poles for the body: the soundboard, case and room are one linear system; a strike on any key excites the
same poles with different amplitudes. Sharing them (a) constrains the fit physically (about 1000 poles explain 480
recordings x 2 channels, far from encoding any one recording), and (b) costs CPU once, not per voice: a strike just
adds its amplitudes into the bank's state.

"No recorded audio in the sound path" is made checkable: `Tools/hybrid/audit_blob.py` lists the blob sections and
fails if any section is a time series, and prints parameters per note against samples per note. All classes respond
to the hammer force (hardness, distance absorption, re-contacts), which a stored sample would not.

Known consequence, stated plainly: like the sampler, a given key and velocity sounds the same on every strike (plus the
existing 0-1 ms hammer jitter). That is what "indistinguishable from the recordings" asks for.

### 2.2 Strings (class S): analysis

Per anchor key (30), with the recordings high-passed at 16 Hz zero-phase and the 16 layers aligned to a common onset
(integer samples; the per-layer delay is removed so phases are consistent across layers):

1. Partial frequencies. Bass and middle: peaks of a long-window spectrum averaged over the loud layers (v10-v16, both
   channels), guided by f_n = n f0 sqrt(1 + B n^2) with B refitted iteratively. From C6 up: plain peak picking (peaks
   >= 25 dB above the local median, below 16 kHz); the inharmonicity law is not trusted there (this is one of the two
   causes of the prototype's treble failure).
2. Tracks. Each partial is demodulated to baseband by frequency-domain band extraction, with bandwidth
   min(0.45 x spacing, max(40 Hz, 6 x estimated decay rate)). In the treble the spacing is 1-4 kHz, so the band is wide
   enough for fast decays (the second cause of the failure).
3. Poles. ESPRIT on the stacked tracks (layers v6-v16 x 2 channels, each RMS-normalised), order 1-4 (up to 6 for the
   first 8 partials of triple-strung keys), order chosen by ESTER plus the prototype's "keep a component only if it
   cuts the error by 30 %" rule. Two segments are fitted and merged: early [20 ms, T_a] and late [T_a, T_floor], where
   T_floor is where the track reaches floor + 6 dB. The late segment supplies the slow poles (the late-tail fix).
4. Amplitudes. Per layer and channel, weighted least squares with w(t) = 1 / (|smoothed track| + floor), using only
   frames above floor + 6 dB. This is relative-error (log-domain to first order) weighting, so the loud start no longer
   dominates.
5. Refinement. Variable-projection nonlinear least squares (scipy `least_squares`; poles nonlinear and shared,
   amplitudes linear inside), cost = weighted complex error + lambda x (dB|x| - dB|model|)^2 at a 10 ms hop, the same
   resolution as the gate's partial metric. Bounds: decay rate 0.02-400 1/s, frequency within half the band.
6. Budget. Components are ranked by the cost increase when removed and pruned to <= 320 per key (the prototype needs
   about 260 at A0, 273 at C2, 146 at C4, 103 at A4). The mode order in the blob is by expected lifetime at layer v10,
   longest first, and is the same for every velocity (the voice trims from the end and re-strikes reuse the states).

### 2.3 Global bank (class G): analysis

1. Residual r = recording - strings model, subtracted in the time domain with the reference renderer (phase exact).
2. 24 sub-bands from 30 Hz to 8 kHz, each demodulated and decimated to about 3x its bandwidth.
3. Pooled ESPRIT per band over all 30 anchors x layers {v8, v12, v16} x 2 channels, segment [5 ms, floor + 6 dB or 3 s],
   each signal RMS-normalised, by accumulating the Hankel covariance (one eigen-decomposition per band). Order by ESTER,
   capped so the total is <= 1024. Poles with T60 < 60 ms are left to class K. Near-duplicates are merged.
4. Undamped strings: the string poles of anchors F#6-C8 are seeded into the pool (when another key is struck these
   strings ring); a seeded pole is kept only if the pooled fit confirms it.
5. Per-key amplitudes: weighted least squares of each key's residual onto the pole set, per channel.
   Velocity dependence: the reference layer v12 holds the complex amplitudes; a real gain per layer and band
   (16 x 24, dB) scales them (a linear body driven by a force whose spectrum changes smoothly with velocity).
   Decision rule: if this rank-1 form scores more than 0.3 dB worse on the gate than free per-layer amplitudes, store
   free amplitudes at 4 layers instead (about 1 MB; the blob cap still holds).

### 2.4 Strike modes (class K): analysis

Residual after S and G, per anchor key, 16 sub-bands from 30 Hz to 16 kHz, segment [-2 ms, 300 ms], pooled over layers
and channels. ESPRIT, keep the <= 64 strongest with T60 3-600 ms; amplitudes at 4 layers x 2 channels. Up to two onset
groups per key (hammer contact and a delayed one such as the key bottom), found from the residual's energy envelope;
each mode stores its delay. Treble keys have few string modes, so their unused string budget moves to K (up to 128).

### 2.5 Unsampled keys (58 of 88) and velocity

- Decision: transpose the nearest sampled key, exactly the SFZ's zones (the key itself and +-1 semitone). String
  poles: frequency x 2^(d/12) and decay rate x 2^(d/12) (what resampling does; 6 %). Reason: beat patterns, false beats
  and component structure do not correspond between anchors 3 semitones apart, so they cannot be interpolated; and the
  sampler is the only reference that exists for these keys, so this choice is the only measurable one.
- G and K are NOT transposed (the body does not change pitch with the key): the nearest anchor's amplitudes are used
  on the fixed poles. This departs from the sampler by a 6 % formant shift on unsampled keys, on the physically right
  side; the off-anchor check (B12) scores partials as the gate and third-octave as information.
- Smoothing the timbre steps between zones (which the sampler also has) is left out; possible follow-up.
- Tuning: Piano I takes the recorded fundamental of each anchor ("Natural" tuning, the SFZ default) x a4/440. The
  Railsback/stiff-string laws stay for Piano II and the fallback.
- Velocity: between layer centres, log-magnitude linear in velocity and phase by shortest arc, per mode and channel.
  At a layer centre the model is exactly that layer's fit. Below layer 1: the existing 20 log10(v / v1) rule.
- Level: amplitudes are absolute (no per-layer or per-key normalisation), with one global gain. So the velocity curve
  and the key balance are the recorded piano's. `kMeasuredTrimDb` (the flat -32 dB trim) is removed; the blob stores
  each anchor's recorded level and `--calibrate 0` reports the deviation from it. AGENTS directive 8 changes
  accordingly. This is a visible behaviour change: Piano I's keys are no longer equally loud.

### 2.6 Release, dampers, undamped keys, pedal (class R)

- Damper: at note-off the string modes get an added decay rate (today the whole voice output is faded). The rate per
  key (two values: partials below and above 1 kHz) is fitted from the string remnant in rel<key>.flac, for all 88 keys.
- Keys >= 89 have no damper (region.txt; today's constant is 90). The exact first key is confirmed in B11 from the
  rel* remnants and the recordings' decay, and `kFirstUndampedKey` follows the data.
- Release noise: rel<key> minus its string remnant is projected onto the global poles (per-key amplitudes), the rest
  onto <= 16 local modes; injected at note-off with the SFZ's rule (volume -37 dB, rt_decay 2 dB/s of note age).
- Pedal noise: pedalD1/2 and pedalU1/2 fitted as modes (seeded with the 88 keys' fundamentals plus the global poles;
  <= 256 and <= 96 modes), injected into the transient pool on CC64 edges at the SFZ's -20 / -19 dB; the two variants
  alternate by the seeded RNG.
- Pedal-down string resonance: the 24 combs stay as the model, with level and decay per register calibrated against
  harm* (fits per file, applied by the SFZ's velocity split at 45). For Piano I the combs' pedal-up share becomes 0:
  that bloom is already in the measured body, and keeping it would count it twice.

[director, B11 round 2] The last bullet misread the data: the SFZ plays harm* (Data/str_res.txt, master_label "Release
string resonances", `trigger=release`, harmL from velocity 45, harmS below) at note release. They are the release
string resonance, not a pedal-down resonance. The residual damper stage and the undamped strings' sympathetic tail that
they call for become item B18 (after B11's merge); R3 is information only until then.

[builder B11] As built (rounds 1 and 2).
- Dampers: two added rates per key (string modes below / above 1 kHz) measured from harmL/S: each partial's first
  20 dB of fall minus its own decay, a weighted median per key, smoothed over the 3-key zones (5.4-12.5 /s below
  1 kHz, 2.5-9.3 /s above, A0 to F6). The first undamped key is 90 (F#6), from the data: rel70 (key 90) rings at its
  own fundamental before its noise begins, which no lower key's does; that line stands 9-24 dB over its neighbours'
  in the tails of keys 90-94 (89 and below: within 5 dB); the harm recordings stop at 88. Check R4 passes.
- Release noise: per key at most N_GLOBAL atoms on the G poles (a start on the 256-sample grid; from 500 Hz up an
  optional extra decay of 25 or 60 /s) plus 16 local modes, fitted on the gate's band energies (bandfit.py). An atom
  with an extra decay is its own pool mode at the pole's frequency with decay pole + extra, an exact exponential; the
  others join their pole's state at their start. (Round 1 applied the extra decay as a staircase on the shared pole
  every 128 samples: amplitude modulation at 375 Hz, sidebands -30 to -39 dB under the atom's line; removed.)
  The budget is the audit's 2 % rule per key: the table (16 + 12 atoms + 18 locals bytes) within 2 % of its rel<n>
  recording as 16-bit stereo, so N_GLOBAL = 120 (102 for key 96, 105 for key 101, whose recordings are shorter);
  RELS stores each key's source length in ms and audit_blob fails any table above 2 %. Level: the SFZ's rule
  (volume -37 dB, amp_veltrack 82 against the notes' 73, rt_decay 2 dB/s of note age).
- The release noise belongs to the key, not to the voice (PetrichorEngine::KeyRelease, armed at each strike with the
  voice's BodyRelease and the engine's sample clock): a key whose note has gone idle or whose voice was stolen still
  plays its noise at note-off (or at the pedal's lift), at the age since its strike. Round 1 lost it (key 105 V 60 held
  3 s: silent).
- Pedal: pedalD1/2 at 256 modes, pedalU1/2 capped by the same 2 % rule (148 and 118 modes for their 0.70 and 0.56 s);
  the PEDL header stores each table's source seconds. The combs' pedal-up share for Piano I is 0 (as above).
- Checks (compare_release.py; round 2 numbers in section 3, B11): R1 release noise, R2 pedal, R4 dampers (tests).
- R3 diagnostics, the input for B18 (scripts in research/b18-harm/, renders to $B18_TMP): against harmL A0-A5, the
  damped note (V 100, held 2 s) is 15.2 dB off, level-aligned (A0 16.3, A1 14.9, A2 17.8, A3 14.0, A4 14.5, A5 13.6;
  round 2, after the merge with B17 and the B6 round-2 model: 15.3, A0 15.9, A1 14.7, A2 18.2, A3 13.8, A4 14.6, A5 14.7).
  A residual damper stage (each mode falls at the damper's rate to -D dB, then keeps its own decay; r3_resid.py) reaches
  11.5 dB at best (D = 35 dB). Scanning the unknown hold time and velocity (V 60/100/127, hold 0.15-2 s; r3_scan.py)
  reaches 13.4 dB (A3) and 13.8 dB (A1). The cause (harm_vs_note.py, harm_spec.py, harm_env.py): at the damper's
  landing the harm recordings' partial balance differs from the recorded held note's by 10-25 dB per partial (A1:
  partial 6 the strongest, not 2; A4: partials 2 and 3 are 17 and 26 dB under f1), which no damper acting for 30 ms
  produces; a long plateau follows, holding the undamped treble strings ringing in sympathy (A4's 4th partial, A6,
  still at -3 dB after 1 s) and an undamped residual of the bass partials; the recordings' editing fade-out drags the
  metric's 5th-percentile floor down, so hiss in the plateau is scored (r3_cells.py). The SFZ plays harmL from
  velocity 45 at volume -4 dB, amp_veltrack 90-94 and rt_decay 6-9 dB/s per register group, harmS below 45 at 0 dB
  (amp_veltrack 90-95, rt_decay 7), and harmV3 (amp_veltrack 96, rt_decay 2) in its own group.

[builder B18] As built.
- Reference: Tools/hybrid/sfz_release.py renders the SFZ's release from the recordings. The note layer's sample is
  faded by sfizz's amplitude-EG release, x exp(-9 / (T fs)) per sample with T = ampeg_release + the CC72 term
  (1.001 s below key 89, 4 s for 89-94), down to 1e-4 and then a 50 ms linear fade. rel<n> and the zone's harmL/S and
  harmV3 each play from their sample 0 at the release, by their group's rule. compare_release.py R3 scores the engine
  against it with compare_to_recordings.py's metric functions, unchanged.
- Dampers: the protocol's own rate, 9 / T on every string mode (8.99 /s below key 89, 2.25 /s at 89, none from 90;
  release.py protocol_damper, written into RELS). B11's rates were measured on harm*, which now plays as tables, so
  they counted that energy twice; release.py keeps fit_damper as evidence.
- The damper on the body bank: each voice keeps a ledger of its share of the G states (what its strikes injected,
  advanced exactly). When the damper lands, the share is moved into the pool at each pole's sigma + the damper's rate,
  the largest first, up to 256 poles, until all but 1e-4 of the damping's benefit is taken. The other voices' shares
  and the release tables' atoms ring on. The ledger starts from zero at a new note and is cleared of its damper by any
  strike; a contact that lands after the damper is moved out at once.
- HARM: 69 tables (harmL, harmS, harmV3 x 23 zones; keys 21-88), each RELS's form: atoms on the G poles (starts on a
  512-sample grid, an optional extra decay of 6, 20 or 60 /s as its own pool mode) plus 16 local modes (the zone's
  string partials x 1/3/8/20 /s and third-octave centres). Fitted from file sample 0 on the gate's band energies with
  bandfit's machinery; the starts are searched coarse to fine (every 4 grid steps to 0.36 s, every 16 after, two at
  each late knock, then +-2 steps around each kept start). Each table is held to the 2 % rule (harmL 859-894 atoms,
  harmS 574-638, harmV3 642-662; HARM 611,140 bytes); HARM stores every table's source length in ms, and audit_blob
  fails a breach or a zero length (in exact integer arithmetic: a table at exactly 2.000 % passes).
- Joint polish: a release plays two tables, L or S with V3, and the recordings hold the same strings, so they add by
  relative phase (sign-flipped sums are 3.4-4.4 dB apart in the gate's terms). Each L and S table is polished in sum
  with its zone's V3 table (each mode: sign flip, x 0.71 or x 1.41, or unchanged) at the level ratios the SFZ gives at
  note ages 0.25, 1 and 3 s. R3 2.86 dB after it, 3.22 before (pre-merge numbers).
- Engine: PianoVoice::getBodyRelease adds the key's harm tables (PianoModel::harmTablesFor: the zone's harmL from
  velocity 45 or harmS, and harmV3) with their rule's gain, x (1 - c) x the global gain; PianoBody plays them through
  the release noise's per-key KeyRelease path, aged by the time since the strike (rt_decay). Up to 96 release tables
  play at once (the oldest gives way). Piano II is untouched: (1 - c) = 0 plays nothing, and the bank share only
  exists for I's body.
- Timing and end, for both RELS and HARM: rel<n> opens with 2-50 ms (median 24 ms) before the gate's trim point, from
  which B11's fit measured; the SFZ plays it from sample 0, so every start moves on by that lead-in on the 256 grid
  (lead_steps; R1 now scores from the lead-in). Every table ends where its recording does: its pool modes fade at
  100 /s and its atoms still on the bank move into the pool at sigma + 100 /s. Without the end, R3 was 3.45 dB.
- Rerun from a model directory M (B19 may move the G poles; the fit reads only the recordings, global.npz and the
  anchors): python3 Tools/hybrid/resynth/release.py --model-dir M --protocol-only (damper rates and lead-in),
  python3 Tools/hybrid/resynth/harm.py --model-dir M --jobs N (fit, then the joint polish), then
  python3 Tools/hybrid/resynth/blob.py splice --model-dir M.

### 2.7 Engine

- `PianoHybrid` becomes `PianoModel` (Source/DSP/PianoModel.h/.cpp, Data/piano_model.bin). No `residual()`, no mu-law.
- `PianoVoice` holds only string modes for I (and II's modes and thump as today):
  - `kMaxModes` = 320 (40 groups of 8). State s' = z s + d f(t), driven by the hammer force as today.
  - Stereo out: yL = Re(cL s), yR = Re(cR s). The state amplitude is the channel-RMS reference amplitude and cL, cR carry
    the measured channel relation, so everything that works in state units (fused rain drops and hiss, crack drive,
    reference energy, stealing energy) keeps its meaning.
  - d = A / F_meas(s_pole), a COMPLEX division by the closed-form transform of the gamma pulse at default hardness,
    (1 + s theta)^(-kappa). At default settings the free response is exactly the fitted model. Hardness re-voices by
    F_cur / F_meas, as today but with phase.
  - Inner loop: lane group outer, samples inner over the <= 32-sample chunk (state and coefficients stay in registers).
  - Trimming: unchanged idea, modes pre-sorted by lifetime.
  - The tension-modulation glide is scaled by character c (0 for I: the measured data has the real behaviour).
- New `PianoBody` (Source/DSP/PianoBody.h/.cpp), one instance in `PetrichorEngine`:
  - global bank: <= 1024 poles with two states each (L, R); a strike adds amplitude x absorption(f, distance) x
    F_cur/F_meas x (1 - c); re-contact taps inject delayed, scaled copies; modes sorted by decay, active count trimmed;
    idle when silent.
  - transient pool: 1024 slots (pole + L/R state), quietest slot recycled; hosts strike, release and pedal modes;
    delayed onsets are scheduled at control rate.
  - cleared by all-sound-off; scaled by piano_level; feeds the sympathetic combs with the voices.
- Mixing: voices output L/R directly. Key pan and the prompt-minus-aftersound side move into per-mode cL/cR for
  Piano II (same numbers as today); Piano I has no key pan (its image is measured).
  `stereo_width`: for I the side is scaled by w / 0.7, so the default 0.7 is "as recorded" and 0 is mono.
- `PetrichorRender --note` renders factory defaults with the weather off (wind, rain, crack, absorption, rumble = 0);
  stereo width and resonance at their defaults (the compare tool passes resonance; the judge asked for the combs on).
- I <-> II morph: per partial, components sorted by energy; component 0 morphs to II's prompt mode and component 1 to
  II's aftersound (frequencies and decays geometric, amplitudes linear, as today); further components fade with
  (1 - c); body injection x (1 - c). At c = 1 the I path is skipped: Piano II is unchanged (checked by a null test).
- Weather under the new model:
  - wind pitch: bends the string modes only (the body does not detune);
  - wind timbre: weights multiply cL, cR per mode at control rate;
  - fused rain: unchanged, in state units, still open-loop from `referenceEnergy`;
  - crack and re-contacts: in the force that drives the strings, as today; body and strike modes get the felt pulse
    and the re-contact taps, not the crack (as today, where only the strings receive it for I);
  - absorption: exact per mode on S, G and K (the two one-pole residual darkening goes with the residual);
  - sustain: scales the strings' decay only; String Detune: scales each component's offset from its partial's
    energy-weighted centre by unison / 1.2; una corda: as today, with the non-dominant components x 1.5.
- CPU estimate: about 2x today's mode count at 1.7x per mode, less about 2x from the loop interchange, plus the shared
  body (about 4000 rotations per sample worst case): about 1.6x today's cost, so about 1.7x real time for 64 voices.
  Gate in B14: >= 1.3x natively; Wasm >= 2x real time for 16 voices.

### 2.8 Data format (blob version 2, little-endian, sections with a tag and a byte length)

    HEAD  version 2, sample-rate independent (poles in Hz and 1/s), 16 layer velocities, global gain
    KEYS  30 anchors: key, recorded f1, recorded level (dB), counts, onset group delays
    STRG  per anchor, per mode: partial index u8, flags u8, f/f1 f32, decay f32,
          then 16 layers x 2 channels x (log-magnitude i16 at 0.01 dB, phase i16)        -> 138 bytes per mode
    GLOB  poles: f f32, decay f32; per anchor x channel: (i16, i16) per pole; 30 x 16 x 24 band gains i8 (0.25 dB)
    STRK  per anchor, per mode: f, decay, delay u8, 4 layers x 2 channels x (i16, i16)
    RELS  88 keys: damper rates (2 x f32), global-pole amplitudes for the release, <= 16 local modes
    PEDL  pedalD x 2, pedalU x 2 mode tables; harm* fits and the comb calibration
    META  per anchor recorded L/R correlation and band levels (for tests), source credit string (CC-BY 3.0)

Size: strings about 0.7 MB (1.3 MB worst case), global 0.26 MB (1 MB with free layers), the rest under 0.4 MB.
Target <= 3 MB, hard limit 4 MB (the brief allows 10). Today's blob is 1.57 MB.

### 2.9 Thunder: the rumble aftertouch

[B17] Superseded by 2.10: the rumble force, its tones and its level prediction are gone; what stays of this section is
the swell train m(t), the key weight w, the distance fraction d, the two controls, the rumble's own Rng and the damper
stop. The text below is the design as it was built in B10.

Removed: the roll's low-pass sweep (`updateWeights` thunder branch), the 8-cent pitch sag, the loudness makeup, the
directly heard body rumble (the SVF noise), `getThunderRoll` / `getThunderCutoffHz`. Kept: velocity = distance, crack,
re-contacts, exact absorption, `thunderKeyWeight`.

Added: a rumble force in the hammer-string contact, summed with the hammer force and applied through the same drive
d_i, so it reaches the microphones only through the string's own modes.

    f_r(t) = A m(t) LP2(HP1(n(t)))
    n      white, unit variance, from its own Rng (voice seed x strike count): other random draws do not move
    HP1    20 Hz one-pole; LP2: two-pole, Q 0.7, corner 90 Hz x 2^(-d)  (d = distance fraction: 90 Hz overhead, 45 Hz far)
    m(t)   2-4 swells sum a_k (u/tau_k) e^(1 - u/tau_k), first at 30-100 ms, widths (0.12-0.37 s)(0.7 + 0.3 d),
           later heights (0.55-1) e^(-0.5 t_k / T), T = rumble_decay x (0.5 + 0.5 d), clipped at 1.2
           (the existing swell generator, reused)
    drive  string modes below 400 Hz only (the rest are more than 26 dB down in the force and are skipped for CPU)
    level  A set at strike, open loop: predicted rumble power
           P = A^2 sum_i |c_i d_i|^2 S(f_i) min(1 / (1 - rho_i^2), tau_eff fs)  equals  (g w a_note)^2
           a_note = the strike's open-loop RMS; g: -38 + 24 x rumble_mix dB, + 20 log10(0.6 + 0.4 d); w = thunderKeyWeight

- Defaults: rumble_mix 0.5 gives -26 dB under the note (6 dB inside the brief's -20 dB); 1.0 gives -14 dB; 0 is exactly
  off. rumble_decay 3.5 s. Ids, ranges and defaults in Parameters.h do not change; only the descriptions do.
- Key dependence: w = 0 from C4 up (hard zero: renders are bit-identical with rumble on or off), rising to 1 at A0;
  the force spectrum itself only reaches strings with modes below about 200 Hz.
- It cannot outlast or overtake the note: the energy it adds sits in the note's own modes and decays at their rates,
  and the damper acts on those modes. It reads no live energy (open loop, as AGENTS requires of fused effects).
- No pitch change, no filter on the note, nothing heard directly.
- `StrikeSettings::rollDepth/rollSeconds` become `rumbleLevel/rumbleSeconds`.

### 2.10 Storm fuse: character, not level (B17) [director, 2026-12-10]

User report: "the note swells a lot in volume; I just want other characteristics of its synthesis to be affected so
that the overall character is shifting in a slight way that could never be achieved with a piano and editing".
User decision for the rumble: "Modulate, add nothing".

Director measurement (scratchpad swell harness; 50 ms RMS frames vs the bare note, 8 s, after 2 s of weather):
- The rumble force changes the note's level by < 0.2 dB at every key: it is not the swell.
- Fused rain is: drops and hiss keep re-exciting the string's modes, so the note climbs back to 15-25 dB above its
  natural decay within 1-2 s (A1 v80 +24 dB at 2.5 s; C4 v80 +25 dB at 4 s; rain blend 1, defaults otherwise). The
  patter AM (0.3-1.7) adds level flutter on top.
- Fused wind timbre adds +-2 to +-6 dB of level wobble in the bass (A0, A1); wind pitch alone does not.

Principle for every fused storm effect from here on: it adds no energy to the note and moves its level by at most
about 1 dB (the user's "10 % weight" in volume); it changes pitch, timbre, beating or decay character slightly.
- Thunder rumble: the swell train m(t), key weight w (0 from C4), distance fraction d, rumble_mix, rumble_decay, own
  Rng and the damper stop stay. The rumble force, its tones and its prediction grid go. During each swell the string's
  tone darkens toward thunder's rumble spectrum (upper partials a few dB down), its pitch sags a few cents, and its
  level moves <= 1 dB. mix 0 and keys from C4 up are bit-identical to no thunder.
- Rain fuse: no drops into the modes, no hiss excitation, no patter AM. The landing drops and the patter instead
  modulate the partials slightly (e.g. a small decaying detune kick per drop on the partials in its impact band, so
  the upper partials shimmer), level-neutral.
- Wind fuse: pitch (f ~ U^delta) stays; the timbre sweep and tilt are normalised to the open-loop predicted mode
  energies, so they recolour without changing the level.
- Overlay layers (audible rain and wind) are not part of this item.

[builder B17] As built.

Common: every storm effect now only rotates poles (wind pitch, rumble sag, rain kicks) or reweights modes (wind timbre,
rumble darkening). A reweighting is level-held by two gains, g_M = sqrt(sum_c P_c / sum_c P_c w_c^2) on each mode's mid
output and g_S, the same from the side powers and clamped to g_M x [0.5, 2], on its side output (round 2; see below),
where P_c is the open-loop predicted output power of cluster c (modes within 4 Hz: unison strings and the fitted near-cancelling pairs
add coherently, e.g. 1175.11 / 1175.30 Hz with outputs -0.16 / +0.14; an incoherent per-mode reference was 5 dB wrong
at D#3) and w_c its strongest mode's weight. P_c comes from `startReference()`: the strike's note state through the
re-contact taps M(z), plus the crack's exact deposit crackDrive sum_p f_c[p] z^-p (the crack force is built at the strike,
so it is known; the first version added it as incoherent power and the level drifted +3 dB late at max), both referred
to the first contact (the jitter sample), turned by z0^32 per control period and by the damper, applied lazily
(`flushReference()`, binary powers) and re-summed every >= 8 control periods. Nothing reads the live state.
Storm bends turn each cluster by its centre's omega (a common ratio used to scale the unison beat rates too, which
moved 300 ms frames by +-2 dB); the hammer glide (II) still turns each mode by its own, so bare renders are unchanged.

- Rumble: f'/f = 2^(-20 D m / 1200), w_n = (|H_r(f_n)| / |H_r(f_1)|)^(0.45 D m), level-held; D = mix (0.6 + 0.4 d) w,
  H_r = HP1 20 Hz x LP2 Q 0.7 at 90 x 2^-d Hz (`atmos::thunderRumbleMagnitude`). kRumbleSagCents 20, kRumbleDarken 0.45.
  50 ms fade at the damper; pitch and weights return exactly to the plain note's when the swells end.
- Rain: per drop, every ringing string: detune_m += +-k s_d |BP(f_m)| (band-pass Q 0.6 at 0.3 x impact centre),
  decaying with 40 ms; k = 40 sqrt(fuse level min(density, 2) / grain rate) cents (<= 20), so the RMS detune is about
  40 sqrt(fuse level min(density, 2) tau / 2) whatever the drop rate. Sign random per string; sharp for a bubble (the
  overlay's odds: surface x 0.45 over 1 mm, x 0.1 below), after the Minnaert bubble's rising chirp. Detune clamp +-2 %.
- Wind: pitch law unchanged; the bend grows in over the voice's first strike as a smoothstep u^2 (3 - 2u),
  u = min(t / 250 ms, 1): the body's class-K strike modes are not bent, and a string bent away from them from the first
  sample moved A6's first 300 ms by -1.1 dB (the same in the old build); round 1's 1 - e^(-t / 120 ms) still moved
  C6 V30 by +1.9 dB in a gale (gust length 2 m), the smoothstep 0.7 dB. The +-15 % amplitude swell is removed; the
  sweep and tilt are level-held.

Default depths, from the research (found by web search, or from memory where marked (m); Scite was over its monthly
quota, so none of these is Scite-verified):
- Pitch: frequency difference limens for tones near 1 kHz are about 0.2 % (~3 cents), larger below 500 Hz and for
  short tones (Moore 1973/1974; Wier, Jesteadt & Green 1977, JASA 61, 178-184). F0 discrimination of complex tones is
  as fine when resolved harmonics are present and worse above harmonic rank 6-8 (Bernstein & Oxenham 2003 (m); Mehta &
  Oxenham 2020, PMC7166120). So: the rumble's default sag of ~4 cents at A1 sits just above threshold (felt as a sag, not heard as
  a detuned note); fused rain's ~1.3 cents RMS on partials 4-16 is under the 3-cent limen per drop, heard as a shimmer.
- Level: the intensity JND is about 0.5-1.5 dB for tones and noise (Jesteadt, Wier & Green 1977, JASA 61, 169-177;
  the near-miss to Weber's law), so K1's 1 dB at the defaults is at the edge of audibility by design.
- Spectral tilt / shape: a single spectral peak or notch of 1-2 dB is detectable in profile-analysis tasks (Green 1988 (m);
  Moore, Oldfield & Dooley 1989 (m)), but no direct JND for a broad tilt was found, and listeners can be insensitive to a
  6 dB/octave tilt in some tasks (Matsui et al.). So the rumble darkens the partials above 8 f1 by ~3.5 dB against
  partial 1 (2x the peak threshold, at the swell's peak only), and the wind keeps its earlier tilt range (+-0.6).
- Physics of the sag: f ~ sqrt(T) (Mersenne), so df/f = dT / 2T, with dT = E A dl / l. 1 cent needs dT/T = 1.16e-3,
  i.e. a bridge displacement of ~6 um per metre of speaking length for steel at ~1 GPa working stress; the bridge and
  soundboard move under string tension and low-frequency loading by that order (KTH Music Acoustics, "string tension
  and soundboard", www.speech.kth.se/music/5_lectures/wogram/stringtension.html). The model takes the sag as downward.

Measured (scripts in the B17 scratch: k1.sh, k1_ii.sh, k2.py; 300 ms frames where the bare note is within 40 dB of
its peak; 14 keys A0-C7 x V 30/80/120, 8 s, after 2 s of weather):
- K1, fuse only, crack/absorption off: defaults 0.47 dB (before: 36.6 dB), max 0.92 dB (before: 53.9 dB); with the
  strike on: defaults 0.45 dB (39.4), max (crack 1, absorption 1) 0.89 dB (61.3). Piano II 0.13 / 0.14 dB, the morph
  at 0.5 0.38 / 0.82 dB. No NaN; peak <= 0.994.
- K2: rumble at A1 V80, defaults: first swell peak 0.38 s, sag 4.2 cents (partials 2-8; partial 1 reads 5.1), partials
  above 8 f1 -3.6 dB against partial 1; mix 1: 8.5 cents, -7.6 dB (x2.00, x2.11). Keys 60, 72, 84 bit-identical to mix 0.
  (Round 2 numbers below.)
  Rain alone at defaults (blend 1): partials 4-16 at 1.35 (A1), 1.24 (A2), 0.63 (A3) cents RMS (median). Wind pitch
  vs the old build at C4: RMS 9.17 vs 9.18 cents, difference 0.04 cents RMS after 0.5 s.

[builder B17] Round 2 (director's check: mono sum (L + R) / 2, gust length 2 m in the max set).
- Cause: the level hold was one gain on 0.5 (|L|^2 + |R|^2). That holds each channel, not their sum: clusters differ
  in their mid/side balance (the recorded stereo), so reweighting them moves the mono sum. A2 V80 at the max set
  (gust 2 m, strike on): channels within 0.05 dB, mono sum 2.8-3.0 dB off. Fix: two open-loop powers per cluster,
  mid |sum m_i s_ref|^2 and side |sum d_i s_ref|^2, and two gains, g_M on the mid and g_S (clamped to g_M x [0.5, 2])
  on the side; L^2 + R^2 = 2 (M^2 + S^2), so both channels and the sum hold. Bare notes still take the old
  coefficient path (both gains exactly 1), so they stay bit-identical.
- Wind onset: the exponential (tau 120 ms) still let the bend build phase against the unbent class-K strike modes
  during the attack: C6 V30 in the gale, +1.9 dB in the first 300 ms (+1.5 dB in the first 100 ms). A smoothstep over
  250 ms (flat at t = 0, so the phase grows as t^3): 0.7 dB.
- Director's k1v (14 keys x V 30/80/120, mono): defaults 0.84 dB (strike off) / 0.86 dB (on); max 1.05 / 1.08 dB
  (round 1: 1.00 / 1.25 and 2.36 / 2.99). No NaN, peak <= 0.986.
- k1.sh (stereo power, gust 100 m as before): defaults 0.38 / 0.42 dB, max 1.29 / 1.54 dB; gust 2 m max 0.95 / 1.14 dB.
  The max worst is A6 V120's first frame, and it is the fused rain, not the wind: with wind pitch and timbre off it
  is -1.27 dB (strike on -1.49) in both rounds; the wind's coupling raises the rain rate, and the kicks detune the
  strings against the unbent class-K strike modes during the attack, as the wind's bend did. Round 1's 0.92 dB had
  the faster wind onset partly cancelling it (-0.70). On the mono sum the same frame is -0.66 dB (on: -0.96).
- K2: rumble A1 V80 mix 0.5: sag 4.2 cents (partial 1 5.0), above 8 f1 -3.5 dB; mix 1: 8.4 cents, -7.3 dB
  (x2.00, x2.12); keys 60, 72, 84 bit-identical to mix 0; rumble-only level over A0-A3: 0.15 dB (mix 0.5), 0.21 dB
  (mix 1, decay 12). Rain unchanged (1.35 / 1.24 / 0.63 cents RMS). Wind pitch vs the old build after 0.5 s:
  9.17 vs 9.18 cents RMS, difference 0.04 cents RMS.

## 3. Build items

Tiers: Opus 5.5 high = cross-module or hard; Sonnet 5.5 medium = contained. Every item ends with PetrichorTests at
0 failures for the tests that exist at that point. "Python gate" means `compare_to_recordings.py` run with
`Tools/hybrid/render_model.py` as the renderer; "engine gate" means the same tool with PetrichorRender.

**B1 Baseline and harness.** Sonnet. Depends: none.
- Goal: numbers to steer by, without touching the gate's metric.
- Files: Tools/hybrid/score_all.py (the gate's functions over all 30 anchors x 16 layers, information only),
  Tools/hybrid/gate_floor.py (the metric between a recording and the same recording plus an independent noise matched
  to its floor: the part of the gate no model can remove), Tools/hybrid/build_baseline.sh (builds PetrichorRender from
  the baseline commit into build-baseline/), research/baseline-2026-12-10.md.
  [director] The baseline is commit 38186b9 by hash, not a pushed git tag (tags are not pushed from this session).
- Records: the gate with resonance 0 and 0.5, `--calibrate 0/1`, the performance test, six Piano II bare notes.
- Check: resonance-0 gate reproduces the audit means within 0.2 dB (15.9 / 7.1 / 4.7); scripts exit 0.

**B2 Thunder, part 1: remove the roll.** Sonnet. Depends: none (parallel with B3).
- Goal: delete the low-pass sweep, pitch sag, makeup and body rumble; rumble_mix is inert until B10.
- Files: Source/DSP/PianoVoice.h/.cpp, PetrichorEngine.cpp, Tests/EngineTests.cpp (testThunderRollsInTheLowStrings
  becomes testThunderIsOnlyTheStrike), Source/Plugin/PluginProcessor.cpp comment.
- Check (test): with rumble_mix 0 and 1, renders of keys 21, 33, 45, 60, 72 are bit-identical; pitch ratio is 1 with
  the wind off; `thunderKeyWeight` checks stay; 0 failures.

**B3 Analysis: strings, bass and middle, and the reference renderer.** Opus. Depends: B1.
- Goal: section 2.2 for A0-D#5, plus a numpy renderer of the model.
- Files: Tools/hybrid/resynth/ (io.py, esprit.py, strings.py, model.py), Tools/hybrid/build_model.py (stages, `--keys`,
  per-key cache in build-analysis/, 4 processes), Tools/hybrid/render_model.py (same command line as
  `PetrichorRender --note`). `analyse_salamander.py` keeps exporting `LAYER_RANGES, estimate_partials, note_key`.
- Check (Python gate, strings only): partials mean <= 2.0 dB over A0, C2, F#3, C4, A4, D#5 and <= 2.5 dB each;
  the 2 s-end residual at C2 and C4 improves from about 0 dB to <= -8 dB re the recording (hrfit's table format).

**B4 Analysis: treble and the late tail over the whole range.** Opus. Depends: B3.
- Goal: peak-picked partials, wide bands and floor-aware windows from C6 up; refinement on all 30 anchors.
- Files: Tools/hybrid/resynth/strings.py, build_model.py.
- Check (Python gate): partials mean <= 1.4 dB over the 8 gate keys, none above 2.5 dB; score_all partials mean
  <= 1.8 dB over the 30 anchors.

**B5 Analysis: the global body bank.** Opus. Depends: B4.
- Goal: section 2.3, including the undamped-string seeds and the velocity rule.
- Files: Tools/hybrid/resynth/body.py, model.py, build_model.py.
- Check (Python gate, S + G): third-octave early <= 3.5 and late <= 3.5 dB mean (from 20.1 / 20.8), C6 and A7 early
  and late <= 5 dB; C6 v8 at 0.64 s: the 79-800 Hz bands within 3 dB of the recording; pole count <= 1024.

**B6 Analysis: strike modes, joint refinement, budgets; the model-level gate.** Opus. Depends: B5.
- Goal: section 2.4, one joint amplitude re-solve of S + G + K, pruning to the budgets, margin for the engine.
- Files: Tools/hybrid/resynth/strike.py, model.py, build_model.py.
- Check (Python gate, full model): third-octave all <= 1.8 dB with attack <= 2.2; partials <= 1.4; spread <= 0.5 dB;
  score_all: third-octave mean <= 2.3 dB over 480 notes, no note above 4 dB; gate_floor reported beside it.

**B7 Blob version 2 and the C++ loader.** Sonnet. Depends: B3 (format is fixed in 2.8; sections fill as B4-B6 land).
- Goal: the writer, `PianoModel` (parse once, lookups noexcept and allocation-free), the audit.
- Files: Tools/hybrid/resynth/blob.py, Tools/hybrid/audit_blob.py, Source/DSP/PianoModel.h/.cpp (replacing
  PianoHybrid.*), Source/DSP/Data/piano_model.bin, CMakeLists.txt, Tools/BinToCpp.cpp symbol names,
  Tools/web/build_web.py (source list, blob name).
- Check: round trip - Python dumps the decoded tables of A0, C4, A7 and a C++ test prints the same values, max
  relative difference <= 1e-4 (quantisation: <= 0.01 dB, <= 0.01 degrees); audit_blob passes (no time series;
  size <= 4 MB); a corrupt or missing blob leaves the engine on the analytic fallback without a crash (test).

**B8 Engine: the stereo string voice.** Opus. Depends: B2, B7.
- Goal: section 2.7 for `PianoVoice`: 320 modes, complex drive, stereo projection, block inner loop, morph mapping,
  per-mode damper, removal of the residual playback and of `kMeasuredTrimDb`; the engine mixes voice L/R.
- Files: Source/DSP/PianoVoice.h/.cpp, PetrichorEngine.h/.cpp, Tools/RenderDemo.cpp (`--note` defaults),
  Tests/EngineTests.cpp (testPianoIIsResynthesised becomes testPianoIIsSynthesised; testPitchAndInharmonicity reads
  the recorded tuning: rendered f1 within 1 cent of the blob's, within 25 cents of equal temperament).
- Check: null test, engine strings-only against the Python strings-only render, residual <= -40 dB re the signal on
  the 8 gate keys x v8, v16; Piano II: null against the baseline build <= -50 dB on six notes and `--calibrate 1`
  within 0.1 dB; wind-fuse, rain-fuse, character and stability tests pass.

**B9 Engine: the body, and the bare-note gate.** Opus. Depends: B6, B8.
- Goal: `PianoBody` (global bank, transient pool), strike injection with absorption, hardness and re-contact taps.
- Files: Source/DSP/PianoBody.h/.cpp, PetrichorEngine.h/.cpp, PianoVoice.cpp (hand-over at strike), CMakeLists.txt,
  Tools/web/build_web.py, Tests/EngineTests.cpp.
- Check (engine gate = acceptance (a)): third-octave <= 2.0, partials <= 1.5, spread <= 1.0 dB; null against the
  Python full render <= -40 dB; test: after a C6 v8 strike the 79-800 Hz bands at 0.64 s are within 6 dB of the
  blob's stored levels; L/R correlation of A0 and C5 within 0.15 of the recorded values in META.

**B10 Thunder, part 2: the rumble aftertouch.** Opus. Depends: B8.
- Goal: section 2.9.
- Files: Source/DSP/PianoVoice.h/.cpp, PetrichorEngine.cpp (`makeStrikeSettings`), Tests/EngineTests.cpp
  (testThunderRumbleIsAftertouch), frontend/src/params.js (descriptions only).
- Check (test; "rumble" = default render minus rumble_mix 0 render, same seeds), acceptance (d):
  1. keys 21, 33, 45, 57 at velocities 40, 80, 120, defaults: rumble RMS <= note RMS - 20 dB in every 100 ms window,
     and its loudest window is >= note - 36 dB (present, not a no-op);
  2. keys 60, 72, 96: renders bit-identical with rumble on and off;
  3. >= 90 % of the rumble's energy lies within 3 % of the note's partial frequencies (driven strings, no body noise);
  4. third-octave levels above 300 Hz differ by < 1 dB with rumble on or off; pitch ratio unchanged;
  5. rumble_mix 1: between 6 and 16 dB louder than at 0.5 and <= note - 10 dB; 20 s at extreme settings stays finite.

**B11 Release, dampers, undamped keys, pedal.** Opus. Depends: B9.
- Goal: section 2.6, analysis and engine.
- Files: Tools/hybrid/resynth/release.py, pedal.py, blob.py; Tools/hybrid/compare_release.py; Source/DSP/PianoModel.*,
  PianoBody.*, PianoVoice.cpp (`startDamper`), SympatheticResonance.h (pedal-up share for I, calibration),
  PetrichorEngine.cpp (CC64 edges), Tests/EngineTests.cpp.
- Check: compare_release.py (the gate's third-octave metric): synthesized release noise against rel<key> <= 3 dB over
  12 keys; pedal noise against pedalD/U <= 3 dB; pedal-down resonance against harm* <= 3 dB over 6 keys. Tests: an
  undamped key (per the data) loses < 1 dB in the 100 ms after note-off compared with held; a damped key falls by
  >= 20 dB within its fitted time; no recorded-audio section in the blob (audit_blob).
- [builder B11, round 2] Results (merged with febae81: B17 and the B6 round-2 model). R1 release noise 2.75 dB mean over
  12 keys, worst 3.33 (key 45); round 1 was 1.85 / 2.13 at 512 atoms, the 2 % budget (120 atoms) costs 0.9 dB. R2 pedal
  2.93 dB (D1 3.14, D2 2.99, U1 2.67, U2 2.91; round 1 3.30 at 96 up modes; 256 up modes would give U1 1.95, U2 1.87,
  mean 2.49, but at 3.4 % / 4.3 % of their recordings). R3 information only (B18): 15.3 dB. R4 (tests): keys 33 / 60 /
  84 fall 28.1 / 37.1 / 30.8 dB in their fitted time; key 96 loses 0.00 dB without its noise. Release level against
  the SFZ's rel region (keys 21, 60, 96, 105 at V 60 / 124, held 0.5 / 3 s, the noise alone, first 200 ms): +0.14 to
  +0.77 dB. Key 96's rise after its release in R4 (V 100 held 1 s: +15.5 dB in round 1, +11.6 now)
  is right in the SFZ's terms plus a quiet note: the SFZ itself puts the rel noise 5.3 dB over C7v13 there (8.5 after
  3 s), and Piano I's C7 note is 6.1 dB under C7v13 after 1 s (14 dB after 3 s; equal at 0.5 s), 5.3 + 6.1 = 11.4, a
  note-decay gap for B6/B12, not B11. Key 105's
  level_gain +6.75 dB is the median per-frame max-band difference: rel85's strongest band late on is a 62-79 Hz thump
  the 120-atom fit under-fits (broadband RMS within 0.6 dB). Sidebands of the old staircase: gone (worst -71.4 dB at
  key 96, -76.5 at key 60, against the blob's own atoms at +-375 / 750 Hz). audit_blob PASS, largest RELS share 1.99 %
  (key 108), PEDL U1 2.00 %, U2 1.99 %. Storm check (k1v): 0.72 / 1.06 dB (main: 0.81 / 0.98).

**B12 Off-anchor keys and velocity continuity.** Sonnet. Depends: B9.
- Goal: verify 2.5; fix what the checks find.
- Files: Tools/hybrid/compare_offkeys.py (reference = the recording resampled as the SFZ does), Tests/EngineTests.cpp.
- Check: partials <= 2.0 dB on A#0, C#2, G3, C#4, A#4, B6 (third-octave reported); test: for keys 21, 60, 96, velocity
  1..127, adjacent velocities differ by <= 1.0 dB in level and <= 1.5 dB in any third-octave band of the first 0.5 s,
  level is monotone; at each layer centre the render equals the layer model (<= 0.1 dB).

**B13 Weather re-validation, calibration, test suite.** Sonnet. Depends: B9, B10, B11.
- Goal: the existing interactions measured on the new model; loudness; demos.
- Files: Tests/EngineTests.cpp, Tools/RenderDemo.cpp (`--calibrate 0` prints deviation from the recorded levels),
  PianoVoice.cpp constants only if a test shows a level shift.
- Check: `--calibrate 0 1`: every anchor within 0.5 dB of its recorded level, mean at V = 80 at -32 +- 0.5 dB;
  `--calibrate 1` unchanged within 0.1 dB; wind-fuse pitch bend and timbre tests, fused-rain open-loop test (no growth
  at extreme settings), absorption test (per-mode gain on S, G and K) and stability test pass; demos render without
  NaN or clipping; PetrichorTests 0 failures (acceptance (c)).

**B14 CPU and the WebAssembly build.** Opus. Depends: B9, B10, B11.
- Goal: real time, natively and in the browser.
- Files: Source/DSP/PianoVoice.cpp, PianoBody.cpp, Tests/EngineTests.cpp (testPerformance), Tools/web/build_web.py
  (`--wasm-out`), Tools/web/PetrichorWeb.cpp, Tools/web/bench.mjs and render_note.mjs (node).
- Check: testPerformance (64 sustained voices, all weather) <= 7.5 s CPU for 10 s (>= 1.3x); bench.mjs: 16 voices with
  weather >= 2x real time in node's Wasm; Wasm render of 4 notes against native: null <= -60 dB; blob <= 4 MB and the
  HTML size reported; the page builds and plays (existing shell).

**B17 Storm fuse: character, not level.** Opus. Depends: B10. Section 2.10. Own worktree (B11 edits the same files).
- Files: Source/DSP/PianoVoice.h/.cpp (rumble, rain drop and hiss paths, updateWeights, controlTick),
  PetrichorEngine.cpp (landDrops, the patter AM), RainTexture.h/.cpp (only what the new fuse needs), Atmosphere.h if a
  new law is added, Tests/EngineTests.cpp, README.md, AGENTS.md, frontend/src/params.js (texts only).
- Checks (director re-runs):
  K1 level: fuse only (wind and rain blend 1, wind air 0) vs bare, 14 keys A0-C7 x velocities 30/80/120, 8 s,
     300 ms RMS frames where the bare note is within 40 dB of its peak: |diff| <= 1.0 dB at default amounts,
     <= 2.0 dB at every storm control at its maximum; no NaN, peak <= 1.
  K2 character moves: rumble alone at defaults, A1 v80: partial 1 sags 3-6 cents at the first swell peak and the
     partials above 8 f1 drop 2-4 dB relative to partial 1 (vs bare); about double at mix 1; keys >= C4 bit-identical
     to mix 0. Rain alone at defaults: partials 4-16 deviate 0.5-3 cents RMS from bare. Wind pitch unchanged.
  K3 bare renders (Piano I and II) bit-identical to before: null_test.py passes with the same worst values.
  K4 PetrichorTests 0 failures; tests of the removed additive paths are replaced by tests of the new behaviour;
     stability tests kept and run at the extremes; renders deterministic.
  K5 perf test passes; demo render time not worse than before.
  K6 README and AGENTS rows (rain fuse, wind timbre, rumble), section 2.9/2.10, params.js texts; ids, ranges and
     defaults unchanged (script).
  K7 web build builds.

**B19 Every velocity holds (critic findings).** Opus. Depends: B6. [director, 2026-12-10]
- Critic (Sonnet 5.5 high) findings, director-confirmed in the engine (b6r2 model, bare note, 0.5 s RMS / peak):
  A1 v1-v26 -6..-16 dB with peaks at 1.0 against v30 -34 dB (soft notes ~20 dB louder than ff); A7 v14-v26 -14..-21
  and v102-v112 -19..-22 against v124 -28 and v60 -45; F#6 v14 +10 dB; C4 monotone. Also in the round-1 model; not in
  the old engine. Causes (critic): (1) unbounded LS in S's short-track fallback and near-collinear K companions give
  cancelling amplitudes in the hundreds to thousands at layers the gate never scores (1-3, 5-7, ...); (2) S/G
  interpolate in log-magnitude, K complex-linearly, so the fitted S+K cancellation holds only at layer centres; G
  gains of exactly zero (-200 dB grid point) make poles vanish between layers; (3) gate-circular validation (free4
  layers = gate layers); (4) room hum fitted into S (F#1 50.02 Hz, T60 345 s; lines at 100-300 Hz in 10 anchors),
  no T60 cap on S; (5) no freshness check in blob.build, empty GLOB/STRK accepted, hash gaps; (6) parallel reduction
  order nondeterministic; (7) null_test only at layer centres and anchors.
- Checks: V1 all 30 anchors x velocity 1..127, engine and Python: 0.5 s level within 1.0 dB of the recording at layer
  centres and within 1.5 dB of the interpolated recorded level between them, level non-decreasing in velocity (0.5 dB
  tolerance), no peak above the loudest layer's own peak; V2 gate8 official not worse than B6r2 by more than 0.05
  (attack 1.70 early 1.93 partials 0.59 spread 0.2) and piano cells <= 2.0, plus all 16 layers of the 8 gate keys
  reported on piano cells; V3 no S mode within 0.5 Hz of a measured room line unless it is a partial (n, f within
  stretch tolerance) and a physical T60 cap on S, justified by measurement; V4 freshness asserts, audit fails on
  empty or oversized GLOB/STRK, deterministic reduction (two builds of 3 keys byte-identical); V5 null_test adds
  layer-midpoint velocities, two non-anchor keys and a peak ceiling, and passes; V6 tests 0 failures, audit, web.
- Director additions (2026-12-10): below layer 1 (centre V14) the level follows the Salamander SFZ's velocity gain
  (amp_veltrack 73 %: 1 + 0.73 ((v / 127)^2 - 1)) re layer 1's centre, within 1 dB; above V14 the recorded layer levels
  (no veltrack). The engine test testPianoVelocityContinuity (B12's, keys 21, 33, 60, 96, 105) checks V1..127:
  adjacent level steps <= 1 dB; third-octave band steps <= max(1.5 dB, forced + 0.5 dB), forced = |band(L+1) -
  band(L)| / (velocity steps between the centres) from the engine's own layer-centre renders (bands within 50 dB of
  the top); the level falls only inside a segment whose centres fall, by no more than the centres' fall + 0.1 dB in
  total or in one step; layer centres exact (0.1 dB, null < -40 dB). It prints the forced value beside each failure
  and must fail on the B6r2 blob. The forced values come from the recordings themselves (layer_level_db and the
  third-octave bands of the 16 layers): A0 L3->4 1.86 dB per velocity step, C4 L5->6 2.47 dB per step, and C4's level
  falls 0.15 dB at L14->15 and 0.40 dB at L15->16 - so a blanket 1.5 dB band limit or "no decrease anywhere" would
  fail on the recordings.
- Open (B19 report): the level rule is not met by the recordings either. A7's layers 3 -> 4 (V36 -> V40) rise
  1.41 dB per velocity step (layer_level_db; 4.36 dB over the four steps in the test's own 0.5 s measure of the
  model, which holds the centres), A5's 1.04 dB, so with exact centres one step there must exceed 1 dB. The test
  therefore cannot pass on key 105 under any blend rule and is kept out of the suite until the director decides
  (a forced level limit as for the bands, or other keys). The log/arc rule leaves 8 failures (keys 33, 60, 96, 105:
  band steps after a centre, C7's K attack cancellation between centres); a crossfade of the two layers' whole
  models (complex-linear in the common frame, K from each layer's own start, weight (r^a - 1) / (r - 1) on the
  layers' amplitude ratio r) passes keys 60 and 96 and leaves 1-4 band failures on 21, 33, 105 (Python replica).
- Tools: Tools/hybrid/check_velocity.py (V1, engine and Python), Tools/hybrid/scan_velocity.py (B12's level scan).
- Director (2026-12-10): merged at the round cap (f1e63a5) as a net gain, with the rest moved to B20. Re-run
  independently: clean build, 0 warnings; 1573 checks, 0 failures; audit PASS; gate attack 1.71 early 1.90 partials
  0.57 spread 0.2; R1 2.75, R2 2.93 dB; k1v 0.67 / 0.68 dB; Piano II bit-identical to main through releases, pedal
  and resonance; CPU unchanged (8.56 s vs main's 8.53 s, back to back). Level at 1..127 on keys 21, 33, 60, 84, 90,
  96, 104, 105 against main: the soft-layer blow-ups are gone (A1 v1-v26 at -6..-13 dB on main, now -40 dB and
  monotone; A7 v14 -20.9 -> -67.3 dB; G#7 v14 -13.3 -> -66.8 dB), and the between-centre steps that remain are no
  larger than main's (C6 3.6 dB at V40, F#6 2.4 dB at V31). Measured from the FLACs (layer_level_db): A7 L3->4
  rises 1.41 dB per velocity step, A5 1.04, so the level rule takes a forced limit like the bands (B20). The strict
  test is kept at research/b19-velocity/strict_velocity_test.patch.

**B20 Between the layers and off the anchors.** Opus. Depends: B19. [director, 2026-12-10]
- Findings (B19, director-confirmed in the engine, 0.5 s level over every velocity): between layer centres the
  strike modes (K), fitted per layer to cancel strings + body (S+G) in the attack, lose that cancellation: C6
  +2.5 dB at V37 then -3.6 dB at V40, F#6 +2.5 / -2.4 dB at V31-36, C7 +1.9 dB at V38, peaks up to +5.6 dB between
  centres (A5 V121). Off the anchors S is transposed and K is not (2.5), so the cancellation breaks there too: G#7
  (104) and A#7 (106) peak 7.4 / 7.5 dB over the transposed recording at V124 (-1.0 dBFS against A7's -8.5). F#7
  and C8 miss their layer-1 centres by -2.55 / -3.08 dB. Piano cells over all 16 layers of the 8 gate keys: attack
  2.06 (C6 v1-v2, A7 v1, soft layers where the room dominates the recording).
- Lead (B19, Python replica): crossfade the two neighbouring layers' whole models, complex-linear in the common frame,
  each layer's K from its own start, weight (r^a - 1) / (r - 1) on the layers' amplitude ratio r. Keys 60 and 96
  pass; 1-4 band failures are left on 21, 33 and 105. It runs two K sets between centres (PianoBody's K loop); the
  cost is measured, not assumed.
- Off the anchors: 2.5's "K is not transposed" assumed K is body; it is also S's attack companion. Transpose K with S
  on off-anchor keys as the sampler does, or another rule that holds the peak, with B12's off-anchor partials check
  still passing.
- Director decision (strict velocity test): level step <= max(1.0, forced + 0.5) dB, forced from the engine's own
  layer-centre renders as for the bands; the other rules are unchanged. The test (B19's patch) enters the suite with
  this change and key 104 added once it passes.
- Checks: the strict test in the suite, 0 failures; V1 (check_velocity.py, the 30 anchors plus 32, 34, 104, 106):
  centres within 1.0 dB, between within 1.5 dB, drops within 0.5 dB, no peak above the loudest layer's recorded peak
  + 1.0 dB (the fit's own overshoot is 0.1-0.6 dB); V2 gate not worse than B19 by more than 0.05 (attack 1.71 early
  1.90 partials 0.57 spread 0.2), piano cells <= 2.0, all 16 layers of the 8 gate keys reported (attack <= 2.0 is the
  target; if the soft-layer misses come from the gate's level fit on room-dominated layers, show it); null_test
  passes, with windows whose render is under -100 dBFS scored against that floor instead of their own level; B12's
  off-anchor partials <= 2.0 dB; R1 and R2 pass; Piano II bit-identical; k1v <= 1.0 / 2.0 dB; CPU no worse than
  +10 % of B19 on the 64-voice benchmark, measured back to back; audit PASS; deterministic.
- [builder B20] Rule (two attempts of the three allowed; 1fec5d8). Between two layer centres the voice plays the
  crossfade of the two layers' whole models (strings, body bank and strike modes, each from its own onset in the
  anchor's frame), with a weight per third-octave band (27 bands from 31.25 Hz; a mode's band from its frequency
  in the anchor's frame): w_b = (r_b^a - 1) / (r_b - 1), r_b = the layers' amplitude ratio in the band over the
  first 0.5 s (incoherent mode energies, computed at load, PianoModel::derive). Attempt 1 had one weight for all
  bands (r from the total energy): every level rule passed, but a band whose layers differ more than the total
  rose up to 1.6 x its share of the segment in the first step (A1 1587 Hz 3.61 dB against a forced 2.22). The
  later layer's strings are masked until its own onset (PianoVoice::renderMask, exact per channel). Off the
  anchors the strike modes that are not class G companions (245 of 2624: a frequency within 1e-6 of a GLOB pole's
  stay with the body) are transposed with the strings, and both parts of a crossfade are resampled about one pivot,
  the earliest part's onset: each part about its own onset turned the two parts apart by omega (1 - r) dt and G#7
  dipped 7 dB between centres (V57: 0.35 dB against 6.54 / 8.05 at V54 / V60). Also fixed: PianoBody::admitStaged
  indexed its dropped list after compaction (only when the pool overflowed). No blob change.
- Strict test (director's level rule, key 104 added; research/b20-velocity/strict_velocity_test.patch): not in the
  suite. Levels pass on all six keys (worst step 0.95 dB against a forced 0.65, A7), no bad decrease, below layer 1
  within 0.00 dB of the SFZ gain, centres exact (0.000 dB, null -67.2 dB). Band steps fail on 4 keys: A0 1 step
  (1587 Hz V36->37 1.91 against a limit of 1.89), A1 1 (1587 Hz V30->31 2.84 / 2.72), G#7 11, A7 7 (C4 and C7
  pass). B19's rule left 8 failures on 33, 60, 96, 105; attempt 1 left 28 band steps on 21, 33, 60, 104, 105.
  Two causes: (1) the test renders with dryParams, unison 0: the unison pairs then sound as one mode, which moves
  a layer's band ratio by up to 11 dB (A7 6350 Hz, layers 1 -> 2: 23.2 dB in the test, 12.0 dB at the recorded
  unison, engine and model alike); at the recorded unison (a scratch copy of the test, unison 1.2 ct) the 6350 Hz
  failures go and 21: 1, 33: 1, 104: 8, 105: 5 remain; (2) the weights come from incoherent energies, while the
  test's bands are coherent (A1 1587 Hz, layers 2 -> 3: 8.2 dB incoherent, 11.9 coherent, 13.7 in the test's
  Hann-windowed mono) and the A7 bands below 800 Hz (body and strike modes) mix coherent and incoherent parts.
  A third attempt (each band's weight solving its coherent energy, cross terms included, log-linear in velocity)
  would address (2) only; (1) stays with the test's unison.
- V1 (check_velocity.py --engine, 30 anchors + 32, 34, 104, 106): between centres within 1.5 dB everywhere (worst
  A7 1.10), peaks within +1.0 dB of the loudest layer (worst F#2 +0.9; G#7 -0.0 and A#7 +0.1, from +7.4 / +7.5).
  Three keys fail as on B19: C4's drop 0.50 dB at V124 (the recordings fall 0.58 dB from layer 14 to 16; the
  engine is within 0.07 dB of both centres), F#7 and C8 at layer 1 (-2.55 / -3.08 dB, open: B21 or a K refit;
  STRK refit with energy bound 16 fixed C8 to -0.08 dB but not F#7, -1.69).
  The Python reference (--python) gives the same figures within 0.01 dB and the same three failures.
- null_test (Piano I): every case and window <= -40 dB (worst -41.9; A7 / G#7 at V14 / V22 now scored against
  the -100 dBFS floor in their late windows), G#7 V124 peak 0.831 under its ceiling 0.836 (B19 1.956). Four layer
  centres still peak over the recordings' ceiling at V124, the fit's own overshoot, unchanged since B19 (A0 0.843
  / 0.832, C2 0.899 / 0.837, D#5 0.861 / 0.835, C6 0.849 / 0.841, +0.1 to +0.6 dB): the check fails on them.
- V2 gate: attack 1.71, early 1.90, partials 0.57, spread 0.2 (= B19; layer centres play their layer as before).
  Piano cells, gate8: attack 1.66, early 1.35, late 1.25. All 16 layers of the 8 gate keys: attack 2.06 (as
  B19); 1.86 without C6 v1-v2 and A7 v1. Those are the gate's level fit: their late frames are 91-98 % room
  cells, the gate's gain comes out 7-11 dB above the gain of their own attack piano cells (C6 v1 +18.2 against
  +7.0 dB), and with that gain their attack reads 2.90 / 3.07 / 2.59 (C6 v1-v3) and 5.46 (A7 v1) instead of
  10.51 / 10.19 / 6.89 / 10.55; the 16-layer attack is then 1.87.
- Also: B12's off-anchor partials 0.32-0.86 dB, PASS; R1 2.75, R2 2.93, R3 2.87 / worst 4.36 (= B18), PASS;
  Piano II bit-identical to main (9 keys x 4 velocities x resonance 0 / 0.5, and a passage of releases and the
  pedal); k1v 0.67 / 0.73 dB; tests 1871 checks, 0 failures; audit PASS (blob unchanged, 3,028,431 bytes);
  demos bit-identical across two runs; --calibrate 0 within 0.3 dB of main at every key; CPU on the 64-voice benchmark, back to back (main / B19 / B20):
  7.77 / 7.99 / 7.33 s, then 7.32 / 7.79 / 7.06 s (B20 -8 % against B19).
- Director decisions asked: the strict test's render (dryParams' unison 0, or the recorded unison) and whether
  a third attempt (coherent band energies) is wanted; the null test's peak ceiling at layer centres (the V1 margin
  of +1.0 dB for the fit's overshoot, or a refit); V1's drop rule where the recordings themselves fall (C4).
- [builder B20, round 3] Rule: each band's weight from coherent energies, measured as the strict test measures
  band power. Per anchor, layer pair and band, the Gram [Gaa, Gbb, Gab] of the two parts' band signals over a Hann
  window of 0.5 s, both channels: every string, class G (no floor) and strike mode by its frequency in the anchor's
  frame, cross terms included, closed-form kernel (Tools/hybrid/resynth/xfade.py), from the lower layer's onset
  (window 0) and the upper's (1). Stored in a new blob section XFAD (i16 Gaa / Gbb in 0.01 dB, i16 rho; 30 x 15 x 2
  x 27 records, 145,816 bytes; computing them at load would take over a second). At the position a between the
  centres the Grams are interpolated at t = a^2 / ((1 - a)^2 + a^2), and w_b is the point at the fraction a of the
  length of the path (10 log10 P(w), kappa w), P(w) = (1 - w)^2 Gaa + w^2 Gbb + 2 w (1 - w) Gab, 64 steps,
  kappa = 0.5 dB x the centres' distance (PianoModel::crossfadeArcWeight, model.xf_arc_weight). The sound starts at
  the pivot (1 - t) o_j + t o_j+1 (the earlier part advanced to it, the later one held until its own onset;
  transposed keys resample about it), and no strike mode starts before the strike's first sample. kappa 0: 60 / 96 /
  105 failed by 0.01-0.5 dB (a band whose layers cancel moved in one step); 0.25: 96 by 0.19; 1.0: 60 by 0.02. A
  second axis u(w) = log(1 + (r - 1) w) / log r instead of w (log-linear for an in-phase band) passed too but left
  A1 1587 Hz at its limit (1.59 / 1.59) and raised C#4 / C6's largest level step: not kept. Pipeline: xfade.py
  --model-dir M --jobs 2, then blob.py splice --sections XFAD (only XFAD replaced; every other
  section byte-identical, checked). Blob 3,174,255 bytes (3.03 MB). Load is faster (no energies derived at load).
- Strict test in the suite at the default unison 1.2 ct (decision 1) and the default stereo width 0.7 (as
  recorded: I's side x W / 0.7; my reading of decision 1, "the sound the player hears"): 0 failures on 21, 33, 60,
  96, 104, 105. Worst band step against its limit: A0 1.37 / 1.68 (39 Hz), A1 1.47 / 1.59 (1587 Hz), C4 1.43 / 1.50
  (315 Hz), C7 1.75 / 1.83 (50 Hz), G#7 1.31 / 1.56, A7 1.31 / 1.50; worst level step 0.40 / 0.49 / 0.54 / 0.87 /
  1.06 / 1.16 dB (all under max(1, forced + 0.5)); every decrease inside a falling segment and within its fall;
  below layer 1 within 0.00 dB of the SFZ gain; centres 0.000 dB, null -67.2 dB. At width 0 (dryParams') four band
  steps still fail: C4 397 Hz 1.59 / 1.50, C7 50 Hz 2.15 / 1.92, G#7 31 / 39 Hz 1.53 / 1.50 and 1.70 / 1.66 (the
  Grams are the stereo sound's; the mono sum's cross terms differ).
- Checks (after the rule; logs in the B20 scratch r3/): tests 1971 checks, 0 failures; V1 (decision 3: a drop only
  where the recordings fall, within their fall + 0.1 dB) 32 of 34 keys pass, C4 now passes, F#7 / C8 fail only at
  layer 1 (-2.55 / -3.08 dB, moved to B21), between centres worst 0.82 dB (F#6; was 1.10, A7), peaks <= +0.9 dB
  (F#2), the Python reference the same; null_test PASS (decision 2: +1.0 dB at layer centres; 70 Piano I cases,
  worst window -42.5 dB; Piano II against build-baseline -123.6 to -127.6 dB); gate 1.71 / 1.90 / 0.57 / 0.2
  (unchanged); B12 off-anchor partials 0.32-0.86 dB; R1 2.75, R2 2.93, R3 2.87 / 4.36 (unchanged); Piano II
  bit-identical to 8a2e991 (9 keys x 4 velocities x resonance 0 / 0.5, and the release / pedal passage); k1v 0.67 /
  0.69 dB; audit PASS; blob.py verify: XFAD's 24,300 records exact, GLOB / STRK within spec (its RELS check fails as on
  round 2's blob: model_final/release/ is B11's, not B18's); demos bit-identical across two runs; --calibrate 0
  within 0.10 dB of 8a2e991 at every sampled key; CPU on the 64-voice benchmark, back to back (8a2e991 / B20):
  7.71 / 7.55, 7.74 / 7.63, 8.84 / 7.70 s.
- The director's 12-key scan (0.5 s RMS per velocity), largest level step per key against round 2: lower on 61, 90,
  96, 104, 105, 106, 108 (G#7 1.27 -> 1.15, A7 1.32 -> 1.22, A#7 1.22 -> 1.13, C8 1.55 -> 1.20 dB); higher by
  0.001-0.020 dB on 21, 22, 33, 60, 84 (A0 0.375 -> 0.394 at V15, A1 0.476 -> 0.486, C4 0.517 -> 0.525, C6 0.759 ->
  0.760). The cause: kappa's w term gives a band whose crossfade is concave in w (an in-phase pair) larger steps at
  the start of a segment (A0 14 -> 30: 0.394 falling to 0.296 dB per step, the Grams predict 0.406 -> 0.304). A level
  correction from the Grams cannot fix it: their level steps differ from the rendered ones by up to 0.12 dB (C6).
  Open for the director.

**B18 Release string resonance (harm\*).** Opus. Depends: B11. [director, 2026-12-10]
- The SFZ's release protocol is the reference. At note-off the note sample fades with ampeg_release
  (set_hdcc$RELEASE 0.5 x ampeg_release_oncc 2 = 1 s, plus the region's own ampeg_release of 3-4 s for the undamped
  zones from key 89). harm\* play under trigger=release at the STR_RES default (0.5 x amplitude_oncc 200 = 100 %):
  harmL from velocity 45 at -4 dB, harmS below at 0 dB, harmV3 in its own group, each with its group's
  amp_veltrack and rt_decay of note age. rel<n> plays as B11 built it.
- Model: harm\* become measured modal tables on the G poles plus <= 16 local modes, in the same form as RELS. They
  sit in a new blob section HARM, appended after PEDL, with each table's source length stored. They are held to the
  audit's 2 % rule, and the audit fails on a breach. At release, the key's zone table is injected with the SFZ's
  rule (the same KeyRelease path, so a stolen or silent voice still plays it). B11's damper rates (measured on
  harm\*) are re-measured against the full protocol, so that the note's damped remnant and the harm table do not
  count the same energy twice.
- Checks: R3 (redefined, compare_release.py): the engine after note-off (strings, release noise and harm) vs the
  SFZ protocol rendered from the recordings (note layer with its ampeg_release from the release, plus rel<n> and
  harm\* by rule). Scored with the gate's metric code unchanged, on every harm zone's centre key, at V 40 (harmS)
  and V 100 (harmL), held 0.5 s and 2 s, over 1.5 s from the release. Pass: mean <= 3.0 dB, worst <= 4.5 dB.
  Also: R1, R2 and R4 still pass; held notes bit-identical to before (I and II); Piano II bit-identical through
  releases and the pedal; storm k1v <= 1.0 / 2.0 dB; tests 0 failures; perf no worse than +10 %; audit PASS;
  deterministic.
- [builder B18] Results, after merging main at 776806f (B19; the blob is B19's with B18's RELS and HARM spliced on).
  R3 2.87 dB mean over 92 items (23 zone centres x V 40 / 100 x held 0.5 / 2 s), worst 4.36 (key 84 V 40 held 2 s),
  PASS; by window attack 2.71, early 2.73, late 3.16. The same check on main before B18: 8.51, worst 11.16. Steps
  (pre-merge): harm tables and the rel lead-in 3.45 / 5.74; the tables' end 3.22 / 4.72; the joint polish 2.86 / 4.35.
  The worst item's attack window (6.2 dB) is the note model's: key 84's held note at V 40 and 2 s is about 10 dB
  under the recording's in the release's first 100 ms (-77 vs -67 dB), with the note's fade the same 78 dB/s in both.
  R1 2.75 / worst 3.33, R2 2.93 / 3.14, R4 passes (tests): unchanged. Held notes (PetrichorRender --note k 100 4,
  keys 21/45/60/84/100, c 0 and 1) bit-identical to main; Piano II (c 1, resonance 0 and 0.5) bit-identical to main
  through b11r2v's passage of releases, the pedal and a re-strike. k1v 0.67 dB (defaults) / 0.70 dB (max). Tests
  1585 checks, 0 failures. CPU on the 64-voice benchmark, back to back against main: 8.44 vs 8.14 s (+3.7 %),
  then 8.87 vs 8.62 s (+2.9 %). audit_blob PASS (3,028,431 bytes, 2.89 MB; largest HARM share 2.000 %, harmV3 zone
  87); blob.py verify passes against B19's model_final with B18's release/. Demos bit-identical across two runs.

**B21 Note decay against the recordings (treble and soft layers).** Opus. Depends: B20. [director, 2026-12-10]
- Evidence: C7 V100 against C7v13 is -5.9 dB at 2 s and -13.5 dB at 3 s (equal at 0.5 s); C6 (key 84) held at V40 is
  about 10 dB under the recording 2 s in (B18's decomposition, b18/diag/decomp.py: the note's level, not the
  release's); the gate's late window, which is not in its pass line, reads 11.4-16.7 dB on C6, 6.8-7.7 on A7 and
  5.6-7.7 on D#5. Suspects: S's decay fit in the treble, B19's T60 cap (min(2 x the loud layers' T60, 10 x the
  analysed length)) on soft layers, and the room floor in the recordings.
- Also from B20: F#7 and C8 miss their layer-1 level by -2.55 / -3.08 dB (a strike-mode refit fixes C8, -0.08, not
  F#7, -1.69).
- Check: per anchor and layer, the note's 0.5 / 1 / 2 / 3 s levels within 1.5 dB of the recording, scored against the
  recording's noise floor where it is within 6 dB of it; the gate not worse; B18's R3 and B20's checks still pass.
- Result (3 rounds, stopped at the cap, not closed; 2026-12-11): the base reads D1 1822 / 1895 cells; most of the
  C6 / C7 evidence is each take's room floor, which the model must not match. Round 2's model (the hybrid-floor fix,
  a strings floor bound, a strike-mode refit per layer at C6 / F#7 / C8) reached 1851 with the gate (1.70 / 1.91 /
  0.58 / 0.2), V1 (F#7 / C8 layer 1 within 0.33 / 0.76 dB), R1-R3, the null test, Piano II and k1v passing. Round 3
  made the crossfade robust to layers that cancel (Grams per played transposition, split into sustained and strike
  modes; only the strike modes lifted, h <= 2): the strict test passes on the base, round 2's and a failing variant's
  model, and the late check finds no band over. But the new band regression scan finds 65 bands more than 3 dB worse
  than the base at the layer centres, all from rounds 1-2's model changes: F#7 layer 1 2-4 kHz +1.5 / -5.4 -> +8.7 /
  +11.0 dB, D#7 layers 12-16 at 3.2 kHz -4 / -6 -> -13 / -14 dB, F#5 39 Hz late -1 / -6 -> -11 / -13 dB, A7 layers
  13-15 at 5.3-6.7 kHz -3.4 / -3.1 / -1.0 -> -5.3 / -5.4 / -4.9 dB (a near-tie rule for the body's band gains fixes
  A7 but costs D1 and V1). Merged: check_decay.py (D1), scan_band_regression.py, check_crossfade_late.py and
  null_test.py's alignment fix (no change to the sound). Parked on worktree-agent-af8eeeb52de46f104 (5682f37, not
  merged): the model changes and the crossfade's v2 (blob 3.98 MB). Taken to the user: close B21 here, or more rounds
  that bisect the model changes under the scan.

**B21b Decay, keeping only what loses nothing (user, 2026-12-11: "more attempts on decay").** Opus. Depends: B21.
- Goal: B21's gains (D1, F#7 / C8 layer-1 levels) without its losses. Take rounds 1-2's three model changes (the
  hybrid-floor fix, the strings floor bound v2, the per-layer strike-mode refit at C6 / F#7 / C8) and round 3's
  crossfade v2 from 5682f37 one at a time; attribute each of the scan's 65 losses to its change; narrow or fix each
  change at its cause; keep only what passes the scan against the current model.
- Check: scan_band_regression.py against the current model passes (no band more than 3 dB worse unless within 1.5 dB;
  A7's 5.3-6.7 kHz rule); D1 above 1822 / 1895; the gate within +0.05 and no key's late window worse by > 0.3 dB; V1;
  the strict test (crossfade v2 only if it is needed, blob <= 4,000,000 bytes); the late check; null test; offkeys;
  R1-R3; Piano II bit-identical; k1v; CPU within 5 %; audit; determinism. Three rounds.
- [builder B21b, round 1] Attribution. Each change was built alone on the current model
  (b21/recon/m): strings at the anchors it changes, then body, strike, joint and strike there with B6 r2's pole set,
  merged per anchor, xfade v1 recomputed at those anchors. The per-anchor pipeline is deterministic (D#6 from the
  current strings reproduces the model exactly) and not chaotic (the strings x 1.001 at C5 / D#5 / F#5 / A5 / F#6,
  0.009 dB: no band 3 dB worse, D1 unchanged), so a band that moves follows its change.
  - The hybrid-floor fix is two changes. (a1) A decaying layer's bound comes only from flat tracks within 6 dB of the
    lowest level any layer reaches; the old rule took a flat slow tail far above the noise for the noise and cut the
    softer layers' tracks off up to 43.6 dB over their floor (F#6 n1 43.6, A5 n2 37.1, F#5 n1 33.5, D#5 n2 32.1, C5 n2
    31.8 dB). (a2) Such a flat track also got its own floor 20 dB under its minimum. (a2) alone moves D#7, C7, D#6,
    A4, A7 and C6 and is all of the fix's losses there: A4 6 bands, C7 7, D#6 2, D#7 8 (3.2 kHz, layer 14's first 50
    ms -4.1 -> -14.3 dB), A7's 5.3-6.7 kHz rule (A7's strings move 0.03 dB; its body band gain re-picks), and D1's C6
    v4-v7 at 3 s (+6.5 to +7.9 dB). Dropped (a2); kept (a1): strings.py _hybrid_floor, noise_tol_db 6.
  - The strings floor bound v2 changes the strings at 27 of 30 anchors and fires everywhere (excesses up to +40 dB at
    D#5, so no trigger margin narrows it); its share of the losses: A2 2, A5 3 (157 Hz, layers 1-3, early); of D1: C3
    v1 3 s, A5 v1 / v2. Dropped.
  - The strike-mode refit per layer: at F#7 / C8 alone (C6 needed it only under the bound) 28 losses (F#7 5, C8 23),
    V1's layer 1 -2.55 / -3.08 dB -> within 0.33 / 0.76 dB, D1 +1 (C8 v13 0.5 s). 16 of C8's 23 are the scan's own
    level gain: the joint stage refits C8's low body bands, whose late frames set the gain (+1.2 to +1.8 dB). In the
    final strike pass only (body as the joint stage left it): 13 losses, V1 within 0.45 / 0.47 dB, D1 +0. F#7's flags
    are holes filled, in V1's own measure (mid, 0-0.5 s, absolute): layer 1 2.0 / 3.2 kHz -12.3 / -15.4 -> -1.5 / -0.6
    dB, layer 2 2.0 kHz -8.1 -> -2.5 dB, layer 3 -9.5 -> -3.6 dB; the scan reads them +4 to +11.7 dB because its level
    gain at soft treble layers is the median over 2 s, whose late frames are the take's 39-99 Hz rumble (F#7 layer 1:
    +17.7 dB over 2 s, +7.8 dB over 0.5 s), so every band of the base reads 7-14 dB high there and a real hole reads
    near 0. C8's are partly real (absolute: layers 2 and 5-7 at 157-198 Hz up 4-5 dB to +5 to +8 dB, layer 13 at 8 kHz
    -0.3 -> +5.0 dB; the strike cluster at about 6 ms). Dropped this round: no variant can lift F#7's layer 1 (V1)
    without the scan flagging the filled holes.
  - Crossfade v2: not needed (the strict test passes; the anchors it checks are unchanged).
- [builder B21b, round 1] Results with (a1) only, built (C5, D#5, F#5, A5 and F#6 refitted; blob 3,173,565 bytes): D1
  1822 -> 1839 of 1895, engine and Python (+17, none lost: F#6 v1 at 0.5-3 s, v3-v5 at 2-3 s, v6-v7 at 2 s, v9 and
  v11-v13 at 3 s; F#5 v1 at 3 s); gate 1.71 / 1.90 / 0.57 / 0.2 (unchanged), late per key worst +0.00; V1 fails as the
  base does (F#7 / C8 layer 1 -2.55 / -3.08 dB, nothing else); tests 1980 checks, 0 failures (the strict test passes);
  late check 0 over; null test PASS; offkeys PASS; R1 / R2 / R3 2.75 / 2.93 / 2.87; Piano II bit-identical (held notes
  and the passage at resonance 0 / 0.5); k1v 0.67 / 0.74 dB; CPU 7.94 / 7.79 s against the base's 8.61 / 7.96 s, back
  to back; demos bit-identical across two runs; audit PASS; --calibrate 0 moves keys 72 / 75 / 90 by +0.2 / -0.3 /
  -0.2 dB. The scan fails: 9 bands more than 3 dB worse. F#5 layers 5-11 at 39 Hz from 0.5 to 2 s (-0.8 to -5.9 ->
  -11.1 to -11.9 dB; the take's room hiss there is only 1.7-4.1 dB under it, so against the piano's own part the base
  reads -1.0 to +1.3 dB and (a1) -6.4 to -9.0 dB) and F#6 layers 7-8 at 2.0-2.5 kHz in the first 100 ms (-7.8 / -6.9
  -> -11.4 / -10.3 dB; the strike modes there go from 3 to 2). Cause: (a1) refits each changed fundamental at every
  layer (F#5 n1 18 -> 14 components), and a partial's model starts with a step, x(0) = sum Re A, whose spectrum leaks
  into far bands that the body and strike fits then cancel. The strings alone, rendered from each layer's onset, in
  F#5's 39-50 Hz band, first 100 ms: -67.6 / -81.6 / -60.9 dB at layers 5 / 8 / 11 (base), -65.8 / -58.4 / -62.2 dB
  with (a1), the recording -57 / -56 / -51; in F#6's 2.0-2.5 kHz band: -51.6 / -50.6 dB at layers 7 / 8 (base), -49.9
  / -48.7 dB (a1), the recording -50.3 / -48.7. So any refit of a strong partial moves the body and strike fits in
  bands far from it.
- Director, after round 1: the scan stays as it is (scored also under the piano frames' gain, the base's two gains
  differ by more than 1 dB only at 13 soft treble note-layers, and the strike refit still fails 7 bands); the strike
  refit stays dropped; V1 at F#7 / C8 layer 1 stays a carried item (-2.55 / -3.08 dB, as on the base). Round 2: (a1)
  without its losses.
- [builder B21b, round 2] The onset hold (strings.py onset_hold, hold_onsets, hold_pruned). A partial whose floors
  (a1) changes is also fitted under the old rule, and its new amplitudes are solved again, per layer and channel,
  under one complex equality: their sum (the partial's value at the layer's onset and its quadrature) is the old fit's
  after the old pruning, i.e. the current model's. A partial the budget then prunes differently is held the same way
  (D#5's ninth partial, one mode fewer). The poles are (a1)'s. The complex sum, not only x(0) = Re 2 sum a: far from
  the partial the step's spectrum is (sum a) / (j 2 pi f - lambda) for its components alike, and below it about -2
  Im(sum a) / omega. Held: C5 n2, D#5 n2 and n9, F#5 n1, A5 n2, F#6 n1; their onsets equal the current model's to
  1e-13 (unheld, (a1) had moved them by 11-147 %). The strings alone, first 100 ms: F#5 39-50 Hz -67.7 / -81.1 / -60.9
  dB at layers 5 / 8 / 11 (base -67.6 / -81.6 / -60.9), F#6 2.0-2.5 kHz -51.5 / -50.6 dB at layers 7 / 8 (base -51.6 /
  -50.6). The strings stage with the committed code over all 30 anchors: 25 identical to the current model, the 5
  above changed; body, strike, joint and strike rerun there; blob 3,173,565 bytes.
- [builder B21b, round 2] Results against the current model: scan 0 bands more than 3 dB worse (480 note-layers,
  16,386 bands, mean |error| -0.007 dB), A7's 5.3-6.7 kHz rule holds; D1 1822 -> 1839 of 1895, engine and Python (+17,
  none lost: F#6 v1 at 0.5-3 s, v3-v5 at 2-3 s, v6-v7 at 2 s, v9 and v11-v13 at 3 s; F#5 v1 at 3 s); gate 1.71 / 1.90
  / 0.57 / 0.2 (unchanged), late per key worst +0.00 (D#5 6.72 -> 6.71); V1 as the base (F#7 / C8 layer 1 only); tests
  1963 checks, 0 failures (the strict test passes); late check 0 over; null test PASS; offkeys PASS; R1 / R2 / R3 2.75
  / 2.93 / 2.87; Piano II bit-identical (held notes and the passage at resonance 0 / 0.5); k1v 0.67 / 0.93 dB; CPU
  7.87 / 7.45 s against the base's 7.94 / 7.65 s, back to back; demos bit-identical across two runs; audit PASS; a
  clean engine-only build has 0 warnings. --calibrate 0: keys 72 / 78 / 90 move by -0.3 / +0.1 / +0.4 dB, the rest
  unchanged.

**B15 Blind A/B page.** Sonnet. Depends: B1 for the page, B11 and B14 for the final stimuli.
- Goal: acceptance (b). One static page, out/petrichor-abtest.html; it plays recordings and renders side by side; the
  instrument itself never plays a recording.
- Files: Tools/abtest/build_abtest.py, Tools/abtest/page.html/.js, Tools/abtest/sfz_reference.py (offline rendering of
  short passages from the recordings by the SFZ's rules).
- Design: two-alternative forced choice, "which is the recording?", order randomized per trial from a session seed.
  - Stimuli: the 8 gate keys x 2 velocities (3 s) and 3 short passages, FLAC in the page (no lossy codec). Synthesis
    is rendered by the Wasm engine in node (render_note.mjs).
  - Each pair is onset-aligned, equal in length, loudness-matched, and faded out together where the recording comes
    within 10 dB of its noise floor (the recordings' hiss would otherwise identify them; the page says so).
  - Hidden controls: recording vs the baseline engine (should be detected) and recording vs recording (chance).
  - >= 40 scored trials; the page shows the count, a binomial p-value and the controls, and exports JSON. A pass per
    research section 4: controls detected (>= 80 %), real pairs not distinguished (p > 0.05). The user is the judge.
  - CC-BY credit to Alexander Holm on the page. A "lite" build (8 notes, 1 passage, <= 8 MB) for hosts with size limits.
- Check (scripted): loudness difference per pair <= 0.1 dB; onset difference <= 1 ms; a seeded run of 10,000 simulated
  sessions puts the recording first in 50 +- 1 %; a node script decodes every embedded stimulus; file names and
  metadata in the page do not reveal which is which.

**B16 Documentation and the final run.** Sonnet; final second opinion Opus 5.5 high. Depends: all.
- Files: README.md (Piano I section, the formula and parameter tables, thunder section, regeneration command, layout,
  credit), AGENTS.md (introduction, directives 2, 8, 9, the formula table rows "Thunder roll", "Piano I (measured)",
  "Sympathetic resonance", "Piano I <-> II"), frontend/src/params.js texts, task_state.md log.
- Check: a grep script finds no stale term ("attack residual", "250 ms", "mu-law", "two-mode", "roll" in the thunder
  sense, "kMeasuredTrimDb", "piano_hybrid", "PianoHybrid"); the CC-BY credit is present in README and the blob META;
  params.js ids, ranges and defaults equal Parameters.h (script); then all gates rerun from a clean build:
  (a) engine gate, (c) tests, (d) thunder test, B11/B12 checks, B14 numbers, audit_blob.

Order: B1, then B2 beside B3; B4, B5, B6 in sequence with B7 beside them; B8; B9; then B10, B11, B12 in any order;
B13 and B14; B15; B16. The full analysis is expected to take 3-5 hours on 4 cores (the prototype: 25 minutes for
6 keys); iterate on the 8 gate keys with `--keys` (about 40 minutes) and run all 30 once per stage.

## 4. Risks and fallbacks

A stage that misses its check after 3 rounds takes the first fallback that applies; if none closes it, the director
takes the measured numbers to the user. No fallback changes the gate's metric.

| Risk | Sign | Fallback, in order |
|---|---|---|
| Treble partials (B4) | C6/A7 partials > 2.5 dB | free sub-band ESPRIT of the whole signal for keys >= C6 (no partial structure); raise the treble budget; accept one key above 2.5 dB if the mean passes |
| Shared body poles too few (B5) | early/late stuck above 3.5 dB | raise the pole cap to 1536; three pole sets by register (bass, middle, treble bridge); per-key tail modes (<= 96, T60 up to 3 s) in the transient pool, with the CPU re-checked |
| Gate floor (B6/B9) | score stalls while gate_floor.py shows a comparable value | report the floor beside the score; the user decides between accepting floor + margin and more modes. The tool stays as it is |
| Attack sounds "ringy" though it scores (B6) | found by listening on the A/B page | more strike modes with amplitudes at 16 layers; second onset group; shorter minimum T60 |
| Engine does not null against the model (B8/B9) | residual > -40 dB | numeric transform of the sampled force pulse instead of the closed form; double-precision state for the slowest modes |
| CPU (B14) | < 1.3x native or < 2x Wasm | lower the string cap to 256 with masking-based pruning; run the global bank's modes below 1 kHz at a quarter rate; runtime AVX2 dispatch; a 32-voice cap in the web build only |
| Velocity interpolation beats (B12) | level steps or phasing between layers | interpolate each partial's components in phase relative to its strongest component; if needed, per-layer onset re-alignment in the analysis |
| Rank-1 velocity for the body (B5) | > 0.3 dB worse than free amplitudes | store 4 free layers (rule in 2.3) |
| Unsampled keys audibly stepped (B12/B15) | the user hears zone steps in passages | the sampler has the same steps; if the user wants them gone, interpolate band levels between zones (follow-up, off by default) |
| Recorded tuning or key balance unwanted | the user dislikes it in the instrument | the retune table (Data/tune_ret.txt) or a flat trim as a later option; no parameter change now |
| The user tells them apart (B15) | real pairs detected | the exported JSON names the trials; diagnose that component with the gate's per-key rows; two loops, then present the trade-offs |
| Blob or page size | blob > 4 MB, page too large for the host | i8 phase and 0.05 dB magnitudes for weak modes; the lite page |

## 5. Unverified, carried from the research (does not block)

- Literature tolerances (JNDs for decay, beating, stereo) were not reachable from this session; the brief's 2 dB and
  1.5 dB stand as the project's tolerances and the blind page decides.
- Sub-band ESPRIT for dense modal responses is used here on the strength of the prototype, not of a quoted source.
- Whether the Yamaha C5 has duplex scaling is unknown; the pooled fit finds such poles if they are there.

## Critical files

- Source/DSP/PianoVoice.cpp (and .h): strike(), buildForce(), controlTick(), render(); the voice rework and both thunder items
- Source/DSP/PianoHybrid.cpp (and .h): becomes PianoModel, blob version 2
- Source/DSP/PetrichorEngine.cpp: voice mixing, the new PianoBody, pedal edges, makeStrikeSettings()
- Tools/hybrid/analyse_salamander.py and research/prototype/hrfit.py: the starting point of Tools/hybrid/resynth/
- Tools/hybrid/compare_to_recordings.py: the gate (read-only authority; its imports and renderer command line must keep working)
- Tests/EngineTests.cpp, Tools/RenderDemo.cpp, Tools/web/build_web.py: tests, `--note`/`--calibrate`, the Wasm build
