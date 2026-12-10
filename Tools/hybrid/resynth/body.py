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
    decomposition per band, LS-ESPRIT at the band's maximum order. A second pass on the segments from `tail_start`
    (bands below tail_max_hz) finds the slow modes that the strong early modes hide (C6's 79-800 Hz bands decay at
    T60 3-4 s behind 1 s modes); only its new poles are added (novel(): not within half the mean bandwidth of an
    existing pole of similar decay).
 4. Undamped strings: the string modes of the anchors from `seed_key` up (F#6 .. C8) with T60 >= seed_t60 are seeded
    into their bands (merged into an ESPRIT pole closer than `merge_hz`); they compete with the ESPRIT poles in the
    pooled pruning, so a seed is kept only if the pooled fit confirms it.
 5. Pooled pruning to the budget: weighted LS amplitudes for every anchor x esprit layer x channel; the removal cost
    of pole i in one track is |a_i|^2 / (G^-1)_ii (exact for a single removal); summed over tracks relative to each
    track's weighted energy, so every recording counts alike; poles with T60 < min_t60 are class K (B6) and are not
    counted; the least important counted poles are dropped in rounds of at most `prune_share` of them (refit in
    between; a one-shot drop removed whole bands whose near-twin poles each looked dispensable) until `budget`
    remain. Near-duplicates (closer than merge_hz with decays within a factor 2) are merged first. Optional extra
    ESPRIT passes per register (`registers`) were measured worse (denser close poles: ill-conditioned LS) and are off.
 6. Per-anchor amplitudes on the final pole set, weighted LS per layer and channel and band (the band's core poles
    and its neighbours' poles inside its skirts as nuisance columns; the core amplitudes are kept). The fast poles
    (T60 < min_t60) take part in the fit, so the attack does not bias the slow amplitudes, and are dropped after it.
    Weights: 1 / (envelope + floor) on frames 6 dB above the floor (relative error, as the strings), plus the noise
    frames after the active span (at least margin_seconds), so a soft layer's short fit cannot ring on past it.
 7. Band gains in the gate's own domain: plain LS projects only the coherent part of the residual and leaves every
    band 1-10 dB under the recording's band level (the measured lesson), so a real gain per layer and band (shared by
    the channels; 0 allowed) is fitted by grid search on the gate's mean |dB| error over its attack, early and
    late windows and masked cells, with the strings model in the same STFT frames (power = P0 + g P1 + g^2 P2).
 8. The room's noise floor: the gate's floor is the 5th percentile of the whole file, which the recordings' fade-out
    puts 13-17 dB under their stationary room noise, so the gate scores cells that hold only that noise (C4's 62-157
    Hz bands from 1 s on, C6 v8 from 0.5 s). One undamped cosine per gate band (the gate STFT bin nearest the band's
    geometric centre, kind 2, decay 0) carries it; its band power is fitted jointly with the gains (start: the
    residual's stationary level). It belongs to the note, not the strike: the engine must play it as a background
    that does not add up per strike.
    B6: off by default (`floor`; undamped cosines on the gate's own bins, and the instrument is clean). The gain
    fit of 7 instead compares model + the recording's measured stationary hiss (room.hiss_levels, not rendered)
    with the recording (`gain_hiss`), over the attack window too (`gain_attack`).
 9. Velocity, both forms are stored: free complex amplitudes per layer (amp, all 16, gains applied) and the rank-1
    form (amp_ref: layer v12's LS amplitudes, x a real gain per layer and band, gain_db, fitted as in 7 on them). The
    renderer uses the form named in the global file (`velocity`), chosen by measurement (plan 2.3's rule): free4
    since B6.
10. B6, the room and the T60 cap (room_and_cap, resynth/room.py), right after the candidates are merged: spectral
    lines standing in the 2 s tails before the fade of most recordings (mains hum and machine lines) and long-lived
    candidates (T60 >= room_test_t60) whose line is present in >= 25 tails without following the strike (level
    slope vs the layer's level < room_slope) are the room: they become stationary nuisance columns in every fit and
    are never counted or stored. Every other pole's T60 is clipped to the strings' own late T60 envelope per band
    (room.t60_cap_table: nothing in the piano rings longer than its strings).
11. B6, the joint re-solve (joint_gains, build_model --stage joint): after class K, the band gains are refitted as in
    7 with the strings and K fixed; then K is fitted again.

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
    margin_seconds=0.3,     # weighted frames after a track's last active frame (s), at least
    fft_seconds=7.0,        # one FFT length for every anchor, so every band has one track rate and carrier
    L_seconds=0.3,          # Hankel window (s) ...
    L_max=320,              # ... at most this many samples
    order_density=0.25,     # maximum ESPRIT order per band: poles per Hz of extended band ...
    order_min=12,
    order_max=160,
    env_seconds=0.1,        # envelope smoothing for the weights (s)
    budget=1024,            # counted poles (T60 >= min_t60)
    min_t60=0.06,           # faster poles are class K (B6)
    prune_rounds_max=12,    # pruning rounds at most (the last drops the whole remaining excess) ...
    prune_share=0.12,       # ... each dropping at most this share of the counted poles
    merge_hz=0.3,
    seed_key=90,            # undamped strings from F#6 up (plan 2.3 point 4)
    seed_t60=0.3,
    seed_transpose=True,
    tail_start=0.5,         # s: a second ESPRIT pass on the segments from here (0: none) ...
    tail_max_hz=2600.0,     # ... for the bands below this (its new poles only, see novel())
    registers=(),           # key bounds of extra per-register ESPRIT passes (same bands, new poles only); () none    # also seed the +-1 semitone neighbours (unsampled undamped keys)
    ridge=1e-6,
    reference_layer=12,
    velocity="free4",       # the form the renderer plays: 'rank1' or 'free4' (both are stored per anchor); B6: free4 by
                            # measurement (gate8 with K: attack 1.89 vs 2.17, early 1.90 vs 2.36 for rank1)
    gain_t0=0.25,           # band gains: the gate's early (from gain_t0) and late windows are fitted ...
    gain_attack=True,       # ... and its attack window (0 - gain_t0) too, each window weighted alike as the gate
                            # does (B6: without it a gain fitted where a fast band has decayed blew its attack up by
                            # 30-60 dB at 5-12 kHz)
    gain_iterations=2,      # gains <-> floors alternations
    floor=False,            # one noise-floor pole per gate band (B5, rejected: undamped cosines on the gate's own
                            # bins; the instrument is clean). The code path is kept for experiments only.
    room=True,              # room lines and room poles (resynth/room.py) are stationary nuisance columns, dropped
    room_test_t60=3.0,      # s: candidates slower than this are tested for the room
    room_slope=0.35,        # dB/dB: a line whose level grows slower than this with the strike is the room's
    t60_cap=True,           # clip every pole's T60 to the strings' measured T60 envelope (room.t60_cap_table)
    gain_piano_only=False,  # band gains: only the cells where the recording is >= hiss_margin_db above its room hiss
    gain_hiss=True,         # band gains: the objective compares model + the recording's measured stationary hiss
                            # (room.hiss_levels; not rendered) with the recording, in every gated cell
    hiss_margin_db=6.0,
    gain_excess=True,       # B6 r2: band gains also see the cells the gate does not score: where the model (+ hiss)
                            # rises above the gate's own visibility threshold (50 dB under the recording's frame
                            # maximum, 10 dB over the band floor) and above the recording, the excess counts (one-sided,
                            # weighted like a gated cell of its window); a band nothing constrains keeps gain 1
    min_decay=0.05,         # 1/s: bounds of a pole's decay
    max_decay=2000.0,
    excess_hold=3,          # B6 r2: frames (21 ms hop): the excess term skips unscored cells within this many frames
                            # of a scored one (a noisy band's momentary dips; see GateFrames)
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
        """(w (L, M, 2), active (L, M, 2)). Active: frames from t_start whose 0.1 s average is 6 dB above the track's
        floor. Weight 1 / (envelope + floor) on the active frames and on the frames after them up to a margin
        (max(margin_seconds, half the active span)): there the recording is at its floor, and the weight keeps a fit
        from ringing on above it (a soft layer's short active span otherwise lets amplitudes grow without bound)."""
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
        t = band.t
        base = (t[None, :, None] >= self.opts["t_start"]) & valid[None, :, None]
        active = base & (avg > 2.0 * floor[:, None, :])
        used = active.copy()
        for l in range(L):
            for ch in range(C):
                idx = np.nonzero(active[l, :, ch])[0]
                if len(idx):
                    t1 = t[idx[-1]] + max(self.opts["margin_seconds"], 0.5 * (t[idx[-1]] - t[idx[0]]))
                    used[l, :, ch] = base[0, :, 0] & (t >= t[idx[0]]) & (t <= t1)
        w = np.where(used, 1.0 / (env + floor[:, None, :] + 1e-30), 0.0)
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


def esprit_segment(at, b, li, ch, t_from=0.0):
    """The ESPRIT segment of one track: active samples from t_from (the tail pass) or t_start to the last active
    frame, at most esprit_seconds."""
    band = at.bands[b]
    _, active = at.weights(b)
    lo, _, _, _ = band_geometry(b)
    tmax = at.opts["esprit_seconds_low"] if lo < at.opts["low_hz"] else at.opts["esprit_seconds"]
    idx = np.nonzero(active[li, :, ch] & (band.t < tmax) & (band.t >= t_from))[0]
    if len(idx) == 0:
        return None
    return at.tracks[b][li, idx[0]:idx[-1] + 1, ch]


def covariances(at, opts, t_from=0.0):
    """Per band: (R (L, L), tracks used) over this anchor's layers and channels (each track RMS-normalised), on the
    segments from t_from."""
    out = []
    for b in range(NB):
        L = hankel_len(b, opts, at.bands[b].rate)
        R = np.zeros((L, L), complex)
        used = 0
        for li in range(len(at.layers)):
            for ch in range(2):
                x = esprit_segment(at, b, li, ch, t_from)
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
    Only the span of weighted frames is used (zero weight elsewhere).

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
    any_w = np.nonzero((w > 0).any(axis=(0, 2)))[0]
    if len(any_w) == 0 or not active.any():
        return out
    i0, i1 = any_w[0], any_w[-1] + 1
    w, c, active = w[:, i0:i1], c[:, i0:i1], active[:, i0:i1]
    out["tot"] = np.sum(np.abs(w * c) ** 2 * active, axis=1)              # active frames: the normaliser
    out["all"] = np.sum(np.abs(w * c) ** 2, axis=1)
    out["err"] = out["all"].copy()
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
            out["err"][li, ch] = max(out["all"][li, ch] - float(np.real(np.vdot(a, r))), 0.0)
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
        err[b] = float(np.sum(np.where(ok, fit["err"] / np.where(ok, fit.get("all", fit["tot"]), 1.0), 0.0)))
        cnt[b] = float(ok.sum())
    return dict(a=a, rem=rem, err=err, cnt=cnt)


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


def novel(extra, base):
    """The poles of `extra` that are not already in `base`: a pole is a repeat when a base pole lies within half the
    mean -3 dB bandwidth ((s_i + s_j) / (4 pi) Hz, at least 0.3 Hz) and its decay is within a factor 2."""
    keep = []
    for i in range(len(extra["freq"])):
        f, d = extra["freq"][i], extra["decay"][i]
        tol = np.maximum(0.3, (d + base["decay"]) / (4 * np.pi))
        rep = (np.abs(base["freq"] - f) < tol) & (np.abs(np.log(np.maximum(base["decay"], 1e-6) / max(d, 1e-6)))
                                                   < math.log(2.0))
        if not rep.any():
            keep.append(i)
    return take(extra, np.array(keep, int))


def counted(poles, opts):
    """Poles counted against the budget: T60 >= min_t60, not a room pole (origin 2)."""
    return (poles["decay"] <= 6.908 / opts["min_t60"]) & (poles["origin"] != 2)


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
    passes = [0.0] + ([opts["tail_start"]] if opts.get("tail_start", 0) > 0 else [])
    return note, [covariances(at, opts, t) for t in passes], [(bd.rate, bd.f_carrier) for bd in at.bands]


def job_rank(a):
    """Pooled relative removal cost per pole and the band errors on the ESPRIT layers."""
    note, samples, model_dir, opts, poles = a
    km = _load_km(model_dir, note)
    at = AnchorTracks(samples, note, km, opts["esprit_layers"], opts)
    r = fit_anchor_bands(at, poles, opts, removal=True)
    return note, r["rem"], r["err"], r["cnt"]


def job_final(a):
    """All 16 layers: free LS amplitudes (common frame) of the counted poles; band gains and floors fitted in the
    gate's band-level domain for both velocity forms (free: per layer on its own LS amplitudes; rank1: per layer on
    the reference layer's)."""
    note, samples, model_dir, opts, poles = a
    km = _load_km(model_dir, note)
    layers = list(range(1, mdl.LAYERS + 1))
    at = AnchorTracks(samples, note, km, layers, opts)
    fit = fit_anchor_bands(at, poles, opts)
    onset = np.asarray(km.onset)[np.array(layers) - 1]
    A = to_common(fit["a"], poles, onset)                                       # (16, 2, P) real-signal amplitudes
    keep = np.nonzero(counted(poles, opts))[0]
    pc = take(poles, keep)
    Ac = A[:, :, keep]
    # floor start values: the residual's stationary band levels, median over the layers
    lv = np.array([[stationary_floor(gate_band_levels(r[:, ch])[1]) for ch in range(2)] for r in at.res])
    floor0 = np.median(lv, axis=0)                                              # (2, NB) dB
    F0 = np.where(floor0 > -200, 10 ** (floor0 / 10), 0.0) if opts.get("floor", True) else np.zeros_like(floor0)
    del at
    gf = GateFrames(samples, note, km, layers, opts)
    out = dict(amp=Ac, onset=onset, floor0_db=floor0, rel_err=fit["err"] / np.maximum(fit["cnt"], 1))
    ri = opts["reference_layer"] - 1
    for form, amps in (("free", [Ac[li] for li in range(len(layers))]), ("rank1", [Ac[ri]] * len(layers))):
        terms = [gf.body_terms(li, pc, amps[li]) for li in range(len(layers))]
        g0 = np.ones((len(layers), NB))
        e0 = gate_error(gf, terms, g0, F0)
        gains, F = fit_gate_gains(gf, terms, F0, opts)
        out[f"gain_{form}"] = gains
        out[f"floor_{form}"] = F
        out[f"err_{form}"] = (e0, gate_error(gf, terms, gains, F))
    return note, out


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


def room_and_cap(poles, notes, samples, models, opts, info, jobs, log):
    """The room (resynth/room.py): room lines and long-lived candidates whose line does not follow the strike become
    stationary nuisance poles (origin 2, decay 0: fitted, never counted, never stored); then every other pole's T60
    is clipped to the strings' measured T60 envelope."""
    from . import room
    if opts.get("room", False):
        levels = {km.note: km.meta["strings_info"]["layer_level_db"] for km in models}
        tails = room.tail_spectra(samples, notes, levels, jobs)
        lines = room.room_lines(tails)
        is_room, why = room.room_poles(poles["freq"], poles["decay"], tails, lines, opts["room_test_t60"],
                                       opts["room_slope"])
        log("room lines (Hz): " + " ".join(f"{f:.2f}" for f in lines))
        for f, t, w in why:
            log(f"room pole {f:8.2f} Hz T60 {t:6.1f} s: {w}")
        info["room_lines"] = [float(f) for f in lines]
        info["room_poles"] = [dict(freq=f, t60=t, why=w) for f, t, w in why]
        rf = np.sort(np.concatenate([lines, poles["freq"][is_room]]))
        keep_f = []
        for f in rf:
            if not keep_f or f - keep_f[-1] > 0.3:
                keep_f.append(f)
        rp = poles_dict(np.zeros(len(keep_f)), np.array(keep_f), np.full(len(keep_f), 2))
        rp = take(rp, np.nonzero(rp["band"] >= 0)[0])
        poles = concat(take(poles, np.nonzero(~is_room)[0]), rp)
    if opts.get("t60_cap", False):
        table = room.t60_cap_table(models)
        cap = room.cap_of(table, poles["freq"])
        real = poles["origin"] != 2
        before = 6.908 / np.maximum(poles["decay"], 1e-9)
        d = poles["decay"].copy()
        d[real] = np.maximum(d[real], 6.908 / cap[real])
        n = int(np.sum(real & (d > poles["decay"])))
        poles = dict(poles, decay=d)
        info["t60_cap_table"] = [float(v) for v in table]
        info["t60_capped"] = n
        log(f"T60 cap (s) per band: " + " ".join(f"{v:.1f}" for v in table) + f"; {n} poles clipped (longest "
            f"before {before[real].max():.1f} s)")
    order = np.argsort(poles["freq"], kind="stable")
    return take(poles, order)


def run(notes, samples, model_dir, opts, jobs=4, log=print, poles_cache=None):
    """The whole class G analysis over `notes` (normally all 30 anchors). Returns (poles, per-anchor results, info).
    poles_cache: an npz path; when it exists the pole set (steps 1-4) is read from it, else it is written there
    (build_model keys the file by the code and options the pole selection depends on)."""
    import time
    t0 = time.time()
    info = {}
    if poles_cache and os.path.exists(poles_cache):
        import json
        z = np.load(poles_cache, allow_pickle=False)
        poles = {k: z[k] for k in ("decay", "freq", "band", "origin")}
        info = json.loads(str(z["info"]))
        log(f"pole set from {poles_cache}: {len(poles['freq'])} poles ({int(counted(poles, opts).sum())} counted)")
        return final_amplitudes(notes, samples, model_dir, opts, poles, info, jobs, log, t0)
    # 1. pooled covariances (ESPRIT layers): over every anchor, and per register (opts["registers"]: key bounds)
    bounds = list(opts.get("registers", ()))
    groups = len(bounds) + 1 if bounds else 0

    def group_of(note):
        return int(np.searchsorted(bounds, rio.note_key(note), side="right"))

    sums, gsums, rates = None, None, None

    def add(dst, covs):
        for cs, cov in zip(dst, covs):
            for b, (R, u) in enumerate(cov):
                cs[b][0] += R
                cs[b][1] += u

    # B19: the workers' results are reduced in key order, not completion order, so the float sums (and the poles) do
    # not depend on scheduling
    with _pool(jobs) as pool:
        done = {note: (covs, rt) for note, covs, rt in
                pool.imap_unordered(job_cov, [(n, samples, model_dir, opts) for n in notes])}
    for note in sorted(done, key=rio.note_key):
        covs, rt = done[note]
        if sums is None:
            rates = rt
            sums = [[[np.zeros_like(R), 0] for R, _ in cov] for cov in covs]
            gsums = [[[[np.zeros_like(R), 0] for R, _ in cov] for cov in covs] for _ in range(groups)]
        assert np.allclose(rt, rates), "track rates differ between anchors"
        add(sums, covs)
        if groups:
            add(gsums[group_of(note)], covs)
    info["tracks_per_band"] = [[int(u) for _, u in cs] for cs in sums]
    for cs in sums:
        log(f"covariances: {time.time() - t0:.0f} s; tracks per band " + " ".join(str(u) for _, u in cs))
    # 2. candidate poles (the whole segment, and the tail pass from tail_start, which finds the slow modes that the
    # strong early modes hide; then the same per register, whose modes the loudest register hides), 3. seeds, merge
    poles = candidate_poles(sums[0], rates, opts, log)
    extra_sets = [("tail", cs) for cs in sums[1:]]
    for g in range(groups):
        extra_sets += [(f"register {g}" + (" tail" if i else ""), cs) for i, cs in enumerate(gsums[g])]
    for name, cs in extra_sets:
        extra = candidate_poles(cs, rates, opts, lambda *_: None)
        extra = take(extra, np.nonzero(BAND_EDGES[np.maximum(extra["band"], 0)] < opts["tail_max_hz"])[0])
        new = novel(extra, poles)
        log(f"{name} pass: {len(new['freq'])} new poles of {len(extra['freq'])} below {opts['tail_max_hz']:.0f} Hz")
        poles = concat(poles, new)
    models = [_load_km(model_dir, n) for n in notes]
    sd, sf = string_seeds(models, opts)
    seeds = poles_dict(sd, sf, np.ones(len(sf)))
    seeds = take(seeds, np.nonzero(seeds["band"] >= 0)[0])
    poles = merge_poles(concat(poles, seeds), opts["merge_hz"])
    if opts.get("room", False) or opts.get("t60_cap", False):
        poles = room_and_cap(poles, notes, samples, models, opts, info, jobs, log)
    info["candidates"] = int(len(poles["freq"]))
    info["seeds_offered"] = int(len(sf))
    log(f"candidates {len(poles['freq'])} ({int(counted(poles, opts).sum())} counted, {int((poles['origin'] == 1).sum())} "
        f"seeds of {len(sf)})")
    # 4. pooled pruning to the budget
    for r in range(opts["prune_rounds_max"] + 1):
        rem = np.zeros(len(poles["freq"]))
        err = np.zeros(NB)
        cnt = np.zeros(NB)
        with _pool(jobs) as pool:
            done = {note: (rm, e, c) for note, rm, e, c in
                    pool.imap_unordered(job_rank, [(n, samples, model_dir, opts, poles) for n in notes])}
        for note in sorted(done, key=rio.note_key):                   # key order: deterministic sums (B19)
            rm, e, c = done[note]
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
        # drop at most prune_share of the counted poles per round (removal costs are exact for one pole only: a
        # gradual drop lets a pole's neighbours take over before they are judged themselves)
        excess = n_c - opts["budget"]
        n_drop = min(excess, max(1, int(math.ceil(opts["prune_share"] * n_c))))
        if r == opts["prune_rounds_max"] - 1:
            n_drop = excess
        idx = np.nonzero(cn)[0]
        drop = idx[np.argsort(rem[idx], kind="stable")[:n_drop]]
        keep = np.ones(len(poles["freq"]), bool)
        keep[drop] = False
        poles = take(poles, np.nonzero(keep)[0])
    info["seeds_kept"] = int(((poles["origin"] == 1) & counted(poles, opts)).sum())
    if poles_cache:
        import json
        os.makedirs(os.path.dirname(poles_cache), exist_ok=True)
        tmp = poles_cache + ".tmp.npz"
        np.savez_compressed(tmp, info=np.array(json.dumps(info)), **poles)
        os.replace(tmp, poles_cache)
    return final_amplitudes(notes, samples, model_dir, opts, poles, info, jobs, log, t0)


def final_amplitudes(notes, samples, model_dir, opts, poles, info, jobs, log, t0):
    """Step 5: final amplitudes and band gains of every anchor on the pole set."""
    import time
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


def _fill_gains(gains, level, ref):
    """dB gains (16, NB) from linear gains with NaN where a band had no gated cell in a layer: filled from the nearest
    layer of the same band moved by the layers' recorded level difference; a zero gain is -120 dB."""
    valid = np.isfinite(gains)
    gdb = np.where(valid, 20 * np.log10(np.maximum(np.nan_to_num(gains, nan=1.0), 1e-6)), 0.0)
    return fill_missing_layers(gdb, valid, level)


def finalize(poles, results, models, opts, form="rank1"):
    """Final class G: the counted poles (T60 >= min_t60) plus one noise-floor pole per gate band; per-anchor fields.

    amp (16, 2, P): the free form, each layer's LS amplitudes x its gate-fitted band gains, floor poles from the free
    form's floors; gain_db (16, NB): the rank-1 gains on the reference layer's LS amplitudes (amp_ref holds those
    amplitudes and the rank-1 floors). Returns (glob dict for global.npz, {note: body dict})."""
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
    ri = opts["reference_layer"] - 1
    pb = poles["band"][keep]
    out = {}
    for note, r in results.items():
        km = models[note]
        level = np.asarray(km.meta["strings_info"]["layer_level_db"], float)
        A = np.asarray(r["amp"])                                                  # (16, 2, P0) LS, common frame
        gf_db = _fill_gains(r["gain_free"], level, ri)                            # (16, NB)
        gr_db = _fill_gains(r["gain_rank1"], level, ri)
        Afree = A * (10 ** (gf_db[:, pb] / 20))[:, None, :]

        def floor_amp(F):
            if not len(ff):
                return np.zeros((2, 0), complex)
            lv = np.where(F > 0, 10 * np.log10(np.maximum(F, 1e-30)), -300.0)
            return np.stack([floor_amplitudes(lv[ch], ff) * np.exp(1j * ph[ch]) for ch in range(2)])
        ffree, frank = floor_amp(r["floor_free"]), floor_amp(r["floor_rank1"])
        amp = np.concatenate([Afree, np.broadcast_to(ffree[None], (mdl.LAYERS, 2, len(ff)))], axis=2)[:, :, order]
        amp_ls = np.concatenate([A, np.zeros((mdl.LAYERS, 2, len(ff)), complex)], axis=2)[:, :, order]
        ref = np.concatenate([A[ri], frank], axis=1)[:, order]
        # the rank-1 form's reference row replaces the free table's reference layer only in amp_ref; amp_ls (analysis
        # only, not in the blob) keeps the plain LS amplitudes so the joint stage refits gains on them (no compounding)
        out[note] = dict(amp=amp, amp_ls=amp_ls, amp_ref=ref, gain_db=gr_db,
                         floor_db=np.where(r["floor_rank1"] > 0, 10 * np.log10(np.maximum(r["floor_rank1"], 1e-30)), -300.0),
                         err_free=np.asarray(r["err_free"]), err_rank1=np.asarray(r["err_rank1"]),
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
        km.meta["body_hash"] = meta.get("body_hash")          # which bank these fields belong to (B19 freshness)
        km.save(path)


# ------------------------------------------------------------------------------------------------
# band gains and the floor in the gate's own band-level domain

# B19: a finite floor (no exact zero): a band gain of 0 made its poles silent at that stored layer, and the velocity
# rule (log-magnitude between the stored layers) then silenced them for every velocity up to the next layer (C1 26 %,
# D#1 51 % of class G's energy). -60 dB keeps such a band inaudible at its layer and interpolable beside it.
GAIN_GRID_DB = np.arange(-60.0, 20.01, 0.25)


def _stft_bands(x, nb=NB):
    """Complex STFT (the gate's: 2048 / 1024, Hann, scipy defaults) restricted per band: list of (bins, frames)."""
    from scipy import signal
    f, t, Z = signal.stft(x, FS, nperseg=GATE_NPERSEG, noverlap=GATE_NPERSEG // 2)
    out = []
    for b in range(nb):
        sel = (f >= BAND_EDGES[b]) & (f < BAND_EDGES[b + 1])
        out.append(Z[sel])
    return t, out


def _band_power(zs):
    return np.array([np.sum(np.abs(z) ** 2, axis=0) for z in zs])            # (NB, frames)


class GateFrames:
    """One anchor's recordings in the gate's frames (trimmed 3 ms before the onset, high-passed as the gate does),
    the gate's mask and cell weights (early and late windows, each window's cells weighted 1 / count, per layer
    and channel), and the strings model in the same frames."""

    def __init__(self, samples, note, km, layers, opts, strike=False):
        self.layers = list(layers)
        n = int(round(gate_seconds(note) * FS))
        self.n = n
        pre = int(0.003 * FS)
        self.R, self.mask, self.wt, self.recs, self.offs = [], [], [], [], []
        self.T, self.wx = [], []                                                # excess term (gain_excess)
        self.ZS = []
        s = km.strings
        hiss = None
        if opts.get("gain_piano_only", False) or opts.get("gain_hiss", False):
            from . import room
            hiss = room.hiss_levels(samples, note)                             # (16, 2, NB) dB
        self.H = []                                                             # (L) x (2, NB) linear hiss power
        for l in self.layers:
            x, on = rio.load_layer(samples, note, l)
            start = max(0, on - pre)
            full = x[start:]
            rec = full[:n]
            if len(rec) < n:
                rec = np.concatenate([rec, np.zeros((n - len(rec), 2))])
            d = float(km.onset[l - 1])
            off = (on - start) / FS                                             # onset within the trimmed file (s)
            y = mdl.synth(s["freq"], s["decay"], s["amp"][l - 1], n, t_start=d, t0=off - d)
            if strike:                                                          # class K in the fixed part (B6)
                y = y + mdl.render_strike(km, rio.layer_centre_velocity(l), n, off - d)
            Rl, Ml, Wl, ZSl, Tl, WXl = [], [], [], [], [], []
            for ch in range(2):
                _, F = gate_band_levels(full[:, ch])
                gfloor = np.percentile(F, 5, axis=1)
                t, zr = _stft_bands(rec[:, ch])
                R = 10 * np.log10(_band_power(zr) + 1e-14)
                m = (R > R.max(axis=0, keepdims=True) - 50) & (R > gfloor[:, None] + 10)
                if hiss is not None and opts.get("gain_piano_only", False):
                    h = hiss[l - 1, ch]
                    m &= R >= np.where(np.isfinite(h), h, -1e9)[:, None] + opts["hiss_margin_db"]
                w = np.zeros(R.shape)
                wx = np.zeros(R.shape)
                gate_m = (R > R.max(axis=0, keepdims=True) - 50) & (R > gfloor[:, None] + 10)
                if opts.get("excess_hold", 0) > 0:
                    # a cell counts as unscored only when the recording stays under the gate's threshold for
                    # +-excess_hold frames: a momentary dip of a noisy band inside its scored span is not the
                    # recording's end, and charging the model there for not following the dip cut G in low bands
                    from scipy.ndimage import maximum_filter1d
                    k = int(opts["excess_hold"])
                    gate_m = gate_m | maximum_filter1d(gate_m.astype(np.uint8), 2 * k + 1, axis=1).astype(bool)
                wins = ((0.0, opts["gain_t0"]),) if opts.get("gain_attack", False) else ()
                for t0, t1 in wins + ((opts["gain_t0"], 1.0), (1.0, 1e9)):
                    sel = (t >= t0) & (t < t1)
                    cnt = (m[:, sel]).sum()
                    if cnt:
                        w[:, sel] = m[:, sel] / cnt
                    if opts.get("gain_excess", False):
                        # cells the gate does not score, weighted as one gated cell of the window (at least one per
                        # frame when the window has none)
                        wx[:, sel] = (~gate_m[:, sel]) / max(int(cnt), int(sel.sum()))
                # the level the model must not exceed in an unscored cell: the recording, or the gate's threshold
                T = np.maximum(R, np.maximum(R.max(axis=0, keepdims=True) - 50, gfloor[:, None] + 10))
                _, zs = _stft_bands(y[:, ch])
                Rl.append(R), Ml.append(m), Wl.append(w), ZSl.append(zs), Tl.append(T), WXl.append(wx)
            self.t = t
            if hiss is not None and opts.get("gain_hiss", False):
                h = hiss[l - 1]
                self.H.append(np.where(np.isfinite(h), 10 ** (np.nan_to_num(h, nan=-300.0) / 10), 0.0))
            else:
                self.H.append(np.zeros((2, NB)))
            self.R.append(Rl), self.mask.append(Ml), self.wt.append(Wl), self.ZS.append(ZSl)
            self.T.append(Tl), self.wx.append(WXl)
            self.offs.append(off)
        self.onset = np.asarray(km.onset)

    def body_terms(self, li, poles, A):
        """(P0, P1, P2) per channel, (NB, frames) each: the band power of strings + all body poles is
        P0 + g P1 + g^2 P2 when band b's own body poles are scaled by g (the others at 1). A: (2, P) common frame."""
        l = self.layers[li]
        d = float(self.onset[l - 1])
        off = self.offs[li]
        yb = []
        for b in range(NB):
            sel = poles["band"] == b
            yb.append(mdl.synth(poles["freq"][sel], poles["decay"][sel], A[:, sel], self.n, t_start=d, t0=off - d)
                      if sel.any() else None)
        out = []
        for ch in range(2):
            zs = self.ZS[li][ch]
            zb = [None if y is None else _stft_bands(y[:, ch])[1] for y in yb]
            ztot = [zs[b].copy() for b in range(NB)]
            for z in zb:
                if z is None:
                    continue
                for b in range(NB):
                    ztot[b] = ztot[b] + z[b]
            P0, P1, P2 = (np.zeros((NB, len(self.t))) for _ in range(3))
            for b in range(NB):
                if zb[b] is None:
                    P0[b] = np.sum(np.abs(ztot[b]) ** 2, axis=0)
                    continue
                zf = ztot[b] - zb[b][b]
                P0[b] = np.sum(np.abs(zf) ** 2, axis=0)
                P1[b] = 2 * np.sum(np.real(np.conj(zf) * zb[b][b]), axis=0)
                P2[b] = np.sum(np.abs(zb[b][b]) ** 2, axis=0)
            out.append((P0, P1, P2))
        return out


def _objective(P0, P1, P2, F, R, w, g, T=None, wx=None):
    """sum w |10 log10(P0 + g P1 + g^2 P2 + F) - R| for every gain in g (G,) -> (G,); with T and wx also
    sum wx max(0, 10 log10(...) - T) (the excess in the cells the gate does not score)."""
    P = P0[None] + g[:, None] * P1[None] + (g ** 2)[:, None] * P2[None] + F
    M = 10 * np.log10(np.maximum(P, 1e-14))
    out = np.sum(w[None] * np.abs(M - R[None]), axis=-1)
    if T is not None and wx is not None and wx.any():
        out = out + np.sum(wx[None] * np.maximum(M - T[None], 0.0), axis=-1)
    return out


def _pick(obj, grid_db):
    """Index of the best gain; ties (a flat objective: nothing constrains the band) go to the gain nearest 0 dB."""
    best = np.flatnonzero(obj <= obj.min() + 1e-12 * max(1.0, abs(obj.min())))
    return int(best[np.argmin(np.abs(grid_db[best]))])


def fit_gate_gains(gf, terms, floor_init, opts):
    """Band gains (L, NB) and the floor powers (2, NB) minimising the gate's weighted |dB| error (early and late
    windows) over the layers; alternating gains (shared by the channels) and floors (shared by the layers)."""
    L = len(gf.layers)
    g_lin = 10 ** (GAIN_GRID_DB / 20)
    gains = np.ones((L, NB))
    F = np.array(floor_init, float)                                            # (2, NB) linear power
    fgrid = 10 ** (np.arange(-12.0, 12.01, 0.5) / 10)
    excess = opts.get("gain_excess", False) and bool(getattr(gf, "wx", None))
    for _ in range(opts["gain_iterations"]):
        for li in range(L):
            for b in range(NB):
                if not excess and not any(gf.wt[li][ch][b].any() for ch in range(2)):
                    gains[li, b] = np.nan
                    continue
                obj = np.zeros(len(g_lin))
                for ch in range(2):
                    P0, P1, P2 = terms[li][ch]
                    obj += _objective(P0[b], P1[b], P2[b], F[ch, b] + gf.H[li][ch, b], gf.R[li][ch][b],
                                      gf.wt[li][ch][b], g_lin,
                                      gf.T[li][ch][b] if excess else None, gf.wx[li][ch][b] if excess else None)
                gains[li, b] = g_lin[_pick(obj, GAIN_GRID_DB)] if excess else g_lin[int(np.argmin(obj))]
        for ch in range(2):
            for b in range(NB):
                if F[ch, b] <= 0:
                    continue
                cand = F[ch, b] * fgrid
                obj = np.zeros(len(cand))
                for li in range(L):
                    if not gf.wt[li][ch][b].any() or not np.isfinite(gains[li, b]):
                        continue
                    P0, P1, P2 = terms[li][ch]
                    g = gains[li, b]
                    base = P0[b] + g * P1[b] + g * g * P2[b]
                    Pm = base[None] + cand[:, None] + gf.H[li][ch, b]
                    obj += np.sum(gf.wt[li][ch][b][None] * np.abs(10 * np.log10(np.maximum(Pm, 1e-14))
                                                                   - gf.R[li][ch][b][None]), axis=-1)
                if obj.any():
                    F[ch, b] = cand[int(np.argmin(obj))]
    return gains, F


def joint_gains(samples, note, km, glob, opts):
    """B6's joint re-solve, the class G half (block coordinate): the band gains refitted in the gate's domain
    (fit_gate_gains: attack, early and late windows, hiss-aware) with the strings AND class K fixed, on the stored
    amplitudes and poles, in the form the renderer plays. rank1: new gain_db (16, NB) on amp_ref; free4: a gain per
    band on each of the layers 4, 8, 12, 16 of amp, applied to them (the other layers keep theirs; free4 does not
    read them). Returns (dict of the updated body fields, (objective before, after))."""
    opts = dict(DEFAULTS, **(opts or {}))
    form = str(glob["velocity"])
    layers = list(range(1, mdl.LAYERS + 1)) if form == "rank1" else [4, 8, 12, 16]
    gf = GateFrames(samples, note, km, layers, opts, strike=True)
    sel = np.asarray(glob["kind"]) != 2
    poles = dict(freq=np.asarray(glob["freq"])[sel], decay=np.asarray(glob["decay"])[sel],
                 band=np.asarray(glob["band"])[sel].astype(int))
    F0 = np.zeros((2, NB))
    if form == "rank1":
        A = np.asarray(km.body["amp_ref"])[:, sel]
        terms = [gf.body_terms(li, poles, A) for li in range(len(layers))]
        e0 = gate_error(gf, terms, 10 ** (np.asarray(km.body["gain_db"]) / 20), F0)
        gains, _ = fit_gate_gains(gf, terms, F0, opts)
        level = np.asarray(km.meta["strings_info"]["layer_level_db"], float)
        gdb = _fill_gains(gains, level, int(glob["ref_layer"]) - 1)
        return dict(gain_db=gdb), (e0, gate_error(gf, terms, 10 ** (gdb / 20), F0))
    amp = np.array(km.body["amp"])
    pb = np.asarray(glob["band"]).astype(int)
    if "amp_ls" in km.body:
        # B6 r2: the gains are refitted on the plain LS amplitudes (absolute, bounded by the gain grid), not multiplied
        # onto the previous pass's (the compounding put up to +40 dB into bands the gate does not score)
        base = np.asarray(km.body["amp_ls"])
        terms = [gf.body_terms(li, poles, base[l - 1][:, sel]) for li, l in enumerate(layers)]
        cur = np.ones((len(layers), NB))
        for li, l in enumerate(layers):
            for b in range(NB):
                i = np.nonzero(sel & (pb == b) & (np.abs(base[l - 1]).max(axis=0) > 0))[0]
                if len(i):
                    j = i[np.argmax(np.abs(base[l - 1][:, i]).max(axis=0))]
                    ch = int(np.argmax(np.abs(base[l - 1][:, j])))
                    cur[li, b] = abs(amp[l - 1][ch, j]) / abs(base[l - 1][ch, j])
        e0 = gate_error(gf, terms, cur, F0)
    else:
        base = amp
        terms = [gf.body_terms(li, poles, amp[l - 1][:, sel]) for li, l in enumerate(layers)]
        e0 = gate_error(gf, terms, np.ones((len(layers), NB)), F0)
    gains, _ = fit_gate_gains(gf, terms, F0, opts)
    gains = np.where(np.isfinite(gains), gains, 1.0)                           # no gated cell: unchanged
    e1 = gate_error(gf, terms, gains, F0)
    for li, l in enumerate(layers):
        g = np.where(sel, gains[li][np.clip(pb, 0, NB - 1)], 1.0)
        amp[l - 1] = base[l - 1] * g[None, :]
    return dict(amp=amp), (e0, e1)


def gate_error(gf, terms, gains, F):
    """The weighted |dB| objective summed over layers and channels (information)."""
    tot = 0.0
    for li in range(len(gf.layers)):
        for ch in range(2):
            P0, P1, P2 = terms[li][ch]
            g = np.nan_to_num(gains[li], nan=1.0)[:, None]
            P = P0 + g * P1 + g * g * P2 + (F[ch] + gf.H[li][ch])[:, None]
            M = 10 * np.log10(np.maximum(P, 1e-14))
            tot += float(np.sum(gf.wt[li][ch] * np.abs(M - gf.R[li][ch])))
            if getattr(gf, "wx", None):
                tot += float(np.sum(gf.wx[li][ch] * np.maximum(M - gf.T[li][ch], 0.0)))
    return tot / max(1, 2 * len(gf.layers))
