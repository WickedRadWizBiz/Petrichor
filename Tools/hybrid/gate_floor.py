#!/usr/bin/env python3
"""
What part of the gate no noise-based model can remove. Uses the gate's own metric functions (imported from
compare_to_recordings.py), on the gate's 8 keys x layers 4, 8, 12, 16, with no renderer.

    python3 Tools/hybrid/gate_floor.py [--samples DIR] [--jobs 4] [--seed 1] [--envelope-ms 46] [--json out.json]

Floor 1 ("floor noise"): recording versus the same recording plus an independent Gaussian noise whose
third-octave band levels match the recording's own noise floor (per channel, the 5th-percentile band levels the
gate uses; the noise is scaled per band so its own median band level equals that floor: a Gaussian noise's 5th percentile
sits several dB under its typical level, which would make the added noise too loud). This is the
disagreement the gate would show for a perfect model of the piano, because the recording's room noise is a
different realisation.

Floor 2 ("ideal noise model"): recording versus a signal in which every third-octave band (31 Hz - 16 kHz, FFT
band-pass) is replaced by independent Gaussian noise in that band, modulated by the recording's own band
envelope (band-passed signal squared, smoothed by a Hann window of --envelope-ms, default one gate frame). It has the
right spectrum and the right per-frame level in every band and still differs from the recording by what
two noise realisations differ by. It tests the claim that a statistical noise model cannot reach 2 dB.

Output: one row per note in the gate's format for each floor, then the means. Deterministic (seeded).
"""

import argparse
import json
import os
import sys
import zlib
from multiprocessing import Pool

import numpy as np
from scipy import signal

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import compare_to_recordings as gate  # noqa: E402
from analyse_salamander import note_key  # noqa: E402

FS = gate.FS
DEFAULT_SAMPLES = "/home/user/sfzinstruments/salamandergrandpiano/Samples"


def band_edges():
    edges = 31.25 * 2 ** (np.arange(0, 30) / 3)
    return edges[edges <= 16500]


def shape_noise(white, gains_db):
    """Applies per-third-octave-band gains (dB, one per gate band) to a white noise by FFT; outside the bands = 0."""
    n = len(white)
    Z = np.fft.rfft(white)
    f = np.fft.rfftfreq(n, 1 / FS)
    edges = band_edges()
    G = np.zeros_like(f)
    for i in range(len(edges) - 1):
        G[(f >= edges[i]) & (f < edges[i + 1])] = 10 ** (gains_db[i] / 20)
    return np.fft.irfft(Z * G, n)


def floor_noise(rng, n, floor_db):
    """Noise whose median band levels (gate band_levels units) equal floor_db (one value per band): the recording's floor is
    a slowly varying room-noise level, whereas the 5th percentile of a Gaussian noise sits well below its typical level."""
    white = rng.standard_normal(n)
    empty = floor_db <= -139  # bands with no STFT bin in them (the gate's 1e-14 clip): no noise there, so none leaks into a neighbour
    gains = np.where(empty, -300.0, 0.0)
    for _ in range(4):
        x = shape_noise(white, gains)
        _, F = gate.band_levels(x)
        gains = np.where(empty, -300.0, gains + floor_db - np.median(F, axis=1))
    return shape_noise(white, gains)


def envelope_noise(rng, x, envelope_samples):
    """x with each third-octave band replaced by Gaussian noise carrying x's smoothed band envelope."""
    n = len(x)
    X = np.fft.rfft(x)
    f = np.fft.rfftfreq(n, 1 / FS)
    N = np.fft.rfft(rng.standard_normal(n))
    win = np.hanning(envelope_samples)
    win /= win.sum()
    edges = band_edges()
    out = np.zeros(n)
    for i in range(len(edges) - 1):
        sel = (f >= edges[i]) & (f < edges[i + 1])
        b = np.fft.irfft(np.where(sel, X, 0), n)
        w = np.fft.irfft(np.where(sel, N, 0), n)
        env = np.sqrt(np.maximum(signal.fftconvolve(b * b, win, mode="same"), 0))
        out += w / max(np.sqrt(np.mean(w * w)), 1e-30) * env
    return out


def _job(a):
    samples, note, layer, seconds, seed, envelope_ms = a
    full, floors = gate.load_recording(samples, note, layer)
    rng = np.random.default_rng(seed + zlib.crc32(f"{note}v{layer}".encode()))
    n = len(full)
    noisy = np.stack([full[:, ch] + floor_noise(rng, n, floors[ch]) for ch in range(2)], axis=1)
    model = np.stack([envelope_noise(rng, full[:, ch], int(envelope_ms * 1e-3 * FS)) for ch in range(2)], axis=1)
    m = int(seconds * FS)
    rec = full[:m]
    return (gate.score_pair(rec, noisy[:m], floors, note, layer),
            gate.score_pair(rec, model[:m], floors, note, layer))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--samples", default=DEFAULT_SAMPLES)
    ap.add_argument("--jobs", type=int, default=4)
    ap.add_argument("--seed", type=int, default=1)
    ap.add_argument("--envelope-ms", type=float, default=46.0)
    ap.add_argument("--json")
    args = ap.parse_args()

    jobs = [(args.samples, n, l, s, args.seed, args.envelope_ms) for n, s in gate.NOTES for l in gate.LAYERS]
    with Pool(max(1, args.jobs)) as pool:
        res = pool.map(_job, jobs, chunksize=1)
    notes = [n for n, _ in gate.NOTES]
    out = {}
    for idx, title in enumerate(("Floor 1: recording vs recording + independent noise at its own noise floor",
                                 "Floor 2: recording vs ideal statistical noise model (same spectrum and per-frame band envelope)")):
        rows = [r[idx] for r in res]
        m = gate.summarize(rows, notes)
        print(title)
        for r in rows:
            print(gate.format_row(r))
        print("\n" + gate.format_summary(m) + "\n")
        out[f"floor{idx + 1}"] = dict(rows=rows, **m)
    if args.json:
        with open(args.json, "w") as f:
            json.dump(out, f, indent=1)


if __name__ == "__main__":
    main()
