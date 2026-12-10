#!/usr/bin/env python3
"""
Class S against the room (plan item B19, check V3): no string mode sits on a room line unless it is the partial
itself, and no string mode outlives what the recordings measure.

    python3 Tools/hybrid/check_room_t60.py --model-dir DIR [--lines 49.99,99.98,...] [--near 0.5] [--tol 0.01]
        [--samples DIR]

Room lines: --lines, or computed as build_model.py does (resynth/room.py over all anchors' tails). A mode within
--near Hz of a line FAILS unless its partial's inharmonic frequency n f0 sqrt(1 + B n^2) (the key's fitted f0, B)
lies within max(1 Hz, --tol x f) of the mode - then the line is the partial (a string that happens to sit on 50 Hz).
T60: per anchor the longest string T60 and the number of modes above 60 s and above the analysed length's 10x
(strings.DEFAULTS t60_measurable), printed with the strings stage's own counts (room_dropped, bounded_blocks, t60_max).
Exit status 0 when no mode sits on a room line and none exceeds t60_measurable x the analysed length.
"""

import argparse
import os
import sys

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from resynth import io as rio  # noqa: E402
from resynth import model as mdl  # noqa: E402


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--model-dir", required=True)
    ap.add_argument("--lines")
    ap.add_argument("--near", type=float, default=0.5)
    ap.add_argument("--tol", type=float, default=0.01)
    ap.add_argument("--measurable", type=float, default=10.0)
    ap.add_argument("--samples", default=rio.DEFAULT_SAMPLES)
    ap.add_argument("--jobs", type=int, default=2)
    args = ap.parse_args()
    if args.lines:
        lines = np.array([float(x) for x in args.lines.split(",")])
    else:
        from resynth import room
        notes = rio.anchor_notes()
        tails = room.tail_spectra(args.samples, notes, {n: [0.0] * 16 for n in notes}, args.jobs)
        lines = np.asarray(room.room_lines(tails), float)
    print("room lines (Hz): " + " ".join(f"{x:.2f}" for x in lines))
    m = mdl.Model.load(args.model_dir)
    ok = True
    tot_on, tot_partial, tot_long, tot_modes = 0, 0, 0, 0
    worst_t60 = 0.0
    for k in sorted(m.keys):
        km = m.keys[k]
        s = km.strings
        info = km.meta.get("strings_info", {})
        f, dec, n = np.asarray(s["freq"]), np.asarray(s["decay"]), np.asarray(s["partial"]).astype(int)
        f0, B = float(info.get("f0", km.meta["f1"])), float(info.get("B", 0.0))
        fn = n * f0 * np.sqrt(1 + B * n * n)
        near = np.min(np.abs(f[:, None] - lines[None]), axis=1) <= args.near
        genuine = np.abs(f - fn) <= np.maximum(1.0, args.tol * f)
        bad = near & ~genuine
        t60 = 6.908 / dec
        T = float(info.get("seconds", 0.0))
        over = t60 > args.measurable * T if T > 0 else np.zeros(len(t60), bool)
        ok &= not bad.any() and not over.any()
        tot_on += int(bad.sum())
        tot_partial += int((near & genuine).sum())
        tot_long += int((t60 > 60).sum())
        tot_modes += len(f)
        worst_t60 = max(worst_t60, float(t60.max()))
        print(f"  {km.note:>3}: {len(f):3d} modes; on a room line: {int(bad.sum())} (+{int((near & genuine).sum())} that are "
              f"the partial: " + ", ".join(f"n{n[i]} {f[i]:.2f} Hz" for i in np.nonzero(near & genuine)[0][:3])
              + f"); T60 max {t60.max():6.1f} s, > 60 s: {int((t60 > 60).sum()):2d}, > {args.measurable:g} x {T:.1f} s: "
              f"{int(over.sum())}; analysis: room_dropped {info.get('room_dropped')}, bounded blocks "
              f"{info.get('bounded_blocks')}" + ("  FAIL" if bad.any() or over.any() else ""))
        for i in np.nonzero(bad)[0][:5]:
            print(f"       mode n{n[i]} {f[i]:.2f} Hz (partial at {fn[i]:.2f} Hz), T60 {t60[i]:.1f} s")
    print(f"total: {tot_modes} modes, {tot_on} on a room line (not the partial), {tot_partial} partials on a line, "
          f"{tot_long} with T60 > 60 s, longest T60 {worst_t60:.1f} s")
    print("PASS" if ok else "FAIL")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
