"""
Class K (strike modes) analysis, plan section 2.4 (B6): what the strings (S) and the body bank (G) do not explain in
the first few hundred milliseconds - the hammer and action knock, the key bottom, and the strings' build-up.

    from resynth import strike
    # driven by Tools/hybrid/build_model.py --stage strike (one anchor per worker process)

Time base. K's clock starts `pre` (2 ms) before each layer's onset (the gate's 1 % crossing, where the S and G modes
start). Mode i starts at delay_i on that clock (0.25 ms steps), the same for every layer:

    x_ch(t) = Re B_ch,i exp(lambda_i (t - t_i)),  t >= t_i,  t_i = onset(v) - pre + delay_i  (common frame)

B is the complex amplitude at the mode's own start, stored per layer (all 16 since B6; `layers`) and channel. Between
layer centres the renderers blend it as every class (B19, model.strike_modes / PianoModel::strikeAmplitudeAt):
log-magnitude linear and the shortest arc in the anchor's common frame (the strike frame moves with the onset, up to
19 ms between layers: a complex-linear blend in it swung K against S and G by +-7 dB per velocity step); below layer 1
the SFZ gain (model.sfz_gain). The fit itself (16 stored layers = the fitted layers) is the identity at the centres, so
model.strike_weights' rule only matters for the experiments with fewer stored layers. The plan's 4 stored layers
(4, 8, 12, 16) were measured too few: the residual a K mode fits is not smooth in velocity, so interpolating four
independent fits left the in-between layers at attack 3.0-3.6 dB (1.8-2.1 at the stored ones; C3 over all 16 layers),
and one fit through the linear rule over all 16 layers only evened the two out (C6: 3.27 dB mean either way); with 16
stored layers C6's layers 5-15 went from 3.5 to 2.6 dB. joint_solve keeps the general rule (stored layers <
fitted layers) for experiments.

Steps per anchor:
 1. Residual r = recording - S - G (G in the form the renderer plays, at the layer's centre velocity), all 16 layers
    (fit_layers), from -pre to fit_end, in the layer's own frame: phase exact (model.synth). Onset groups and ESPRIT
    use layers 4, 8, 12, 16 (esprit_layers).
 2. Onset groups (at most two): g1 = the S start (delay = pre), where the string build-up and the hammer contact
    begin; g2 = the largest rise of the recordings' log envelope (pooled over the layers) later than g1 + 1 ms
    and within 40 ms, if it rises >= group_rise_db (the strike after the action noise at soft layers, or the key
    bottom); ESPRIT runs on the segment from each group's start and its poles are offered at that start.
 3. Candidates: (a) ESPRIT poles of the residual in n_bands log-spaced sub-bands (30 Hz - 16 kHz; band extraction as
    strings.Band, at least 60 Hz wide so the low bands have enough samples), pooled over the 8 tracks (each RMS-
    normalised), segments [g, seg_end], T60 within [t60_min, t60_max]; (b) build-up companions: for every string
    partial within comp_db of the key's strongest early partial, modes at the partial's dominant pole with the decay
    increased by each of `companions` (1/s; 0 = the pole itself, a correction of a fast string mode's back-
    extrapolated start), starting with the strings, T60 within [t60_min, t60_max]: with a negative amplitude they
    make the partial rise from zero, B (1 - exp(-sigma t)), instead of starting at its fitted level - the strings
    are fitted from 20 ms and would otherwise be extrapolated back to the onset as a step (measured: the model's
    unclipped peak 9.4 dB over the recording at A7 V124, a broadband click in the first gate frame).
    (c) B6 r2 (gcomp_n > 0): the same companions for the class G poles with the most energy in the first td_end s.
 4. Weighted LS in the gate's own bands: per third-octave band (31 Hz - 16 kHz, the gate's 27), the residual's band
    track (strings.Band extraction) of every layer and channel against the candidates' band images (closed form,
    band_image: exact for a truncated exponential starting at its delay; 2 real columns per complex amplitude). Weights
    1 / (e_rec + res_weight e_res + floor): e = the band's running envelope (max then mean over env_ms) of the
    recording and of the S + G residual, floor dyn_db under the band's peak and dyn_global_db under the loudest band.
    So every band counts by its relative error (the gate scores band levels in dB) and a cell where S + G is far too
    loud weighs about 1, not its ratio. Two additions for the waveform's first 50 ms (C4 of B6): a second weight
    relative to the broadband envelope (abs_weight; the loud bands then count by their absolute error too, combined
    as sqrt(w_band^2 + (abs_weight w_broad)^2)), and a factor early_boost on the first early_s after the onset.
    (A time-domain LS with an LPC whitener was tried first: its 40 dB weight range misplaced the low bands and the
    unweighted error grew by 20-30 dB.)
 4b. B6 r2, the waveform's first 50 ms (td_weight > 0): a time-domain LS term on the S + G residual's waveform over
    K's clock [0, pre + td_end), added to every track's normal equations (BandSystem.set_time_domain). Measured
    cause of the first-50-ms level misses: the gate's 1 % onset, where S and G switch on, precedes the hammer's strike
    by 1-17 ms (C2: 5-8 ms on every layer, A0 up to 17, C6 v1-v6 7-17), and S is fitted from 20 ms, so its modes (and
    G's) ring at full level before the strike; K has to cancel them there, and the gate's 46 ms band levels cannot see
    whether it did. The strongest class G poles get build-up companions too (3c, gcomp_n). Measured on A7, A4, C6, C2
    x v12, v16 (peak and RMS of the first 50 ms vs the recording, both channels): neither 4/8 within +-1.5 dB (worst
    +3.77, A4); td_weight 1: 6/8 (+2.24); 4: 7/8 (A4 v12 R +1.73); 16 on A4: 2/2 (+1.40); 4 with gcomp_n 16: 8/8
    (+1.34), the gate's 1/3-octave means unchanged (attack 1.98 -> 1.99, early 2.52 -> 2.54) and A4's attack better
    (v12 1.78 -> 1.55).
 5. Per channel one LS for the stored layers' amplitudes through the velocity rule (joint_solve: every fitted layer's
    normal equations, combined by its rule weights). Pooled relative removal cost of each candidate (exact for a
    single removal, from the 2S x 2S blocks of the inverse), pruning in rounds of at most prune_share until the budget
    remains; final amplitudes per stored layer and channel.
 Budget: 64 modes, or for keys from treble_key up 64 + the string budget the key leaves unused (S <= 320), at most 128.

Deterministic: no random numbers; single-threaded BLAS in the workers.
"""

import math
import os

import numpy as np
from scipy import fft as sfft

from . import io as rio
from . import model as mdl
from .strings import Band

FS = rio.FS
STEP = 0.00025                       # delay quantum (s): u8 steps of 0.25 ms in the blob

DEFAULTS = dict(
    layers=tuple(range(1, 17)),     # the stored layers (B6: all 16; the plan's 4 were measured too few)
    fit_layers=tuple(range(1, 17)),  # the layers fitted through the velocity rule (joint_solve)
    esprit_layers=(4, 8, 12, 16),    # the layers whose residuals give the onset groups and ESPRIT candidates
    pre=0.002,              # s before the onset where K's clock starts
    seg_end=0.300,          # ESPRIT segment end (s after the onset)
    fit_end=0.500,          # amplitude LS window end (s after the onset)
    t60_min=0.003,
    t60_max=0.600,
    budget=64,
    budget_max=128,
    string_budget=320,
    treble_key=78,          # F#5: from here up the unused string budget moves to K
    n_bands=16,
    f_lo=30.0,
    f_hi=16000.0,
    band_min_hz=60.0,       # extraction half-width at least this (Hz), for enough track samples
    order=14,               # ESPRIT order per band (at most)
    L_frac=0.4,             # Hankel window: this share of the track length
    dyn_db=45.0,            # per band: relative weighting saturates this far under the band's peak ...
    dyn_global_db=60.0,     # ... and this far under the loudest band's peak
    env_ms=3.0,
    group_rise_db=6.0,
    group_max=0.040,
    companions=(0.0, 60.0, 250.0, 1000.0),   # 1/s added to a partial's decay (0: a same-pole correction)
    comp_db=-45.0,
    res_weight=1.0,         # weight denominator: recording envelope + res_weight x residual envelope
    abs_weight=6.0,         # > 0: add a weight relative to the broadband envelope (absolute error of loud bands)
    early_boost=4.0,        # weight factor on the first early_s after the onset (the build-up; C4 measures 50 ms)
    early_s=0.025,
    prune_share=0.25,
    ridge=1e-7,
    td_weight=4.0,          # B6 r2: > 0 adds a time-domain LS term on the first td_end s of the waveform (C4 of B6:
                            # the level and peak of the first 50 ms), weighted relative to the band terms (see
                            # BandSystem.set_time_domain)
    td_end=0.050,           # s after the onset (K's clock: + pre)
    energy_bound=4.0,       # B19: per layer and channel, the K modes' own energies over the fit window (each mode
                            # alone, summed) may not exceed this x the larger of the recording's and the S + G
                            # residual's energy there; above it the ridge grows x10 per step. Near-collinear modes
                            # (companions of one pole, ESPRIT poles beside them) otherwise cancel each other at
                            # amplitudes of 10^2-10^4 x the recording (A1 layer 1: 828-4027 against a 0.09 peak)
    gcomp_n=16,             # B6 r2: > 0 also offers build-up companions of the class G poles that carry the most
                            # energy in the first td_end s (this many poles; same added decays as `companions`): G
                            # starts at the layer onset (the gate's 1 % crossing), up to 17 ms before the strike
)


# ------------------------------------------------------------------------------------------------
# data

def budget_for(km, opts):
    n_s = len(km.strings["freq"])
    if km.key >= opts["treble_key"]:
        return int(min(opts["budget_max"], opts["budget"] + max(0, opts["string_budget"] - n_s)))
    return int(opts["budget"])


def body_modes(km, glob, velocity):
    """(freq, decay, amp (2, P), onset) of class G as the renderer plays it (no noise-floor poles)."""
    if glob is None or "amp" not in km.body:
        return np.zeros(0), np.zeros(0), np.zeros((2, 0), complex), 0.0
    A, ob = km.body_amplitudes(glob, velocity)
    sel = np.asarray(glob["kind"]) != 2
    return np.asarray(glob["freq"])[sel], np.asarray(glob["decay"])[sel], A[:, sel], ob


def layer_data(samples, note, km, glob, layer, opts):
    """(recording, S + G model) of one layer, (n, 2), K's clock: sample 0 = the layer onset - pre."""
    pre = int(round(opts["pre"] * FS))
    n = pre + int(round(opts["fit_end"] * FS))
    x, on = rio.load_layer(samples, note, layer)
    xp = np.concatenate([np.zeros((pre, 2)), x, np.zeros((n, 2))])
    rec = xp[on:on + n]                                   # xp index on + pre is the onset
    d = float(km.onset[layer - 1])
    t0 = pre / FS - d                                     # sample m <-> common time m / FS - t0
    s = km.strings
    y = mdl.synth(s["freq"], s["decay"], s["amp"][layer - 1], n, t_start=d, t0=t0)
    fb, db, Ab, ob = body_modes(km, glob, rio.layer_centre_velocity(layer))
    if len(fb):
        y = y + mdl.synth(fb, db, Ab, n, t_start=ob, t0=t0)
    return rec, y


def envelope(x, ms):
    k = max(1, int(round(ms * 1e-3 * FS)))
    return np.sqrt(np.maximum(np.convolve(x ** 2, np.ones(k) / k, "same"), 0.0))


# ------------------------------------------------------------------------------------------------
# onset groups and candidates

def onset_groups(recw, opts):
    """Start times (samples on K's clock) of the onset groups, from the recordings' log envelopes (list of (n, 2))."""
    pre = int(round(opts["pre"] * FS))
    g1 = pre
    E = 0.0
    for x in recw:
        for ch in range(2):
            e = 20 * np.log10(envelope(x[:, ch], 1.0) + 1e-12)
            E = E + (e - e.max())
    E = E / (2 * len(recw))
    h = int(0.001 * FS)
    lo, hi = g1 + h, pre + int(opts["group_max"] * FS)
    rise = E[lo + h:hi + h] - E[lo - h:hi - h]
    i = int(np.argmax(rise))
    groups = [g1]
    if rise[i] >= opts["group_rise_db"]:
        q = int(round(STEP * FS))
        g2 = int(round((lo + i) / q)) * q
        if g2 - g1 > h:
            groups.append(g2)
    return groups, float(rise[i])


def band_layout(opts):
    e = opts["f_lo"] * (opts["f_hi"] / opts["f_lo"]) ** (np.arange(opts["n_bands"] + 1) / opts["n_bands"])
    return e


def esprit_candidates(res, start, opts):
    """ESPRIT poles (decay, freq) of the residuals (list of (n, 2)) on [start, onset + seg_end], per sub-band."""
    from .body import hankel_cov
    pre = int(round(opts["pre"] * FS))
    stop = pre + int(round(opts["seg_end"] * FS))
    NT = stop - start
    N = rio.fast_len(NT + int(0.1 * FS))
    X = [sfft.fft(r[start:stop], N, axis=0) for r in res]
    edges = band_layout(opts)
    smax = 6.908 / opts["t60_min"]
    smin = 6.908 / opts["t60_max"]
    dec, fr = [], []
    for b in range(opts["n_bands"]):
        lo, hi = edges[b], edges[b + 1]
        fc = 0.5 * (lo + hi)
        h = max(0.5 * (hi - lo) / 0.65, opts["band_min_hz"])
        band = Band(fc, h, N, NT)
        valid = band.t < NT / FS
        tracks = []
        for x in X:
            tr = band.extract(x)[valid]
            for ch in range(2):
                tracks.append(tr[:, ch])
        m = len(tracks[0])
        L = int(max(6, min(m - 4, round(opts["L_frac"] * m))))
        R = np.zeros((L, L), complex)
        for c in tracks:
            c = c / (math.sqrt(np.mean(np.abs(c) ** 2)) + 1e-30)
            R += hankel_cov(c, L)
        K = int(min(L - 2, opts["order"]))
        if K < 1:
            continue
        w, U = np.linalg.eigh(R)
        U = U[:, np.argsort(w)[::-1][:K]]
        Phi = np.linalg.lstsq(U[:-1], U[1:], rcond=None)[0]
        p = np.linalg.eigvals(Phi)
        lam = np.log(p.astype(complex) + 1e-300) * band.rate
        d = -lam.real
        f = band.f_carrier + lam.imag / (2 * np.pi)
        ok = (f >= lo) & (f < hi) & (d >= smin) & (d <= smax)
        dec.append(d[ok])
        fr.append(f[ok])
    return np.concatenate(dec) if dec else np.zeros(0), np.concatenate(fr) if fr else np.zeros(0)


def companion_candidates(km, opts):
    """(decay, freq, partial) of the build-up companions (module doc, 4b)."""
    s = km.strings
    L = np.array(opts["layers"]) - 1
    a2 = (np.abs(s["amp"][L]) ** 2).sum(axis=(0, 1))
    if not len(a2):
        return np.zeros(0), np.zeros(0), np.zeros(0, int)
    parts = np.unique(s["partial"])
    pw = np.array([a2[s["partial"] == p].sum() for p in parts])
    keep = pw >= pw.max() * 10 ** (opts["comp_db"] / 10)
    smax = 6.908 / opts["t60_min"]
    smin = 6.908 / opts["t60_max"]
    dec, fr, pp = [], [], []
    for p in parts[keep]:
        i = np.nonzero(s["partial"] == p)[0]
        j = i[np.argmax(a2[i])]
        for sg in opts["companions"]:
            dd = s["decay"][j] + sg
            if smin <= dd <= smax and s["freq"][j] < 0.49 * FS:
                dec.append(dd)
                fr.append(s["freq"][j])
                pp.append(int(p))
    return np.array(dec), np.array(fr), np.array(pp, int)


def body_companion_candidates(km, glob, opts):
    """(decay, freq) of build-up companions of class G (opts gcomp_n): the G poles with the most energy over the first
    td_end s, as the renderer plays them at the ESPRIT layers, each with the decays added by `companions`."""
    n = int(opts.get("gcomp_n", 0))
    if n <= 0 or glob is None or "amp" not in km.body:
        return np.zeros(0), np.zeros(0)
    e = 0.0
    for l in opts["esprit_layers"]:
        fb, db, Ab, _ = body_modes(km, glob, rio.layer_centre_velocity(l))
        if not len(fb):
            return np.zeros(0), np.zeros(0)
        T = opts["td_end"]
        e = e + (np.abs(Ab) ** 2).sum(axis=0) * (1 - np.exp(-2 * db * T)) / (2 * db)
    idx = np.argsort(-e)[:n]
    smax = 6.908 / opts["t60_min"]
    smin = 6.908 / opts["t60_max"]
    dec, fr = [], []
    for j in idx:
        for sg in opts["companions"]:
            dd = db[j] + sg
            if smin <= dd <= smax and fb[j] < 0.49 * FS:
                dec.append(dd)
                fr.append(fb[j])
    return np.array(dec), np.array(fr)


def dedupe(decay, freq, tol_hz=0.5):
    """Drops near-duplicate poles (|df| < tol and decays within a factor 1.5)."""
    order = np.lexsort((decay, freq))
    keep = []
    for i in order:
        if any(abs(freq[i] - freq[j]) < tol_hz and abs(math.log(decay[i] / decay[j])) < math.log(1.5) for j in keep[-6:]):
            continue
        keep.append(i)
    keep = np.array(sorted(keep), int)
    return decay[keep], freq[keep]


# ------------------------------------------------------------------------------------------------
# least squares in the gate's bands

BAND_EDGES = 31.25 * 2.0 ** (np.arange(28) / 3.0)          # the gate's third-octave bands, 31.25 Hz .. 16 kHz


def band_image(band, decay, freq, starts, N, NT):
    """Band tracks (M, K) of the modes z^(m - start), m = start .. NT - 1 (z = exp((-decay + j 2 pi freq) / FS);
    freq may be negative: the conjugate image), in the band's own extraction (strings.Band)."""
    mu = (-np.asarray(decay, float) + 2j * np.pi * np.asarray(freq, float)) / FS
    z = np.exp(mu)
    n0 = np.asarray(starts, float)
    Lr = NT - n0
    zE = z[None, :] * band.E[:, None]                                    # (B, K)
    num = 1.0 - np.exp(mu[None, :] * Lr[None, :]) * np.exp(-2j * np.pi * np.outer(band.k, Lr) / N)
    Xk = num / (1.0 - zE) * np.exp(-2j * np.pi * np.outer(band.k, n0) / N)
    spec = np.zeros((band.M, len(z)), complex)
    spec[band.idx] = Xk * band.w[:, None]
    return sfft.ifft(spec, axis=0) * (band.M / band.N)


class BandSystem:
    """The weighted band-domain LS of one anchor: per gate band, the residual tracks (T tracks = layers x channels),
    their weights, and the candidates' real columns (Re and Im of each complex amplitude: the band image of
    x = Re(B z^n) is (B / 2) img(z) + (B* / 2) img(z*))."""

    def __init__(self, recs, res, opts):
        n = recs[0].shape[0]
        self.n = n
        self.N = N = rio.fast_len(n + int(0.1 * FS))
        T = 2 * len(recs)
        Xr = [sfft.fft(x, N, axis=0) for x in recs]
        Xe = [sfft.fft(x, N, axis=0) for x in res]
        self.bands, self.Y, self.W = [], [], []
        envs = []
        for b in range(len(BAND_EDGES) - 1):
            lo, hi = BAND_EDGES[b], BAND_EDGES[b + 1]
            h = max(0.5 * (hi - lo) / 0.65, opts["band_min_hz"])
            band = Band(0.5 * (lo + hi), h, N, n)
            valid = band.t < n / FS
            yr = np.concatenate([band.extract(x) for x in Xr], axis=1)[valid].T      # (T, M)
            ye = np.concatenate([band.extract(x) for x in Xe], axis=1)[valid].T
            k = max(1, int(round(opts["env_ms"] * 1e-3 * band.rate)))
            from scipy.ndimage import maximum_filter1d, uniform_filter1d
            def env(y):
                return uniform_filter1d(maximum_filter1d(np.abs(y), k, axis=1, mode="nearest"), k, axis=1,
                                        mode="nearest")
            self.bands.append((band, valid))
            self.Y.append(ye)
            envs.append((env(yr), env(ye)))
        gmax = np.max([e.max(axis=1) for e, _ in envs], axis=0)                 # (T,)
        if opts["abs_weight"] > 0:
            # broadband envelopes (time domain, per track): the error relative to the whole signal's level, so the
            # loud bands also count by their absolute error (the waveform's level in the first 50 ms, C4)
            from scipy.ndimage import maximum_filter1d, uniform_filter1d
            k = max(1, int(round(opts["env_ms"] * 1e-3 * FS)))
            def tenv(xs):
                a = np.concatenate([np.abs(x) for x in xs], axis=1).T             # (T, n)
                return uniform_filter1d(maximum_filter1d(a, k, axis=1, mode="nearest"), k, axis=1, mode="nearest")
            er_t, ee_t = tenv(recs), tenv(res)
            tfloor = er_t.max(axis=1) * 10 ** (-opts["dyn_global_db"] / 20)
        for (band, valid), (e, er) in zip(self.bands, envs):
            floor = np.maximum(e.max(axis=1) * 10 ** (-opts["dyn_db"] / 20), gmax * 10 ** (-opts["dyn_global_db"] / 20))
            # relative to the larger of recording and residual: a cell where S+G is far too loud weighs about 1, not
            # its ratio, so no handful of bad cells drowns the others (the gate counts cells in dB, equally)
            w = 1.0 / (e + opts["res_weight"] * er + floor[:, None])
            if opts["abs_weight"] > 0:
                ix = np.minimum((band.t[valid] * FS).astype(int), n - 1)
                wa = 0.5 / (er_t[:, ix] + ee_t[:, ix] + tfloor[:, None])         # track units: |track| = A / 2
                w = np.sqrt(w ** 2 + (opts["abs_weight"] * wa) ** 2)
            if opts["early_boost"] != 1.0:                                      # the build-up's first milliseconds
                tb = band.t[valid]
                w = w * np.where(tb < opts["pre"] + opts["early_s"], opts["early_boost"], 1.0)[None, :]
            self.W.append(w)
        self.T = T

    def set_candidates(self, decay, freq, starts, sig_db=-60.0):
        """Band images of every candidate (cached); a candidate takes part in a band's fit where its image's energy
        is within sig_db of its strongest band."""
        self.C, E = [], []
        for band, valid in self.bands:
            ip = band_image(band, decay, freq, starts, self.N, self.n)[valid]
            im = band_image(band, decay, -np.asarray(freq), starts, self.N, self.n)[valid]
            C = np.empty((ip.shape[0], 2 * len(decay)), complex)
            C[:, 0::2] = 0.5 * (ip + im)
            C[:, 1::2] = 0.5j * (ip - im)
            self.C.append(C)
            E.append(np.sum(np.abs(C[:, 0::2]) ** 2 + np.abs(C[:, 1::2]) ** 2, axis=0))
        E = np.array(E)                                                          # (bands, K)
        self.sig = E >= E.max(axis=0, keepdims=True) * 10 ** (sig_db / 10)

    def set_time_domain(self, recs, res, decay, freq, starts, opts):
        """The time-domain term (B6 r2): per track t, mu_t || e_t - C b ||^2 over K's clock [0, pre + td_end), e_t the
        S + G residual's waveform and C the candidates' waveforms (real columns Re z^m and -Im z^m, m = n - start,
        zero before the start: x = Re(B z^m)). mu_t = td_weight x (the track's band-term energy) / (the recording's
        energy in the window), so at td_weight 1 a waveform error as large as the recording's first 50 ms costs as
        much as leaving the whole band-domain residual unfitted. It ties the waveform (level, peak, the cancellation
        of the S + G modes extrapolated back to the onset), which the gate's 46 ms band levels cannot see."""
        self.td = None
        if opts.get("td_weight", 0.0) <= 0:
            return
        pre = int(round(opts["pre"] * FS))
        n = min(self.n, pre + int(round(opts["td_end"] * FS)))
        mu = (-np.asarray(decay, float) + 2j * np.pi * np.asarray(freq, float)) / FS
        m = np.arange(n)[:, None] - np.asarray(starts, float)[None, :]
        Z = np.where(m >= 0, np.exp(mu[None, :] * np.maximum(m, 0)), 0.0)
        C = np.empty((n, 2 * len(decay)))
        C[:, 0::2] = Z.real
        C[:, 1::2] = -Z.imag
        E = np.concatenate([x[:n] for x in res], axis=1).T                     # (T, n), layer-major, channels
        Rr = np.concatenate([x[:n] for x in recs], axis=1).T
        self.td = dict(G=C.T @ C, r=E @ C, e=np.sum(E ** 2, axis=1), rec=np.sum(Rr ** 2, axis=1), n=n,
                       weight=float(opts["td_weight"]))

    def normal(self, keep):
        """Per track, on the candidates `keep`: the weighted normal equations G (T, 2K, 2K), r (T, 2K) (real
        columns: Re and Im of each complex amplitude) and the track's total weighted energy (T,)."""
        K = len(keep)
        G = np.zeros((self.T, 2 * K, 2 * K))
        r = np.zeros((self.T, 2 * K))
        tot = np.zeros(self.T)
        pos = np.full(self.sig.shape[1], -1)
        pos[keep] = np.arange(K)
        for bi, (C, Y, W) in enumerate(zip(self.C, self.Y, self.W)):
            W2 = W ** 2
            tot += np.sum(W2 * np.abs(Y) ** 2, axis=1)
            cand = keep[self.sig[bi, keep]]
            if not len(cand):
                continue
            cols = np.repeat(2 * cand, 2) + np.tile([0, 1], len(cand))
            dst = np.repeat(2 * pos[cand], 2) + np.tile([0, 1], len(cand))
            Cs = C[:, cols]
            ix = np.ix_(dst, dst)
            for t in range(self.T):
                Cw = Cs * W2[t][:, None]
                G[t][ix] += np.real(Cs.conj().T @ Cw)
                r[t, dst] += np.real(Cw.conj().T @ Y[t])
        td = getattr(self, "td", None)
        if td is not None:
            cols = (2 * keep[:, None] + np.array([0, 1])[None, :]).ravel()
            Gk = td["G"][np.ix_(cols, cols)]
            mu = td["weight"] * tot / np.maximum(td["rec"], 1e-300)              # (T,) the band terms' scale
            for t in range(self.T):
                G[t] += mu[t] * Gk
                r[t] += mu[t] * td["r"][t, cols]
            tot = tot + mu * td["e"]
        return G, r, tot


def mode_energy(decay, starts, n):
    """(K,) energy over samples [start, n) of Re(B z^m) per |B|^2 (the closed form of |B|^2 sum e^(-2 sigma m) / 2)."""
    d = np.maximum(np.asarray(decay, float), 1e-9) / FS
    L = np.maximum(n - np.asarray(starts, float), 0.0)
    return 0.5 * (1.0 - np.exp(-2.0 * d * L)) / (1.0 - np.exp(-2.0 * d))


def joint_solve(G, r, tot, alpha, removal=False, ridge=1e-7, bound=None):
    """The amplitudes at the stored layers, per channel, that fit every fitted layer through the velocity rule: layer
    l's amplitudes are sum_s alpha[l, s] B_s (model.strike_weights: complex-linear in velocity between the stored
    layers), so the in-between layers are fitted, not left to interpolation. G, r, tot: per track (layer-major,
    2 channels). Returns amps (S, 2, K) complex, err (2,), tot (2,), removal costs (2, K) (exact for one removal:
    v^T (H^-1)_ii^-1 v over the mode's 2 S real unknowns).
    bound (B19, the every-layer case only): (coef (K,), limit (T,)): per track, sum_i coef_i |B_i|^2 <= limit, else
    the ridge of that track's solve grows x10 per step (up to 12 steps, then the amplitudes are scaled to the limit)."""
    L, S = alpha.shape
    K2 = G.shape[1]
    K = K2 // 2
    amps = np.zeros((S, 2, K), complex)
    err, totc, rem = np.zeros(2), np.zeros(2), np.zeros((2, K))
    if S == L and np.count_nonzero(alpha) == L and np.all(np.diag(alpha) == 1.0):
        # every layer stored: block diagonal, one solve per layer (costs add over the layers)
        for li in range(L):
            for c in range(2):
                t = 2 * li + c
                totc[c] += tot[t]
                if K == 0:
                    err[c] += tot[t]
                    continue
                trace = np.trace(G[t]) / K2
                rho = ridge
                for step in range(13):
                    H = G[t].copy()
                    H[np.diag_indices(K2)] += rho * trace
                    if removal:
                        Hi = np.linalg.inv(H)
                        b = Hi @ r[t]
                    else:
                        b = np.linalg.solve(H, r[t])
                    if bound is None:
                        break
                    e = float(np.sum(bound[0] * (b[0::2] ** 2 + b[1::2] ** 2)))
                    if e <= bound[1][t]:
                        break
                    if step == 12:
                        b = b * math.sqrt(bound[1][t] / e)
                        break
                    rho *= 10.0
                if removal:
                    for i in range(K):
                        v = b[2 * i:2 * i + 2]
                        rem[c, i] += float(v @ np.linalg.solve(Hi[2 * i:2 * i + 2, 2 * i:2 * i + 2], v))
                err[c] += max(tot[t] - float(b @ r[t]), 0.0)
                amps[li, c] = b[0::2] + 1j * b[1::2]
        return amps, err, totc, rem
    for c in range(2):
        H = np.zeros((S * K2, S * K2))
        h = np.zeros(S * K2)
        for li in range(L):
            t = 2 * li + c
            totc[c] += tot[t]
            nz = np.nonzero(alpha[li])[0]
            for s in nz:
                h[s * K2:(s + 1) * K2] += alpha[li, s] * r[t]
                for s2 in nz:
                    H[s * K2:(s + 1) * K2, s2 * K2:(s2 + 1) * K2] += alpha[li, s] * alpha[li, s2] * G[t]
        if K == 0:
            err[c] = totc[c]
            continue
        H[np.diag_indices(S * K2)] += ridge * np.trace(H) / (S * K2)
        if removal:
            Hi = np.linalg.inv(H)
            b = Hi @ h
            for i in range(K):
                idx = (np.arange(S)[:, None] * K2 + 2 * i + np.array([0, 1])[None, :]).ravel()
                v = b[idx]
                rem[c, i] = float(v @ np.linalg.solve(Hi[np.ix_(idx, idx)], v))
        else:
            b = np.linalg.solve(H, h)
        err[c] = max(totc[c] - float(b @ h), 0.0)
        bb = b.reshape(S, K2)
        amps[:, c, :] = bb[:, 0::2] + 1j * bb[:, 1::2]
    return amps, err, totc, rem


# ------------------------------------------------------------------------------------------------
# one anchor

def analyse(samples, note, km, glob, opts, log=None):
    """Class K of one anchor: dict(freq, decay, delay (s), amp (4, 2, K) complex at each mode's start, layers) and
    info."""
    import time
    t_start = time.time()
    opts = dict(DEFAULTS, **(opts or {}))
    layers = list(opts["layers"])
    fit_layers = list(opts["fit_layers"])
    stored = [fit_layers.index(l) for l in opts["esprit_layers"]]
    alpha = np.array([mdl.strike_weights(rio.layer_centre_velocity(l), layers) for l in fit_layers])
    pre = int(round(opts["pre"] * FS))
    data = [layer_data(samples, note, km, glob, l, opts) for l in fit_layers]
    recs = [d[0] for d in data]
    res = [d[0] - d[1] for d in data]
    system = BandSystem(recs, res, opts)
    groups, rise = onset_groups([recs[i] for i in stored], opts)
    # candidates (from the esprit layers' residuals)
    dec, fr, st = [], [], []
    for g in groups:
        d_, f_ = dedupe(*esprit_candidates([res[i] for i in stored], g, opts))
        dec.append(d_)
        fr.append(f_)
        st.append(np.full(len(d_), g))
    ed, ef = np.concatenate(dec), np.concatenate(fr)
    cd, cf, cp = companion_candidates(km, opts)
    gd, gfr = body_companion_candidates(km, glob, opts)
    c_dec = np.concatenate([ed, cd, gd])
    c_fr = np.concatenate([ef, cf, gfr])
    c_st = np.concatenate(st + [np.full(len(cd) + len(gd), pre)]).astype(int)
    # kind 1: a build-up companion (of a string partial or, B6 r2, of a class G pole)
    c_kind = np.concatenate([np.zeros(len(ed), int), np.ones(len(cd) + len(gd), int)])
    budget = budget_for(km, opts)
    n_cand = len(c_dec)
    keep = np.arange(n_cand)
    system.set_candidates(c_dec, c_fr, c_st)
    system.set_time_domain(recs, res, c_dec, c_fr, c_st, opts)
    tot0 = None
    rounds = 0
    # B19: the energy bound per track (layer-major, channels): the window K is fitted over, both signals
    e_rec = np.array([np.sum(x[:, ch] ** 2) for x in recs for ch in range(2)])
    e_res = np.array([np.sum(x[:, ch] ** 2) for x in res for ch in range(2)])
    limit = opts["energy_bound"] * np.maximum(e_rec, e_res)
    coef_all = mode_energy(c_dec, c_st, system.n)
    while True:
        G, r, tt = system.normal(keep)
        bound = (coef_all[keep], limit) if opts.get("energy_bound", 0) > 0 else None
        amps, err, tot, rem = joint_solve(G, r, tt, alpha, removal=len(keep) > budget, ridge=opts["ridge"],
                                          bound=bound)
        del G, r
        if tot0 is None:
            tot0 = tot
        if len(keep) <= budget:
            break
        rel = (rem / np.maximum(tot, 1e-300)[:, None]).sum(axis=0)
        n_drop = min(len(keep) - budget, max(1, int(math.ceil(opts["prune_share"] * len(keep)))))
        drop = np.argsort(rel, kind="stable")[:n_drop]
        mask = np.ones(len(keep), bool)
        mask[drop] = False
        keep = keep[mask]
        rounds += 1
    # final: amplitudes at each mode's own start, per layer and channel
    K = len(keep)
    amp = amps                                                                  # (S, 2, K)
    delay = c_st[keep] / FS
    order = np.lexsort((c_fr[keep], delay))
    out = dict(freq=c_fr[keep][order], decay=c_dec[keep][order], delay=delay[order], amp=amp[:, :, order],
               layers=np.array(layers), kind=c_kind[keep][order].astype(np.uint8))
    rel_err = float(10 * np.log10(np.sum(err / np.maximum(tot0, 1e-300)) / len(err) + 1e-30))
    info = dict(groups_ms=[1e3 * (g - pre) / FS for g in groups], group_rise_db=rise, candidates=int(n_cand),
                fit_layers=fit_layers,
                esprit=int(len(ed)), companions=int(len(cd)), body_companions=int(len(gd)), budget=budget,
                modes=int(K),
                companions_kept=int(out["kind"].sum()), rounds=rounds, rel_err_db=rel_err,
                wall_s=time.time() - t_start)
    if log:
        log(f"{note}: K {K}/{budget} ({info['companions_kept']} companions) of {n_cand} candidates, groups "
            f"{info['groups_ms']} ms (rise {rise:.1f} dB), weighted residual {rel_err:.1f} dB re the S+G residual, "
            f"{info['wall_s']:.0f} s")
    return out, info
