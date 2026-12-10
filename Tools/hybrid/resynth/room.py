"""
What in the recordings is the room, not the piano (B6): stationary room lines (mains hum and machine lines), the
stationary room hiss per recording, and the physical upper bound on a pole's T60.

    from resynth import room
    tails = room.tail_spectra(samples, notes)                # 2 s before each recording's fade-out (30 keys x 5 layers)
    lines = room.room_lines(tails)                           # Hz: lines common to every recording's tail
    is_room = room.room_poles(freq, t60, tails)              # long-lived poles whose line does not follow the strike
    hiss = room.hiss_levels(samples, note)                   # (16, 2, NB) dB, the gate's band units
    cap = room.t60_cap(models)                               # callable: f (Hz) -> the largest T60 allowed (s)

Room lines. The tail of every recording (the 2 s before its fade-out, where every key has decayed toward the room) is
taken for the 30 anchors x layers 1, 4, 8, 12, 16. A line is a room line when its excess over the local median spectrum
(+-6 Hz) has a median >= 8 dB over all 150 tails: it is there whatever key or velocity was played. Measured: 50.1, 99.9,
120.7, 144.7, 193.0, 299.8, 399.9, 434.1, 499.8 and 2205.6 Hz, at -68 .. -116 dB, inter-quartile level spread 4-10 dB
while the layers' own levels span 40 dB: mains (50 Hz and harmonics) and machine lines of the room, not the piano.

Room poles. A class G candidate whose T60 exceeds `test_t60` is tested on the tails: per key, its line level in the
layers' tails (max within +-0.3 Hz, kept where it stands 6 dB above the local median) against the layers' recorded
levels; a strike-excited mode grows with the strike (slope near 1 dB/dB), a room line does not. A pole is a room pole
when it lies within 0.5 Hz of a room line, or when its line stands >= 10 dB above the local median in at least 25 of
the 150 tails (pure noise reaches ~6 dB by chance) and the median per-key slope (keys with >= 3 such tails spanning
> 6 dB of layer level) is under `slope_max` (0.35). A long-lived pole that is not visible in the tails is undecided by
this test and kept (under the T60 cap). Room poles are not part of the instrument (it is clean by default); the analysis keeps
them as stationary nuisance columns (decay 0) so the body poles near them do not absorb the hum, and drops them.

Room hiss. Each recording's stationary band levels (gate band units, 46 ms frames): over the part before the fade-out,
the minimum over ~0.5 s windows of the median band level; a band still falling at the end (last window > 3 dB under
the one three windows earlier) has not reached the room and takes the lowest estimate of the key's other layers that
did (same session and room); none: no hiss estimate (NaN). Used to leave the cells that hold only room hiss (the
recording < hiss + 6 dB) out of the body's gate-domain band-gain fit: the model fits the piano, not the room.

T60 cap. Nothing in the piano rings longer than its strings, the lowest-loss resonators in it (the soundboard, case and
room modes are far more damped; the undamped treble strings are strings). The cap is measured, not chosen: every string
partial of the 30 anchors (class S, layer 12) within 30 dB of its key's total string power gets its effective late T60
from the slope of its modes' summed power over 1-4 s; per third-octave band (at least 3 partials) the 90th percentile
of those T60s, then the maximum over the band and its two neighbours (so the bound is smooth and never undercuts a
neighbouring band's strings); bands with fewer partials take the nearest band's value. A class G pole's T60 is clipped to the cap at its frequency.

Deterministic: no random numbers.
"""

import math

import numpy as np

from . import io as rio

FS = rio.FS
TAIL_SECONDS = 2.0
TAIL_LAYERS = (1, 4, 8, 12, 16)
TAIL_NFFT = 1 << 20
TAIL_FMAX = 3000.0
PRESENT_DB = 10.0           # a line is present in a tail when it stands this far above the local median (the
                            # maximum of pure noise over the +-0.3 Hz window exceeds the median by ~6 dB by chance)
BAND_EDGES = 31.25 * 2.0 ** (np.arange(28) / 3.0)


# ------------------------------------------------------------------------------------------------
# tails and room lines

def _tail_job(a):
    samples, note, layer = a
    x, on = rio.load_layer(samples, note, layer)
    fade = rio.fade_seconds(x)
    end = x.shape[0] - int((fade + 0.05) * FS)
    seg = x[max(on, end - int(TAIL_SECONDS * FS)):end].mean(axis=1)
    nb = int(TAIL_FMAX / (FS / TAIL_NFFT))
    w = np.hanning(len(seg))
    S = 20 * np.log10(np.abs(np.fft.rfft(seg * w, TAIL_NFFT))[:nb] * 2 / w.sum() + 1e-12)
    return note, layer, S.astype(np.float32)


def _excess(S):
    """dB excess of a tail spectrum over its running median (+-6 Hz, sampled every 8 bins)."""
    from scipy.ndimage import median_filter
    df = FS / TAIL_NFFT
    k = int(round(12 / df)) | 1
    step = 8
    med = median_filter(S[::step], size=(k // step) | 1, mode="nearest")
    return S - np.interp(np.arange(len(S)), np.arange(0, len(S), step), med)


class Tails:
    """Tail spectra (dB) of the anchors x TAIL_LAYERS, their excess over the local median, the layers' levels."""

    def __init__(self, rows, levels):
        self.meta = [(n, l) for n, l, _ in rows]
        self.S = np.array([s for _, _, s in rows], np.float32)
        self.E = np.array([_excess(s) for s in self.S], np.float32)
        self.level = np.array([levels[n][l - 1] for n, l in self.meta])
        self.df = FS / TAIL_NFFT


def tail_spectra(samples, notes, levels, jobs=4):
    """Tails of `notes` x TAIL_LAYERS. levels: {note: 16 recorded layer levels (dB)}."""
    from multiprocessing import Pool
    args = [(samples, n, l) for n in notes for l in TAIL_LAYERS]
    with Pool(max(1, jobs)) as pool:
        rows = pool.map(_tail_job, args, chunksize=1)
    return Tails(rows, levels)


def room_lines(tails, min_excess=8.0, fmin=20.0):
    """Frequencies (Hz) of the lines whose median excess over all tails is >= min_excess dB."""
    from scipy.signal import find_peaks
    med = np.median(tails.E, axis=0)
    pk, _ = find_peaks(med, height=min_excess, distance=int(1.0 / tails.df))
    f = pk * tails.df
    out = []
    for p, fp in zip(pk, f):
        if fp < fmin:
            continue
        # sub-bin peak of the mean tail spectrum
        sl = slice(p - int(0.3 / tails.df), p + int(0.3 / tails.df) + 1)
        m = tails.S[:, sl].mean(axis=0)
        out.append(float((sl.start + int(np.argmax(m))) * tails.df))
    return np.array(out)


def line_stats(tails, freq):
    """(present count, median per-key slope of line level vs layer level) of a line at `freq` over the tails."""
    i = int(round(freq / tails.df))
    h = int(round(0.3 / tails.df))
    if i + h >= tails.S.shape[1]:
        return 0, float("nan")
    lv = tails.S[:, i - h:i + h + 1].max(axis=1)
    ex = tails.E[:, i - h:i + h + 1].max(axis=1)
    present = ex >= PRESENT_DB
    slopes = []
    notes = sorted({n for n, _ in tails.meta})
    for n in notes:
        sel = np.array([m[0] == n for m in tails.meta]) & present
        if sel.sum() >= 3 and np.ptp(tails.level[sel]) > 6.0:
            slopes.append(np.polyfit(tails.level[sel], lv[sel], 1)[0])
    return int(present.sum()), (float(np.median(slopes)) if slopes else float("nan"))


def room_poles(freq, decay, tails, lines, test_t60=3.0, slope_max=0.35, near_hz=0.5, min_present=25):
    """Boolean mask: the poles that are the room (see the module doc), and a list of (freq, T60, reason) for the log."""
    freq = np.asarray(freq, float)
    t60 = 6.908 / np.maximum(np.asarray(decay, float), 1e-9)
    out = np.zeros(len(freq), bool)
    why = []
    for i in np.nonzero(t60 > test_t60)[0]:
        if len(lines) and np.min(np.abs(lines - freq[i])) < near_hz:
            out[i] = True
            why.append((float(freq[i]), float(t60[i]), "room line"))
            continue
        if freq[i] >= TAIL_FMAX - 1:
            continue
        n, slope = line_stats(tails, freq[i])
        if n >= min_present and np.isfinite(slope) and slope < slope_max:
            out[i] = True
            why.append((float(freq[i]), float(t60[i]), f"line in {n} tails, slope {slope:.2f}"))
    return out, why


# ------------------------------------------------------------------------------------------------
# room hiss per recording (gate band units)

def _stationary(F, frames=11, step=3):
    n = F.shape[1]
    if n < frames + 3 * step:
        return np.full(F.shape[0], np.nan), np.ones(F.shape[0], bool)
    med = np.array([np.median(F[:, i:i + frames], axis=1) for i in range(0, n - frames + 1, step)])
    return med.min(axis=0), med[-1] < med[-4] - 3.0


def _gate():
    import os
    import sys
    sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
    import compare_to_recordings as gate
    return gate


def hiss_levels(samples, note):
    """(16, 2, NB) dB: each layer's stationary room-hiss band levels (module doc); NaN where none is known."""
    gate = _gate()
    per = []
    for layer in range(1, 17):
        full, _ = gate.load_recording(samples, note, layer)
        fade = rio.fade_seconds(full)
        pre = full[: max(FS, len(full) - int((fade + 0.05) * FS))]
        per.append([_stationary(gate.band_levels(pre[:, ch])[1]) for ch in range(2)])
    nb = len(per[0][0][0])
    out = np.full((16, 2, nb), np.nan)
    for li in range(16):
        for ch in range(2):
            v, falling = per[li][ch]
            for b in range(nb):
                if not falling[b]:
                    out[li, ch, b] = v[b]
                else:
                    alt = [per[l][ch][0][b] for l in range(16) if not per[l][ch][1][b]]
                    if alt:
                        out[li, ch, b] = min(alt)
    return out


# ------------------------------------------------------------------------------------------------
# the T60 cap

def partial_t60(models, layer=12, t0=1.0, t1=4.0, min_db=-30.0):
    """(freq, T60) per string partial of every anchor whose power is within min_db of the key's total string power:
    power-weighted frequency and the effective T60 of the summed power of its modes over t0..t1 s (layer `layer`)."""
    F, T = [], []
    t = np.linspace(t0, t1, 31)
    for km in models:
        s = km.strings
        a2 = (np.abs(s["amp"][layer - 1]) ** 2).sum(axis=0)
        tot = a2.sum()
        for p in np.unique(s["partial"]):
            i = np.nonzero(s["partial"] == p)[0]
            if a2[i].sum() <= 0 or a2[i].sum() < tot * 10 ** (min_db / 10):
                continue
            P = (a2[i][:, None] * np.exp(-2 * s["decay"][i][:, None] * t[None])).sum(axis=0)
            sl = np.polyfit(t, 10 * np.log10(P + 1e-300), 1)[0]
            F.append(float(np.average(s["freq"][i], weights=a2[i])))
            T.append(60.0 / max(-sl, 1e-3))
    return np.array(F), np.array(T)


def t60_cap_table(models, pct=90.0):
    """(NB,) the largest T60 (s) allowed per third-octave band (module doc)."""
    F, T = partial_t60(models)
    nb = len(BAND_EDGES) - 1
    v = np.full(nb, np.nan)
    for b in range(nb):
        sel = (F >= BAND_EDGES[b]) & (F < BAND_EDGES[b + 1])
        if sel.sum() >= 3:
            v[b] = np.percentile(T[sel], pct)
    ok = np.nonzero(np.isfinite(v))[0]
    for b in range(nb):
        if not np.isfinite(v[b]):
            v[b] = v[ok[np.argmin(np.abs(ok - b))]]
    return np.array([np.max(v[max(0, b - 1):b + 2]) for b in range(nb)])


def cap_of(table, freq):
    """The cap (s) at each frequency from a band table (below the first band: the first band's, above: the last's)."""
    b = np.clip(np.searchsorted(BAND_EDGES, np.asarray(freq, float), side="right") - 1, 0, len(table) - 1)
    return np.asarray(table)[b]
