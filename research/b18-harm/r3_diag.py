# B11 round 1 diagnostics of the damped release against harmL/S (plan 2.6, input for B18).
# Renders go to $B18_TMP (default /tmp/b18-harm); the samples are the Salamander V3 set.
"""R3 diagnosis: broadband and per-octave envelopes from the release, synthesis vs harmL recording."""
import os
import subprocess
import sys
import numpy as np
import soundfile as sf

root = sys.argv[1]
keys = [(n, int(k)) for n, k in (a.split(":") for a in sys.argv[2:])] or [("A3", 57)]
S = "/home/user/sfzinstruments/salamandergrandpiano/Samples/"
tmp = os.environ.get("B18_TMP", "/tmp/b18-harm")
os.makedirs(tmp, exist_ok=True)
R = root + "/build-engine/PetrichorRender"
FS = 48000


def env(x, w=0.1):
    m = x.mean(axis=1) if x.ndim == 2 else x
    n = int(w * FS)
    return np.array([10 * np.log10(np.mean(m[i * n:(i + 1) * n] ** 2) + 1e-20) for i in range(len(m) // n)])


def octave_env(x, lo, hi, w=0.1):
    m = x.mean(axis=1)
    n = int(w * FS)
    out = []
    for i in range(len(m) // n):
        X = np.abs(np.fft.rfft(m[i * n:(i + 1) * n] * np.hanning(n))) ** 2
        f = np.fft.rfftfreq(n, 1 / FS)
        out.append(10 * np.log10(X[(f >= lo) & (f < hi)].sum() + 1e-20))
    return np.array(out)


for note, key in keys:
    rec, _ = sf.read(S + f"harmL{note}.flac", always_2d=True)
    e = env(rec)
    pk = int(np.argmax(e[:5]))
    rec = rec[pk * int(0.1 * FS):]
    ev = f"{tmp}/ev{key}.txt"
    open(ev, "w").write(f"0.01 {key} 100 2.0\n")
    out = {}
    for tag, extra in [("all", {}), ("strings", dict(PETRICHOR_BODY="off", PETRICHOR_STRIKE="off"))]:
        o = f"{tmp}/{tag}{key}.wav"
        envv = dict(os.environ, PETRICHOR_RELEASE="off", PETRICHOR_PEDAL="off", **extra)
        subprocess.run([R, "--events", ev, "5.0", o], check=True, env=envv, stdout=subprocess.DEVNULL)
        y, _ = sf.read(o, always_2d=True)
        out[tag] = y
    off = int(2.01 * FS)
    print(f"== harmL{note} (key {key})")
    y = out["all"]
    pre = env(y[off - int(0.1 * FS):off])[0]
    print(f"  synth level just before release {pre:.1f} dB; recording peak {e[pk]:.1f} dB")
    for tag in ("all", "strings"):
        ye = env(out[tag][off:])
        print(f"  synth {tag:<8} from release, rel. to pre-release:", " ".join(f"{v - pre:+.0f}" for v in ye[:28]))
    re_ = env(rec)
    print(f"  recording from peak, rel. to peak:             ", " ".join(f"{v - re_[0]:+.0f}" for v in re_[:28]))
    for lo, hi in [(20, 200), (200, 800), (800, 3200), (3200, 12800)]:
        a = octave_env(rec, lo, hi)
        b = octave_env(out["all"][off:], lo, hi)
        print(f"  band {lo:>5}-{hi:<5} rec:", " ".join(f"{v - a[0]:+.0f}" for v in a[:20]))
        print(f"  band {lo:>5}-{hi:<5} syn:", " ".join(f"{v - b[0]:+.0f}" for v in b[:20]), f"  (start rec {a[0]:.0f}, syn {b[0]:.0f})")
