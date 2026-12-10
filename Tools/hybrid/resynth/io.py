"""
Loading the Salamander recordings for the analysis (read-only; nothing is ever written next to them).

    from resynth import io
    key = io.load_key(io.DEFAULT_SAMPLES, "C4", seconds=16.0)

Every recording is high-passed at 16 Hz (2nd-order Butterworth, zero-phase: exactly the gate's `trimmed()` filter) and
cut at its own onset by the gate's rule (first sample whose max |x| over the channels exceeds 1 % of the file's
maximum). Time 0 of a layer is that onset sample, so a model fitted in this frame lines up with the gate's trimmed
recording (which starts 3 ms earlier). The common onset across layers (`align_onsets`) is found by cross-correlating
neighbouring layers over their first 300 ms: the 1 % crossing often fires on the action's pre-noise a few ms before the
strike, so the layers' own onsets are not one event. The model stores each layer's onset in the common frame.
"""

import math
import os

import numpy as np
import soundfile as sf
from scipy import signal

FS = 48000
LAYERS = 16
DEFAULT_SAMPLES = "/home/user/sfzinstruments/salamandergrandpiano/Samples"
NAMES = {"C": 0, "C#": 1, "D": 2, "D#": 3, "E": 4, "F": 5, "F#": 6, "G": 7, "G#": 8, "A": 9, "A#": 10, "B": 11}
# Salamander layer velocity ranges (SFZ lovel/hivel), as in analyse_salamander.LAYER_RANGES.
LAYER_RANGES = [(1, 26), (27, 34), (35, 36), (37, 43), (44, 46), (47, 50), (51, 56), (57, 64), (65, 72),
                (73, 80), (81, 88), (89, 96), (97, 104), (105, 112), (113, 120), (121, 127)]


def note_key(name):
    pitch, octave = name[:-1], int(name[-1])
    return 12 * (octave + 1) + NAMES[pitch]


def anchor_notes():
    """The 30 sampled keys, A0 .. C8, every 3 semitones (plus C8)."""
    notes = ["A0", "C1", "D#1", "F#1"] + [f"{n}{o}" for o in range(1, 8) for n in ("A", "C", "D#", "F#")
                                         if not (o == 1 and n in ("C", "D#", "F#"))] + ["C8"]
    notes = sorted(set(notes), key=note_key)
    assert len(notes) == 30
    return notes


def layer_centre_velocity(layer):
    """The MIDI velocity at which a layer is reproduced exactly: the gate's `layer_velocity` (integer, Python's
    round of the range midpoint), so the gate scores each layer's own fit."""
    lo, hi = LAYER_RANGES[layer - 1]
    return int(round(0.5 * (lo + hi)))


_SOS = None


def highpass(x):
    global _SOS
    if _SOS is None:
        _SOS = signal.butter(2, 16.0, "highpass", fs=FS, output="sos")
    return signal.sosfiltfilt(_SOS, x, axis=0)


def gate_onset(x):
    a = np.abs(x).max(axis=1)
    return int(np.argmax(a > 0.01 * a.max()))


def load_layer(samples, note, layer):
    """(high-passed stereo float64 array of the whole file, onset sample by the gate's rule)."""
    path = os.path.join(samples, f"{note}v{layer}.flac")
    x, fs = sf.read(path, dtype="float64", always_2d=True)
    if fs != FS or x.shape[1] != 2:
        raise ValueError(f"{path}: expected 48 kHz stereo")
    x = highpass(x)
    return x, gate_onset(x)


class KeyAudio:
    """The 16 layers of one anchor, each cut at its own onset and truncated to a common length.

    seg[l]    (n_samples, 2) array, layer l + 1, sample 0 = the layer's onset
    onset[l]  onset sample in the original file
    full_len  samples available after the onset per layer (before truncation)
    """

    def __init__(self, note, segs, onsets, full_len):
        self.note = note
        self.key = note_key(note)
        self.seg = segs
        self.onset = onsets
        self.full_len = full_len
        self.n = segs[0].shape[0]

    @property
    def seconds(self):
        return self.n / FS


def load_key(samples, note, seconds=16.0, layers=range(1, LAYERS + 1)):
    """All layers of `note`, cut at their onsets, truncated to min(seconds, shortest layer)."""
    xs, ons, lens = [], [], []
    for layer in layers:
        x, on = load_layer(samples, note, layer)
        xs.append(x[on:])
        ons.append(on)
        lens.append(x.shape[0] - on)
    n = int(min(min(lens), round(seconds * FS)))
    segs = [np.ascontiguousarray(x[:n]) for x in xs]
    return KeyAudio(note, segs, ons, lens)


def align_onsets(audio, ref=12, window=0.3, max_ms=15.0):
    """Each layer's onset (its sample 0) in the common frame (s), layer `ref` at 0.

    Neighbouring layers are cross-correlated (sum of channels, band-pass 150 Hz - 4 kHz, the first `window` s from
    their onsets, lags within +-max_ms; parabolic sub-sample peak) and the delays chained outward from `ref`. The
    waveform's onset envelope makes the correlation peak unique; a phase comparison of the fitted modes is ambiguous
    by whole periods of the fundamental for a near-harmonic tone."""
    sos = signal.butter(4, [150.0, 4000.0], "bandpass", fs=FS, output="sos")
    n = int(window * FS)
    sig = [signal.sosfiltfilt(sos, x[:n].sum(axis=1)) for x in audio.seg]
    lmax = int(max_ms * 1e-3 * FS)
    L = len(sig)
    d = np.zeros(L)

    def lag(a, b):
        c = signal.correlate(a, b, "full")
        lags = np.arange(-len(b) + 1, len(a))
        sel = np.abs(lags) <= lmax
        c, lags = c[sel], lags[sel]
        i = int(np.argmax(c))
        off = 0.0
        if 0 < i < len(c) - 1:
            a_, b_, c_ = c[i - 1:i + 2]
            off = float(np.clip(0.5 * (a_ - c_) / (a_ - 2 * b_ + c_ + 1e-300), -0.5, 0.5))
        return (lags[i] + off) / FS          # a(t) ~ b(t - lag)

    r = ref - 1
    for l in range(r - 1, -1, -1):
        d[l] = d[l + 1] - lag(sig[l], sig[l + 1])
    for l in range(r + 1, L):
        d[l] = d[l - 1] - lag(sig[l], sig[l - 1])
    return d


def trimmed_recording(samples, note, layer, seconds):
    """The recording exactly as the gate trims it (from 3 ms before the onset), first `seconds`; and the onset offset
    within it (samples)."""
    x, on = load_layer(samples, note, layer)
    start = max(0, on - int(0.003 * FS))
    return x[start:start + int(round(seconds * FS))], on - start


def fast_len(n):
    from scipy import fft as sfft
    return sfft.next_fast_len(int(n))


def db(x):
    return 20.0 * math.log10(max(float(x), 1e-30))
