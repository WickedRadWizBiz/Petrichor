# B11 round 1 diagnostics of the damped release against harmL/S (plan 2.6, input for B18).
# Renders go to $B18_TMP (default /tmp/b18-harm); the samples are the Salamander V3 set.
"""What the harm recordings' plateau holds: partial lines of the note (residual string) or broadband (noise)."""
import numpy as np
import soundfile as sf

S = "/home/user/sfzinstruments/salamandergrandpiano/Samples/"
FS = 48000
for name, key in [("harmLA0", 21), ("harmLA3", 57), ("harmLA4", 69)]:
    x, _ = sf.read(S + name + ".flac")
    m = x.mean(axis=1)
    f1 = 440 * 2 ** ((key - 69) / 12)
    N = 32768
    w = np.hanning(N)
    for t0 in (0.05, 1.0, 1.7):
        s = int(t0 * FS)
        X = 20 * np.log10(np.abs(np.fft.rfft(m[s:s + N] * w)) + 1e-12)
        f = np.fft.rfftfreq(N, 1 / FS)
        # line levels at partials 1..16 vs the median level between partials (the floor near them)
        rows = []
        for n in range(1, 17):
            fn = n * f1 * np.sqrt(1 + 3e-4 * n * n)
            if fn > 12000:
                break
            sel = (f > fn * 0.985) & (f < fn * 1.015)
            line = X[sel].max()
            bg = np.median(X[(f > fn * 1.03) & (f < fn * 1.15)])
            rows.append(f"{n}:{line:.0f}/{line - bg:+.0f}")
        print(f"{name} @ {t0:.2f}s  line dB / over background: " + " ".join(rows))
