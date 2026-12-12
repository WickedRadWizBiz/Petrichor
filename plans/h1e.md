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
