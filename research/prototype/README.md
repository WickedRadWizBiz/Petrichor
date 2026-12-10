# Prototype: high-resolution partial fit (2026-12-10)

`hrfit.py` demodulates each partial of a Salamander note to a slow complex track (frequency-domain band extraction),
estimates up to 4 damped components per partial with ESPRIT on the loud layers' tracks stacked together (poles shared
across layers and channels; a component is kept only if it cuts the track error by 30 %), fits per-layer per-channel
complex amplitudes by least squares, resynthesizes and compares with the recording. Run:
`python3 -I hrfit.py Tools/hybrid <Salamander>/Samples` (about 25 minutes on 4 cores).

Results (`hrfit-results-2026-12-10.txt`), the evidence the plan builds on:
- Low and middle keys (A0, C2, C4, A4): partial tracks fit to about -17 dB median error (C2 -12 dB); most partials need
  3-4 components. With the partials alone, the residual over 50-300 ms is -13 to -24 dB re the recording.
- First 50 ms: residual only -2 to -5 dB: the attack (hammer, action, knock) is not partials and needs its own model.
- After 2 s and between partials: residual -3 to 0 dB at C2/C4: the late tail is under-weighted by a linear least-squares
  fit dominated by the loud start, and the body/room ringing (audit section 2.1) is not partials.
- Treble (C6, C8): the fit fails (track error -1 to -7 dB; third-octave distance > 40 dB): frequency estimation and the
  demodulation bandwidth need rework there, and the room/body/noise floor dominate the decay.
