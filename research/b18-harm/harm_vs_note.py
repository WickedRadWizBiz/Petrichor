# B11 round 1 diagnostics of the damped release against harmL/S (plan 2.6, input for B18).
# Renders go to $B18_TMP (default /tmp/b18-harm); the samples are the Salamander V3 set.
"""Partial balance: harmL recording at its start vs the synthesised note just before its release, and vs the
recorded note itself (Salamander A4v12 etc.) at matching level, to see what the harm recordings are."""
import os

import numpy as np
import soundfile as sf

S = "/home/user/sfzinstruments/salamandergrandpiano/Samples/"
tmp = os.environ.get("B18_TMP", "/tmp/b18-harm") + "/"
FS = 48000


def lines(m, s, f1, N=16384):
    X = 20 * np.log10(np.abs(np.fft.rfft(m[s:s + N] * np.hanning(N))) + 1e-12)
    f = np.fft.rfftfreq(N, 1 / FS)
    out = []
    for n in range(1, 13):
        fn = n * f1 * np.sqrt(1 + 4e-4 * n * n)
        sel = (f > fn * 0.985) & (f < fn * 1.015)
        out.append(X[sel].max())
    return np.array(out)


for note, key in [("A3", 57), ("A4", 69), ("A1", 33)]:
    f1 = 440 * 2 ** ((key - 69) / 12)
    h, _ = sf.read(S + f"harmL{note}.flac")
    hm = h.mean(axis=1)
    y, _ = sf.read(tmp + f"all{key}.wav")
    ym = y.mean(axis=1)
    r, _ = sf.read(S + f"{note}v12.flac")
    rm = r.mean(axis=1)
    on = int(np.argmax(np.abs(rm) > 0.01 * np.abs(rm).max()))
    H = lines(hm, int(0.03 * FS), f1)
    Y = lines(ym, int(1.65 * FS), f1)
    rows = {"harm start": H - H.max(), "synth @1.65s": Y - Y.max()}
    for ts in (0.3, 1.0, 2.0, 4.0):
        Rn = lines(rm, on + int(ts * FS), f1)
        rows[f"rec v12 @{ts}s"] = Rn - Rn.max()
    print(f"== {note}")
    for k, v in rows.items():
        print(f"  {k:<14}" + " ".join(f"{x:+5.0f}" for x in v))
