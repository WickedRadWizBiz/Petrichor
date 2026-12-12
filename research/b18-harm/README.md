# research/b18-harm

Diagnostics from B11 round 1 and B18 on the damped release against the SFZ's harmL / harmS recordings (plan 2.6).
They need the Salamander samples, numpy, soundfile and a built `PetrichorRender`, and read the samples from a fixed
path (`/home/user/sfzinstruments/...`).

Retired in B16: `r3_resid.py` (would a residual damper stage close the gap?) and `r3_scan.py` (a scan over the harm
recordings' unknown hold time and velocity). Both answered a question that B18 closed by playing the harm recordings
as tables (`Tools/hybrid/resynth/harm.py`, scored by `Tools/hybrid/compare_release.py` R3), and they imported
`compare_release.HARM_R3`, `HOLD_S` and `VELOCITY_R3`, which no longer exist (today's constants are `KEYS_R3`,
`HOLDS_R3` and `VELOCITIES_R3`, with a different shape). They are in git history (before the B16 commit) if the
estimate is ever wanted again. The other scripts here (`harm_env.py`, `harm_spec.py`, `harm_vs_note.py`,
`r3_cells.py`, `r3_diag.py`) are unchanged.
