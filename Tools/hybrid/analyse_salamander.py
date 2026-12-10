#!/usr/bin/env python3
"""
Shared helpers for the Salamander Grand Piano V3 recordings (Yamaha C5, Alexander Holm, CC-BY 3.0): the sampled
notes and their keys, the SFZ's velocity layers, decoding a sample, and a first estimate of a note's fundamental,
inharmonicity and partials from its spectrum. Imported by the gate (compare_to_recordings.py), score_all.py,
gate_floor.py, the A/B tools (Tools/abtest) and the resynthesis (resynth/strings.py).

Piano I is synthesised from the model that Tools/hybrid/build_model.py fits (Tools/hybrid/resynth, written to
Source/DSP/Data/piano_model.bin by resynth/blob.py). The earlier two-mode-per-partial analysis with its recorded
attack residuals, which this file used to write, is retired with the hybrid data: no recorded audio reaches the
engine.

Decoding a FLAC needs ffmpeg.
"""

import math
import subprocess

import numpy as np

FS = 48000
NOTES = ["A0", "C1", "D#1", "F#1"] + [f"{n}{o}" for o in range(1, 8) for n in ("A", "C", "D#", "F#") if not (o == 1 and n in ("C", "D#", "F#"))]
NAMES = {"C": 0, "C#": 1, "D": 2, "D#": 3, "E": 4, "F": 5, "F#": 6, "G": 7, "G#": 8, "A": 9, "A#": 10, "B": 11}
LAYERS = 16
# Centre MIDI velocity of each Salamander layer (from the SFZ's lovel / hivel).
LAYER_RANGES = [(1, 26), (27, 34), (35, 36), (37, 43), (44, 46), (47, 50), (51, 56), (57, 64), (65, 72),
                (73, 80), (81, 88), (89, 96), (97, 104), (105, 112), (113, 120), (121, 127)]
LAYER_VELOCITY = [0.5 * (a + b) for a, b in LAYER_RANGES]
MAX_PARTIALS = 96


def note_key(name):
    pitch, octave = name[:-1], int(name[-1])
    return 12 * (octave + 1) + NAMES[pitch]


def anchor_notes():
    notes = sorted(set(NOTES + ["C8"]), key=note_key)
    assert len(notes) == 30, notes
    return notes


#==================================================================================================
def load(path):
    """Stereo float32 at 48 kHz: from a decoded .f32 file, or a FLAC via ffmpeg."""
    if path.endswith(".f32"):
        x = np.fromfile(path, dtype=np.float32)
    else:
        raw = subprocess.run(["ffmpeg", "-loglevel", "error", "-i", path, "-ar", str(FS), "-t", "12", "-f", "f32le", "-"],
                             check=True, capture_output=True).stdout
        x = np.frombuffer(raw, dtype=np.float32)
    return x.reshape(-1, 2).astype(np.float64)


def find_onset(mono):
    a = np.abs(mono)
    i = int(np.argmax(a > 0.02 * a.max()))
    return max(i - int(0.002 * FS), 0)


def law_b(key):
    """PianoVoice::inharmonicity(), the starting guess."""
    k = min(max(key, 21), 108)
    lg = (math.log10(3e-4) + (-4.0 - math.log10(3e-4)) * (k - 21) / 24.0) if k <= 45 else (-4.0 + (math.log10(8e-3) + 4.0) * (k - 45) / 63.0)
    return 10 ** lg


def estimate_partials(mono, f_nominal, key):
    """Fundamental and inharmonicity from a long spectrum; returns (f0, B, measured {n: freq})."""
    seg = mono[int(0.05 * FS):int(1.5 * FS)]
    n_fft = 1 << int(math.ceil(math.log2(len(seg) * 8)))
    spec = np.abs(np.fft.rfft(seg * np.hanning(len(seg)), n_fft))
    freqs = np.fft.rfftfreq(n_fft, 1.0 / FS)
    B = law_b(key)
    # The tuning is stretched (the top octave by up to a semitone): find partial 1 within +-6 %,
    # or partial 2 for the low bass, whose fundamental barely radiates.
    f0 = f_nominal
    for n in ((2, 3) if f_nominal < 60 else (1,)):
        fp = n * f_nominal * math.sqrt(1 + B * n * n)
        lo, hi = np.searchsorted(freqs, fp * 0.94), np.searchsorted(freqs, fp * 1.06)
        i = lo + int(np.argmax(spec[lo:hi]))
        f0 = freqs[i] / (n * math.sqrt(1 + B * n * n))
        break
    found = {}
    for _ in range(4):
        found = {}
        for n in range(1, 61):
            fp = n * f0 * math.sqrt(1 + B * n * n)
            if fp > min(5000.0, 0.45 * FS):
                break
            half = min(0.3 * f0, 0.015 * fp + 2.0)
            lo, hi = np.searchsorted(freqs, fp - half), np.searchsorted(freqs, fp + half)
            if hi - lo < 3:
                continue
            i = lo + int(np.argmax(spec[lo:hi]))
            if spec[i] < 1e-3 * spec.max():
                continue
            found[n] = freqs[i]
        ns = np.array(sorted(found))
        if len(ns) >= 5:
            fs_ = np.array([found[n] for n in ns])
            A = np.vstack([np.ones_like(ns, float), ns.astype(float) ** 2]).T
            y = (fs_ / ns) ** 2
            c, *_ = np.linalg.lstsq(A, y, rcond=None)
            resid = np.abs(A @ c - y) / y
            keep = resid < 3 * np.median(resid) + 1e-6
            c, *_ = np.linalg.lstsq(A[keep], y[keep], rcond=None)
            if c[0] > 0:
                f0, B = math.sqrt(c[0]), max(c[1] / c[0], 0.0)
        elif len(ns) >= 1:
            f0 = found[ns[0]] / ns[0]
    return f0, B, found
