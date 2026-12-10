"""
Loading the Salamander recordings for the analysis (read-only; nothing is ever written next to them).

    from resynth import io
    key = io.load_key(io.DEFAULT_SAMPLES, "C4", seconds=16.0)

Every recording is high-passed at 16 Hz (2nd-order Butterworth, zero-phase: exactly the gate's `trimmed()` filter) and
cut at its own onset by the gate's rule (first sample whose max |x| over the channels exceeds 1 % of the file's
maximum). Time 0 of a layer is that onset sample, so a model fitted in this frame lines up with the gate's trimmed
recording (which starts 3 ms earlier). The common onset across layers (phase-consistent velocity interpolation) is
estimated later, in the model domain, with sub-sample precision (`strings.align_layers`): it needs the fitted modes.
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
