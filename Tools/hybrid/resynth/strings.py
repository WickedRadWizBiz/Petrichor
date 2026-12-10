"""
Class S (string partials) analysis for one anchor key, plan section 2.2.

    from resynth import io, strings
    audio = io.load_key(io.DEFAULT_SAMPLES, "C4")
    res = strings.analyse(audio)          # dict of arrays, see model.StringModes

Steps per anchor:
 1. Partial frequencies from the loud layers' (v10-v16, both channels) long-window spectrum, guided by
    f_n = n f0 sqrt(1 + B n^2) with (f0, B) refitted on the peaks found.
 2. Tracks: each partial is extracted by frequency-domain band selection (raised-cosine edges) and decimated, half
    bandwidth h = min(0.45 x spacing, max(40 Hz, 6 x estimated decay rate)). The same band operator is applied to each
    candidate mode in closed form (the DFT of a truncated damped exponential), so amplitudes are fitted against the
    exact band-limited image of a mode: no bias from the band edges, the onset smear or the record end.
 3. Poles: ESPRIT on the stacked tracks of layers v6-v16 x 2 channels (each RMS-normalised), in two segments, early
    [20 ms, T_a] and late [T_a, T_floor] (T_floor: the track is still 6 dB above its floor); a further component is kept
    only if it cuts the weighted error by 30 %. The late segment supplies the slow poles.
 4. Amplitudes: per layer and channel, weighted least squares with w(t) = 1 / (envelope(t) + floor) over the frames above
    floor + 6 dB (relative-error weighting, so the loud start does not dominate).
 5. Refinement: variable projection (poles nonlinear and shared over the 32 tracks, amplitudes linear inside), scipy
    least_squares, bounds 0.02-400 1/s and the band; then backward elimination of components that do not pay.
 6. Pruning to the key's budget (default 320) by the weighted-energy cost of removing each mode.

All randomness-free; results are deterministic for the same inputs.
"""

import math

import numpy as np
from scipy import fft as sfft
from scipy.optimize import least_squares

from . import esprit as es
from . import io as rio

FS = rio.FS

DEFAULTS = dict(
    max_seconds=16.0,      # analysis length (s)
    nmax=96,               # partial index limit
    fmax=16000.0,          # Hz
    t0=0.02,               # fit start (s)
    esprit_layers=tuple(range(6, 17)),
    kmax=4,                # components per partial (ESPRIT order cap)
    kmax_low=6,            # ... for the first `n_low` partials
    n_low=8,
    gain_rule=0.7,         # keep a further component only if the error falls below 0.7 x
    elim_rule=0.03,        # backward elimination: drop a component whose removal costs < 3 %
    budget=320,
    ridge=1e-7,
    max_nfev=60,
)


# ------------------------------------------------------------------------------------------------
# 1. partial frequencies

def _law(n, f0, B):
    return n * f0 * math.sqrt(1.0 + B * n * n)


def _initial_f0_B(mid, key):
    """(f0, B) from the shared estimate_partials() (the gate's own estimator)."""
    import os
    import sys
    sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
    from analyse_salamander import estimate_partials
    f0, B, found = estimate_partials(mid, 440.0 * 2 ** ((key - 69) / 12), key)
    return f0, B, found


def long_spectrum(audio, layers=range(10, 17), t0=0.05, seconds=4.0):
    """Power spectrum averaged over layers and channels (Hann, zero-padded x4); returns (freqs, power)."""
    a, b = int(t0 * FS), int(min(audio.n, (t0 + seconds) * FS))
    n_fft = rio.fast_len(4 * (b - a))
    w = np.hanning(b - a)
    P = 0.0
    for layer in layers:
        x = audio.seg[layer - 1][a:b]
        P = P + (np.abs(sfft.rfft(x * w[:, None], n_fft, axis=0)) ** 2).sum(axis=1)
    return np.fft.rfftfreq(n_fft, 1.0 / FS), P


def partial_frequencies(audio, opts):
    """List of (n, f_Hz, found) for the partials to model, and (f0, B)."""
    key = audio.key
    mid = 0.5 * (audio.seg[11][:, 0] + audio.seg[11][:, 1])
    f0, B, _ = _initial_f0_B(mid, key)
    freqs, P = long_spectrum(audio)
    df = freqs[1] - freqs[0]
    found = {}
    for _ in range(3):
        found = {}
        misses = 0
        for n in range(1, opts["nmax"] + 1):
            fp = _law(n, f0, B)
            if fp > opts["fmax"]:
                break
            sp = _law(n + 1, f0, B) - fp
            half = min(0.25 * sp, 0.02 * fp + 2.0)
            lo, hi = np.searchsorted(freqs, fp - half), np.searchsorted(freqs, fp + half) + 1
            wlo, whi = np.searchsorted(freqs, fp - 0.5 * sp), np.searchsorted(freqs, fp + 0.5 * sp) + 1
            if hi - lo < 3:
                continue
            i = lo + int(np.argmax(P[lo:hi]))
            med = np.median(P[wlo:whi])
            if P[i] > 10.0 * med and P[i] > 1e-9 * P.max():
                # parabolic peak interpolation
                if 0 < i < len(P) - 1:
                    a_, b_, c_ = np.log(P[i - 1:i + 2] + 1e-300)
                    d = 0.5 * (a_ - c_) / (a_ - 2 * b_ + c_ + 1e-300)
                    found[n] = freqs[i] + float(np.clip(d, -0.5, 0.5)) * df
                else:
                    found[n] = freqs[i]
                misses = 0
            else:
                misses += 1
                if n > 24 and misses >= 10:
                    break
        ns = np.array(sorted(found), float)
        if len(ns) >= 5:
            fs_ = np.array([found[int(n)] for n in ns])
            A = np.vstack([np.ones_like(ns), ns ** 2]).T
            y = (fs_ / ns) ** 2
            keep = np.ones(len(ns), bool)
            for _ in range(3):
                c, *_ = np.linalg.lstsq(A[keep], y[keep], rcond=None)
                r = np.abs(A @ c - y) / y
                keep = r < 3 * np.median(r[keep]) + 1e-6
            if c[0] > 0:
                f0, B = math.sqrt(c[0]), max(c[1] / c[0], 0.0)
    last = max(found) if found else 1
    out = []
    for n in range(1, min(opts["nmax"], last + 2) + 1):
        fp = found.get(n, _law(n, f0, B))
        if fp > opts["fmax"]:
            break
        out.append((n, fp, n in found))
    return out, f0, B


# ------------------------------------------------------------------------------------------------
# 2. bands and tracks

class Band:
    """Frequency-domain band extraction around fc, half-width h (Hz), for signals of NT samples in an FFT of N."""

    def __init__(self, fc, h, N, NT):
        df = FS / N
        self.N, self.NT = N, NT
        self.kc = int(round(fc / df))
        H = max(2, int(math.ceil(h / df)))
        self.k = np.arange(self.kc - H, self.kc + H + 1)
        u = np.abs(self.k - self.kc) / (H + 0.5)       # 0 at centre, -> 1 at the edge
        edge = 0.65                                     # flat to 65 % of h, raised cosine to the edge
        w = np.ones_like(u)
        m = u > edge
        w[m] = 0.5 + 0.5 * np.cos(np.pi * (u[m] - edge) / (1 - edge))
        self.w = w
        self.h = h
        self.fc = fc
        self.f_carrier = self.kc * df
        self.M = rio.fast_len(int(math.ceil(1.25 * (2 * H + 1))))
        self.rate = self.M * FS / N                    # track sample rate (Hz)
        self.t = np.arange(self.M) / self.rate
        self.idx = (self.k - self.kc) % self.M
        self.E = np.exp(-2j * np.pi * self.k / N)
        self.EN = np.exp(-2j * np.pi * (self.k * (NT % N)) / N)

    def extract(self, X):
        """X: rfft-free full complex FFT (N, ch) or (N,) of a signal -> track (M, ch)."""
        spec = np.zeros((self.M,) + X.shape[1:], complex)
        seg = X[self.k % self.N]
        spec[self.idx] = seg * (self.w if X.ndim == 1 else self.w[:, None])
        return sfft.ifft(spec, axis=0) * (self.M / self.N)

    def basis(self, s, f):
        """Tracks of the analytic modes z^n (n = 0 .. NT-1), z = exp((-s + j 2 pi f) / FS): (M, K)."""
        lam = (-np.asarray(s, float) + 2j * np.pi * np.asarray(f, float)) / FS
        z = np.exp(lam)
        zN = np.exp(lam * self.NT)
        Xk = (1.0 - zN[None, :] * self.EN[:, None]) / (1.0 - z[None, :] * self.E[:, None])
        spec = np.zeros((self.M, len(z)), complex)
        spec[self.idx] = Xk * self.w[:, None]
        return sfft.ifft(spec, axis=0) * (self.M / self.N)


def _envelope(mag, rate, win_s=0.2):
    """Smooth upper envelope: running max over win_s, then a running mean over win_s."""
    from scipy.ndimage import maximum_filter1d, uniform_filter1d
    k = max(1, int(round(win_s * rate)))
    return uniform_filter1d(maximum_filter1d(mag, k, axis=0, mode="nearest"), k, axis=0, mode="nearest")


def _floor(mag, rate):
    """Minimum over sliding 15 %-windows of the median magnitude (the noise floor, or the end level)."""
    n = len(mag)
    L = max(8, n // 7)
    hop = max(1, L // 3)
    best = np.full(mag.shape[1:], np.inf)
    for a in range(0, max(1, n - L + 1), hop):
        best = np.minimum(best, np.median(mag[a:a + L], axis=0))
    return best


# ------------------------------------------------------------------------------------------------
# 3-5. fitting one partial

class PartialFit:
    """Tracks of one partial over all layers and channels, the weights and the fitting machinery."""

    def __init__(self, band, tracks, opts):
        self.band = band
        self.c = tracks                       # (L, M, 2) complex
        self.opts = opts
        L, M, C = tracks.shape
        mag = np.abs(tracks)
        rate = band.rate
        env = _envelope(mag.transpose(1, 0, 2).reshape(M, L * C), rate).reshape(M, L, C).transpose(1, 0, 2)
        floor = np.array([_floor(mag[l], rate) for l in range(L)])          # (L, C)
        self.env, self.floor = env, floor
        t = band.t
        t0 = max(opts["t0"], 0.0)
        valid = t < band.NT / FS
        active = (t[None, :, None] >= t0) & valid[None, :, None] & (env > 2.0 * floor[:, None, :])
        # keep only the leading run (once a track sinks into its floor it stays there, apart from beat notches)
        self.t_end = np.zeros((L, C))
        for l in range(L):
            for ch in range(C):
                idx = np.nonzero(active[l, :, ch])[0]
                if len(idx) == 0:
                    continue
                gaps = np.nonzero(np.diff(idx) > max(3, int(0.5 * rate)))[0]
                last = idx[gaps[0]] if len(gaps) else idx[-1]
                active[l, last + 1:, ch] = False
                self.t_end[l, ch] = t[last]
        self.active = active
        self.w = np.where(active, 1.0 / (env + floor[:, None, :] + 1e-30), 0.0)
        self.n_active = active.sum(axis=1)                                  # (L, C)

    # --- amplitudes for given poles
    def solve(self, s, f, B=None, return_resid=False):
        """Weighted LS amplitudes for all tracks: a (L, C, K) and the weighted residual (L, M, C)."""
        if B is None:
            B = self.band.basis(s, f)                                       # (M, K)
        w2 = self.w ** 2                                                    # (L, M, C)
        G = np.einsum("mk,lmc,mj->lckj", B.conj(), w2, B, optimize=True)    # (L, C, K, K)
        r = np.einsum("mk,lmc->lck", B.conj(), w2 * self.c, optimize=True)  # (L, C, K)
        K = B.shape[1]
        tr = np.real(np.trace(G, axis1=2, axis2=3)) / K
        empty = tr <= 0
        G = G + (self.opts["ridge"] * tr)[..., None, None] * np.eye(K)
        G[empty] = np.eye(K)
        a = np.linalg.solve(G, r[..., None])[..., 0]
        if not return_resid:
            return a, B
        model = np.einsum("mk,lck->lmc", B, a, optimize=True)
        return a, B, self.w * (self.c - model)

    def cost(self, s, f):
        a, B, res = self.solve(s, f, return_resid=True)
        return float(np.sum(np.abs(res) ** 2)), a

    def total(self):
        return float(np.sum(np.abs(self.w * self.c) ** 2)) + 1e-300

    # --- ESPRIT on a segment
    def esprit_poles(self, ta, tb, kmax, layers):
        t = self.band.t
        sel = (t >= ta) & (t < tb)
        tracks = []
        for l in layers:
            for ch in range(2):
                m = sel & self.active[l - 1, :, ch]
                idx = np.nonzero(m)[0]
                if len(idx) < 12:
                    continue
                tracks.append(self.c[l - 1, idx[0]:idx[-1] + 1, ch])
        if not tracks:
            return []
        n_min = min(len(c) for c in tracks)
        tracks = [c for c in tracks if len(c) >= max(12, n_min)]
        sub = es.subspace(tracks)
        out = []
        for K in range(1, kmax + 1):
            if K >= sub[2] - 1:
                break
            p, _ = es.esprit(tracks, K, subspace=sub)
            out.append(self._to_sf(p))
        return out

    def _to_sf(self, p):
        lam = np.log(p.astype(complex) + 1e-300) * self.band.rate
        s = np.clip(-lam.real, 0.02, 400.0)
        f = self.band.f_carrier + np.clip(lam.imag / (2 * np.pi), -self.band.h, self.band.h)
        return s, f

    # --- variable projection
    def refine(self, s, f, max_nfev=None):
        K = len(s)
        h = self.band.h
        fc = self.band.f_carrier
        x0 = np.concatenate([np.log(np.clip(s, 0.021, 399.0)), np.clip(f - fc, -h * 0.999, h * 0.999)])
        lo = np.concatenate([np.full(K, math.log(0.02)), np.full(K, -h)])
        hi = np.concatenate([np.full(K, math.log(400.0)), np.full(K, h)])
        mask = self.w > 0

        def fun(x):
            _, _, res = self.solve(np.exp(x[:K]), fc + x[K:], return_resid=True)
            r = res[mask]
            return np.concatenate([r.real, r.imag])

        try:
            sol = least_squares(fun, x0, bounds=(lo, hi), method="trf", x_scale="jac",
                                max_nfev=max_nfev or self.opts["max_nfev"] * (2 * K + 1) // 4 + 20)
            x = sol.x
        except (ValueError, np.linalg.LinAlgError):
            x = x0
        return np.exp(x[:K]), fc + x[K:]


def _close(s1, f1, s2, f2):
    return abs(f1 - f2) / 0.5 + abs(math.log(s1 / s2)) / math.log(2.0) < 1.0


def fit_partial(pf, n, opts):
    """Poles (s, f) and amplitudes (L, C, K) of one partial. Returns dict or None."""
    if pf.n_active.sum() == 0 or pf.n_active.max() < 12:
        return None
    total = pf.total()
    kmax = opts["kmax_low"] if n <= opts["n_low"] else opts["kmax"]
    t_floor = float(np.median(pf.t_end[np.array(opts["esprit_layers"]) - 1]))
    ta = float(np.clip(t_floor / 4.0, 0.4, 2.5))
    layers = opts["esprit_layers"]

    def select(cands):
        best = None
        for s, f in cands:
            c, _ = pf.cost(s, f)
            if best is None or c < opts["gain_rule"] * best[0]:
                best = (c, s, f)
        return best

    early = select(pf.esprit_poles(opts["t0"], ta, kmax, layers))
    late = select(pf.esprit_poles(ta, t_floor, kmax, layers)) if t_floor > ta + 0.5 else None
    if early is None and late is None:
        return None
    s_list, f_list = [], []
    if late is not None:
        s_list += list(late[1]); f_list += list(late[2])
    if early is not None:
        for s_, f_ in zip(early[1], early[2]):
            if not any(_close(s_, f_, a, b) for a, b in zip(s_list, f_list)):
                s_list.append(s_); f_list.append(f_)
    s = np.array(s_list); f = np.array(f_list)
    s, f = pf.refine(s, f)
    # backward elimination
    while len(s) > 1:
        c_all, _ = pf.cost(s, f)
        incs = []
        for i in range(len(s)):
            keep = np.arange(len(s)) != i
            c, _ = pf.cost(s[keep], f[keep])
            incs.append(c - c_all)
        i = int(np.argmin(incs))
        if incs[i] < opts["elim_rule"] * c_all:
            keep = np.arange(len(s)) != i
            s, f = pf.refine(s[keep], f[keep])
        else:
            break
    c, a = pf.cost(s, f)
    return dict(n=n, s=s, f=f, a=a, err=c / total)


# ------------------------------------------------------------------------------------------------
# driver

def analyse(audio, opts=None, log=None):
    opts = dict(DEFAULTS, **(opts or {}))
    partials, f0, B = partial_frequencies(audio, opts)
    NT = audio.n
    N = rio.fast_len(NT + int(0.5 * FS))
    X = [sfft.fft(audio.seg[l], N, axis=0) for l in range(len(audio.seg))]
    fits = []
    for j, (n, fp, found) in enumerate(partials):
        f_prev = partials[j - 1][1] if j > 0 else fp - (partials[1][1] - fp if len(partials) > 1 else f0)
        f_next = partials[j + 1][1] if j + 1 < len(partials) else fp + (fp - f_prev)
        spacing = 0.5 * (f_next - f_prev)
        h0 = min(0.45 * spacing, 40.0)
        band = Band(fp, h0, N, NT)
        tr = np.stack([band.extract(Xl) for Xl in X])
        # decay estimate from the loud layers' first 0.5 s
        mag = np.abs(tr[9:]).mean(axis=(0, 2))
        sel = (band.t > 0.03) & (band.t < 0.5)
        s_est = 0.0
        if sel.sum() > 4 and np.all(mag[sel] > 0):
            s_est = max(0.0, -np.polyfit(band.t[sel], np.log(mag[sel]), 1)[0])
        h = min(0.45 * spacing, max(40.0, 6.0 * s_est))
        if abs(h - h0) > 1e-9:
            band = Band(fp, h, N, NT)
            tr = np.stack([band.extract(Xl) for Xl in X])
        pf = PartialFit(band, tr, opts)
        r = fit_partial(pf, n, opts)
        if r is None:
            continue
        r["h"] = h
        r["found"] = found
        fits.append(r)
        if log:
            log(f"  n{n:3d} f {fp:8.2f} h {h:5.1f} K {len(r['s'])} err {10 * math.log10(r['err'] + 1e-30):6.1f} dB")
    return dict(partials=partials, f0=f0, B=B, fits=fits)
