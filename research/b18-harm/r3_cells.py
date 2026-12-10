# B11 round 1 diagnostics of the damped release against harmL/S (plan 2.6, input for B18).
# Renders go to $B18_TMP (default /tmp/b18-harm); the samples are the Salamander V3 set.
"""R3 diagnosis: where the gate's error comes from (per band, per window), and how the floor choice matters."""
import os
import sys
import numpy as np
import soundfile as sf

root = sys.argv[1]
sys.path.insert(0, root + "/Tools/hybrid")
import compare_to_recordings as C  # noqa: E402

S = "/home/user/sfzinstruments/salamandergrandpiano/Samples/"
tmp = os.environ.get("B18_TMP", "/tmp/b18-harm")
FS = 48000
keys = [(n, int(k)) for n, k in (a.split(":") for a in sys.argv[2:])]

for note, key in keys:
    rec = C.trimmed(sf.read(S + f"harmL{note}.flac", always_2d=True)[0])
    bl = C.band_levels(0.5 * (rec[:, 0] + rec[:, 1]))[1]
    peak = int(np.argmax(10 * np.log10(np.sum(10 ** (bl / 10), axis=0) + 1e-30)[: int(0.5 * FS / 1024)]))
    rec = rec[peak * 1024:]
    y = sf.read(f"{tmp}/all{key}.wav", always_2d=True)[0][int(2.01 * FS):][:len(rec)]
    g = C.level_gain(rec, y)
    t, A = C.band_levels(rec[:, 0])
    _, B = C.band_levels(y[:, 0])
    n = min(A.shape[1], B.shape[1])
    A, B, t = A[:, :n], B[:, :n] + g, t[:n]
    tot = 10 * np.log10(np.sum(10 ** (A / 10), axis=0))
    fade = int(np.argmax(tot < tot.max() - 45)) if (tot < tot.max() - 45).any() else n
    for label, fl in [("gate floor (5th pct, whole)", np.percentile(A, 5, axis=1)),
                      ("floor before the fade-out", np.percentile(A[:, :max(fade - 8, 10)], 5, axis=1))]:
        mask = (A > A.max(axis=0, keepdims=True) - 50) & (A > fl[:, None] + 10)
        d = np.abs(A - B)
        s = []
        for name, (t0, t1) in {"attack": (0, 0.25), "early": (0.25, 1.0), "late": (1.0, 1e9)}.items():
            sel = (t >= t0) & (t < t1)
            m = mask[:, sel]
            s.append(f"{name} {d[:, sel][m].mean() if m.any() else float('nan'):5.2f} ({m.sum()} cells)")
        print(f"harmL{note} key {key} gain {g:+.1f}: {label}: " + ", ".join(s))
    # per band signed error over the early+late windows (with the gate floor)
    fl = np.percentile(A, 5, axis=1)
    mask = (A > A.max(axis=0, keepdims=True) - 50) & (A > fl[:, None] + 10)
    edges = 31.25 * 2 ** (np.arange(0, 30) / 3)
    rows = []
    for b in range(A.shape[0]):
        for name, (t0, t1) in {"att": (0, 0.25), "ear": (0.25, 1.0), "lat": (1.0, 1e9)}.items():
            sel = (t >= t0) & (t < t1) & mask[b]
            if sel.any():
                rows.append((b, name, float((B[b, sel] - A[b, sel]).mean()), int(sel.sum())))
    print("  band signed error syn-rec (dB) [att / ear / lat]:")
    for b in range(A.shape[0]):
        r = {nm: (e, c) for bb, nm, e, c in rows if bb == b}
        print(f"   {edges[b]:7.0f} Hz: " + "  ".join(f"{nm} {r[nm][0]:+6.1f}({r[nm][1]:3d})" if nm in r else f"{nm}    -      "
                                            for nm in ("att", "ear", "lat")))
