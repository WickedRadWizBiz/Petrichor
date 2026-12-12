# H1d: the click criterion's power away from 1.0 s

Hole (plans/h2b.md, item 3): H1's negative control (hard splice A | B at the jump, every real discontinuity must be
flagged) was only run at 1.0 s. At 1.024 s the wind_speed splice max -> min (step 4.5x the largest within +-8 ms) sat
under the step line (2 x the largest step of A or B over the whole 102 ms window, raised by a gust 20-100 ms later).

Plan
1. `testHostParamJumps` runs every jump (smoothed and spliced, 27 parameters x 2 directions x 2 contexts x blocks 512 / 1)
   at five times: 1.0, 1.024, 1.2105, 1.5, 1.8023 s (on and off block boundaries, spread over a second). The constant
   renders are made once, 1.96 s long (the weather-alone ones 8 s as before); the weather's own level is taken over
   [jump - 0.5 s, jump + 0.16 s) for each time (H1's span at 1.0 s; the plug-in tests do the same).
2. Measure the control's flag count per time with the criterion as it was (before).
3. If a real splice is missed: make the step line local, the largest step of A and B within +-8 ms of each 1 ms frame
   (restricted to the 102 ms window, so the line is never above the old one), instead of one line for the window.
   Re-measure the control and the smoothed jumps' worst margins (frame and step) at every time.
4. Comments, README line, plans/host-robustness.md note.

## Result (engine-only, `PetrichorTests host`, 0 failures; full `PetrichorTests` 0 failures, build 0 warnings)

Change
- `Tests/ClickMetric.h`: the step line is local: for each 1 ms frame of the window, 2 x max(A's and B's largest step
  within +-8 frames, inside the window; the weather's own largest step). `stepFrames()` added. `SpliceResult` gains
  `hidden`, `jumpStep`, `local` (additive: `judgeClicks` / `judgeSplice` signatures unchanged, PluginTests.cpp needs no
  edit and keeps its strict check `!real || flagged`; the plug-in jumps at 1.0 s and 1.024 s must be re-run by the
  director, with the local line).
- `Tests/HostTests.cpp`: 12 jump times (1.0, 1.024, 1.0105, 1.1, 1.2105, 1.3, 1.4, 1.5, 1.6, 1.7, 1.8023, 1.9 s), both
  blocks (512, 1), both contexts, 27 parameters, both directions. The control runs at all of them (constant renders
  made once); the smoothed jumps at 1.0, 1.024, 1.2105, 1.7 s. The weather floor is taken per time over
  [jump - 0.5 s, jump + 0.16 s) (chord context; weather alone keeps 7.5 s). Runtime of `host`: 2m14 -> 3m55.
- A real splice whose step is no larger than 2 x the weather's own largest step (the floor that keeps chance rain
  drops and gusts of another realisation from reading as clicks) cannot be told from weather by a step line: counted as
  `hidden`, not required (7 of 212: rain_rate chord at 1.4 / 1.9 s, wind_speed weather at 1.8023 s). Shrinking the
  floor to the window (120 ms) makes the weather-alone smoothed jumps fail (rain drops: +14 dB), so the floor stays.

Control, real splices flagged / real (before = window-wide step line, after = local), same 12 times:
| t (s) | 1.0 | 1.024 | 1.0105 | 1.1 | 1.2105 | 1.3 | 1.4 | 1.5 | 1.6 | 1.7 | 1.8023 | 1.9 |
| before | 18/18 | 16/16 | 26/26 | 16/18 | 18/19 | 15/15 | 15/21 | 23/23 | 22/22 | 8/8 | 7/9 | 14/17 |
| after | 18/18 | 16/16 | 26/26 | 18/18 | 19/19 | 15/15 | 19/21 | 23/23 | 22/22 | 8/8 | 7/9 | 14/17 |
After, the unflagged rest are the 7 `hidden` ones (2 at 1.4, 2 at 1.8023, 3 at 1.9). Before, 7 were missed
outright that are no longer (wind_speed chord b1 at 1.1 s: step 7.1 x local, hidden by a gust; rain_level at 1.216,
1.408, 1.4 s; ...).

Smoothed jumps (worst frame margin dB / worst step over its line), before -> after:
| 1.0 s | -3.6 / 0.58 -> -3.6 / 0.66 |
| 1.024 s | -4.5 / 0.55 -> -4.5 / 0.65 |
| 1.2105 s | -2.1 / 0.64 -> -2.1 / 0.77 |
| 1.7 s | -4.1 / 0.57 -> -4.1 / 0.65 |
(Frames unchanged; the local line is tighter, never looser, so the margin can only shrink.) 864 smoothed jumps, 0 clicks.

Not tested at the other times, found while exploring (all 12 times smoothed, local line):
- Rain chance: rain_level / rain_rate / rain_follow frames of +1 to +4 dB at 1.0105, 1.1, 1.3, 1.4, 1.8023, 1.9 s
  (a drop in C's realisation above the 0.66 s floor; the old line fails the same ones). Not clicks (h2b item 1).
- ENGINE FINDING (not changed here): wind_timbre, held chord, block 512, jump at 1.504 s (a refresh tick): C steps to
  B's value at the jump sample, 0.0185 (min -> max) / 0.0319 (max -> min) on the right channel against a local largest
  step of 0.0039, i.e. 5-8 x: an unsmoothed change that the window-wide line had hidden. wind_timbre is not in
  `SmoothedParams`; at 1.0-1.2 s A and B differ little at the jump (tilt ~ ln(U_key / U) is small), so it was never
  visible. Needs an engine fix (glide the weights) and then 1.5 s can join the smoothed times.

## Round 2

- Merged main (88264a3) clean; `Tools/check_docs.py` ALL PASS.
- Strictness: at 1.0 s and 1.024 s the control's check is again exactly `!real || flagged`; `hidden` is allowed only
  at the later times (and the final summary check counts hidden ones only from the third time on). Each hidden splice is
  printed; the per-time line keeps real / flagged / hidden.
- Engine: `windTimbre` joins `SmoothedParams` (`smoothedFrom`, `advanceSmoothing`, default 0.4; `controlTick` feeds
  `live.windTimbre`). 1.504 s is a smoothed-jump time (13 control times now).
  wind_timbre at 1.504 s, chord, blocks 512 and 1, both directions: before the fix 4 failures (step 0.0185 / 0.0319 in
  frame +0 ms against a line of 2 x 0.00773); after it 0 failures, worst step 0.64 of its line, frame -2.7 dB.
- Other raw reads checked (windPitch, windAir, rainRate, rainCoupling, rainSurface, rainFollow, gustLength, windSpeed
  go through their own models or only gate drops): in the all-times exploration only wind_timbre stepped. rain_follow
  (weather alone, 1.504 s) has one drop of 0.0173 at +32 ms (line 0.0113): smoothing rainFollow (tried) leaves the same
  drop bit for bit, so it is a draw and not a step; that engine change was dropped, and that single case is not judged
  at 1.504 s (`JumpTime::chance`; the control still runs there).
- Constant settings are bit-identical to main: 120 `--note` renders (keys 21..108 step 3, V 30 / 127, character 0 / 1,
  3 s) cmp equal; the 7 demos equal; `--calibrate 0 1` and `--calibrate 1 1` outputs identical.
- Smoothed jumps: 1076, 0 clicks, worst frame -2.1 dB, worst step 0.77 of its line. Control: 228 real splices, 221
  flagged, 7 hidden (none at 1.0 s or 1.024 s).
