#!/usr/bin/env python3
"""
The crossfade's late check (plan item B21): between two layer centres the engine plays both layers crossfaded per
third-octave band (PianoModel::crossfade); its weights are fitted on the first 0.5 s, so this checks that the blend does
not swell later, where the weights were not fitted.

    python3 Tools/hybrid/check_crossfade_late.py --renderer build-engine/PetrichorRender
        [--baseline OTHER/PetrichorRender] [--jobs 3] [--json out.json]

Renders (PetrichorRender --note <key> <vel> 3.1 <wav> 0 0 0.7 1 0: weather and resonance off, the recorded width,
the strict velocity test's setting) every anchor at every layer centre and at every pair's middle velocity
(floor((c_j + c_j+1) / 2)), and the strict velocity test's keys (21, 33, 60, 96, 104, 105) at every velocity between
two centres. Measures the third-octave band levels (both channels, Hann, 31.25 Hz - 16 kHz) over 0.5 - 1 s, 1 - 2 s
and 2 - 3 s after the render's start. A band of a velocity between two centres is over when it is more than
LIMIT_DB above the louder of the two centres' levels in that window; only bands within WINDOW_DB of the window's
loudest band (of the louder centre) count. FAILS on any band over. With --baseline the same numbers are reported for
the other renderer (information).
Exit status 0 when nothing is over.
"""

import argparse
import json
import math
import os
import subprocess
import sys
import tempfile
from concurrent.futures import ProcessPoolExecutor

for _v in ("OMP_NUM_THREADS", "OPENBLAS_NUM_THREADS", "MKL_NUM_THREADS", "NUMEXPR_NUM_THREADS"):
    os.environ.setdefault(_v, "1")

import numpy as np  # noqa: E402
import soundfile as sf  # noqa: E402

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from resynth import model as mdl  # noqa: E402

FS = 48000
SECONDS = 3.1
WINDOWS = [(0.5, 1.0), (1.0, 2.0), (2.0, 3.0)]
LIMIT_DB = 1.0
WINDOW_DB = 50.0
STRICT_KEYS = [21, 33, 60, 96, 104, 105]
ANCHORS = [21 + 3 * i for i in range(30)]
CENTRES = [int(c) for c in mdl.CENTRES]


def band_edges():
    e = []
    b = 0
    while True:
        lo, hi = 31.25 * 2 ** (b / 3), 31.25 * 2 ** ((b + 1) / 3)
        if hi > 16500.0:
            return e
        e.append((lo, hi))
        b += 1


EDGES = band_edges()


def bands(x):
    """(len(WINDOWS), bands) dB: each window's third-octave levels (Hann, both channels summed)."""
    out = []
    for t0, t1 in WINDOWS:
        a, b = int(round(t0 * FS)), int(round(t1 * FS))
        seg = x[a:b]
        n = len(seg)
        w = 0.5 - 0.5 * np.cos(2 * np.pi * (np.arange(n) + 0.5) / n)
        nf = 1 << int(math.ceil(math.log2(n)))
        P = sum(np.abs(np.fft.rfft(seg[:, ch] * w, nf)) ** 2 for ch in range(2))
        f = np.fft.rfftfreq(nf, 1 / FS)
        out.append([10 * math.log10(P[(f >= lo) & (f < hi)].sum() + 1e-30) for lo, hi in EDGES])
    return np.array(out)


def render_one(job):
    renderer, key, vel, tmp = job
    path = os.path.join(tmp, f"{os.getpid()}_{key}_{vel}.wav")
    subprocess.run([renderer, "--note", str(key), str(vel), str(SECONDS), path, "0", "0", "0.7", "1", "0"],
                   check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    x, _ = sf.read(path, dtype="float64", always_2d=True)
    os.remove(path)
    return (key, vel), bands(x)


def cases():
    """[(key, velocity, lower centre, upper centre, kind)]."""
    out = []
    for k in ANCHORS:
        for j in range(len(CENTRES) - 1):
            out.append((k, (CENTRES[j] + CENTRES[j + 1]) // 2, CENTRES[j], CENTRES[j + 1], "middle"))
    for k in STRICT_KEYS:
        for j in range(len(CENTRES) - 1):
            for v in range(CENTRES[j] + 1, CENTRES[j + 1]):
                out.append((k, v, CENTRES[j], CENTRES[j + 1], "strict"))
    return out


def run(renderer, jobs):
    cs = cases()
    need = sorted({(k, v) for k, v, _, _, _ in cs} | {(k, c) for k, _, lo, hi, _ in cs for c in (lo, hi)})
    with tempfile.TemporaryDirectory() as tmp, ProcessPoolExecutor(jobs) as ex:
        levels = dict(ex.map(render_one, [(renderer, k, v, tmp) for k, v in need], chunksize=4))
    rows, checked, over = [], 0, []
    for k, v, lo, hi, kind in cs:
        ref = np.maximum(levels[(k, lo)], levels[(k, hi)])
        x = levels[(k, v)]
        for wi in range(len(WINDOWS)):
            sel = ref[wi] > ref[wi].max() - WINDOW_DB
            ex_db = x[wi] - ref[wi] - LIMIT_DB
            checked += int(sel.sum())
            for b in np.nonzero(sel & (ex_db > 0))[0]:
                over.append(dict(key=k, velocity=v, kind=kind, window=list(WINDOWS[wi]), band_hz=EDGES[b][0],
                                 excess_db=float(x[wi][b] - ref[wi][b])))
        rows.append(dict(key=k, velocity=v, kind=kind, worst_db=float(np.max([np.max((x[wi] - ref[wi])[ref[wi] > ref[wi].max() - WINDOW_DB])
                                                                               for wi in range(len(WINDOWS))]))))
    worst = max(rows, key=lambda r: r["worst_db"])
    return dict(renderer=renderer, cases=len(cs), bands_checked=checked, bands_over=len(over), over=over,
                worst=worst, rows=rows)


def report(name, r):
    w = r["worst"]
    print(f"{name}: {r['cases']} cases, {r['bands_checked']} bands checked (within {WINDOW_DB:.0f} dB of the loudest), "
          f"{r['bands_over']} more than {LIMIT_DB:.1f} dB over the louder centre; worst {w['worst_db']:+.2f} dB "
          f"(key {w['key']} V {w['velocity']}, {w['kind']})")
    for o in sorted(r["over"], key=lambda o: -o["excess_db"])[:12]:
        print(f"   over: key {o['key']} V {o['velocity']} ({o['kind']}) {o['window'][0]:.1f}-{o['window'][1]:.1f} s "
              f"{o['band_hz']:7.0f} Hz +{o['excess_db']:.2f} dB")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--renderer", required=True)
    ap.add_argument("--baseline")
    ap.add_argument("--jobs", type=int, default=3)
    ap.add_argument("--json")
    args = ap.parse_args()
    out = dict(candidate=run(args.renderer, args.jobs))
    if args.baseline:
        out["baseline"] = run(args.baseline, args.jobs)
        report("baseline ", out["baseline"])
    report("candidate", out["candidate"])
    ok = out["candidate"]["bands_over"] == 0
    print("PASS" if ok else "FAIL")
    if args.json:
        with open(args.json, "w") as f:
            json.dump(out, f, indent=1)
    sys.exit(0 if ok else 1)


if __name__ == "__main__":
    main()
