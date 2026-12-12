#!/usr/bin/env python3
"""
Piano I's loudness calibration (plan item B13): at V = 80, each of the 30 anchor keys' engine level against the
recordings' level interpolated at V = 80, both in recording units, measured as check_velocity.py measures
(build_model.layer_level_db: the first 0.5 s from the note's onset, mid signal, two one-pole 100 Hz high-passes).

    python3 Tools/hybrid/check_calibration.py [--renderer build-engine/PetrichorRender] [--velocity 80]
        [--tol 0.5] [--jobs 2] [--json out.json]

Piano I has no per-key trims: its level is the measured model's absolute one, so the keyboard takes the recordings' own
key balance. The check FAILS when an anchor is more than --tol dB (0.5) from its recording. It also prints the mean
of the engine's anchor levels and of the recordings' (the offset between them is Piano I's single global gain).
Exit status 0 when every anchor passes.
"""

import argparse
import json
import os
import subprocess
import sys
import tempfile
from concurrent.futures import ProcessPoolExecutor

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import check_velocity as cv  # noqa: E402
from resynth import io as rio  # noqa: E402

import numpy as np  # noqa: E402


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--renderer", default=os.path.join(cv.ROOT, "build-engine", "PetrichorRender"))
    ap.add_argument("--samples", default=rio.DEFAULT_SAMPLES)
    ap.add_argument("--velocity", type=int, default=80)
    ap.add_argument("--tol", type=float, default=0.5)
    ap.add_argument("--jobs", type=int, default=2)
    ap.add_argument("--json")
    args = ap.parse_args()
    anchors = {rio.note_key(n): n for n in rio.anchor_notes()}
    keys = sorted(anchors)
    gdb = float(subprocess.run([args.renderer, "--model-gain"], check=True, capture_output=True, text=True).stdout)
    gain = 10 ** ((gdb + cv.MASTER_DB) / 20)
    with tempfile.TemporaryDirectory() as tmp, ProcessPoolExecutor(args.jobs) as pool:
        eng = {k: lv for k, _, lv, _ in pool.map(cv.engine_job, [(args.renderer, k, args.velocity, gain, tmp)
                                                                for k in keys])}
        rec = dict(zip(keys, pool.map(cv.recorded, [args.samples] * len(keys), [anchors[k] for k in keys])))
    rows, bad = [], []
    print(f"anchor  key  engine dB  recorded dB  diff dB   (V {args.velocity}, recording units)")
    for k in keys:
        ref = float(cv.reference_curve(rec[k][0])[args.velocity - 1])
        d = eng[k] - ref
        rows.append(dict(key=k, note=anchors[k], engine=eng[k], recorded=ref, diff=d))
        flag = "" if abs(d) <= args.tol else "  <-- FAIL"
        if flag:
            bad.append(k)
        print(f"{anchors[k]:>6} {k:4d} {eng[k]:10.2f} {ref:12.2f} {d:+8.2f}{flag}")
    diffs = np.array([r["diff"] for r in rows])
    print(f"mean engine {np.mean([r['engine'] for r in rows]):.2f} dB, mean recorded "
          f"{np.mean([r['recorded'] for r in rows]):.2f} dB, mean diff {diffs.mean():+.3f} dB, "
          f"max |diff| {np.abs(diffs).max():.2f} dB")
    if args.json:
        with open(args.json, "w") as f:
            json.dump(rows, f)
    print("PASS" if not bad else f"FAIL: {len(bad)} anchors beyond {args.tol} dB")
    return 0 if not bad else 1


if __name__ == "__main__":
    sys.exit(main())
