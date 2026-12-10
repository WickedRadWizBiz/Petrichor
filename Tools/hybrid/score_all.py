#!/usr/bin/env python3
"""
Scores any set of anchors x layers with the gate's own metric (imported from compare_to_recordings.py, not copied).
Information only: the gate's 8 keys x 4 layers stay the pass/fail authority.

    python3 Tools/hybrid/score_all.py [--samples DIR] [--renderer EXE] [--keys A0,C4,...] [--layers 4,8,12,16]
                                      [--resonance 0.5] [--character 0] [--jobs 4] [--json out.json]

Defaults: all 30 sampled keys, layers 4, 8, 12, 16, resonance 0, character 0, samples
/home/user/sfzinstruments/salamandergrandpiano/Samples, renderer build-baseline/PetrichorRender, 4 jobs.
Note lengths are the gate's for its 8 keys and linearly interpolated in the key number for the rest.
Output is deterministic and ordered by key then layer: one row per note in the gate's format, then the means
(same formulas as the gate; the velocity spread is over the notes scored).
"""

import argparse
import json
import os
import sys
import tempfile
from multiprocessing import Pool

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import compare_to_recordings as gate  # noqa: E402
from analyse_salamander import anchor_notes, note_key  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
DEFAULT_SAMPLES = "/home/user/sfzinstruments/salamandergrandpiano/Samples"


def note_seconds(note):
    """The gate's duration for its keys; otherwise interpolated between them by key number."""
    table = sorted((note_key(n), s) for n, s in gate.NOTES)
    return float(np.interp(note_key(note), [k for k, _ in table], [s for _, s in table]))


def _job(a):
    samples, renderer, note, layer, character, resonance = a
    with tempfile.TemporaryDirectory() as tmp:
        return gate.score_note(samples, renderer, note, layer, note_seconds(note), character, resonance, tmp)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--samples", default=DEFAULT_SAMPLES)
    ap.add_argument("--renderer", default=os.path.join(ROOT, "build-baseline", "PetrichorRender"))
    ap.add_argument("--keys", default="all", help="comma-separated note names (A0,C4,...) or 'all'")
    ap.add_argument("--layers", default="4,8,12,16")
    ap.add_argument("--resonance", type=float, default=0.0)
    ap.add_argument("--character", type=float, default=0.0)
    ap.add_argument("--jobs", type=int, default=4)
    ap.add_argument("--json")
    args = ap.parse_args()

    notes = anchor_notes() if args.keys == "all" else args.keys.split(",")
    layers = [int(x) for x in args.layers.split(",")]
    jobs = [(args.samples, args.renderer, n, l, args.character, args.resonance) for n in notes for l in layers]
    with Pool(max(1, args.jobs)) as pool:
        rows = pool.map(_job, jobs, chunksize=1)
    for r in rows:
        print(gate.format_row(r))
    m = gate.summarize(rows, notes)
    print("\n" + gate.format_summary(m))
    if args.json:
        with open(args.json, "w") as f:
            json.dump(dict(rows=rows, **m), f, indent=1)


if __name__ == "__main__":
    main()
