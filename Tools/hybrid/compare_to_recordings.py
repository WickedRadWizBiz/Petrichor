#!/usr/bin/env python3
"""
Scores Piano I against the Salamander recordings it is modelled on: renders bare notes with
PetrichorRender --note and compares them with the recordings, channel by channel.

    python3 Tools/hybrid/compare_to_recordings.py <Salamander>/Samples build-engine/PetrichorRender [--json out.json]

Metrics, per sampled key and velocity layer (both channels, level-aligned by one gain per note):
  * third-octave distance: mean |dB difference| of 1/3-octave band levels (31 Hz - 16 kHz, 46 ms
    frames), over the cells within 50 dB of the recording's loudest band in that frame and at least
    10 dB above that band's noise floor (the recording's room noise is not part of the piano);
    reported for the attack (0-0.25 s), the early decay (0.25-1 s) and the late decay (1 s - end).
  * partial envelopes: mean |dB difference| of the first 12 partials' amplitude tracks (10 ms hop,
    0.05 s - end), over the frames where the recording's partial is within 60 dB of its strongest
    partial and clear of the noise floor.
  * velocity curve: spread (max - min) of the per-note level gain across the velocity layers - how
    far soft-to-loud balance departs from the real piano's.
Targets (user brief, 2026-12-10): third-octave <= 2 dB, partial envelopes <= 1.5 dB.

Needs numpy, scipy and soundfile.
"""

import argparse
import json
import math
import os
import subprocess
import sys
import tempfile

import numpy as np
import soundfile as sf
from scipy import signal

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from analyse_salamander import LAYER_RANGES, estimate_partials, note_key  # noqa: E402

FS = 48000
NOTES = [("A0", 6.0), ("C2", 6.0), ("F#3", 5.0), ("C4", 5.0), ("A4", 4.0), ("D#5", 3.5), ("C6", 3.0), ("A7", 2.0)]
LAYERS = [4, 8, 12, 16]


def trimmed(x):
    sos = signal.butter(2, 16.0, "highpass", fs=FS, output="sos")
    x = signal.sosfiltfilt(sos, x, axis=0)
    a = np.abs(x).max(axis=1)
    onset = int(np.argmax(a > 0.01 * a.max()))
    return x[max(0, onset - int(0.003 * FS)):]


def band_levels(x):
    f, t, Z = signal.stft(x, FS, nperseg=2048, noverlap=1024)
    P = np.abs(Z) ** 2
    edges = 31.25 * 2 ** (np.arange(0, 30) / 3)
    edges = edges[edges <= 16500]
    L = np.array([P[(f >= edges[i]) & (f < edges[i + 1])].sum(axis=0) for i in range(len(edges) - 1)])
    return t, 10 * np.log10(L + 1e-14)


def third_octave(rec, syn, gain_db, floors):
    out = {}
    for ch in range(2):
        t, A = band_levels(rec[:, ch])
        _, B = band_levels(syn[:, ch])
        n = min(A.shape[1], B.shape[1])
        A, B, t = A[:, :n], B[:, :n] + gain_db, t[:n]
        diff = np.abs(A - B)
        mask = (A > A.max(axis=0, keepdims=True) - 50) & (A > floors[ch][:, None] + 10)
        for name, (t0, t1) in {"attack": (0, 0.25), "early": (0.25, 1.0), "late": (1.0, 1e9)}.items():
            sel = (t >= t0) & (t < t1)
            m = mask[:, sel]
            if m.any():
                out.setdefault(name, []).append(float(diff[:, sel][m].mean()))
    return {k: float(np.mean(v)) for k, v in out.items()}


def partial_tracks(x, freqs, f0):
    win = max(2048, 1 << int(math.ceil(math.log2(4.0 * FS / f0))))
    hop = 480
    w = np.hanning(win)
    bins = np.fft.rfftfreq(2 * win, 1 / FS)
    xp = np.concatenate([np.zeros(win // 2), x, np.zeros(win)])
    frames = range(0, len(x) - win // 2, hop)
    T = np.zeros((len(frames), len(freqs)))
    for i, s in enumerate(frames):
        X = np.abs(np.fft.rfft(xp[s:s + win] * w, 2 * win)) * 2 / w.sum()
        for j, fp in enumerate(freqs):
            half = min(0.3 * f0, 0.006 * fp + 2 * FS / (2 * win))
            sel = (bins > fp - half) & (bins < fp + half)
            T[i, j] = X[sel].max() if sel.any() else 0.0
    t = np.array(list(frames)) / FS
    return t, T


def partial_error(rec, syn, gain_db, key):
    mid_r = 0.5 * (rec[:, 0] + rec[:, 1])
    mid_s = 0.5 * (syn[:, 0] + syn[:, 1]) * 10 ** (gain_db / 20)
    f0, B, found = estimate_partials(mid_r, 440 * 2 ** ((key - 69) / 12), key)
    freqs = [found.get(n, n * f0 * math.sqrt(1 + B * n * n)) for n in range(1, 13)]
    freqs = [f for f in freqs if f < 16000]
    n = min(len(mid_r), len(mid_s))
    t, R = partial_tracks(mid_r[:n], freqs, f0)
    _, S = partial_tracks(mid_s[:n], freqs, f0)
    Rd, Sd = 20 * np.log10(R + 1e-9), 20 * np.log10(S + 1e-9)
    floor = np.percentile(Rd[-max(5, len(t) // 10):], 50, axis=0)  # per-partial tail level as a floor proxy
    mask = (t[:, None] > 0.05) & (Rd > Rd.max(axis=1, keepdims=True) - 60) & (Rd > floor[None, :] + 6)
    return float(np.abs(Rd - Sd)[mask].mean()) if mask.any() else float("nan")


def level_gain(rec, syn):
    """One gain per note: the median frame-peak difference over the recording's louder frames."""
    _, A = band_levels(0.5 * (rec[:, 0] + rec[:, 1]))
    _, B = band_levels(0.5 * (syn[:, 0] + syn[:, 1]))
    n = min(A.shape[1], B.shape[1])
    a, b = A[:, :n].max(axis=0), B[:, :n].max(axis=0)
    sel = a > a.max() - 40
    return float(np.median(a[sel] - b[sel]))


def load_recording(samples, note, layer):
    """The trimmed recording of one note and layer, and each band's noise floor (its quietest part of the
    whole recording: the 5th-percentile band level, per channel)."""
    full, _ = sf.read(os.path.join(samples, f"{note}v{layer}.flac"), dtype="float64", always_2d=True)
    full = trimmed(full)
    floors = []
    for ch in range(2):
        _, F = band_levels(full[:, ch])
        floors.append(np.percentile(F, 5, axis=1))
    return full, floors


def layer_velocity(layer):
    lo, hi = LAYER_RANGES[layer - 1]
    return int(round(0.5 * (lo + hi)))


def score_note(samples, renderer, note, layer, seconds, character, resonance, tmp):
    """The gate's metrics for one note and layer: renders with `renderer` into the directory `tmp` and returns the row."""
    key = note_key(note)
    velocity = layer_velocity(layer)
    full, floors = load_recording(samples, note, layer)
    rec = full[: int(seconds * FS)]
    out = os.path.join(tmp, "n.wav")
    subprocess.run([renderer, "--note", str(key), str(velocity), str(seconds + 0.1), out, str(character), str(resonance)], check=True)
    syn, _ = sf.read(out, dtype="float64", always_2d=True)
    syn = trimmed(syn)[: len(rec)]
    return score_pair(rec, syn, floors, note, layer)


def score_pair(rec, syn, floors, note, layer):
    """The gate's metrics between a recording and a synthesis (both trimmed stereo arrays, same start); returns the row."""
    n = min(len(rec), len(syn))
    rec, syn = rec[:n], syn[:n]
    key = note_key(note)
    g = level_gain(rec, syn)
    third = third_octave(rec, syn, g, floors)
    perr = partial_error(rec, syn, g, key)
    return dict(note=note, layer=layer, velocity=layer_velocity(layer), gain_db=g, partials=perr, **third)


def format_row(row):
    nan = float("nan")
    return (f"{row['note']:>3} v{row['layer']:<2} (V {row['velocity']:3d}): 1/3-oct attack {row.get('attack', nan):5.2f} early {row.get('early', nan):5.2f} "
            f"late {row.get('late', nan):5.2f} dB | partials {row['partials']:5.2f} dB | level offset {row['gain_db']:+6.1f} dB")


def summarize(rows, notes):
    """Means over the rows: dict of attack, early, late, third_octave (all), partials, velocity_spread."""
    def mean(k):
        v = [r[k] for r in rows if k in r and not math.isnan(r[k])]
        return float(np.mean(v)) if v else float("nan")
    third_all = float(np.mean([np.mean([r[k] for k in ("attack", "early", "late") if k in r]) for r in rows]))
    spreads = []
    for note in notes:
        g = [r["gain_db"] for r in rows if r["note"] == note]
        if g:
            spreads.append(max(g) - min(g))
    return dict(attack=mean("attack"), early=mean("early"), late=mean("late"), third_octave=third_all,
                partials=mean("partials"), velocity_spread=float(np.mean(spreads)))


def format_summary(m):
    return (f"MEAN 1/3-oct attack {m['attack']:.2f} early {m['early']:.2f} late {m['late']:.2f} (all {m['third_octave']:.2f}) dB | "
            f"partials {m['partials']:.2f} dB | velocity-curve spread {m['velocity_spread']:.1f} dB   [targets: 1/3-oct <= 2.0, partials <= 1.5]")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("samples")
    ap.add_argument("renderer")
    ap.add_argument("--json")
    ap.add_argument("--character", type=float, default=0.0)
    ap.add_argument("--resonance", type=float, default=0.0, help="sympathetic strings (0 = off, as in the audit)")
    args = ap.parse_args()

    rows = []
    with tempfile.TemporaryDirectory() as tmp:
        for note, seconds in NOTES:
            for layer in LAYERS:
                row = score_note(args.samples, args.renderer, note, layer, seconds, args.character, args.resonance, tmp)
                rows.append(row)
                print(format_row(row), flush=True)

    m = summarize(rows, [n for n, _ in NOTES])
    print("\n" + format_summary(m))
    if args.json:
        with open(args.json, "w") as f:
            json.dump(dict(rows=rows, third_octave=m["third_octave"], partials=m["partials"], velocity_spread=m["velocity_spread"]), f, indent=1)


if __name__ == "__main__":
    main()
