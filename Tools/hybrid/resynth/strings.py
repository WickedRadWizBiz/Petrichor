"""
Class S (string partials) analysis for one anchor key, plan section 2.2.

    from resynth import io, strings
    audio = io.load_key(io.DEFAULT_SAMPLES, "C4")
    res = strings.analyse(audio)                     # per-partial fits
    modes, onsets, info = strings.assemble(res, audio, budget=320)   # -> model.KeyModel.strings, .onset

Steps per anchor:
 0. Input (io.load_key): every layer ends where the recording's fade-out begins (the editor's linear ramp to zero,
    0.35-9.7 s long depending on the key); inside it a partial looks faster and the noise floor falls.
 1. Partial frequencies. Below `treble_key` (A4): from the loud layers' (v10-v16, both channels) long-window
    spectrum, guided by f_n = n f0 sqrt(1 + B n^2) with (f0, B) refitted on the peaks found (10 dB above the local
    median). From A4 up (picked_partials): plain peak picking, lines 20 dB above the local median in 20-150 ms and
    20-500 ms windows (excess averaged over v10-v16), below 16 kHz; lines within max(25 Hz, 0.8 % f) are one group and
    one band. Picking early keeps the undamped strings' sympathetic ringing (F#6 up), which builds up later, out.
 2. Tracks: each partial (or group) is extracted by frequency-domain band selection (flat to 65 % of h, raised-cosine
    edges) and decimated; half bandwidth h = half the group's width + min(0.45 x distance to the nearer neighbour,
    max(40 Hz, 6 x decay rate estimated over the first 0.5 s)). The same band operator is applied to every candidate
    mode in closed form (the DFT of a truncated damped exponential, and its derivative), so modes are fitted against
    their exact band-limited image: no bias from the band edges, the onset smear or the record end.
 3. Frames and weights: a frame is used when the track's 0.2 s moving average is 6 dB above the track's floor (the
    smallest 15 %-window median; 20 dB lower if the track still decays at the record end; from A4 up not below the
    floor of the layers whose track did reach the noise, i.e. is flat at its end within 6 dB of the lowest level any
    layer reaches, _hybrid_floor). Weight 1 / (envelope + w0), envelope = 0.2 s
    running max then mean, w0 = max(floor, layer peak - 75 dB): relative-error weighting (each frame counts in
    proportion to its error in dB), saturating 75 dB under the note so a fast partial's deep tail cannot outweigh the
    part that is heard.
 4. Poles: ESPRIT on the stacked tracks of layers v6-v16 x 2 channels (each RMS-normalised), in two segments, early
    [20 ms, T_a] and late [T_a, T_floor], T_a = T_floor / 4 within 0.4-2.5 s; in each, a further component (up to 4,
    or 6 for partials 1-8) is kept only if it cuts that segment's weighted error by 30 %. Late poles, plus early poles
    not already among them, are merged. The whole fit is made twice, the early order chosen on its own and beside the
    late poles, and the smaller error is kept. From A4 up both segments use ESPRIT order 10 (the lines move 1-2 Hz with
    velocity, so poles shared by the 16 layers need many components) and elimination decides.
 5. Refinement: variable projection (poles nonlinear and shared over the 32 tracks, amplitudes linear inside, Kaufman's
    analytic Jacobian), scipy least_squares, bounds 0.02-400 1/s and +-h; then backward elimination of a component only
    if removing it costs < 3 % both over all frames and over the early segment (a strong short-lived prompt component
    is never traded for the tail's many frames). Amplitudes: weighted least squares per layer and channel; a track
    too short to count gets its amplitude from its first 0.25 s, so every layer has a finite level to interpolate.
    B19 bounds, all measured on the partial's own recording:
      - decay floor (a T60 cap): T60 <= min(t60_cap_factor x the partial's late T60 on the loud layers' track
        (v10-v16 power slope over the second half of its active span, >= 0.3 s), t60_measurable x the analysed
        length); the 0.02 1/s floor alone let components reach T60 345 s, far beyond anything the record measures;
      - amplitude bound: per layer and channel the fitted track's magnitude from the onset on may not exceed amp_bound
        x the recorded track's peak; when it does, the least squares is ridged (x10 per step) until it holds (a soft
        layer with near-collinear components blew up to +56 dB at A1 v14);
      - room lines (opts room_lines: resynth/room.py over all anchors' tails, 50/100 Hz hum and its kin): a component
        within room_near_hz of a line and not on the partial's own frequency (max(1 Hz, room_partial_tol x f)) is
        dropped, and the band's room lines are solved as stationary nuisance columns, so the hum is not fitted into S
        (Piano I stays clean: no room tone).
 6. Pruning to the key's budget (default 320) by the larger relative cost of removing each mode, times the square root
    of its partial's level re the strongest; the pruned partials' amplitudes are re-solved.
 7. Layer onsets in the common frame (io.align_onsets); amplitudes moved there; modes ordered by lifetime at v10.
    Mode flags: bit 0 the partial's peak was found, bit 1 a picked line more than 2.5 % off the inharmonicity law.
 8. B21b, the onset hold (onset_hold): a partial whose floors the 6 dB noise rule of point 3 changes is also fitted
    under the rule before it (every flat track the noise), and after its own fit its amplitudes are solved again so
    that, per layer and channel, their sum (the partial's complex value at the layer's onset) is that fit's after its
    pruning; so is any partial the budget then prunes differently. A partial's model starts with a step, whose
    spectrum reaches far bands, and the body and strike fits are built around it (hold_onsets).

Deterministic: no random numbers (run with single-threaded BLAS for bit-identical results, as build_model.py does).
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
    dyn_db=75.0,           # relative weighting saturates this far below the layer's peak (track units)
    floor_mode="layer",    # track floors: "layer" (each layer's own, _floor) or "hybrid" (_hybrid_floor)
    ridge=1e-7,
    max_nfev=60,
    # treble (plan 2.2 point 1 from `treble_key` up): plain peak picking instead of the inharmonicity law. The plan
    # said F#5; measured in the gate, A4 and D#5 fall from 0.8 to 0.3 dB with it (C4: 0.31 -> 0.23, at 10x the time)
    treble_key=69,         # first key analysed by peak picking (MIDI; 69 = A4)
    peak_db=20.0,          # a line is a spectral peak this far above the local median (dB)
    peak_med_hz=150.0,     # half-width of the local median (Hz)
    peak_win=((0.02, 0.15), (0.02, 0.5)),  # windows the struck key's lines are picked in (s): its partials dominate
                           # them; the undamped strings' sympathetic ringing builds up later
    peak_layers=(10, 16),  # layers whose excess over the local median (dB) is averaged for the picking
    group_gap=0.008,       # lines closer than max(25 Hz, group_gap x f) share one band (one fit, several poles)
    kmax_treble=6,         # components per treble band (order selection as in the bass)
    order_fixed_treble=10, # ... or, if > 0, this ESPRIT order in both segments, then refinement and elimination
    floor_mode_treble="hybrid",
    noise_tol_db=6.0,      # B21b: hybrid floor, a flat track is at its noise only within this of the lowest level
    onset_hold=True,       # B21b: a partial whose floors that changes keeps the onset of its fit under the old rule
    elim_nfev=0,           # refinement steps after each elimination (0: max_nfev)
    joint_early=True,      # also fit with the early order chosen beside the late segment's poles; keep the better
    # B19: every layer's amplitudes are bounded and no component is slower than the strings measure
    amp_bound=2.0,         # a partial's fitted track (any layer, channel, time from the onset) may not exceed this
                           # times the recorded track's own peak; above it the amplitude LS is ridge-regularised more
                           # (x10 per step) until it holds (the soft layers' unregularised fits reached 10^3-10^4)
    t60_cap_factor=2.0,    # a component's T60 <= this x its partial's measured late T60 (the loud layers' track) ...
    t60_measurable=10.0,   # ... and <= this x the analysed length (slower decays are not measurable: < 6 dB over it)
    room_lines=(),         # Hz: the room's stationary lines (resynth/room.room_lines, set by build_model)
    room_near_hz=0.5,      # a component this close to a room line is the room, unless it is the partial itself:
    room_partial_tol=0.01,  # within max(1 Hz, this x f) of the partial's measured frequency
)

ROOM_DECAY = 1e-3          # 1/s: the stationary nuisance column a room line gets in the amplitude fit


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


def _local_median_db(dB, df, half_hz, step=4):
    """Running median of a dB spectrum over +-half_hz, computed on every `step`-th bin and interpolated."""
    from scipy.ndimage import median_filter
    k = max(3, int(round(2 * half_hz / df / step)) | 1)
    med = median_filter(dB[::step], size=k, mode="nearest")
    return np.interp(np.arange(len(dB)), np.arange(0, len(dB), step), med)


def picked_partials(audio, opts):
    """Treble partials by plain peak picking (plan 2.2 point 1, from opts['treble_key'] up).

    Lines: peaks that stand opts['peak_db'] above the local median (the excess in dB averaged over layers v10-v16, so a
    line must be there in every layer and the noise's excess averages down) in either early window (0.02-0.15 s for
    the fast high partials, 0.02-0.5 s for resolution), between 0.9 x the nominal fundamental and fmax. Lines closer than max(25 Hz, group_gap x f) form one group (a
    partial's unison and polarisation lines; they are fitted together in one band). The fundamental is the strongest
    group within -5 % .. +10 % of the nominal pitch (the top octave is stretched by up to a semitone); each group gets
    the partial index of the nearest position of n f0 sqrt(1 + B n^2) with (f0, B) fitted to the groups; flags bit 1
    marks a group more than 2.5 % off that law (a line that is not a transverse partial, e.g. the lines at 1.45-1.5 f1
    of A7 and C8). Returns (groups, f0, B), groups = [dict(n, fc, lo, hi, found=True, off_law)] sorted by frequency."""
    key = audio.key
    f_nom = 440.0 * 2 ** ((key - 69) / 12)
    l0, l1 = opts["peak_layers"]
    from scipy.signal import find_peaks
    lines = []
    for t0, t1 in opts["peak_win"]:
        a, b = int(t0 * FS), int(min(audio.n, t1 * FS))
        n_fft = rio.fast_len(4 * (b - a))
        w = np.hanning(b - a)
        freqs = np.fft.rfftfreq(n_fft, 1.0 / FS)
        df = freqs[1] - freqs[0]
        exc = 0.0
        for layer in range(l0, l1 + 1):
            x = audio.seg[layer - 1][a:b]
            dB = 10 * np.log10((np.abs(sfft.rfft(x * w[:, None], n_fft, axis=0)) ** 2).sum(axis=1) + 1e-300)
            exc = exc + (dB - _local_median_db(dB, df, opts["peak_med_hz"])) / (l1 - l0 + 1)
        pk, _ = find_peaks(exc, height=opts["peak_db"], distance=max(1, int(round(8.0 / df))))
        pk = pk[(freqs[pk] >= 0.9 * f_nom) & (freqs[pk] < opts["fmax"])]
        for i in pk:
            a_, b_, c_ = exc[i - 1:i + 2]
            d = 0.5 * (a_ - c_) / (a_ - 2 * b_ + c_ + 1e-300)
            f = freqs[i] + float(np.clip(d, -0.5, 0.5)) * df
            # the same line in two windows: keep the first (the shorter window comes first)
            if not any(abs(f - g) < max(2.0 * df, 3.0) for g, _ in lines):
                lines.append((f, float(exc[i])))
    lines.sort()
    if not lines:
        raise RuntimeError(f"{audio.note}: no spectral peaks found")
    groups = []
    for f, lv in lines:
        if groups and f - groups[-1]["hi"] <= max(25.0, opts["group_gap"] * f):
            g = groups[-1]
            g["hi"] = f
            g["lines"].append((f, lv))
        else:
            groups.append(dict(lo=f, hi=f, lines=[(f, lv)]))
    for g in groups:
        g["fc"] = 0.5 * (g["lo"] + g["hi"])
        g["level"] = max(lv for _, lv in g["lines"])
    cand = [g for g in groups if 0.95 * f_nom <= g["fc"] <= 1.10 * f_nom]
    g1 = max(cand, key=lambda g: g["level"]) if cand else groups[0]
    f1 = max(g1["lines"], key=lambda x: x[1])[0]
    f0, B = f1, 1e-3
    for _ in range(4):
        ns = np.array([max(1, int(round(g["fc"] / (f0 * math.sqrt(1 + B * (g["fc"] / f0) ** 2))))) for g in groups])
        law = np.array([_law(n, f0, B) for n in ns])
        fc = np.array([g["fc"] for g in groups])
        on = np.abs(fc / law - 1) < 0.025
        if on.sum() >= 3:
            A = np.vstack([np.ones(on.sum()), ns[on].astype(float) ** 2]).T
            c, *_ = np.linalg.lstsq(A, (fc[on] / ns[on]) ** 2, rcond=None)
            if c[0] > 0 and c[1] >= 0:
                f0, B = math.sqrt(c[0]), c[1] / c[0]
    out = []
    for g in groups:
        n = int(np.argmin([abs(g["fc"] - _law(k, f0, B)) for k in range(1, 97)])) + 1
        out.append(dict(n=n, fc=g["fc"], lo=g["lo"], hi=g["hi"], found=True,
                        off_law=abs(g["fc"] / _law(n, f0, B) - 1) > 0.025, lines=g["lines"]))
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

    def basis(self, s, f, deriv=False):
        """Tracks of the analytic modes z^n (n = 0 .. NT-1), z = exp(mu), mu = (-s + j 2 pi f) / FS: (M, K).
        With deriv=True also d(track)/d(mu) (M, K)."""
        mu = (-np.asarray(s, float) + 2j * np.pi * np.asarray(f, float)) / FS
        z = np.exp(mu)
        zN = np.exp(mu * self.NT)
        num = 1.0 - zN[None, :] * self.EN[:, None]
        zE = z[None, :] * self.E[:, None]
        den = 1.0 - zE
        Xk = num / den
        K = len(z)
        spec = np.zeros((self.M, 2 * K if deriv else K), complex)
        spec[self.idx, :K] = Xk * self.w[:, None]
        if deriv:
            dX = (-self.NT * zN[None, :] * self.EN[:, None] * den + num * zE) / den ** 2
            spec[self.idx, K:] = dX * self.w[:, None]
        out = sfft.ifft(spec, axis=0) * (self.M / self.N)
        return (out[:, :K], out[:, K:]) if deriv else out


def _envelope(mag, rate, win_s=0.2):
    """Smooth upper envelope: running max over win_s, then a running mean over win_s."""
    from scipy.ndimage import maximum_filter1d, uniform_filter1d
    k = max(1, int(round(win_s * rate)))
    return uniform_filter1d(maximum_filter1d(mag, k, axis=0, mode="nearest"), k, axis=0, mode="nearest")


def _floor_parts(mag, rate):
    """(the minimum over sliding 15 %-windows of the median magnitude, whether the track is still decaying at its end:
    the last window's median > 3 dB under the one a window earlier)."""
    n = len(mag)
    L = max(8, n // 7)
    hop = max(1, L // 3)
    starts = list(range(0, max(1, n - L + 1), hop))
    meds = np.array([np.median(mag[a:a + L], axis=0) for a in starts])     # (W, ...)
    best = meds.min(axis=0)
    decaying = meds[-1] < 10 ** (-3 / 20) * meds[-4] if len(meds) > 3 else np.zeros_like(best, bool)
    return best, decaying


def _floor(mag, rate):
    """Noise floor of a track: the minimum over sliding 15 %-windows of the median magnitude. If the track is still
    decaying at its end, that minimum is signal, not noise, and the floor is put 20 dB under it."""
    best, decaying = _floor_parts(mag, rate)
    return np.where(decaying, best * 0.1, best)


def _hybrid_floor(mag, rate, tol_db=6.0):
    """Per-layer floors (L, C): a layer whose track no longer decays at its end keeps its own floor (its minimum); a
    layer still decaying at its end gets 20 dB under its own minimum, but not under the noise, the lowest minimum of
    the flat tracks that have reached it (the room and microphone noise is the same in every layer): such a layer must
    not fit the noise below it.
    B21b: a flat track has reached the noise only when its minimum lies within tol_db of the lowest minimum any layer's
    track reaches (an upper bound of the noise in that band and channel; the noise minima of the 16 takes lie within
    5.9 dB of each other in 99 % of the treble bands). A track that is flat at its end far above that is a slow tail
    (an aftersound decaying < 3 dB over 15 % of the record), not noise: it rises with velocity (F#6's fundamental,
    R channel: v16 flat at -66 dB, v1 down to -89.5 dB), and taking it for the noise cut every softer layer's track off
    up to 43.6 dB above its own floor (F#6 v1 rang 12.9 dB over its recording 0.5 s in). Only that bound changes: the
    flat track itself keeps its own minimum as before (B21 also put such a track's floor 20 dB under its minimum; that
    moved the fits of D#7, C7, D#6, A4, A7 and C6, whose decaying layers it never cut, and their refitted body and
    strike modes lost up to 9 dB in single bands: D#7 at 3.2 kHz, F#5 and A4 at 39-62 Hz late, A7 at 5.3-6.7 kHz)."""
    parts = [_floor_parts(m, rate) for m in mag]
    mins = np.array([p[0] for p in parts])                                  # (L, C)
    dec = np.array([p[1] for p in parts])
    out = np.where(dec, 0.1 * mins, mins)
    for ch in range(mins.shape[1]):
        noise = ~dec[:, ch]
        if tol_db is not None:                                              # None: every flat track (before B21b)
            noise &= mins[:, ch] <= mins[:, ch].min() * 10 ** (tol_db / 20)
        if noise.any():
            out[:, ch] = np.where(dec[:, ch], np.maximum(out[:, ch], mins[noise, ch].min()), out[:, ch])
    return out


# ------------------------------------------------------------------------------------------------
# 3-5. fitting one partial

class PartialFit:
    """Tracks of one partial over all layers and channels, the weights and the fitting machinery."""

    def __init__(self, band, tracks, opts, peak=None):
        self.band = band
        self.c = tracks                       # (L, M, 2) complex
        self.opts = opts
        L, M, C = tracks.shape
        mag = np.abs(tracks)
        rate = band.rate
        env = _envelope(mag.transpose(1, 0, 2).reshape(M, L * C), rate).reshape(M, L, C).transpose(1, 0, 2)
        from scipy.ndimage import uniform_filter1d
        avg = uniform_filter1d(mag, max(1, int(round(0.2 * rate))), axis=1, mode="nearest")
        t = band.t
        t0 = max(opts["t0"], 0.0)
        valid = t < band.NT / FS                                            # the zero padding is not data
        if opts.get("floor_mode") == "hybrid":
            floor = _hybrid_floor(mag[:, valid], rate, opts.get("noise_tol_db", 6.0))   # (L, C)
        else:
            floor = np.array([_floor(mag[l][valid], rate) for l in range(L)])
        self.env, self.floor = env, floor
        # Active frames: the 0.2 s moving average of |track| is 6 dB above the floor (noise alone stays near its
        # median, so it does not pass; a beat notch may drop out, the frames after it stay in).
        active = (t[None, :, None] >= t0) & valid[None, :, None] & (avg > 2.0 * floor[:, None, :])
        self.t_end = np.zeros((L, C))
        for l in range(L):
            for ch in range(C):
                idx = np.nonzero(active[l, :, ch])[0]
                if len(idx):
                    self.t_end[l, ch] = t[idx[-1]]
        self.active = active
        # Relative-error weighting, saturating dyn_db below the layer's peak: the deep tail of a fast partial, 80 dB
        # and more under the note, must not outweigh the part that is heard (and scored).
        wfloor = floor if peak is None else np.maximum(floor, peak * 10 ** (-opts["dyn_db"] / 20))
        wfloor = np.broadcast_to(wfloor[:, None, :], (L, M, C))
        self.wfloor = wfloor
        self.w = np.where(active, 1.0 / (env + wfloor + 1e-30), 0.0)
        self.n_active = active.sum(axis=1)                                  # (L, C)
        # Amplitude-only weights: tracks too short to count (a partial at its floor in a soft layer) still get an
        # amplitude, from the first 0.25 s, so every layer has a finite level to interpolate in log-magnitude.
        self.w_amp = self.w.copy()
        self.track_peak = np.abs(np.where(valid[None, :, None], tracks, 0.0)).max(axis=1)     # (L, C)
        self.s_min = self._decay_floor(mag, valid, rate)
        self.bounded = 0
        self.onset = None                     # (L, C) complex: the held onset, sum of the amplitudes (onset_hold)
        short = self.n_active < 12
        if short.any():
            early = (t >= t0) & (t < t0 + max(0.25, 12.0 / rate)) & valid
            for l, ch in zip(*np.nonzero(short)):
                self.w_amp[l, :, ch] = np.where(early, 1.0 / (env[l, :, ch] + wfloor[l, :, ch] + 1e-30), 0.0)

    def _decay_floor(self, mag, valid, rate):
        """The smallest decay rate (1/s) a component of this partial may have (B19, the physical T60 cap): T60 <=
        t60_cap_factor x the partial's late T60 measured on its recorded track (power of the loud layers v10-v16, both
        channels, slope over the second half of their active span, at least 0.3 s long) and <= t60_measurable x the
        analysed length (a component that falls less than 6 dB over the whole recording cannot be told from a
        stationary line: the room's hum lines sat in S at the 0.02 1/s bound, T60 345 s)."""
        T = self.band.NT / FS
        cap = self.opts["t60_measurable"] * T
        L = mag.shape[0]
        loud = list(range(min(9, L - 1), L))
        t = self.band.t
        tb = float(np.median(self.t_end[loud])) if hasattr(self, "t_end") else 0.0
        ta = max(self.opts["t0"], 0.5 * tb)
        sel = valid & (t >= ta) & (t <= tb)
        if tb - ta >= 0.3 and sel.sum() >= 8:
            P = (mag[loud][:, sel] ** 2).sum(axis=(0, 2))
            from scipy.ndimage import uniform_filter1d
            P = uniform_filter1d(P, max(1, int(round(0.1 * rate))), mode="nearest")
            slope = np.polyfit(t[sel], 10 * np.log10(P + 1e-300), 1)[0]          # dB/s
            if slope < 0:
                cap = min(cap, self.opts["t60_cap_factor"] * 60.0 / -slope)
        return float(np.clip(6.908 / cap, 0.02, 50.0))

    def amplitudes(self, s, f, room=()):
        """Final amplitudes (L, C, K) with the amplitude-only weights (B19): room lines in the band are stationary
        nuisance columns (fitted, not returned), and each layer and channel is bounded: the partial's model, from the
        onset to the end, may not exceed amp_bound x the recorded track's peak (else the ridge grows x10 per step).
        B21b (onset_hold): with self.onset set, each layer's and channel's amplitudes sum to it (the partial's value at
        the layer's onset, x(0) = Re 2 sum a, and its quadrature): the weighted least squares under that one complex
        equality (a Lagrange multiplier per layer and channel)."""
        K = len(s)
        room = np.asarray(room, float)
        ss = np.concatenate([np.asarray(s, float), np.full(len(room), ROOM_DECAY)])
        ff = np.concatenate([np.asarray(f, float), room])
        B = self.band.basis(ss, ff)                                         # (M, K + R)
        w2 = self.w_amp ** 2
        G = np.einsum("mk,lmc,mj->lckj", B.conj(), w2, B, optimize=True)
        r = np.einsum("mk,lmc->lck", B.conj(), w2 * self.c, optimize=True)
        Kt = B.shape[1]
        tr = np.real(np.trace(G, axis1=2, axis2=3)) / Kt
        empty = tr <= 0
        valid = self.band.t < self.band.NT / FS
        Bv = B[valid][:, :K]
        rho = np.full(tr.shape, float(self.opts["ridge"]))
        limit = self.opts["amp_bound"] * self.track_peak
        if self.onset is not None:
            u = np.zeros(Kt)
            u[:K] = 1.0                                                     # the string columns (not the room's)
            rhs = np.concatenate([r[..., None], np.broadcast_to(u, r.shape)[..., None].astype(complex)], axis=-1)
        for _ in range(16):
            H = G + (rho * tr)[..., None, None] * np.eye(Kt)
            H[empty] = np.eye(Kt)
            if self.onset is None:
                a = np.linalg.solve(H, r[..., None])[..., 0]
            else:
                x = np.linalg.solve(H, rhs)                                 # H^-1 r, H^-1 u
                xr, xu = x[..., 0], x[..., 1]
                mu = (self.onset - xr[..., :K].sum(axis=-1)) / np.maximum(np.real(xu[..., :K].sum(axis=-1)), 1e-300)
                a = xr + mu[..., None] * xu
            peak = np.abs(np.einsum("mk,lck->lcm", Bv, a[..., :K], optimize=True)).max(axis=2)
            bad = (peak > limit) & ~empty
            if not bad.any():
                break
            self.bounded += int(bad.sum())
            rho = np.where(bad, rho * 10.0, rho)
        else:
            scale = np.where(bad, limit / np.maximum(peak, 1e-300), 1.0)
            a = a * scale[..., None]
        return a[..., :K]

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

    def costs(self, s, f, windows):
        """Weighted residual energy over each time window [(t0, t1), ...] (all frames for None)."""
        _, _, res = self.solve(s, f, return_resid=True)
        e = (np.abs(res) ** 2).sum(axis=(0, 2))
        t = self.band.t
        return np.array([e.sum() if w is None else e[(t >= w[0]) & (t < w[1])].sum() for w in windows])

    def total(self, window=None):
        e = (np.abs(self.w * self.c) ** 2).sum(axis=(0, 2))
        if window is not None:
            t = self.band.t
            e = e[(t >= window[0]) & (t < window[1])]
        return float(e.sum()) + 1e-300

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
        s = np.clip(-lam.real, self.s_min, 400.0)
        f = self.band.f_carrier + np.clip(lam.imag / (2 * np.pi), -self.band.h, self.band.h)
        return s, f

    # --- variable projection (Kaufman's Jacobian, analytic)
    def _eval(self, x, K):
        fc = self.band.f_carrier
        s, f = np.exp(x[:K]), fc + x[K:]
        B, Bp = self.band.basis(s, f, deriv=True)
        w2 = self.w ** 2
        G = np.einsum("mk,lmc,mj->lckj", B.conj(), w2, B, optimize=True)
        r = np.einsum("mk,lmc->lck", B.conj(), w2 * self.c, optimize=True)
        tr = np.real(np.trace(G, axis1=2, axis2=3)) / K
        empty = tr <= 0
        G = G + (self.opts["ridge"] * tr)[..., None, None] * np.eye(K)
        G[empty] = np.eye(K)
        Hm = np.einsum("mk,lmc,mj->lckj", B.conj(), w2, Bp, optimize=True)
        sol = np.linalg.solve(G, np.concatenate([r[..., None], Hm], axis=-1))
        a = sol[..., 0]                                                     # (L, C, K)
        X = sol[..., 1:]                                                    # (L, C, K, K)
        model = np.einsum("mk,lck->lmc", B, a, optimize=True)
        res = self.w * (self.c - model)                                     # (L, M, C)
        D = Bp[None, None] - np.einsum("mk,lckj->lcmj", B, X, optimize=True)  # (L, C, M, K)
        Jmu = -(self.w.transpose(0, 2, 1)[..., None] * D * a[:, :, None, :])  # d res / d mu_i
        Jmu = Jmu.transpose(0, 2, 1, 3)                                     # (L, M, C, K)
        return res, Jmu, s

    def refine(self, s, f, max_nfev=None):
        K = len(s)
        h = self.band.h
        fc = self.band.f_carrier
        x0 = np.concatenate([np.log(np.clip(s, self.s_min * 1.05, 399.0)), np.clip(f - fc, -h * 0.999, h * 0.999)])
        lo = np.concatenate([np.full(K, math.log(self.s_min)), np.full(K, -h)])
        hi = np.concatenate([np.full(K, math.log(400.0)), np.full(K, h)])
        mask = self.w > 0
        cache = {}

        def ev(x):
            key = x.tobytes()
            if key not in cache:
                cache.clear()
                cache[key] = self._eval(x, K)
            return cache[key]

        def fun(x):
            res, _, _ = ev(x)
            r = res[mask]
            return np.concatenate([r.real, r.imag])

        def jac(x):
            _, Jmu, s_ = ev(x)
            J = Jmu[mask]                                                   # (rows, K)
            Js = J * (-s_ / FS)[None, :]
            Jf = J * (2j * np.pi / FS)
            Jc = np.concatenate([Js, Jf], axis=1)
            return np.concatenate([Jc.real, Jc.imag], axis=0)

        try:
            sol = least_squares(fun, x0, jac=jac, bounds=(lo, hi), method="trf", x_scale="jac",
                                max_nfev=max_nfev or self.opts["max_nfev"])
            x = sol.x
        except (ValueError, np.linalg.LinAlgError):
            x = x0
        return np.exp(x[:K]), fc + x[K:]


def _close(s1, f1, s2, f2):
    return abs(f1 - f2) / 0.5 + abs(math.log(s1 / s2)) / math.log(2.0) < 1.0


def fit_partial(pf, n, opts):
    """Poles (s, f) and amplitudes (L, C, K) of one partial. Returns dict or None.

    Orders are chosen per segment on that segment's own frames; backward elimination drops a component only if it is
    cheap both over all frames and over the early segment, so a strong but short-lived (prompt) component is never
    traded for the long tail's many frames. With opts['joint_early'] (not for order_fixed) the fit is also made with
    the early order chosen beside the late segment's poles, and the result with the smaller error is kept: neither
    start is better everywhere (F#3: the joint start fixes the first partial, 2.0 -> 0.8 dB in the gate, and loses the
    fifth, 0.4 -> 6.2 dB)."""
    if pf.n_active.sum() == 0 or pf.n_active.max() < 12:
        return None
    if opts.get("joint_early") and not opts.get("order_fixed"):
        a = _fit_partial(pf, n, dict(opts, joint_early=False))
        b = _fit_partial(pf, n, opts)
        if a is None or (b is not None and b["err"] < a["err"]):
            return b
        return a
    return _fit_partial(pf, n, opts)


def _fit_partial(pf, n, opts):
    kmax = opts["kmax_low"] if n <= opts["n_low"] else opts["kmax"]
    t_floor = float(np.median(pf.t_end[np.array(opts["esprit_layers"]) - 1]))
    ta = float(np.clip(t_floor / 4.0, 0.4, 2.5))
    layers = opts["esprit_layers"]
    W_early, W_late = (opts["t0"], ta), (ta, t_floor + 1e-9)
    windows = [None, W_early]
    totals = np.array([pf.total(), pf.total(W_early)])

    def select(cands, win):
        best = None
        for s, f in cands:
            c = pf.costs(s, f, [win])[0]
            if best is None or c < opts["gain_rule"] * best[0]:
                best = (c, s, f)
        return best

    if opts.get("order_fixed"):
        # treble: the partial's lines change with velocity (the loud layers' early lines sit 1-2 Hz from the soft
        # layers'), so poles shared by the 16 layers need many components; take each segment's ESPRIT at a fixed high
        # order and let refinement and backward elimination decide (measured on C6's third partial: error -2 dB at
        # the selected orders, -13.6 dB with 10 + 10 refined)
        def select(cands, win):
            if not cands:
                return None
            s_, f_ = cands[-1]
            return pf.costs(s_, f_, [win])[0], s_, f_
        kmax = opts["order_fixed"]
    late = select(pf.esprit_poles(ta, t_floor, kmax, layers), W_late) if t_floor > ta + 0.5 else None
    early_c = pf.esprit_poles(opts["t0"], ta, kmax, layers)
    if opts.get("joint_early") and late is not None and not opts.get("order_fixed"):
        # the early segment also holds the slow components (a fast partial that dives 50 dB and re-emerges on its
        # slow string): its order is chosen with the late segment's poles beside it, or the slow part costs every
        # early candidate alike and the lowest order wins (C2's third partial: -6.9 dB, -14.3 dB joint)
        early = None
        for s_, f_ in early_c:
            c = pf.costs(np.concatenate([late[1], s_]), np.concatenate([late[2], f_]), [W_early])[0]
            if early is None or c < opts["gain_rule"] * early[0]:
                early = (c, s_, f_)
    else:
        early = select(early_c, W_early)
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

    def increases(s, f):
        c = pf.costs(s, f, windows)
        if len(s) == 1:
            return c, np.array([[1.0, 1.0]])
        inc = []
        for i in range(len(s)):
            keep = np.arange(len(s)) != i
            inc.append((pf.costs(s[keep], f[keep], windows) - c) / np.maximum(c, 1e-300))
        return c, np.array(inc)

    # backward elimination
    while len(s) > 1:
        c, inc = increases(s, f)
        worst = inc.max(axis=1)
        i = int(np.argmin(worst))
        if worst[i] < opts["elim_rule"]:
            keep = np.arange(len(s)) != i
            s, f = pf.refine(s[keep], f[keep], max_nfev=opts.get("elim_nfev"))
        else:
            break
    c, inc = increases(s, f)
    # importance for pruning: the larger relative cost increase (all frames, early segment), re the partial's totals
    imp = (inc * c[None, :] / totals[None, :]).max(axis=1)
    return dict(n=n, s=s, f=f, a=pf.amplitudes(s, f), err=c[0] / totals[0], inc=imp)


# ------------------------------------------------------------------------------------------------
# driver

def _bands_for(parts, f0, N, NT, X):
    """Yield (j, part, band, tracks) with the final band of each partial (or treble line group).

    parts: dicts with n, fc, lo, hi (the group's outer lines; lo = hi = fc for a law partial), found, off_law. The band
    is centred on fc with half-width h = (hi - lo) / 2 + min(0.45 x gap, max(40 Hz, 6 x decay rate estimated over the
    loud layers' first 0.5 s)), gap = the distance from the group's outer line to the nearer neighbour's: for a single
    line exactly the plan's min(0.45 x spacing, max(40 Hz, 6 x decay))."""
    for j, p in enumerate(parts):
        fp, lo, hi = p["fc"], p["lo"], p["hi"]
        if j > 0:
            g_prev = lo - parts[j - 1]["hi"]
        else:
            g_prev = (parts[1]["lo"] - hi) if len(parts) > 1 else f0
        g_next = parts[j + 1]["lo"] - hi if j + 1 < len(parts) else g_prev
        gap = min(g_prev, g_next)
        half = 0.5 * (hi - lo)
        band = Band(fp, half + min(0.45 * gap, 40.0), N, NT)
        tr = np.stack([band.extract(Xl) for Xl in X])
        # decay estimate (1/s) from the loud layers' first 0.5 s
        mag = np.abs(tr[9:]).mean(axis=(0, 2))
        sel = (band.t > 0.03) & (band.t < 0.5)
        s_est = 0.0
        if sel.sum() > 4 and np.all(mag[sel] > 0):
            s_est = max(0.0, -np.polyfit(band.t[sel], np.log(mag[sel]), 1)[0])
        h = half + min(0.45 * gap, max(40.0, 6.0 * s_est))
        if abs(h - band.h) > 1e-9:
            band = Band(fp, h, N, NT)
            tr = np.stack([band.extract(Xl) for Xl in X])
        yield j, p, band, tr


def analyse(audio, opts=None, log=None):
    """Fits every partial of one anchor. Returns dict(partials, f0, B, fits): fits[i] has n, s, f, a (L, C, K) in the
    layers' own onset frames (track units: the real mode amplitude is 2 a), err, inc, h, found, off_law."""
    import time
    opts = dict(DEFAULTS, **(opts or {}))
    treble = audio.key >= opts["treble_key"]
    if treble:
        parts, f0, B = picked_partials(audio, opts)
    else:
        partials, f0, B = partial_frequencies(audio, opts)
        parts = [dict(n=n, fc=fp, lo=fp, hi=fp, found=found, off_law=False) for n, fp, found in partials]
    NT = audio.n
    N = rio.fast_len(NT + int(0.5 * FS))
    X = [sfft.fft(audio.seg[l], N, axis=0) for l in range(len(audio.seg))]
    peak = layer_peaks(audio)
    fits = []
    if treble:
        opts = dict(opts, floor_mode=opts["floor_mode_treble"])
    o = dict(opts, kmax=opts["kmax_treble"], kmax_low=opts["kmax_treble"], order_fixed=opts["order_fixed_treble"]) \
        if treble else opts
    held = {}
    hold = opts.get("floor_mode") == "hybrid" and opts.get("onset_hold", False) and opts.get("noise_tol_db") is not None
    for j, p, band, tr in _bands_for(parts, f0, N, NT, X):
        t1 = time.time()
        pf = PartialFit(band, tr, opts, peak)
        n = p["n"]
        if hold:
            pf_old = PartialFit(band, tr, dict(opts, noise_tol_db=None), peak)
            if not np.array_equal(pf_old.floor, pf.floor):
                r_old = fit_partial(pf_old, n, o)
                if r_old is not None:
                    r_old = _without_room(pf_old, r_old, p["fc"], band, dict(opts, noise_tol_db=None))
                held[j] = r_old
                if r_old is not None:
                    r_old.update(j=j, n=n, h=band.h, fp=p["fc"], found=p["found"], off_law=p["off_law"])
        r = fit_partial(pf, n, o)
        if r is None:
            continue
        r = _without_room(pf, r, p["fc"], band, opts)
        if r is None:
            continue
        r["j"] = j
        r["bounded"] = pf.bounded
        r["t60_cap"] = 6.908 / pf.s_min
        r["h"] = band.h
        r["found"] = p["found"]
        r["off_law"] = p["off_law"]
        r["fp"] = p["fc"]
        fits.append(r)
        if log:
            log(f"  {audio.note} n{n:3d} f {p['fc']:8.2f} h {band.h:6.1f} K {len(r['s'])} err {10 * math.log10(r['err'] + 1e-30):6.1f} dB"
                f" ({time.time() - t1:4.1f} s)")
    return dict(partials=parts, f0=f0, B=B, fits=fits, N=N, NT=NT, X=X, opts=opts, peak=peak, treble=treble,
                held=held)


def room_in_band(band, opts):
    """The room lines (opts room_lines) inside a partial's band."""
    lines = np.asarray(opts.get("room_lines", ()), float)
    return lines[np.abs(lines - band.fc) <= band.h]


def _without_room(pf, r, fp, band, opts):
    """B19: a component within room_near_hz of a room line that is not the partial itself (more than
    max(1 Hz, room_partial_tol x fp) from the partial's measured frequency fp) is the room's hum, not the string: it is
    dropped, and the amplitudes are re-solved with every room line of the band as a stationary nuisance column."""
    room = room_in_band(band, opts)
    r["room_dropped"] = 0
    if not len(room):
        return r
    near = np.array([np.min(np.abs(room - f)) < opts["room_near_hz"] for f in r["f"]])
    genuine = np.abs(r["f"] - fp) <= max(1.0, opts["room_partial_tol"] * fp)
    drop = near & ~genuine
    if drop.all():
        return None
    keep = ~drop
    r["s"], r["f"], r["inc"] = r["s"][keep], r["f"][keep], r["inc"][keep]
    r["a"] = pf.amplitudes(r["s"], r["f"], room)
    r["room_dropped"] = int(drop.sum())
    return r


def layer_peaks(audio):
    """Peak |x| per layer and channel, in track units (a sinusoid of amplitude A has |track| = A / 2)."""
    return np.array([0.5 * np.abs(x).max(axis=0) for x in audio.seg])


def resolve_amplitudes(res, keep):
    """Re-solve the amplitudes of the partials that lost modes in pruning. keep: list of bool arrays per fit."""
    X, N, NT, opts = res["X"], res["N"], res["NT"], res["opts"]
    for r, k in zip(res["fits"], keep):
        if k.all() or not k.any():
            continue
        band = Band(r["fp"], r["h"], N, NT)
        tr = np.stack([band.extract(Xl) for Xl in X])
        pf = PartialFit(band, tr, opts, res["peak"])
        pf.onset = r.get("onset")
        r["s"], r["f"], r["inc"] = r["s"][k], r["f"][k], r["inc"][k]
        r["a"] = pf.amplitudes(r["s"], r["f"], room_in_band(band, opts))


def prune(res, budget):
    """Drops the least important modes until at most `budget` remain. Importance: the relative weighted-cost increase
    when the mode is removed, times the square root of its partial's level re the key's strongest partial (so a weak
    high partial's mode goes before a main partial's)."""
    fits = res["fits"]
    total = sum(len(r["s"]) for r in fits)
    if total <= budget:
        return 0
    lvl = np.array([np.sqrt(np.mean(np.abs(r["a"][9:]) ** 2) * len(r["s"])) for r in fits])
    lvl = lvl / (lvl.max() + 1e-300)
    imp = []
    for j, r in enumerate(fits):
        for i in range(len(r["s"])):
            imp.append((r["inc"][i] * math.sqrt(lvl[j]), j, i))
    imp.sort()
    keep = [np.ones(len(r["s"]), bool) for r in fits]
    for _, j, i in imp[: total - budget]:
        keep[j][i] = False
    resolve_amplitudes(res, keep)
    res["fits"] = [r for r, k in zip(fits, keep) if k.any()]
    return total - budget


def hold_onsets(res, budget):
    """B21b (onset_hold): the partials whose track floors noise_tol_db changes keep, per layer and channel, the onset
    their fit has under the old rule (noise_tol_db None), after that rule's pruning, i.e. the current model's: their
    amplitudes are solved again on their new poles under that equality. A partial's model starts with a step (its
    value at the layer's onset) whose spectrum reaches far bands, and the body and strike fits are built around it.
    Refitting F#5's fundamental under the 6 dB rule moved its step's part in the 39-50 Hz band (first 100 ms, the
    strings alone) by up to 23 dB (layer 8), and the body's 39-50 Hz poles then fell 5-10 dB from 0.5 to 2 s in layers
    5-11; F#6's moved its 2-2.5 kHz attack by 1.7-1.9 dB, and the strike modes there went from 3 to 2 (3.4-3.6 dB
    down in layers 7-8). The step's spectrum far from the partial is (sum a) / (j 2 pi f - lambda) for all its
    components alike (their frequencies lie within a few per cent), so holding the complex sum (not only its real
    part, x(0): below the partial the spectrum is about -2 Im(sum a) / omega) holds it in every far band; with the hold
    the scan finds no band worse at the five anchors the rule changes.
    Returns the old rule's final fits by band (j), for hold_pruned, or None."""
    held = res.get("held") or {}
    if not held:
        return None
    import copy
    X, N, NT, opts = res["X"], res["N"], res["NT"], res["opts"]
    old_opts = dict(opts, noise_tol_db=None)
    old = dict(res, opts=old_opts, fits=[copy.deepcopy(held[r["j"]]) if r["j"] in held else copy.deepcopy(r)
                                         for r in res["fits"] if r["j"] not in held or held[r["j"]] is not None])
    old["fits"] += [copy.deepcopy(r) for j, r in held.items() if r is not None
                    and all(f["j"] != j for f in res["fits"])]
    prune(old, budget)
    L, C = res["fits"][0]["a"].shape[:2] if res["fits"] else (0, 0)
    target = {j: np.zeros((L, C), complex) for j in held}
    for r in old["fits"]:
        if r["j"] in held:
            target[r["j"]] = r["a"].sum(axis=2)
    res["held_info"] = []
    for r in res["fits"]:
        if r["j"] not in held:
            continue
        band = Band(r["fp"], r["h"], N, NT)
        tr = np.stack([band.extract(Xl) for Xl in X])
        pf = PartialFit(band, tr, opts, res["peak"])
        pf.onset = r["onset"] = target[r["j"]]
        before = r["a"].sum(axis=2)
        r["a"] = pf.amplitudes(r["s"], r["f"], room_in_band(band, opts))
        moved = np.abs(before - target[r["j"]]).max() / max(np.abs(target[r["j"]]).max(), 1e-300)
        res["held_info"].append((int(r["n"]), float(moved), float(np.abs(r["a"].sum(axis=2) - target[r["j"]]).max()
                                                               / max(np.abs(target[r["j"]]).max(), 1e-300))))
    return {r["j"]: r for r in old["fits"]}


def hold_pruned(res, old):
    """B21b (onset_hold), after the pruning: a partial the held ones displaced in the key's budget (D#5: its second
    partial keeps one mode more, its ninth one fewer) ends unlike the old rule's; it too is solved again with the old
    rule's onset (zero for a partial that rule pruned away). Every other partial is the old rule's to the bit."""
    if old is None:
        return
    X, N, NT, opts = res["X"], res["N"], res["NT"], res["opts"]
    held = res.get("held") or {}
    for r in res["fits"]:
        if r["j"] in held:
            continue
        o = old.get(r["j"])
        if o is not None and np.array_equal(o["s"], r["s"]) and np.array_equal(o["f"], r["f"]) \
                and np.array_equal(o["a"], r["a"]):
            continue
        L, C = r["a"].shape[:2]
        target = o["a"].sum(axis=2) if o is not None else np.zeros((L, C), complex)
        band = Band(r["fp"], r["h"], N, NT)
        tr = np.stack([band.extract(Xl) for Xl in X])
        pf = PartialFit(band, tr, opts, res["peak"])
        pf.onset = r["onset"] = target
        before = r["a"].sum(axis=2)
        r["a"] = pf.amplitudes(r["s"], r["f"], room_in_band(band, opts))
        res["held_info"].append((int(r["n"]), float(np.abs(before - target).max() / max(np.abs(target).max(), 1e-300)),
                                 float(np.abs(r["a"].sum(axis=2) - target).max() / max(np.abs(target).max(), 1e-300))))


def assemble(res, audio, budget=320):
    """Pruned, aligned string modes of one anchor: dict for model.KeyModel.strings plus the layer onsets and info."""
    from . import model as mdl
    old = hold_onsets(res, budget)
    pruned = prune(res, budget)
    hold_pruned(res, old)
    fits = res["fits"]
    s = np.concatenate([r["s"] for r in fits])
    f = np.concatenate([r["f"] for r in fits])
    A = 2.0 * np.concatenate([r["a"] for r in fits], axis=2)              # (L, C, K), own frames
    part = np.concatenate([np.full(len(r["s"]), r["n"], np.int16) for r in fits])
    flags = np.concatenate([np.full(len(r["s"]), (1 if r["found"] else 0) | (2 if r.get("off_law") else 0), np.uint8)
                            for r in fits])
    d = rio.align_onsets(audio)
    lam = -s + 2j * np.pi * f
    A = A * np.exp(-lam[None, None, :] * d[:, None, None])                 # common frame
    life = mdl.lifetime(s, np.sqrt(0.5 * (np.abs(A[9]) ** 2).sum(axis=0)))
    order = np.lexsort((f, -life))
    strings = dict(partial=part[order], flags=flags[order], freq=f[order], decay=s[order], amp=A[:, :, order],
                   lifetime=life[order])
    info = dict(bounded_blocks=int(sum(r.get("bounded", 0) for r in fits)),
                onset_held=[[n, round(m, 4), round(e, 6)] for n, m, e in res.get("held_info", [])],
                room_dropped=int(sum(r.get("room_dropped", 0) for r in fits)),
                t60_max=float(np.max(6.908 / s)) if len(s) else 0.0,
                f0=float(res["f0"]), B=float(res["B"]), pruned=int(pruned), modes=int(len(s)), treble=bool(res["treble"]),
                partials=int(len(fits)), seconds=float(audio.seconds),
                err_db_median=float(10 * np.log10(np.median([r["err"] for r in fits]) + 1e-30)))
    p1 = [r for r in fits if r["n"] == 1]
    info["f1"] = float(p1[0]["fp"]) if p1 else float(res["f0"])
    return strings, d, info
