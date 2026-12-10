# B11 round 1 diagnostics of the damped release against harmL/S (plan 2.6, input for B18).
# Renders go to $B18_TMP (default /tmp/b18-harm); the samples are the Salamander V3 set.
"""R3: the harm recordings' hold time and velocity are unknown; scan them (nuisance parameters) to see the best
the current damper reaches on the gate metric."""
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
R = root + "/build-engine/PetrichorRender"
FS = 48000
keys = [(n, int(k)) for n, k in (a.split(":") for a in sys.argv[2:])]
for note, key in keys:
    rec = C.trimmed(CR.load(S, f"harmL{note}"))
    bl = C.band_levels(0.5 * (rec[:, 0] + rec[:, 1]))[1]
    peak = int(np.argmax(10 * np.log10(np.sum(10 ** (bl / 10), axis=0) + 1e-30)[: int(0.5 * FS / 1024)]))
    rec = rec[peak * 1024:]
    best = None
    for vel in (60, 100, 127):
        row = []
        for hold in (0.15, 0.4, 1.0, 2.0):
            ev = f"{tmp}/scan.txt"
            open(ev, "w").write(f"0.01 {key} {vel} {hold}\n")
            o = f"{tmp}/scan.wav"
            e = dict(os.environ, PETRICHOR_RELEASE="off", PETRICHOR_PEDAL="off")
            subprocess.run([R, "--events", ev, str(0.01 + hold + len(rec) / FS + 0.05), o], check=True, env=e,
                           stdout=subprocess.DEVNULL)
            y = sf.read(o, dtype="float64", always_2d=True)[0][int(round((0.01 + hold) * FS)):]
            sc = CR.score(rec, y, aligned=True)
            row.append(f"hold {hold}: {sc['distance']:.2f} ({' '.join(f'{k[0]}{v:.1f}' for k, v in sc['aligned'].items())})")
            if best is None or sc["distance"] < best[0]:
                best = (sc["distance"], vel, hold)
        print(f"harmL{note} V{vel}: " + " | ".join(row), flush=True)
    print(f"  best {best[0]:.2f} dB at V{best[1]} hold {best[2]} s")
