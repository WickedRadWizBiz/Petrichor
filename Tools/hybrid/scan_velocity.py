#!/usr/bin/env python3
"""
Velocity scan of Piano I (plan item B12; a check for the blend rule, B19): every anchor key x MIDI velocity 1..127,
one bare note each (PetrichorRender --note, weather and resonance off), the level of its first 0.5 s (both channels,
dB), then per key the adjacent-velocity steps and the places where the level falls as velocity rises.

    python3 Tools/hybrid/scan_velocity.py build-engine/PetrichorRender [--jobs 2] [--keys 21,60,96] [--step-db 1.0]
        [--json out.json]

Reports per key: the worst adjacent step (dB, between which velocities), the number of steps above --step-db, the
number of decreases (and the worst one), and the level at V=1, V=14 (the softest layer's centre) and V=127. A line
"outliers" lists velocity runs where the level departs from the median of its neighbours' trend by > 6 dB.
"""

import argparse
import json
import os
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor

import numpy as np
import soundfile as sf

FS = 48000
ANCHORS = list(range(21, 109, 3)) + [108]
ANCHORS = sorted(set(k for k in ANCHORS if k <= 108))


def level(renderer, key, velocity, tmp):
    out = os.path.join(tmp, f"k{key}v{velocity}.wav")
    subprocess.run([renderer, "--note", str(key), str(velocity), "0.6", out, "0", "0"], check=True, stdout=subprocess.DEVNULL)
    x, _ = sf.read(out, dtype="float64", always_2d=True)
    os.remove(out)
    seg = x[int(0.010 * FS): int(0.510 * FS)]
    return float(10 * np.log10((seg ** 2).sum() + 1e-30))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("renderer")
    ap.add_argument("--jobs", type=int, default=2)
    ap.add_argument("--keys", help="comma-separated MIDI keys (default: the 30 anchors)")
    ap.add_argument("--step-db", type=float, default=1.0)
    ap.add_argument("--json")
    args = ap.parse_args()
    keys = [int(k) for k in args.keys.split(",")] if args.keys else ANCHORS
    result = {}
    with tempfile.TemporaryDirectory() as tmp, ThreadPoolExecutor(args.jobs) as pool:
        for key in keys:
            lv = list(pool.map(lambda v: level(args.renderer, key, v, tmp), range(1, 128)))
            L = np.array(lv)
            d = np.diff(L)
            steps = np.abs(d)
            worst = int(np.argmax(steps))
            dec = np.where(d < -1e-3)[0]
            worst_dec = int(dec[np.argmin(d[dec])]) if len(dec) else -1
            # outliers: more than 6 dB from the straight line through the levels 3 velocities either side
            out = [v + 1 for v in range(3, 124) if abs(L[v] - 0.5 * (L[v - 3] + L[v + 3])) > 6.0]
            print(f"key {key:3d}: V1 {L[0]:6.1f}  V14 {L[13]:6.1f}  V127 {L[126]:6.1f} dB | worst step {steps[worst]:5.2f} dB "
                  f"(V {worst + 1}->{worst + 2}) | steps > {args.step_db:g} dB: {int((steps > args.step_db).sum()):3d} | "
                  f"decreases {len(dec):3d}" + (f" (worst {d[worst_dec]:+.2f} dB at V {worst_dec + 1}->{worst_dec + 2})" if worst_dec >= 0 else "")
                  + (f" | outliers at V {out[:12]}" if out else ""), flush=True)
            result[key] = dict(level_db=lv)
    if args.json:
        with open(args.json, "w") as f:
            json.dump(result, f)


if __name__ == "__main__":
    sys.exit(main())
