# B11 round 1 diagnostics of the damped release against harmL/S (plan 2.6, input for B18).
# Renders go to $B18_TMP (default /tmp/b18-harm); the samples are the Salamander V3 set.
"""Envelope of harm recordings: broadband level per 50 ms, and f1-line level, to see the decay shape."""
import sys
import numpy as np
import soundfile as sf

S = "/home/user/sfzinstruments/salamandergrandpiano/Samples/"
for name, key in [("harmLA0", 21), ("harmLA1", 33), ("harmLA3", 57), ("harmLA4", 69), ("harmSA3", 57)]:
    x, fs = sf.read(S + name + ".flac")
    m = x.mean(axis=1)
    w = int(0.05 * fs)
    n = len(m) // w
    lv = [10 * np.log10(np.mean(m[i * w:(i + 1) * w] ** 2) + 1e-20) for i in range(n)]
    pk = int(np.argmax(lv))
    f1 = 440 * 2 ** ((key - 69) / 12)
    # f1 line via STFT 8192
    N = 8192
    hop = 2400
    lines = []
    for s0 in range(0, len(m) - N, hop):
        X = np.abs(np.fft.rfft(m[s0:s0 + N] * np.hanning(N)))
        b = int(round(f1 * N / fs))
        lines.append(20 * np.log10(X[b - 2:b + 3].max() + 1e-12))
    print(f"{name}: {len(m)/fs:.2f} s, peak {lv[pk]:.1f} dB at {pk*0.05:.2f} s")
    print("  broadband every 0.1 s from peak:", " ".join(f"{v - lv[pk]:+.0f}" for v in lv[pk::2][:40]))
    lp = int(np.argmax(lines))
    print("  f1 line every 0.1 s from its peak:", " ".join(f"{v - lines[lp]:+.0f}" for v in lines[lp::2][:40]))
