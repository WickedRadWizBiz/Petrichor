# B11 round 1 diagnostics of the damped release against harmL/S (plan 2.6, input for B18).
# Renders go to $B18_TMP (default /tmp/b18-harm); the samples are the Salamander V3 set.
"""R3 estimate: would a residual damper stage (each string mode falls at the damper's rate down to -D dB, then
keeps its own undamped decay) close the gap?  y = all_damped + 10^(-D/20) u(t) s(t), u the undamped strings
(held on), s a smooth step at the switch time.  Scored exactly as compare_release.check_r3."""
import os
import subprocess
import sys
import numpy as np
import soundfile as sf

root = sys.argv[1]
sys.path.insert(0, root + "/Tools/hybrid")
import compare_release as CR  # noqa: E402
import compare_to_recordings as C  # noqa: E402

S = "/home/user/sfzinstruments/salamandergrandpiano/Samples"
tmp = os.environ.get("B18_TMP", "/tmp/b18-harm")
os.makedirs(tmp, exist_ok=True)
R = root + "/build-engine/PetrichorRender"
FS = 48000
HOLD = CR.HOLD_S


def rend(key, hold, tag, extra):
    ev = f"{tmp}/ev_{tag}{key}.txt"
    open(ev, "w").write(f"0.01 {key} {CR.VELOCITY_R3} {hold}\n")
    o = f"{tmp}/{tag}{key}.wav"
    e = dict(os.environ, PETRICHOR_RELEASE="off", PETRICHOR_PEDAL="off", **extra)
    subprocess.run([R, "--events", ev, str(0.01 + HOLD + 3.2), o], check=True, env=e, stdout=subprocess.DEVNULL)
    return sf.read(o, dtype="float64", always_2d=True)[0]


strings_only = dict(PETRICHOR_BODY="off", PETRICHOR_STRIKE="off")
res = {}
for note, key in CR.HARM_R3:
    rec = C.trimmed(CR.load(S, f"harmL{note}"))
    bl = C.band_levels(0.5 * (rec[:, 0] + rec[:, 1]))[1]
    peak = int(np.argmax(10 * np.log10(np.sum(10 ** (bl / 10), axis=0) + 1e-30)[: int(0.5 * FS / 1024)]))
    rec = rec[peak * 1024:]
    off = int(round((0.01 + HOLD) * FS))
    a = rend(key, HOLD, "all", {})[off:]
    u = rend(key, 10.0, "und", strings_only)[off:]
    n = min(len(a), len(u), len(rec))
    a, u = a[:n], u[:n]
    t = np.arange(n) / FS
    for D in (None, 15, 20, 25, 30, 35):
        if D is None:
            y = a
        else:
            rate = 8.0  # ~ the fitted damper rates (1/s): the switch where e^{-rate t} reaches -D dB
            tsw = D / (8.686 * rate)
            s = 1.0 / (1.0 + np.exp(-(t - tsw) / 0.03))
            y = a + 10 ** (-D / 20) * u * s[:, None]
        sc = CR.score(rec, y, aligned=True)
        res.setdefault(D, []).append(sc["distance"])
    print(f"harmL{note} key {key}: " + "  ".join(f"D={D}: {res[D][-1]:.2f}" for D in res), flush=True)
for D in res:
    print(f"D={D}: mean {np.mean(res[D]):.2f} dB")
