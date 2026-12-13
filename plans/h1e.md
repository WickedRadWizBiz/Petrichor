# H1e: the second opinion's blockers (block-size invariance), the steal schedule's budget, and its minors

Builder plan. Scope: the second opinion on 7ada9de..0437faa (two blockers, one major, minors 2-6). AGENTS.md binds:
real-time safe, deterministic, block-size invariant ("anything that is not per sample happens once per tick"), the H1c
set-up rules and their only allowed delays, `prepare()` restores the power-on state, Piano II bit-identical.

## Blocker 1: streamed release modes staged inside `controlTick()`

A pending (stolen-voice) note whose key is already up is released at its commit, inside the engine's tick, after
`body.controlTick()` has flushed the streamed staging. From a tick's third release on, its tables' pool modes are staged
with offsets from the tick's start and sat in `later` until the next `process()` call or tick: late by a
split-dependent amount. Fix: `body.flushStaged()` at the end of `PetrichorEngine::controlTick()` (after the voice loop
and `strikeEarly()`), so everything staged in a tick is admitted before the tick renders, on its own sample. Nothing in
the tick stages after that point.

## Blocker 2: pool decisions inside a chunk

Two things inside `PianoBody::renderChunk` read the pool as of the chunk's start, and the chunk's start follows the
host's splits:

1. `admitStaged` on a full pool (a contact that lands after its key's damper: `inject` -> `dampAt`; an exact table's
   end: `endTable` -> `moveEnded`) ranks the slots by `|state|^2` (sounding) or `|injection|^2` (waiting), with the
   states and `kStart` of the chunk's start.
2. `endTable` (an exact table's end) fades the table's pool modes "within this chunk": from the chunk's start, and it
   cancels the modes that had not started by the chunk's start.

Design (final): render the pool up to the sample of a mid-chunk event that acts on it, so every pool decision reads the
pool's true state on the event's own sample, whatever the host's splits.

- `PianoBody::poolAt`: inside a chunk, the samples the pool has rendered (0 between chunks). `renderPool(from, to, n)`
  renders [from, to), injecting the modes that start there; `kStart` moves on only at the chunk's end.
- `eventsTouchPool(at)`: a pending contact at or before `at` whose owner's key is damped (its share goes into the pool),
  or an exact (non-streamed) release table ending at or before `at`. In the class-G loop, after the bank renders up to
  `at`, the pool renders up to `at` too when this is true. At the chunk's end the pool renders the rest.
- `admitStaged` ranks a slot by `|state|^2` if it started before `poolAt`, else by `|injection|^2`; `endTable` cancels
  the modes that have not started by `poolAt` and fades the rest from there.
- Splitting the pool's render does the same operations per sample in the same order: renders without such events are
  bit-identical, and with them the result is the same for every split.

No new delay: nothing moves in time; an exact table's pool modes now fade from its end's own sample (before: from the
chunk's start, up to 31 samples early). An earlier design (rank by a snapshot at the tick's start, fade ending tables at
the tick's start) was tried and dropped: it fixed the table ends but not admissions inside a chunk (two notes released
before their contacts still nulled at -41.8 dB between blocks 7 and 32), since a recycled slot fell silent from the
chunk's start.

## Major 1: the steal schedule

- The schedule's work for a slot not struck yet counts its real contacts: `PianoVoice::bodyContactsFor (key, velocity,
  settings)`: parts (the crossfade at the velocity) x taps (1 + round (4 multipath d), at most 8): the most the strike
  can give (the 20 ms span can only drop taps). Piano II and the morph's end (c = 1): 0.
- Room is checked before the stand-in is struck: `PianoBody::canPrepare (anchor, contacts, modes)` (a free prepared
  slot, `contacts` free contact slots, the arena's room for the upper bound of its strike modes). No room: the slot is
  not struck this tick (no wasted strike); it is tried again next tick. If `prepareStrike` still fails, the work is
  charged and the slot is marked: it is struck at its start tick as usual, never again ahead.
- Cost of a contact (`contactValues`, about 80 us): the hammer-ratio factor per pole (2 log1p, 2 atan), each
  re-contact's low-pass per pole, and the part's log amplitudes are the same for every contact of a strike that shares
  them. If the measurements need it to fit 16 steals at V40 in the budget, these are computed once per strike (the same
  double values, so the same bits) and the contact's work unit is split accordingly. Measured with callgrind first
  (instructions), then wall clock on core 3 once the machine is free.
- `PetrichorTests cpu`: the spike scene (b) at V100 (as now), V80 and V40 (16 steals, default settings): set-up peak
  <= 800 (gated in every run) and wall max <= 3 x median (strict run). Information: V20 / crack 1 / 16 and 32 steals.

## Minors

2. `UiNoteQueue::read`: the reader keeps a per-key bit (audio thread only) for a note-on it dropped as stale (or that
   `discardPending` discarded); the key's next note-off is then not delivered (and clears the bit); a fresh note-on
   clears it. The writer's `held` stays the keyboard's state (the key is still down on screen, its note-off still
   fits the reserve). Plug-in test: a host note on key 60 held, a stale UI note-on 60 dropped, the UI's note-off: the
   host note still sounds.
3. `Tests/fixtures/state_v1.bin`, written by the current processor with parameter i at normalised
   fmod (0.531 + 0.217 i, 1), and a test that loads it (stateVersion 1, all 27 ids within 1e-6).
4. `PianoBody::prepare`: the strike staging holds at least `kMaxLateFade` (and `kMaxFade`) modes by construction, with
   an assert.
5. `sameSettings` no longer compares the stereo width: a stand-in struck at another width is retuned to the live width
   by `setStereoWidth` on the start tick, before anything renders (pan gains and coefficients recomputed from the same
   inputs). Test: a steal while the width glides commits the stand-in, bit-identical to the direct strike.
1, 6. No behaviour change: AGENTS.md's set-up line says that steals and releases are spread (a chord on free voices is
   not), and README Known limits notes that a note-on during the CC120 fade ends it at once.

## Tests

`testHostBlockSizes` gets three new scenes (44.1 and 192 kHz, blocks 1, 7, 512 and the existing patterns, against 32,
-90 dB): (a) keys 21 and 22 at V90 on and off after 0 and 13 samples (released before their contacts land); (b) 64 held
voices, then 3 and 8 notes stealing and released at once at an odd sample; (c) a release table's exact end with the
pool full. Each shown failing on the current code first.

## Checks

- Engine build: 0 warnings; `PetrichorTests` 0 failures; `PetrichorTests host` 0 failures; `PetrichorTests cpu` on core 3.
- `PetrichorRender --note` keys 21-108 step 3, V 30/80/127, character 0 and 1, 3 s: cmp against main.
- `--calibrate 0 1` and `--calibrate 1 1` identical; the demos' differences against main per file (dB re peak).
- `Tools/host/check_h2.sh` items 0-6; `python3 Tools/check_docs.py` ALL PASS.

## Results

- Blockers 1 and 2: `PetrichorTests blocksizes` on main with the new scenes: 28 failures (scene (a) gap 0 and 13:
  -55.1 dB at 44.1 kHz, -71.7 at 192; (b) 3 steals -69.4 / -72.0, 8 steals -57.7 / -56.6; (c) -130.1 / -74.0). Now 134
  checks, 0 failures, every scene bit-identical (the original scene too: was -128.5 to -154.5 dB). The reviewer's probes
  (probe6, probe10): -30.6 to -44 dB before, identical now.
- Major 1: strikeEarly() budgets parts x taps (`PianoVoice::bodyStrikeShape()`, cached per pending note; its crossfade
  count is `PianoModel::crossfadeCount()`: the full crossfade cost about one contact per call and was called every
  tick), checks `PianoBody::canPrepare()` before striking, and a failed prepare is charged and never retried. Contacts
  share bodyLogAmplitudes() per (anchor, part velocity) (`kAmpCache` 4). `standins` checks the estimate against 5676
  strikes (anchor, parts equal; taps at least).
- Set-up peaks (block 32): 16 V100 525 (525 before), V80 765 (925), V40 765 (925), V20 crack 1 1565 (1495, 8 failed
  stand-ins: now 0), 32 V20 crack 1 3130 (2950, 72 failed), 32 V100 1132 (1132). No failed prepares.
- Wall (core 3, best of 5, max / median, block 32 / 256): V100 x2.67 / 2.12 (x2.73 / 2.18 on main); V80 x3.38 / 2.96
  (x4.21 / 3.02); V40 x3.62 / 3.25 (x4.44 / 3.25); info: 16 V20 x7.8 / 4.3 (x8.0 / 5.0), 32 V20 x19.4 / 6.7
  (x19.3 / 8.8), 32 V100 x6.1 / 3.0 (x6.4 / 3.3). V80 and V40 stay above x3: measured, a two-part or two-tap stand-in costs about
  330 us (copy 32, strike 100-127, staging 31-39, contacts 80-102 each) against 255 units; sixteen are ~5.3 ms inside
  the 4 ms fade (6 ticks), so even an even spread leaves ~880 us a tick over a ~390 us median. Open: a faster contact
  (bit-identity to main forbids changing its math here), units per parts and taps, or a cheaper copy.
- Bit-identity: `--note` keys 21-108 step 3, V 30/80/127, character 0 and 1: 180 of 180 identical to main;
  `--calibrate 0 1` and `--calibrate 1 1` identical.
- Demos against main (max difference re peak): 01 -138.5 dB, 02 -133.2, 03 -133.6, 04 -132.5, 05 -138.4, 06 -124.1,
  07 identical; 1-2 LSB of 24-bit from the first exact release-table end on (4.8-10.5 s): its pool modes now fade from
  the end's own sample instead of the chunk's start.
- Minors: stale/discarded UI note-ons drop their note-off (PluginTests midi: a host note on the same key keeps
  sounding, bit-same); `state_v1.bin` fixture and test; staged >= kMaxLateFade asserted; `sameSettings` without the
  width (`standins`: committed while the width glides, bit-identical).
- check_h2 items 0-6 PASS (0 warnings; pluginval strictness 10).

## Round 2: the real cost of a steal

One V80 stand-in, measured (core 3, best of 5, keys 90-105 over 64 held voices; callgrind for the split):

| step | before (round 1) | after |
|---|---|---|
| `standInFor` copy (`*this = from`: 221 KB, 148 KB of it the strike's own buffers) | 32 us | 11 us |
| `PianoVoice::strike` (strikeModel 56 %, startReference 30 %, buildForce 13 % of its instructions) | 101 us | 99 us |
| `prepareStrike` / `stageStrike` | 39 us | 37 us |
| a contact (`contactValues`, 1024 poles: bodyLogAmplitudes, 2 exp + 2 sincos each) x 2 | 80 us each | 86-94 us computed, 2 us from the cache |
| a re-contact's one-pole (V40 tap 1: + polar, log, atan2 per pole) | ~124 us | 123 us (z^-1 kept per pole) |
| `commitEarly` (admitStaged into a full pool) | ~150 k instructions | same |
| the start tick's share steps (`advanceShare`: exp + sincos per pole per landing contact; V40 start tick extra) | 2.6 M instructions, 844 us | a table: 482 us |

Changes (all bit-identical: each cached or tabled value is what the code computed, from the same inputs):
- `PianoVoice::StrikeBuffer`: the strike's buffers (model scratch, force, difference force, crack force, pulse
  scratch, measured pulse) are not copied by `standInFor`; every strike writes them before it reads them (lengths
  reset by `endFade`/`buildForce`). The spare count and the stand-in bookkeeping are unchanged.
- `PianoBody::kContactCache` (16): a contact's values by everything `computeContactValues()` reads (anchor, onset,
  part velocity and weights, distance, gain, the tap's gain and one-pole, the pulses' ratio when it is used); the
  keys of an anchor at one velocity share them (V80: 20 of 32 contacts here).
- `gZinvRe/Im`: each bank pole's e^(-lambda/fs) for `tapFactor()`'s one-pole.
- `shareStepC/S`: `advanceShare()`'s step for 1-64 samples (a contact landing after its strike), as it computes it.
- Tried and dropped: charging contacts their real units (hits 4, one-pole 120) and capping each tick at its budget
  (the schedule then front-loads: worse), and leaving a share of contacts to the start tick (no gain).

Wall max / median at 16 steals (core 3, `PetrichorTests cpu`, three runs), set-up peaks unchanged (525 / 765 / 765):

| scene | block 32 | block 256 |
|---|---|---|
| V100 | x2.26-2.41 (round 1 x2.67) | x1.83-1.86 (x2.12) |
| V80 | x2.96-3.00 (x3.38) | x2.35-2.38 (x2.96) |
| V40 | x3.09-3.10 (x3.62) | x2.60-2.62 (x3.25) |

Floor: per fade tick the set-up is now ~700-760 us over a ~380-400 us median (16 stand-ins of 110-140 us strike +
30-40 us staging + 85-125 us per computed contact, spread evenly over the 4 ms fade's six ticks; the start tick
carries ~450 us of the notes' own first samples). V40 cannot reach x3 with margin without changing the sound or the
fade: what would be needed is a longer steal fade (8 ticks would give ~560 us a tick), or a cheaper strike or contact
(their math is fixed by bit-identity to main here).

## Round 3: a cheaper strike and staging

Line-level profile (callgrind `--dump-instr`, the 16-steal event window, per stand-in) before this round: V80 strike
1.06 M instructions, of which `PianoModel::crossfade` 258 k (`crossfadeArcWeight`: 27 bands x 65 `log10`), the strings'
`amplitudeAt` 151 k (`pow` + `sincos` per mode, layer and channel), `startReference` 206 k (the crack's deposit),
`buildForce` 74 k; `stageStrike` 403 k, half of it `strikeAmplitudeAt` (`pow` + `sincos` per stored layer, then `log`,
`arg`, `exp`, `sincos` for the blend). V40 is not a crossfade; its cost is the contacts (2 per stand-in, the re-contact's
one-pole per pole: complex division, `hypot`, `log`, `atan2`, besides 2 `exp` + 2 `sincos` + `fmod`).

Changes (all bit-identical: each table holds what the code computed, from the same inputs):
- `PianoModel` (built once per process in `derive()`, at the first `prepare()`; 3.3 MB with the embedded model):
  `amplitude()` per mode x layer x channel (6456 modes: 1.65 MB), `strikeAmplitudeAt()` at each layer centre per strike
  mode x layer x channel (2624 modes: 0.67 MB; a part of a crossfade, and every one-part velocity that is a centre,
  plays at a centre: `StrikeBlend::centre`), and `crossfade()` per anchor x integer velocity 0-127 (30 x 128: 0.95 MB;
  any other velocity is computed as before). Build time ~0.2 s once.
- `PianoBody::tapPulse()`: the hammer pulses' F_cur / F_meas term, the same for every tap of a strike, computed once per
  mode in `stageStrike()` and once per bank pole per pulse shape in `computeContactValues()` (`pulseRe/Im`, 16 KB);
  `stageStrike()` computes a mode's z^-1 once for all its taps.

One stand-in at 44.1 kHz (core 3, FTZ / DAZ on as in `process()`, best of 5, two runs each; round 2 -> round 3;
round 2's own table was measured without FTZ, which inflated V40's strike by subnormals):

| | V100 | V80 | V40 |
|---|---|---|---|
| strike | 69-74 -> 69-73 us (no crossfade) | 100 -> 76-80 us | 79-82 -> 73-82 us (no crossfade) |
| prepareStrike | 19 -> 12-13 us | 37 -> 23-24 us | 30-31 -> 24-25 us |
| contact (computed) | 36-38 us x 1 | 32-36 us x 2 | 70-76 us x 2 (unchanged) |

Wall max / median at 16 steals, block 32, five consecutive `taskset -c 3 PetrichorTests cpu` runs:

| run | V100 | V80 | V40 | failures |
|---|---|---|---|---|
| 1 | x2.24 | x2.65 | x2.96 | 0 |
| 2 | x2.25 | x2.63 | x3.10 | 1 |
| 3 | x2.29 | x2.65 | x3.00 | 0 |
| 4 | x2.29 | x2.69 | x3.06 | 1 |
| 5 | x2.30 | x2.67 | x2.99 | 0 |

(The tables alone, before the pulse hoist, five runs: V100 x2.20-2.31, V80 x2.47-2.71, V40 x2.96-3.03.)

V100 and V80 now pass with margin; V40 stays at the floor (x2.96-3.10, 2 of 5 runs over). A V40 stand-in is ~270 us of
set-up (strike 80, staging 25, two contacts 150, copy 10) against its 255 units: 16 of them fill the fade's six ticks
at ~700-800 us over a ~370-400 us median. What is left in a contact is per pole, per contact and fixed by bit-identity
(each value is exp and sincos of a sum that differs per tap and channel; the re-contact's one-pole depends on the
key's hammer corner, so it does not repeat between keys). Not changed, as asked: the gate, the 4 ms fade, the scenes.
