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

Every Salamander file ends in a linear fade-out (amplitude ramp to 0) whose length is a property of the key, the same
for its 16 layers to within 0.1 s: 9.7 s at A0, 4.5 s at C2, 2.4 s at C4, 1.7 s at C6, 0.35-0.7 s from F#7 up
(`fade_seconds`). Inside it a decaying partial looks faster and the noise floor falls, so `load_key` ends every layer
where its fade begins: the analysis never sees the editor's ramp.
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


def fade_seconds(x, max_s=12.0):
    """Length (s) of the linear fade-out at the end of a recording (stereo array).

    Model of the 10-20 kHz level (dB, 50 ms frames) against the time to the end tt: c + d min(tt, F + 1) +
    20 log10(min(tt / F, 1)), fitted over tt < F + 1.5 s for F = 0.1 .. max_s in 50 ms steps (c, d by least squares;
    the slope d absorbs a partial still decaying before the fade); the F with the smallest mean |error| wins."""
    seg = FS // 20
    n = x.shape[0]
    K = int(min(round((max_s + 1.6) / 0.05), n // seg - 2))
    tail = x[max(0, n - (K + 4) * seg):].sum(axis=1)
    sos = signal.butter(4, [10000.0, 20000.0], "bandpass", fs=FS, output="sos")
    y = signal.sosfiltfilt(sos, tail)
    m = len(y)
    lv = np.array([10 * np.log10(np.mean(y[m - (k + 1) * seg:m - k * seg] ** 2) + 1e-30) for k in range(K)])
    tt = (np.arange(K) + 0.5) * 0.05
    best = (np.inf, 0.0)
    for F in np.arange(0.1, min(max_s, K * 0.05 - 1.55) + 1e-9, 0.05):
        g = 20 * np.log10(np.minimum(tt / F, 1.0))
        sel = tt < F + 1.5
        A = np.vstack([np.ones(K), np.minimum(tt, F + 1.0)]).T[sel]
        c, *_ = np.linalg.lstsq(A, (lv - g)[sel], rcond=None)
        e = float(np.mean(np.abs((lv - g)[sel] - A @ c)))
        if e < best[0]:
            best = (e, float(F))
    return best[1]


class KeyAudio:
    """The 16 layers of one anchor, each cut at its own onset and truncated to a common length.

    seg[l]    (n_samples, 2) array, layer l + 1, sample 0 = the layer's onset
    onset[l]  onset sample in the original file
    full_len  samples available after the onset per layer, up to the fade-out (before truncation)
    fade      the key's fade-out length (s; median over its layers), cut from every layer
    """

    def __init__(self, note, segs, onsets, full_len, fade=0.0):
        self.note = note
        self.key = note_key(note)
        self.seg = segs
        self.onset = onsets
        self.full_len = full_len
        self.fade = fade
        self.n = segs[0].shape[0]

    @property
    def seconds(self):
        return self.n / FS


def load_key(samples, note, seconds=16.0, layers=range(1, LAYERS + 1)):
    """All layers of `note`, cut at their onsets and before the key's fade-out (fade_seconds, median over the layers,
    plus 50 ms), truncated to min(seconds, shortest layer)."""
    xs, ons, fades = [], [], []
    for layer in layers:
        x, on = load_layer(samples, note, layer)
        xs.append(x)
        ons.append(on)
        fades.append(fade_seconds(x))
    fade = float(np.median(fades))
    cut = int(round((fade + 0.05) * FS))
    lens = [x.shape[0] - cut - on for x, on in zip(xs, ons)]
    n = int(min(min(lens), round(seconds * FS)))
    segs = [np.ascontiguousarray(x[on:on + n]) for x, on in zip(xs, ons)]
    return KeyAudio(note, segs, ons, lens, fade)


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
