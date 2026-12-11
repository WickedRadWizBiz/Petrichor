#!/usr/bin/env python3
"""
Band regression scan (plan item B21): every anchor x velocity layer, the engine's third-octave band levels against the
recording's, for a baseline renderer and a candidate, so that a change that improves the gate's means cannot hide a
band it made worse.

    python3 Tools/hybrid/scan_band_regression.py <Salamander>/Samples --baseline OLD/PetrichorRender
        --renderer build-engine/PetrichorRender [--jobs 3] [--json out.json]

Per anchor and layer: renders as the recording comparison does (compare_to_recordings.py: PetrichorRender --note at
the layer's velocity, weather and resonance off, both trimmed at their onsets, one level gain per note and layer by
its level_gain), then per window (0 - 0.5 s and 0.5 - 2 s; up to the recording's end) the third-octave band levels
(the gate's 2048-sample STFT bands, both channels, power averaged over the window's frames) within 40 dB of the
recording's loudest band in that window and at least FLOOR_DB above the band's room floor (the gate's rule: the
recording's 5th-percentile band level; the room's noise is not part of the piano, and the model must not be scored for
matching it). The error of a band is render + gain - recording (dB). A7's check measures 5.3 - 6.7 kHz itself (the
STFT bins in that range: the third-octave band there is held by a strings cluster at 5.1 - 5.3 kHz).
FAILS where the candidate's |error| exceeds the baseline's by more than WORSE_DB, unless the candidate's |error| is
within OK_DB; and where A7's layers 13 - 15 in 5.3 - 6.7 kHz are more than A7_DB worse than the baseline (B21: the
regression this scan was made for). The count without the floor rule is reported too (information).
Exit status 0 when nothing fails.
"""

import argparse
import json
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
import compare_to_recordings as gate  # noqa: E402
from analyse_salamander import note_key  # noqa: E402

FS = 48000
WINDOWS = [(0.0, 0.5), (0.5, 2.0)]
RANGE_DB = 40.0
FLOOR_DB = 10.0
WORSE_DB = 3.0
OK_DB = 1.5
A7_DB = 1.0
A7_LAYERS = (13, 14, 15)
A7_BAND = (5300.0, 6700.0)     # Hz
NAMES = ["C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"]
NOTES = [f"{NAMES[k % 12]}{k // 12 - 1}" for k in range(21, 109, 3)]     # the 30 sampled keys, A0 to C8
EDGES = 31.25 * 2 ** (np.arange(0, 30) / 3)
EDGES = EDGES[EDGES <= 16500]


def window_bands(x):
    """(len(WINDOWS), bands) dB: power-mean over each window's STFT frames, both channels summed (gate.band_levels)."""
    t, A = gate.band_levels(x[:, 0])
    _, B = gate.band_levels(x[:, 1])
    P = 10 ** (A / 10) + 10 ** (B / 10)
    out = np.full((len(WINDOWS), P.shape[0]), np.nan)
    for i, (t0, t1) in enumerate(WINDOWS):
        sel = (t >= t0) & (t < t1)
        if sel.any():
            out[i] = 10 * np.log10(P[:, sel].mean(axis=1) + 1e-14)
    return out


def window_range(x, lo, hi):
    """(len(WINDOWS),) dB: the power in [lo, hi) Hz (the gate's STFT bins), both channels, averaged per window."""
    from scipy import signal
    out = np.full(len(WINDOWS), np.nan)
    f, t, Z = signal.stft(x.T, FS, nperseg=2048, noverlap=1024)
    P = (np.abs(Z[:, (f >= lo) & (f < hi)]) ** 2).sum(axis=(0, 1))
    for i, (t0, t1) in enumerate(WINDOWS):
        sel = (t >= t0) & (t < t1)
        if sel.any():
            out[i] = 10 * np.log10(P[sel].mean() + 1e-14)
    return out


def errors(job):
    samples, renderers, note, layer, tmp = job
    full, floors = gate.load_recording(samples, note, layer)
    seconds = min(len(full) / FS, WINDOWS[-1][1])
    rec = full[: int(seconds * FS)]
    R = window_bands(rec)
    floor = 10 * np.log10(10 ** (floors[0] / 10) + 10 ** (floors[1] / 10))
    special = note == "A7" and layer in A7_LAYERS
    Ra = window_range(rec, *A7_BAND) if special else None
    key = note_key(note)
    out, outa = [], []
    for i, r in enumerate(renderers):
        path = os.path.join(tmp, f"{os.getpid()}_{i}.wav")
        subprocess.run([r, "--note", str(key), str(gate.layer_velocity(layer)), str(seconds + 0.1), path, "0", "0"],
                       check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        syn, _ = sf.read(path, dtype="float64", always_2d=True)
        os.remove(path)
        syn = gate.trimmed(syn)[: len(rec)]
        n = min(len(rec), len(syn))
        g = gate.level_gain(rec[:n], syn[:n])
        out.append(window_bands(syn[:n]) + g - (R if n == len(rec) else window_bands(rec[:n])))
        if special:
            outa.append(window_range(syn[:n], *A7_BAND) + g - Ra)
    mask = R > np.nanmax(R, axis=1, keepdims=True) - RANGE_DB
    return note, layer, mask, mask & (R > floor[None, :] + FLOOR_DB), out, outa


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("samples")
    ap.add_argument("--baseline", required=True)
    ap.add_argument("--renderer", required=True)
    ap.add_argument("--jobs", type=int, default=3)
    ap.add_argument("--notes", default="all", help="comma-separated sampled notes (default: all 30)")
    ap.add_argument("--json")
    args = ap.parse_args()
    notes = NOTES if args.notes == "all" else args.notes.split(",")
    jobs = []
    with tempfile.TemporaryDirectory() as tmp:
        for note in notes:
            for layer in range(1, 17):
                jobs.append((args.samples, [args.baseline, args.renderer], note, layer, tmp))
        with ProcessPoolExecutor(args.jobs) as ex:
            res = list(ex.map(errors, jobs, chunksize=2))
    fails, a7, checked, nofloor = [], [], 0, 0
    worse_sum = []
    for note, layer, mask_all, mask, (eb, ec), outa in res:
        for wi in range(len(WINDOWS)):
            ok = np.isfinite(eb[wi]) & np.isfinite(ec[wi])
            bad = (np.abs(ec[wi]) > np.abs(eb[wi]) + WORSE_DB) & (np.abs(ec[wi]) > OK_DB)
            nofloor += int((mask_all[wi] & ok & bad).sum())
            for b in np.nonzero(mask[wi] & ok)[0]:
                checked += 1
                worse_sum.append(abs(ec[wi][b]) - abs(eb[wi][b]))
                if bad[b]:
                    fails.append(dict(note=note, layer=layer, window=list(WINDOWS[wi]), band_hz=float(EDGES[b]),
                                      base_db=float(eb[wi][b]), cand_db=float(ec[wi][b])))
        if outa:
            for wi in range(len(WINDOWS)):
                eb_, ec_ = float(outa[0][wi]), float(outa[1][wi])
                a7.append(dict(layer=layer, window=list(WINDOWS[wi]), base_db=eb_, cand_db=ec_,
                               ok=bool(abs(ec_) <= abs(eb_) + A7_DB)))
    print(f"{len(res)} anchor x layer renders, {checked} bands checked (within {RANGE_DB:.0f} dB of the recording's "
          f"loudest and {FLOOR_DB:.0f} dB over its room floor); mean |error| change {np.mean(worse_sum):+.3f} dB; "
          f"{len(fails)} more than {WORSE_DB:.0f} dB worse (and over {OK_DB} dB); without the floor rule {nofloor}")
    for f in sorted(fails, key=lambda f: -(abs(f["cand_db"]) - abs(f["base_db"])))[:20]:
        print(f"   worse: {f['note']:>3} L{f['layer']:<2} {f['window'][0]:.1f}-{f['window'][1]:.1f} s {f['band_hz']:7.0f} Hz "
              f"error {f['base_db']:+6.2f} -> {f['cand_db']:+6.2f} dB")
    for r in a7:
        print(f"   A7 L{r['layer']} {r['window'][0]:.1f}-{r['window'][1]:.1f} s {A7_BAND[0]:.0f}-{A7_BAND[1]:.0f} Hz: error {r['base_db']:+6.2f} -> "
              f"{r['cand_db']:+6.2f} dB {'ok' if r['ok'] else 'WORSE'}")
    ok = not fails and all(r["ok"] for r in a7)
    print("PASS" if ok else "FAIL")
    if args.json:
        with open(args.json, "w") as f:
            json.dump(dict(checked=checked, fails=fails, a7=a7, mean_change_db=float(np.mean(worse_sum)),
                           fails_without_floor_rule=nofloor), f, indent=1)
    sys.exit(0 if ok else 1)


if __name__ == "__main__":
    main()
