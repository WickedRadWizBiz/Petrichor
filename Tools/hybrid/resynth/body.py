"""
Class G (the global body bank) analysis, plan section 2.3: the soundboard, case and room modes and the undamped
treble strings, as one set of poles shared by every key, layer and channel, with per-anchor complex amplitudes.

    from resynth import body
    # driven by Tools/hybrid/build_model.py --stage body (map over anchors in worker processes, reduce here)

Steps:
 1. Residual r = recording - strings model, per anchor, layer and channel, in the layer's own frame (sample 0 = the
    gate's onset), subtracted in the time domain with the reference renderer's own synthesis (model.synth), so it is
    phase exact. Length: the gate's note length for the key (score_all's rule) + `pad_seconds`, up to the fade-out.
 2. Sub-bands: the gate's own third-octave bands, 31.25 Hz - 16 kHz (27 bands; the plan said 24 bands to 8 kHz: the
    treble's 5-16 kHz bands are missing energy too, measured 22-34 dB at C6 late). Each band is extracted in the
    frequency domain (strings.Band: flat over the gate band, raised-cosine skirts 27 % of its width beyond each edge)
    and decimated to about 1.9 x its extended width. Poles are fitted on the extended band and kept only inside the
    gate band ("core"), so every pole belongs to exactly one band.
 3. Pooled ESPRIT per band over all anchors x layers `esprit_layers` x 2 channels: segment [t_start, the track's last
    frame 6 dB above its floor, at most esprit_seconds], each track RMS-normalised, Hankel covariances accumulated by
    the shift recursion R[i+1, j+1] = R[i, j] - x_i x_j* + x_(i+Nc) x_(j+Nc)* (O(n L) per track), one eigen-
    decomposition per band, LS-ESPRIT at the band's maximum order.
 4. Undamped strings: the string modes of the anchors from `seed_key` up (F#6 .. C8) with T60 >= seed_t60 are seeded
    into their bands (merged into an ESPRIT pole closer than `merge_hz`); they compete with the ESPRIT poles in the
    pooled pruning, so a seed is kept only if the pooled fit confirms it.
 5. Pooled pruning to the budget: weighted LS amplitudes for every anchor x esprit layer x channel; the removal cost
    of pole i in one track is |a_i|^2 / (G^-1)_ii (exact for a single removal); summed over tracks relative to each
    track's weighted energy, so every recording counts alike; poles with T60 < min_t60 are class K (B6) and are not
    counted; the least important counted poles are dropped in `prune_rounds` rounds (refit in between) until
    `budget` remain. Near-duplicates (closer than merge_hz with decays within a factor 2) are merged first.
 6. Per-anchor amplitudes on the final pole set, weighted LS per layer and channel and band (the band's core poles
    and its neighbours' poles inside its skirts as nuisance columns; the core amplitudes are kept). The fast poles
    (T60 < min_t60) take part in the fit, so the attack does not bias the slow amplitudes, and are dropped after it.
    Weights: 1 / (envelope + floor) on frames 6 dB above the floor (relative error, as the strings).
 7. Velocity, both forms are stored: free complex amplitudes per layer (all 16) and the rank-1 form (layer v12's
    complex amplitudes x a real gain per layer and band, fitted by LS in each band). The renderer uses the form
    named in the global file (`velocity`), chosen by measurement (plan 2.3's rule).

Everything is in track units inside (a real sinusoid of amplitude A has |track| = A / 2); the stored amplitudes are
real-signal amplitudes in the anchor's common frame, as the strings (x = Re sum A exp(lambda t)).
Deterministic: no random numbers; single-threaded BLAS in the workers.
"""

import math
import os

import numpy as np
from scipy import fft as sfft

from . import io as rio
from . import model as mdl
from .strings import Band, _envelope, _floor

FS = rio.FS
BAND_EDGES = 31.25 * 2.0 ** (np.arange(28) / 3.0)          # the gate's band edges, 31.25 Hz .. 16 kHz
NB = len(BAND_EDGES) - 1
EDGE = 0.65                                                 # strings.Band: flat to 65 % of the half-width
# gate note lengths (compare_to_recordings.NOTES), interpolated in the key number (score_all.note_seconds)
GATE_SECONDS = (("A0", 6.0), ("C2", 6.0), ("F#3", 5.0), ("C4", 5.0), ("A4", 4.0), ("D#5", 3.5), ("C6", 3.0),
                ("A7", 2.0))

DEFAULTS = dict(
    esprit_layers=(8, 12, 16),
    t_start=0.005,          # fit start (s), every class
    esprit_seconds=3.0,     # ESPRIT segment end at most (s) ...
    esprit_seconds_low=6.0,  # ... below low_hz (low bands are narrow: few samples per second)
    low_hz=200.0,
    pad_seconds=0.5,        # residual length = gate note length + pad (s), up to the fade
    fft_seconds=7.0,        # one FFT length for every anchor, so every band has one track rate and carrier
    L_seconds=0.3,          # Hankel window (s) ...
    L_max=320,              # ... at most this many samples
    order_density=0.25,     # maximum ESPRIT order per band: poles per Hz of extended band ...
    order_min=12,
    order_max=160,
    env_seconds=0.1,        # envelope smoothing for the weights (s)
    budget=1024,            # counted poles (T60 >= min_t60)
    min_t60=0.06,           # faster poles are class K (B6)
    prune_rounds=6,
    merge_hz=0.3,
    seed_key=90,            # undamped strings from F#6 up (plan 2.3 point 4)
    seed_t60=0.3,
    seed_transpose=True,    # also seed the +-1 semitone neighbours (unsampled undamped keys)
    ridge=1e-6,
    reference_layer=12,
    velocity="rank1",       # the form the renderer plays: 'rank1' or 'free4' (both are stored per anchor)
    floor=True,             # one noise-floor pole per gate band (the recordings' room noise, see finalize)
    min_decay=0.05,         # 1/s: bounds of a pole's decay
    max_decay=2000.0,
)


def gate_seconds(note):
    table = sorted((rio.note_key(n), s) for n, s in GATE_SECONDS)
    return float(np.interp(rio.note_key(note), [k for k, _ in table], [s for _, s in table]))


def band_geometry(b):
    """(lo, hi, fc, h) of band b: core [lo, hi), the extraction centre and half-width."""
    lo, hi = BAND_EDGES[b], BAND_EDGES[b + 1]
    return lo, hi, 0.5 * (lo + hi), 0.5 * (hi - lo) / EDGE


def band_of(freq):
    """Band index of each frequency (-1 outside 31.25 Hz .. 16 kHz)."""
    i = np.searchsorted(BAND_EDGES, np.asarray(freq, float), side="right") - 1
    return np.where((i >= 0) & (i < NB), i, -1)


# ------------------------------------------------------------------------------------------------
# residuals and band tracks

def anchor_length(note, km, opts):
    """Samples of residual to use: the gate's note length + pad, up to the fade-out (strings' analysis length)."""
    avail = float(km.meta.get("strings_info", {}).get("seconds", 1e9))
    return int(round(min(gate_seconds(note) + opts["pad_seconds"], avail) * FS))


def layer_residual(samples, note, km, layer, n):
    """Recording minus the strings model, (n, 2), layer's own frame (sample 0 = the gate onset)."""
    x, on = rio.load_layer(samples, note, layer)
    n = min(n, x.shape[0] - on)
    rec = x[on:on + n]
    s = km.strings
    d = float(km.onset[layer - 1])
    y = mdl.synth(s["freq"], s["decay"], s["amp"][layer - 1], n, t_start=d, t0=-d)
    return rec - y


class AnchorTracks:
    """Band tracks of one anchor's residual for a set of layers: tracks[b] (L, M_b, 2) complex, bands[b] Band."""

    def __init__(self, samples, note, km, layers, opts):
        self.note, self.layers, self.opts = note, list(layers), opts
        n = anchor_length(note, km, opts)
        res = [layer_residual(samples, note, km, l, n) for l in self.layers]
        self.n = n = min(r.shape[0] for r in res)
        self.N = N = rio.fast_len(max(int(round(opts["fft_seconds"] * FS)), n + int(0.2 * FS)))
        assert N == rio.fast_len(int(round(opts["fft_seconds"] * FS))), "residual longer than fft_seconds"
        self.res = res
        X = [sfft.fft(r[:n], N, axis=0) for r in res]
        self.bands, self.tracks, self.valid = [], [], []
        for b in range(NB):
            _, _, fc, h = band_geometry(b)
            band = Band(fc, h, N, n)
            self.bands.append(band)
            self.tracks.append(np.stack([band.extract(x) for x in X]))       # (L, M, 2)
            self.valid.append(band.t < n / FS)
        self.onset = km.onset
        self._w = {}

    def weights(self, b):
        """(w (L, M, 2), active (L, M, 2)): 1 / (envelope + floor) on frames from t_start whose 0.1 s average is
        6 dB above the floor; zero elsewhere."""
        if b in self._w:
            return self._w[b]
        from scipy.ndimage import uniform_filter1d
        band, c, valid = self.bands[b], self.tracks[b], self.valid[b]
        L, M, C = c.shape
        mag = np.abs(c)
        k = max(1, int(round(self.opts["env_seconds"] * band.rate)))
        env = _envelope(mag.transpose(1, 0, 2).reshape(M, L * C), band.rate, self.opts["env_seconds"]) \
            .reshape(M, L, C).transpose(1, 0, 2)
        avg = uniform_filter1d(mag, k, axis=1, mode="nearest")
        floor = np.array([_floor(mag[l][valid], band.rate) for l in range(L)])     # (L, C)
        active = (band.t[None, :, None] >= self.opts["t_start"]) & valid[None, :, None] & \
            (avg > 2.0 * floor[:, None, :])
        w = np.where(active, 1.0 / (env + floor[:, None, :] + 1e-30), 0.0)
        self._w[b] = (w, active)
        return self._w[b]


# ------------------------------------------------------------------------------------------------
# pooled ESPRIT

def hankel_cov(x, L):
    """sum_k v_k v_k^H, v_k = x[k:k+L] (k = 0 .. n-L), by the shift recursion; (L, L) complex Hermitian."""
    n = len(x)
    Nc = n - L + 1
    xc = np.conj(x)
    r0 = np.array([np.dot(x[:Nc], xc[j:j + Nc]) for j in range(L)])      # R[0, j]
    R = np.zeros((L, L), complex)
    for d in range(L):
        m = L - 1 - d
        if m > 0:
            terms = x[Nc:Nc + m] * xc[Nc + d:Nc + d + m] - x[:m] * xc[d:d + m]
            diag = r0[d] + np.concatenate([[0.0], np.cumsum(terms)])
        else:
            diag = np.array([r0[d]])
        idx = np.arange(L - d)
        R[idx, idx + d] = diag
    iu = np.triu_indices(L, 1)
    R[iu[1], iu[0]] = np.conj(R[iu])
    return R


def hankel_len(b, opts, rate):
    _, _, _, h = band_geometry(b)
    return int(max(8, min(opts["L_max"], round(opts["L_seconds"] * rate))))


def esprit_segment(at, b, li, ch):
    """The ESPRIT segment of one track: samples from t_start to the last active frame, at most esprit_seconds."""
    band = at.bands[b]
    _, active = at.weights(b)
    lo, _, _, _ = band_geometry(b)
    tmax = at.opts["esprit_seconds_low"] if lo < at.opts["low_hz"] else at.opts["esprit_seconds"]
    idx = np.nonzero(active[li, :, ch] & (band.t < tmax))[0]
    if len(idx) == 0:
        return None
    return at.tracks[b][li, idx[0]:idx[-1] + 1, ch]


def covariances(at, opts):
    """Per band: (R (L, L), tracks used) over this anchor's layers and channels (each track RMS-normalised)."""
    out = []
    for b in range(NB):
        L = hankel_len(b, opts, at.bands[b].rate)
        R = np.zeros((L, L), complex)
        used = 0
        for li in range(len(at.layers)):
            for ch in range(2):
                x = esprit_segment(at, b, li, ch)
                if x is None or len(x) < L + max(4, L // 2):
                    continue
                x = x / (math.sqrt(np.mean(np.abs(x) ** 2)) + 1e-30)
                R += hankel_cov(x, L)
                used += 1
        out.append((R, used))
    return out


def max_order(b, opts, L):
    _, _, _, h = band_geometry(b)
    return int(min(L - 2, opts["order_max"], max(opts["order_min"], round(opts["order_density"] * 2 * h))))


def esprit_poles(R, K, band):
    """LS-ESPRIT of order K from a pooled covariance -> (decay 1/s, freq Hz) on the band's carrier."""
    w, U = np.linalg.eigh(R)
    U = U[:, np.argsort(w)[::-1][:K]]
    Phi = np.linalg.lstsq(U[:-1], U[1:], rcond=None)[0]
    p = np.linalg.eigvals(Phi)
    lam = np.log(p.astype(complex) + 1e-300) * band.rate
    return -lam.real, band.f_carrier + lam.imag / (2 * np.pi), np.sort(w)[::-1]


# ------------------------------------------------------------------------------------------------
# weighted LS on a band

def band_columns(poles, b):
    """Indices of the poles inside band b's extraction range (its core and the skirts)."""
    _, _, fc, h = band_geometry(b)
    return np.nonzero(np.abs(poles["freq"] - fc) < h)[0]


def band_fit(at, b, decay, freq, layers=None, ridge=1e-6, removal=False):
    """Weighted LS of every (layer, channel) track of band b onto the modes (decay, freq) (track units, layer frame).
    Only the span of active frames is used (zero weight elsewhere).

    Returns dict(a (L, C, K), err (L, C) weighted residual energy, tot (L, C) weighted energy, rem (L, C, K) the
    removal cost of each mode when `removal`: |a_i|^2 / (G^-1)_ii, exact for removing that one mode)."""
    band = at.bands[b]
    w, active = at.weights(b)
    c = at.tracks[b]
    if layers is not None:
        w, c, active = w[layers], c[layers], active[layers]
    Lc = c.shape[0]
    K = len(decay)
    out = dict(a=np.zeros((Lc, 2, K), complex), err=np.zeros((Lc, 2)), tot=np.zeros((Lc, 2)),
               rem=np.zeros((Lc, 2, K)))
    any_act = np.nonzero(active.any(axis=(0, 2)))[0]
    if len(any_act) == 0:
        return out
    i0, i1 = any_act[0], any_act[-1] + 1
    w, c = w[:, i0:i1], c[:, i0:i1]
    out["tot"] = np.sum(np.abs(w * c) ** 2, axis=1)
    out["err"] = out["tot"].copy()
    if K == 0:
        return out
    B = band.basis(decay, freq)[i0:i1]                                          # (m, K)
    eye = np.eye(K)
    for li in range(Lc):
        for ch in range(2):
            ww = w[li, :, ch]
            if not np.any(ww > 0):
                continue
            Bw = B * ww[:, None]
            yw = c[li, :, ch] * ww
            G = Bw.conj().T @ Bw
            r = Bw.conj().T @ yw
            tr = float(np.real(np.trace(G))) / K
            G = G + ridge * tr * eye
            try:
                if removal:
                    Gi = np.linalg.inv(G)
                    a = Gi @ r
                    out["rem"][li, ch] = np.abs(a) ** 2 / np.maximum(np.real(np.diag(Gi)), 1e-300)
                else:
                    a = np.linalg.solve(G, r)
            except np.linalg.LinAlgError:
                continue
            out["a"][li, ch] = a
            out["err"][li, ch] = max(out["tot"][li, ch] - float(np.real(np.vdot(a, r))), 0.0)
    return out


def poles_dict(decay, freq, origin=None):
    decay = np.asarray(decay, float)
    freq = np.asarray(freq, float)
    return dict(decay=decay, freq=freq, band=band_of(freq),
                origin=np.zeros(len(freq), np.int8) if origin is None else np.asarray(origin, np.int8))


def take(poles, idx):
    return {k: v[idx] for k, v in poles.items()}


def concat(*ps):
    return {k: np.concatenate([p[k] for p in ps]) for k in ps[0]}


def fit_anchor_bands(at, poles, opts, layers=None, removal=False):
    """For every band: LS of the band's tracks onto the poles in its extraction range; the core poles' results are
    kept. Returns a (L, C, P) track-unit amplitudes (layer frames), rem (P,) pooled relative removal cost (sum over
    tracks of rem / tot), err (NB,) and tot (NB,) pooled relative errors (sum over tracks of err / tot, and count)."""
    P = len(poles["freq"])
    Lc = len(at.layers) if layers is None else len(layers)
    a = np.zeros((Lc, 2, P), complex)
    rem = np.zeros(P)
    err = np.zeros(NB)
    cnt = np.zeros(NB)
    for b in range(NB):
        cols = band_columns(poles, b)
        core = poles["band"][cols] == b
        fit = band_fit(at, b, poles["decay"][cols], poles["freq"][cols], layers, opts["ridge"], removal)
        ok = fit["tot"] > 0
        a[:, :, cols[core]] = fit["a"][:, :, core]
        if removal and core.any():
            rel = fit["rem"][:, :, core] / np.where(ok, fit["tot"], 1.0)[..., None]
            rem[cols[core]] = np.sum(rel * ok[..., None], axis=(0, 1))
        err[b] = float(np.sum(np.where(ok, fit["err"] / np.where(ok, fit["tot"], 1.0), 0.0)))
        cnt[b] = float(ok.sum())
    return dict(a=a, rem=rem, err=err, cnt=cnt)


def rank1_gains(at, poles, a_ref, opts):
    """Real gain per layer and band (L, NB) of the reference amplitudes a_ref (L, 2, P) (track units, already moved to
    each layer's own frame), LS in each band's track over both channels. The core poles carry the gain; the skirt
    poles of the lower and the upper neighbour enter with a free gain each. NaN where the band had no active frame."""
    Lc = len(at.layers)
    g = np.full((Lc, NB), np.nan)                   # NaN: no active frame in that layer and band
    for b in range(NB):
        cols = band_columns(poles, b)
        if len(cols) == 0:
            continue
        core = poles["band"][cols] == b
        if not core.any():
            continue
        band = at.bands[b]
        w, _ = at.weights(b)
        Bm = band.basis(poles["decay"][cols], poles["freq"][cols])          # (M, K)
        for li in range(Lc):
            cols_m = []
            for sel in (core, ~core & (poles["band"][cols] < b), ~core & (poles["band"][cols] > b)):
                cols_m.append(np.stack([Bm[:, sel] @ a_ref[li, ch, cols[sel]] if sel.any() else np.zeros(len(Bm), complex)
                                        for ch in range(2)], axis=1))           # (M, 2)
            D = np.stack(cols_m, axis=-1)                                   # (M, 2, 3)
            y = at.tracks[b][li]                                            # (M, 2)
            ww = w[li]
            Dw = (ww[..., None] * D).reshape(-1, 3)
            yw = (ww * y).reshape(-1)
            A = np.concatenate([Dw.real, Dw.imag])
            rhs = np.concatenate([yw.real, yw.imag])
            used = np.any(A != 0, axis=0)
            if not used[0]:
                continue
            sol, *_ = np.linalg.lstsq(A[:, used], rhs, rcond=None)
            g[li, b] = sol[0]
    return g


# ------------------------------------------------------------------------------------------------
# seeds: the undamped strings

def string_seeds(models, opts):
    """(decay, freq) of the string modes of the anchors from seed_key up with T60 >= seed_t60 (and their +-1 semitone
    transpositions when seed_transpose), each one per (anchor, partial): the strongest component."""
    dec, fr = [], []
    t60_s = 6.908 / opts["seed_t60"]
    for km in models:
        if km.key < opts["seed_key"]:
            continue
        s = km.strings
        a = np.sqrt((np.abs(s["amp"][9]) ** 2).sum(axis=0))
        for p in np.unique(s["partial"]):
            i = np.nonzero((s["partial"] == p) & (s["decay"] < t60_s))[0]
            if len(i) == 0:
                continue
            j = i[np.argmax(a[i])]
            shifts = (0.0, -1.0, 1.0) if opts["seed_transpose"] else (0.0,)
            for d in shifts:
                r = 2.0 ** (d / 12.0)
                if s["freq"][j] * r < BAND_EDGES[-1]:
                    dec.append(s["decay"][j] * r)
                    fr.append(s["freq"][j] * r)
    return np.array(dec), np.array(fr)


def merge_poles(poles, merge_hz):
    """Merges near-duplicates (|df| < merge_hz and decays within a factor 2): the ESPRIT pole (origin 0) is kept over
    a seed (origin 1) at the same place."""
    order = np.lexsort((poles["origin"], poles["freq"]))
    keep = []
    for i in order:
        dup = False
        for j in keep[-8:]:
            if abs(poles["freq"][i] - poles["freq"][j]) < merge_hz and \
                    abs(math.log(max(poles["decay"][i], 1e-6) / max(poles["decay"][j], 1e-6))) < math.log(2.0):
                dup = True
                break
        if not dup:
            keep.append(i)
    return take(poles, np.array(sorted(keep, key=lambda i: poles["freq"][i]), int))


def counted(poles, opts):
    """Poles counted against the budget: T60 >= min_t60."""
    return poles["decay"] <= 6.908 / opts["min_t60"]


# ------------------------------------------------------------------------------------------------
# rendering (used by model.py)

def render(freq, decay, amp, n, t_start, t0):
    return mdl.synth(freq, decay, amp, n, t_start=t_start, t0=t0)


def to_common(a_track, poles, onset):
    """Track-unit amplitudes in each layer's own frame (L, C, P) -> real-signal amplitudes in the common frame."""
    lam = -poles["decay"] + 2j * np.pi * poles["freq"]
    return 2.0 * a_track * np.exp(-lam[None, None, :] * np.asarray(onset)[:, None, None])


# ------------------------------------------------------------------------------------------------
# the room's noise floor (measured in the gate's own band levels)

GATE_NPERSEG = 2048


def gate_band_levels(x):
    """The gate's band levels (compare_to_recordings.band_levels, imported, not copied): (t, (27, frames) dB)."""
    import sys
    sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
    import compare_to_recordings as gate
    return gate.band_levels(x)


def stationary_floor(levels, frames=11, step=3):
    """Per band: the minimum over sliding windows (`frames` gate frames, about 0.5 s) of the median band level (dB);
    a band still falling at the end (last window > 3 dB under the one three windows earlier) has not reached its
    floor: it gets -300 (no floor)."""
    n = levels.shape[1]
    if n < frames + 3 * step:
        return np.full(levels.shape[0], -300.0)
    med = np.array([np.median(levels[:, i:i + frames], axis=1) for i in range(0, n - frames + 1, step)])
    best = med.min(axis=0)
    falling = med[-1] < med[-4] - 3.0
    return np.where(falling, -300.0, best)


def floor_poles():
    """One floor pole per gate band that holds an STFT bin of the gate: the bin nearest the band's geometric centre
    (so its level falls in that band only). Returns (freq, band)."""
    df = FS / GATE_NPERSEG
    fr, bd = [], []
    for b in range(NB):
        lo, hi = BAND_EDGES[b], BAND_EDGES[b + 1]
        bins = np.arange(math.ceil(lo / df), math.ceil(hi / df)) * df
        bins = bins[(bins >= lo) & (bins < hi)]
        if len(bins) == 0:
            continue
        fr.append(float(bins[np.argmin(np.abs(np.log(bins / math.sqrt(lo * hi))))]))
        bd.append(b)
    return np.array(fr), np.array(bd)


_UNIT = {}


def floor_unit_power(freq):
    """(NB, F) linear band power (gate units) of a unit-amplitude cosine at each floor frequency."""
    key = tuple(np.round(freq, 6))
    if key not in _UNIT:
        t = np.arange(int(1.0 * FS)) / FS
        cols = []
        for f in freq:
            _, L = gate_band_levels(np.cos(2 * np.pi * f * t))
            cols.append(np.median(10 ** (L[:, 2:-2] / 10), axis=1))
        _UNIT[key] = np.array(cols).T
    return _UNIT[key]


def floor_amplitudes(level_db, freq):
    """Amplitudes (F,) of the floor cosines so that the gate's band levels equal level_db (NB,) where a floor exists
    (non-negative LS on powers; bands without a floor get none)."""
    from scipy.optimize import nnls
    C = floor_unit_power(freq)
    target = np.where(level_db > -200, 10 ** (np.asarray(level_db) / 10), 0.0)
    rows = np.nonzero(C.max(axis=1) > 0)[0]
    p, _ = nnls(C[rows], target[rows])
    return np.sqrt(p)


def floor_phases(n_poles):
    """Fixed phases per floor pole and channel (golden-ratio sequence: deterministic, decorrelated L/R)."""
    g = (math.sqrt(5) - 1) / 2
    k = np.arange(2 * n_poles).reshape(2, n_poles)
    return 2 * np.pi * ((k * g) % 1.0)


# ------------------------------------------------------------------------------------------------
# the stage (map over anchors in worker processes, reduce in the parent)

def _load_km(model_dir, note):
    return mdl.KeyModel.load(os.path.join(model_dir, note + ".npz"))


def job_cov(a):
    note, samples, model_dir, opts = a
    km = _load_km(model_dir, note)
    at = AnchorTracks(samples, note, km, opts["esprit_layers"], opts)
    return note, covariances(at, opts), [(bd.rate, bd.f_carrier) for bd in at.bands]


def job_rank(a):
    """Pooled relative removal cost per pole and the band errors on the ESPRIT layers."""
    note, samples, model_dir, opts, poles = a
    km = _load_km(model_dir, note)
    at = AnchorTracks(samples, note, km, opts["esprit_layers"], opts)
    r = fit_anchor_bands(at, poles, opts, removal=True)
    return note, r["rem"], r["err"], r["cnt"]


def job_final(a):
    """All 16 layers: free amplitudes (common frame), rank-1 gains, the floor levels."""
    note, samples, model_dir, opts, poles = a
    km = _load_km(model_dir, note)
    layers = list(range(1, mdl.LAYERS + 1))
    at = AnchorTracks(samples, note, km, layers, opts)
    fit = fit_anchor_bands(at, poles, opts)
    onset = np.asarray(km.onset)[np.array(layers) - 1]
    A = to_common(fit["a"], poles, onset)                                       # (16, 2, P) real-signal amplitudes
    ri = opts["reference_layer"] - 1
    lam = -poles["decay"] + 2j * np.pi * poles["freq"]
    ref_track = 0.5 * A[ri][None] * np.exp(lam[None, None, :] * onset[:, None, None])   # (16, 2, P), layer frames
    g = rank1_gains(at, poles, ref_track, opts)                                 # (16, NB)
    # floor: the residual's stationary band levels, per layer and channel, median over the layers
    lv = []
    for r in at.res:
        lv.append([stationary_floor(gate_band_levels(r[:, ch])[1]) for ch in range(2)])
    lv = np.array(lv)                                                           # (16, 2, NB)
    floor_db = np.median(lv, axis=0)
    # per-band fit quality on every layer (relative weighted error)
    rel = fit["err"] / np.maximum(fit["cnt"], 1)
    return note, dict(amp=A, gain=g, floor_db=floor_db, rel_err=rel, onset=onset)


def _pool(jobs):
    from multiprocessing import Pool
    return Pool(max(1, jobs))


def candidate_poles(cov_sum, rates, opts, log=print):
    """Per band: LS-ESPRIT at the band's maximum order on the pooled covariance; core poles only."""
    from types import SimpleNamespace
    dec, fr, per_band = [], [], []
    for b in range(NB):
        R, used = cov_sum[b]
        if used < 4:
            per_band.append(0)
            continue
        K = max_order(b, opts, len(R))
        bd = SimpleNamespace(rate=rates[b][0], f_carrier=rates[b][1])
        d, f, _ = esprit_poles(R / used, K, bd)
        keep = (band_of(f) == b) & (d < opts["max_decay"])
        d = np.clip(d[keep], opts["min_decay"], None)
        dec.append(d)
        fr.append(f[keep])
        per_band.append(int(keep.sum()))
    log("candidate poles per band: " + " ".join(str(k) for k in per_band))
    return poles_dict(np.concatenate(dec), np.concatenate(fr))


def run(notes, samples, model_dir, opts, jobs=4, log=print):
    """The whole class G analysis over `notes` (normally all 30 anchors). Returns (poles, per-anchor results, info)."""
    import time
    t0 = time.time()
    info = {}
    # 1. pooled covariances (ESPRIT layers)
    cov_sum, rates = None, None
    with _pool(jobs) as pool:
        for note, cov, rt in pool.imap_unordered(job_cov, [(n, samples, model_dir, opts) for n in notes]):
            if cov_sum is None:
                cov_sum, rates = [[R.copy(), u] for R, u in cov], rt
            else:
                assert np.allclose(rt, rates), "track rates differ between anchors"
                for b, (R, u) in enumerate(cov):
                    cov_sum[b][0] += R
                    cov_sum[b][1] += u
    info["tracks_per_band"] = [int(u) for _, u in cov_sum]
    log(f"covariances: {time.time() - t0:.0f} s; tracks per band " + " ".join(str(u) for _, u in cov_sum))
    # 2. candidate poles, 3. seeds, merge
    poles = candidate_poles(cov_sum, rates, opts, log)
    models = [_load_km(model_dir, n) for n in notes]
    sd, sf = string_seeds(models, opts)
    seeds = poles_dict(sd, sf, np.ones(len(sf)))
    seeds = take(seeds, np.nonzero(seeds["band"] >= 0)[0])
    poles = merge_poles(concat(poles, seeds), opts["merge_hz"])
    info["candidates"] = int(len(poles["freq"]))
    info["seeds_offered"] = int(len(sf))
    log(f"candidates {len(poles['freq'])} ({int(counted(poles, opts).sum())} counted, {int((poles['origin'] == 1).sum())} "
        f"seeds of {len(sf)})")
    # 4. pooled pruning to the budget
    rounds = opts["prune_rounds"]
    for r in range(rounds + 1):
        rem = np.zeros(len(poles["freq"]))
        err = np.zeros(NB)
        cnt = np.zeros(NB)
        with _pool(jobs) as pool:
            for note, rm, e, c in pool.imap_unordered(job_rank, [(n, samples, model_dir, opts, poles) for n in notes]):
                rem += rm
                err += e
                cnt += c
        cn = counted(poles, opts)
        n_c = int(cn.sum())
        log(f"round {r}: {n_c} counted poles, pooled relative error per band (dB): " +
            " ".join(f"{10 * math.log10(e / max(c, 1) + 1e-12):.1f}" for e, c in zip(err, cnt)) +
            f"  [{time.time() - t0:.0f} s]")
        info.setdefault("rounds", []).append(dict(counted=n_c, band_err_db=[10 * math.log10(e / max(c, 1) + 1e-12)
                                                                           for e, c in zip(err, cnt)]))
        if n_c <= opts["budget"]:
            break
        # drop a share of the excess each round (all of it in the last)
        excess = n_c - opts["budget"]
        n_drop = excess if r == rounds - 1 else int(math.ceil(excess / max(1, rounds - 1 - r)))
        idx = np.nonzero(cn)[0]
        drop = idx[np.argsort(rem[idx], kind="stable")[:n_drop]]
        keep = np.ones(len(poles["freq"]), bool)
        keep[drop] = False
        poles = take(poles, np.nonzero(keep)[0])
    info["seeds_kept"] = int(((poles["origin"] == 1) & counted(poles, opts)).sum())
    # 5. final amplitudes on every layer
    results = {}
    with _pool(jobs) as pool:
        for note, res in pool.imap_unordered(job_final, [(n, samples, model_dir, opts, poles) for n in notes]):
            results[note] = res
    info["wall_s"] = time.time() - t0
    log(f"final amplitudes: {time.time() - t0:.0f} s")
    return poles, results, info


def fill_missing_layers(values_db, valid, level_db):
    """(16, NB) dB values with gaps (valid False) filled from the nearest valid layer of the same band, moved by the
    difference of the layers' recorded levels (the body follows the strike's loudness)."""
    out = values_db.copy()
    level_db = np.asarray(level_db, float)
    for b in range(values_db.shape[1]):
        ok = np.nonzero(valid[:, b])[0]
        if len(ok) == 0:
            continue
        for l in np.nonzero(~valid[:, b])[0]:
            j = ok[np.argmin(np.abs(ok - l))]
            out[l, b] = values_db[j, b] + level_db[l] - level_db[j]
    return out


def finalize(poles, results, models, opts, form="rank1"):
    """Final class G: the counted poles (T60 >= min_t60) plus one noise-floor pole per gate band; per-anchor fields.

    Returns (glob dict for global.npz, {note: body dict})."""
    keep = np.nonzero(counted(poles, opts))[0]
    ff, fb = floor_poles() if opts.get("floor", True) else (np.zeros(0), np.zeros(0, int))
    P0 = len(keep)
    freq = np.concatenate([poles["freq"][keep], ff])
    decay = np.concatenate([poles["decay"][keep], np.zeros(len(ff))])
    band = np.concatenate([poles["band"][keep], fb]).astype(np.int16)
    kind = np.concatenate([np.where(poles["origin"][keep] == 1, 1, 0), np.full(len(ff), 2)]).astype(np.int8)
    order = np.lexsort((freq, kind == 2))                   # body and seed poles by frequency, then the floor poles
    glob = dict(freq=freq[order], decay=decay[order], band=band[order], kind=kind[order], band_edges=BAND_EDGES,
                velocity=np.array(form), ref_layer=np.array(opts["reference_layer"]))
    ph = floor_phases(len(ff))
    out = {}
    for note, r in results.items():
        km = models[note]
        level = np.asarray(km.meta["strings_info"]["layer_level_db"], float)
        A = r["amp"][:, :, keep]                                               # (16, 2, P0)
        # layers where a band had no active frame (all zero): filled from the nearest layer, scaled by the level
        pb = poles["band"][keep]
        nz = np.zeros((mdl.LAYERS, NB), bool)
        for b in range(NB):
            sel = pb == b
            if sel.any():
                nz[:, b] = np.abs(A[:, :, sel]).max(axis=(1, 2)) > 0
        for b in range(NB):
            sel = np.nonzero(pb == b)[0]
            ok = np.nonzero(nz[:, b])[0]
            if len(sel) == 0 or len(ok) == 0:
                continue
            for l in np.nonzero(~nz[:, b])[0]:
                j = ok[np.argmin(np.abs(ok - l))]
                A[l][:, sel] = A[j][:, sel] * 10 ** ((level[l] - level[j]) / 20)
        g = np.asarray(r["gain"], float)                                       # (16, NB) real
        gvalid = np.isfinite(g) & (g > 1e-6)
        gvalid[opts["reference_layer"] - 1] = True
        gdb = np.where(gvalid, 20 * np.log10(np.maximum(np.abs(g), 1e-6)), 0.0)
        gdb = fill_missing_layers(gdb, gvalid, level)
        gdb[opts["reference_layer"] - 1] = 0.0
        # noise floor, per channel (velocity independent: the same in every layer)
        fa = np.stack([floor_amplitudes(r["floor_db"][ch], ff) * np.exp(1j * ph[ch]) for ch in range(2)]) \
            if len(ff) else np.zeros((2, 0), complex)                                        # (2, F)
        Af = np.broadcast_to(fa[None], (mdl.LAYERS, 2, len(ff)))
        amp = np.concatenate([A, Af], axis=2)[:, :, order]
        out[note] = dict(amp=amp, gain_db=gdb, floor_db=np.asarray(r["floor_db"]),
                         gain_negative=np.array(int(np.sum(np.nan_to_num(g, nan=1.0) < 0))),
                         rel_err=np.asarray(r["rel_err"]))
    return glob, out


def save(model_dir, glob, per_anchor, meta):
    """Writes global.npz and the g_ fields of every anchor's npz (other classes untouched)."""
    import json
    g = dict(glob)
    g["meta"] = np.array(json.dumps(meta, sort_keys=True))
    tmp = os.path.join(model_dir, "global.tmp.npz")
    np.savez_compressed(tmp, **g)
    os.replace(tmp, os.path.join(model_dir, "global.npz"))
    for note, d in per_anchor.items():
        path = os.path.join(model_dir, note + ".npz")
        km = mdl.KeyModel.load(path)
        km.body = dict(d)
        km.save(path)
