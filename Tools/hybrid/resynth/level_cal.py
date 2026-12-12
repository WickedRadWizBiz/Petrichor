#!/usr/bin/env python3
"""
Per-layer level calibration of Piano I's model (plan item B13 round 2): every layer centre plays at its recording's level.

    python3 Tools/hybrid/resynth/level_cal.py --model-dir IN --out OUT [--samples DIR] [--jobs 2] [--tol 0.05] [--deadband 0.4]

The check (Tools/hybrid/check_velocity.py, rule 1) measures the first 0.5 s of a layer's note, mid signal, two one-pole
100 Hz high-passes, in recording units, against the same measure of the layer's recording. The fits leave a residual
(0.05 to 0.4 dB at most layers, up to 3 dB at layer 1 of the top keys), which no per-key trim can remove: it belongs
to one layer. Here, per anchor and layer l, the Python model (Model.render at the layer's centre velocity, body and
strike on, floor poles off, as V1) is measured, and every class that carries that layer's amplitudes is scaled by
r_l = recorded / measured:
    S  strings   s_amp[l]
    K  strike    k_amp[l]  (all 16 layers stored)
    G  body      g_amp[l] for the stored layers of the 'free4' form (4, 8, 12, 16; the other layers play from these,
                 so a scale at layer 4 reaches layers 1 to 3, which the iteration then corrects through S and K)
A layer is raised no further than keeps
the note's peak within 0.9 dB of the loudest layer's recorded peak (V1 rule 4, limit 1.0 dB: F#7's top layers). The layer's amplitudes of all classes move together, so what the fits made cancel still cancels. An anchor whose worst
layer is within --deadband dB (default 0.4; 0 calibrates every anchor) is left as fitted: the gate (compare_to_recordings.py)
measures a note's level over its whole length, not the first 0.5 s, and moving the small residuals to V1's measure
spreads the gate's per-layer offsets (velocity-curve spread +0.09 dB over the base with every anchor calibrated). Passes repeat until
every layer is within --tol dB (0.05) or 8 passes. The release tables (r_*) and the poles are untouched. The class K
fit's inputs digest (model.strike_inputs) is refreshed, since class G's amplitudes changed. Each anchor's total gains
(dB per layer) are logged to OUT/level_cal.json and printed. The crossfade Grams (resynth/xfade.py) are to be computed
for the new model afterwards (xfade.py --model-dir OUT), then blob.py write.
"""

import argparse
import json
import math
import os
import shutil
import sys
from concurrent.futures import ProcessPoolExecutor

for _v in ("OMP_NUM_THREADS", "OPENBLAS_NUM_THREADS", "MKL_NUM_THREADS", "NUMEXPR_NUM_THREADS"):
    os.environ.setdefault(_v, "1")

import numpy as np  # noqa: E402

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
from resynth import io as rio  # noqa: E402
from resynth import model as mdl  # noqa: E402
import check_velocity as cv  # noqa: E402

G_LAYERS = (3, 7, 11, 15)       # class G 'free4': layers 4, 8, 12, 16 (0-based)
MAX_PASSES = 8
PEAK_CAP_DB = 0.9           # dB: V1 rule 4 allows the render's peak 1.0 dB over the loudest layer's recorded peak


def measure(m, km, key):
    """((16,) the model's level (dB), (16,) its peak) at every layer centre, as check_velocity.python_job."""
    out, peaks = [], []
    for v in mdl.CENTRES:
        y = np.asarray(m.render(key, float(v), 0.6 + cv.PY_PRE, pre=cv.PY_PRE, body=True, floor=False), float)
        on = int(round((cv.PY_PRE + km.start_at(float(v))) * cv.FS))
        out.append(cv.level_db(y[on:]))
        peaks.append(float(np.abs(y).max()))
    return np.array(out), np.array(peaks)


def calibrate_anchor(a):
    model_dir, out_dir, samples, note, tol, deadband = a
    key = rio.note_key(note)
    m = mdl.Model.load_nearest(model_dir, key)
    km = m.keys[key]
    km.xfade = None
    rec, peak_rec = cv.recorded(samples, note)
    cap = peak_rec * 10.0 ** (PEAK_CAP_DB / 20.0)
    total = np.zeros(mdl.LAYERS)
    first = None
    for p in range(MAX_PASSES + 1):
        lv, pk = measure(m, km, key)
        d = rec - lv
        first = d.copy() if first is None else first
        if p == 0 and np.max(np.abs(d)) <= deadband:
            return note, first, d, total, p
        # a layer is not raised past V1's peak rule (rule 4): its note's peak stays within PEAK_CAP_DB of the loudest
        # layer's recorded peak; the level residual that leaves is within V1's own 1 dB at the centres
        d_eff = np.minimum(d, 20.0 * np.log10(cap / pk))
        if np.max(np.abs(d_eff)) <= tol or p == MAX_PASSES:
            break
        r = 10.0 ** (d_eff / 20.0)
        km.strings["amp"] = np.asarray(km.strings["amp"]) * r[:, None, None]
        km.strike["amp"] = np.asarray(km.strike["amp"]) * r[:, None, None]
        if "amp" in km.body and str(m.global_modes.get("velocity", "")) == "free4":
            g = np.array(km.body["amp"])
            for l in G_LAYERS:
                g[l] = g[l] * r[l]
            km.body["amp"] = g
        total += d_eff
    gmeta = json.loads(str(m.global_modes["meta"])) if m.global_modes is not None and "meta" in m.global_modes else {}
    if "strike_inputs" in km.meta:
        km.meta["strike_inputs"] = mdl.strike_inputs(km, gmeta.get("body_hash"))
    km.meta["level_cal_db"] = [round(float(x), 4) for x in total]
    km.save(os.path.join(out_dir, note + ".npz"))
    return note, first, d, total, p


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--model-dir", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--samples", default=rio.DEFAULT_SAMPLES)
    ap.add_argument("--jobs", type=int, default=2)
    ap.add_argument("--tol", type=float, default=0.05)
    ap.add_argument("--deadband", type=float, default=0.4)
    ap.add_argument("--anchors", default="all")
    args = ap.parse_args()
    assert not os.path.exists(args.out), "the output directory exists"
    shutil.copytree(args.model_dir, args.out, ignore=shutil.ignore_patterns("xfade"))
    notes = sorted(n[:-4] for n in os.listdir(args.model_dir) if n.endswith(".npz") and n != "global.npz")
    if args.anchors != "all":
        notes = [n for n in notes if n in args.anchors.split(",")]
    log = {}
    with ProcessPoolExecutor(args.jobs) as pool:
        for note, first, last, total, passes in pool.map(
                calibrate_anchor, [(args.model_dir, args.out, args.samples, n, args.tol, args.deadband) for n in notes]):
            log[note] = dict(before_db=(-first).round(3).tolist(), gains_db=total.round(3).tolist(),
                             after_db=(-last).round(3).tolist(), passes=passes)
            print(f"{note:>3}: passes {passes}, worst before {np.max(np.abs(first)):.2f} dB, after {np.max(np.abs(last)):.3f} dB, "
                  "gains " + " ".join(f"{x:+.2f}" for x in total), flush=True)
    with open(os.path.join(args.out, "level_cal.json"), "w") as f:
        json.dump(log, f, indent=1)


if __name__ == "__main__":
    main()
