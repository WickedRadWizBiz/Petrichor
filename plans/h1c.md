# H1c: CPU spikes (stage H1 item 5)

Builder plan, round 1. Scope: plans/host-robustness.md item 5 (testHostCpuSpikes) and its risks. AGENTS.md sections 1-2 bind:
no allocation, locks or I/O on the audio path, deterministic, set-up per control tick, block-size invariant.

Status: done (round 1): the baseline, what changed, the numbers after, and what is open.

## Baseline (main cfac860, 44.1 kHz, default parameters, `taskset -c 3`)

Scenes: 64 voices struck one per 1024 samples with the pedal down (keys 24-87, V 70-119), the event at 2 s, timed blocks
from 0.5 s before to 0.5 s after; the event call is inside its block's timing.

| scene | block | median | max (block) | max / median |
|-------|-------|--------|-------------|--------------|
| (a) pedal up, 64 releases | 256 | 4.0-4.2 ms | 34-43 ms (event) | 8.4-10.2 |
| (a) | 32 | 445-523 us | 30-33 ms (event) | 63-67 |
| (b) 16 steals in one block | 256 | 3.8 ms | 8.2-9.2 ms (event) | 2.3-2.4 |
| (b) | 32 | 410-478 us | 4.7-7.2 ms (+6: the fade's end) | 11.5-15 |
| (c) CC123 | 256 | 4.0 ms | 34-36 ms (event) | 8.4-9.0 |
| (c) | 32 | 441-468 us | ~30 ms (event) | 63-68 |

Where the time goes (callgrind, instructions):

- A plain 32-sample block with 64 voices: 5.8 M (voice render 3.7 M, voice ticks 1.3 M, body render 0.6 M).
- (a) / (c), the event block: 172 M. releaseVoice x 64: 165 M = body.release 130 M (192 tables: decoding the atoms,
  pow + sincos per atom, 60 M; staging ~29 k pool modes, 51 M, of which makePole's complex log 39 M; admitStaged into a
  full pool, nth_element per table, 19 M) + body.damp 33 M (advanceShare: exp + fmod + cos + sin per pole and owner,
  13 M; partial_sort, staging 256 modes, admission). 192 tables also overflow the 96 release slots (endTable per table).
- (b), the start tick (+6): 57 M. 16 strikes: PianoVoice::strike 28 M (startReference's crack deposit 20 M, strikeModel
  6.5 M, buildForce 1.2 M), PianoBody::strike 7.3 M, and the contacts' injection 15 M (bodyLogAmplitude 7 M, exp, sincos)
  at the same tick: ~290 us per strike, a whole 64-voice block each.
- The demos: no steals; pedal changes release 3-7 voices in one tick; chords strike up to 6 notes in one tick.


A side finding: the engine's event calls ran outside `process()`'s FTZ / DAZ guard, so the release set-up met
subnormals: (a) at block 32, the event block took 22.9 ms with FTZ off and 7.4 ms with it on. `noteOff`,
`setSustainPedal` and `allNotesOff` now take a `DenormalGuard`; the demos are unchanged by it. `noteOn` does not: its
strike there would change demo 06's bits, and a stolen voice's strike runs in the ticks, inside the guard, anyway.

## The test

`testHostCpuSpikes` (Tests/HostTests.cpp, `RUN` in EngineTests.cpp, name filter `cpu` or `host`). 44.1 kHz, blocks 256
and 32, `steady_clock` around each `process()` call (the event's call inside its block's timing). The scenes: 64 voices
struck one per 1024 samples with the pedal down (keys 24-87, V 70-119), then at 2 s (a) the pedal up, (b) 16 notes
(keys 90-105, V 100) stealing 16 voices, (c) CC123; timed from 0.5 s before to 0.5 s after. Best of 5 per block (the
renders are identical, so the least of the 5 times). Always printed: median, p99, max / median and the block it falls
on, and the set-up peak.

- Default `PetrichorTests`: the gate is deterministic: each scene's busiest control tick, in set-up work units
  (`PetrichorEngine::getSetupPeak()`, below), within `PetrichorEngine::kSetupBudget` (800). Timing is information.
- `PetrichorTests cpu`: the strict wall-clock check, max <= 3 x median per scene and block size. Run it pinned to an
  idle core: `taskset -c 3 ./build-engine/PetrichorTests cpu`.

## What changed

Bit-identical speed-ups (the same values computed once, or in the same order per lane):

- `PianoModel::derive()` decodes the release, harm and pedal tables (atoms, locals) once, not per release.
- `PianoBody` precomputes per sample rate the pool pole of every table mode, extra-decay atom, damper rate, end fade
  and pedal mode (the same `makePole` values; its complex log was 39 M of the 172 M). `startDamper`'s rate and exp are
  cached.
- `PianoVoice::startReference`'s crack deposit (latency-bound, 20 M of a steal tick's 57 M) runs as explicit vectors,
  one mode per lane, each lane's operations in the scalar loop's order, no FMA: 4 lanes x 8 groups (SSE, the baseline)
  and 8 lanes x 4 groups under `__attribute__((target("avx")))`, chosen in `prepare()` by `__builtin_cpu_supports`.
  50 -> 16 us per strike. Non-GCC/Clang builds keep the scalar loop.
- `PianoModel::bodyLogAmplitudes()`: a contact's log amplitudes for all poles in one pass, reading the free-form rows
  straight from the blob with `bodyLogAmplitude`'s arithmetic (rank-1 and out-of-range poles fall back to it):
  2.4 M -> 0.65 M instructions in a steal tick.

Releases (key or pedal up, CC123), `PetrichorEngine::kExactReleasesPerTick` = 2:

- A tick's first two releases take today's exact path.
- Each further release streams its tables (`PianoBody::release(..., streamed)`): every pool mode is admitted on the tick
  before its start, with its start sample and value unchanged; the tables end on the tick after their end, summed
  with the others ending there (`endStreamed`, up to 31 samples late).
- Its strings' dampers land on their sample. Its share of the body bank goes to the late dampers (`dampLater`): moved
  on one of the next ticks, at most `kDamperDelaySeconds` (2 ms, `floor(0.002 fs)` samples, >= 32) later, as the damper
  would have left it since its sample, summed per pole and rate with the tick's other late dampers, one ranking, the
  largest up to 512 poles (`kMaxLateFade`) until all but 1e-4 of the benefit. A queue that is fresh this tick starts
  on the next one, so the event's tick holds only the two exact releases. Only the share's first <= 2 ms ring
  undamped.
- The release slots are 192 (`kMaxReleases`, 64 releases x 3 tables; 96 used to evict half of them in (a) and (c)).
- Pool saturation: a release fills the 1024-slot pool, so which modes keep a slot depends on when they arrive.
  Against an unlimited pool, main's exact path deviates by -22 to -46 dB, the streamed path by -35 to -53 dB.

Steals (16 notes in one block):

- `VoiceSlot` points at its voice; 24 spare voices rotate (`kSpareVoices`). During the 4 ms fade, `strikeEarly()`
  strikes a stand-in (a copy of the voice as the fade will leave it: identity, random generator, strike count, wind
  LFO), prepares its body strike (modes staged, `prepareStrike`) and its contacts (`prepareContact`). On the start
  tick `commitEarly()` swaps them in, in slot order: the same samples as striking there. A cancelled note returns its
  spare (`dropEarly`).
- Schedule: earliest deadline first. Each slot's deadline is `ceil(stealSamplesLeft / 32)` ticks (1 to 32); its work is
  `kWorkVoiceStrike + kWorkStrike + kWorkContact` per contact. The budget per tick is
  `max(kEarlyMinWork, max_d ceil(W(<= d) / d))` (100 units at least): 16 steals spread evenly over the fade's 6
  ticks (peak 525 units).

Work units (about 1 us each on the reference machine, this container; a plain 32-sample tick of 64 voices is about
400 us): `kWorkTable` 20, `kWorkStreamTable` 1, `kWorkDamp` 35, `kWorkLateDamp` 8, `kWorkFlushDamp` 30, `kWorkContact` 80,
`kWorkStrike` 20, `kWorkEnd` 20, `kWorkAdmitFull` 12, `kWorkCommit` 2, `kWorkVoiceStrike` 75. `kSetupBudget` 800 is
twice the plain tick, so that the busiest block stays within 3 x the median.

## After (this commit, 44.1 kHz, `taskset -c 3`, best of 5)

Two runs: the full suite (default) and `PetrichorTests cpu` (strict, 18 checks, 0 failures).

| scene | block | median | max (block +0) | max / median | set-up peak |
|-------|-------|--------|----------------|--------------|-------------|
| (a) pedal up | 256 | 3307-3367 us | 4258-4290 us | 1.27-1.29 | 518 |
| (a) | 32 | 396-408 us | 737-771 us | 1.86-1.89 | 518 |
| (b) 16 steals | 256 | 3115-3149 us | 6801-6850 us | 2.18 | 525 |
| (b) | 32 | 379-380 us | 1024-1037 us | 2.70-2.73 | 525 |
| (c) CC123 | 256 | 3340-3357 us | 4282-4361 us | 1.28-1.31 | 486 |
| (c) | 32 | 427-429 us | 763-805 us | 1.78-1.89 | 486 |

Instructions per 32-sample block (callgrind; a plain block is 5.85 M):

- (a), blocks +0 to +2: 9.3, 9.0, 8.9 M, then about 6 M (main: 172 M in the event block).
- (b), blocks +0 to +5: 11.1, 11.9, 12.5, 12.2, 11.5, 10.3 M, the commit at +6 (main: 57 M at +6).
- (c), blocks +0 to +2: 9.2, 9.0, 8.9 M, then about 6 M (main: 172 M).

Per piece (wall clock): a stand-in copy 15 us, `PianoVoice::strike` 57-63 us (`startReference` 16, was 50),
`prepareStrike` 19 us, a contact about 80 us (libm `sincos` and `exp`).

## Verification

- Clean engine-only build: 0 warnings. `PetrichorTests`: 3045 checks, 0 failures.
- `PetrichorTests host`: block-size null against the 32-sample render, worst -128.5 dB (44.1 kHz), -129.8 (48),
  -147.3 (88.2), -154.1 (96), -154.5 (192), Piano II exact; 216 parameter jumps, 0 clicks; the mid-note prepare chains
  bit-identical.
- Single notes: every key 21-108 at V 30, 80 and 127, character 0 and 1, 3 s: 528 identical to main, 0 differ.
- `--calibrate 0 1` and `--calibrate 1 1`: printouts identical to main (Piano I mean -31.91 dB).
- testPerformance, back to back with main (6 pairs, `taskset -c 3`): 64 sustained voices, 10 s: 6.35-7.21 s CPU
  (median 6.53) against main's 6.56-7.11 (median 6.85).
- The demos all differ from main, only through the streamed path (releases past a tick's second; a build with every
  release exact renders all 7 identical to main):

| demo | max abs diff re peak | first at | cause |
|------|----------------------|----------|-------|
| 01 | -68.4 dB | 2.70 s | pedal change |
| 02 | -72.1 dB | 8.40 s | pedal change |
| 03 | -65.7 dB | 4.40 s | pedal change |
| 04 | -21.0 dB | 4.0 s | pedal change, then the rain overlay decorrelates (below) |
| 05 | -75.4 dB | 16.50 s | pedal change |
| 06 | -62.2 dB | 3.38 s | pedal change |
| 07 | -73.4 dB | 10.80 s | pedal change |

  Against the local signal the differences are about -45 to -65 dB. Demo 04's -21 dB is its rain: the overlay follows
  the piano's RMS and centroid, so the tiny piano difference shifts the rain's grains from about 39 s on (the
  difference there is as loud as the rain). With the rain's follow at 0 in both builds, demo 04 differs by -40 to
  -71 dB against the signal per second, -59.7 dB re peak at most.

## Open

- (b) at block 32 has the least margin, x2.65-2.73 against 3 in every run: 16 strikes must be ready by the fade's end
  (6 ticks); a contact's libm `sincos` / `exp` dominates, and a cheaper one would change bits.
- The AVX path is x86 GCC / Clang only; elsewhere the SSE vectors (GCC / Clang) or the scalar loop (MSVC), the same
  values.
- The README's "66 checks in 17 tests" was already stale on main (the suite prints 3045 checks); left as it is.
- needs_user: accept the demo differences (listen to 04 past 39 s: the same storm, other drops).
