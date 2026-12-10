"""
Fitting damped modes to a recording's third-octave band energies (B11: the release and pedal noise).

The gate (compare_to_recordings.py) scores 1/3-octave band levels of 2048-sample Hann frames, hop 1024; it cannot
see phase. So noise-like sounds are fitted in exactly those terms: a dictionary of modes (pole x start time), each
column the band energies its unit-amplitude mode puts into every frame (computed with the gate's own STFT), and non-negative weights fitted by multiplicative updates of a beta-divergence
(beta 0.5: between Itakura-Saito, which reads level ratios like dB, and KL, which keeps a mode from overshooting where
the recording is quiet). The weights are energies; the amplitudes are their square roots in sine phase (every mode starts from zero: a mode
that started on a step would click, spreading its energy up the spectrum at 6 dB/octave, far over a recording's
quiet treble; from zero the start falls at 12 dB/octave) with a seeded random sign.

Start times lie on a grid of STEP samples. Everything is at 48 kHz, mono per channel.
"""

import math

import numpy as np
from scipy import signal, sparse

FS = 48000
NPERSEG, HOP = 2048, 1024
SUB = 4
STEP = HOP // SUB                    # 256 samples, 5.3 ms
STAIR = 128                          # staircase step (samples): see stair_time
EDGES = 31.25 * 2 ** (np.arange(0, 30) / 3)
EDGES = EDGES[EDGES <= 16500]
NB = len(EDGES) - 1
_BINS = np.fft.rfftfreq(NPERSEG, 1.0 / FS)
IND = np.array([((_BINS >= EDGES[i]) & (_BINS < EDGES[i + 1])).astype(np.float64) for i in range(NB)])
CENTRES = np.sqrt(EDGES[:-1] * EDGES[1:])


def stair_time(tau):
    """The staircase clock (s): an extra decay e acts as exp(-e stair_time(t)), one step every STAIR samples (the
    engine multiplies a shared pole's contribution by exp(-e STAIR / fs) at each step by re-injection)."""
    return np.floor(np.asarray(tau) * FS / STAIR + 1e-9) * (STAIR / FS)


def band_energy(x):
    """(NB, frames) linear band energies of a mono signal, exactly as compare_to_recordings.band_levels (before dB)."""
    _f, _t, Z = signal.stft(x, FS, nperseg=NPERSEG, noverlap=NPERSEG - HOP)
    return IND @ (np.abs(Z) ** 2)


def gate_frames(n):
    """Frames band_energy returns for n samples."""
    return n // HOP + 1


class Dictionary:
    """Band-energy profiles of unit modes, per pole and start phase (start = 2 HOP + r STEP in a padded signal).

    column(p, q, K): the (NB, K) energies of pole p starting at sample q STEP of a K-frame recording."""

    def __init__(self, freq, decay, frames, extra=None, batch=48):
        self.freq = np.asarray(freq, float)
        self.decay = np.asarray(decay, float)
        self.extra = np.zeros(len(self.freq)) if extra is None else np.asarray(extra, float)
        self.frames = int(frames)
        P = len(self.freq)
        n = (self.frames + 3) * HOP
        nn = np.arange(n)
        self.base = np.zeros((SUB, P, NB, self.frames + 3), np.float32)
        for r in range(SUB):
            n0 = 2 * HOP + r * STEP
            tt = (nn - n0) / FS
            on = nn >= n0
            for b0 in range(0, P, batch):
                f = self.freq[b0:b0 + batch, None]
                s = self.decay[b0:b0 + batch, None]
                e = self.extra[b0:b0 + batch, None]
                tau = np.maximum(tt, 0.0)
                env = np.where(on, np.exp(-s * tau - e * stair_time(tau)), 0.0)
                ph = 2 * math.pi * f * tt
                _f, _t, Z = signal.stft(env * np.sin(ph), FS, nperseg=NPERSEG, noverlap=NPERSEG - HOP, axis=-1)
                E = np.einsum("bf,pfk->pbk", IND, np.abs(Z) ** 2)
                self.base[r, b0:b0 + batch] = E[:, :, :self.frames + 3].astype(np.float32)

    def column(self, p, q, K):
        m, r = divmod(int(q), SUB)
        out = np.zeros((NB, K), np.float32)
        lo = max(0, m - 2)                       # frame k reads base frame k - m + 2
        hi = min(K, self.frames + 3 + m - 2)
        if hi > lo:
            out[:, lo:hi] = self.base[r, p, :, lo - m + 2:hi - m + 2]
        return out


def build_matrix(dic, cols, K, rel_floor=1e-7):
    """Sparse (NB K, len(cols)) matrix of the columns [(pole, q)], entries under rel_floor x the column's peak dropped."""
    data, rows, idx = [], [], []
    for j, (p, q) in enumerate(cols):
        c = dic.column(p, q, K).ravel()
        mx = c.max()
        if mx <= 0:
            continue
        nz = np.flatnonzero(c > rel_floor * mx)
        data.append(c[nz])
        rows.append(nz)
        idx.append(np.full(len(nz), j))
    if not data:
        return sparse.csc_matrix((NB * K, len(cols)))
    return sparse.csc_matrix((np.concatenate(data), (np.concatenate(rows), np.concatenate(idx))), shape=(NB * K, len(cols)))


def fit_weights(A, V, W, iters=400, beta=0.5, x0=None, eps=1e-20):
    """Non-negative x minimising the W-weighted beta-divergence between V and A x (multiplicative updates)."""
    A = sparse.csc_matrix(A)
    At = A.T.tocsr()
    V = np.maximum(V, eps)
    if x0 is None:
        # Start every column at the level that would explain a small share of its rows' target.
        num = At @ (W * V)
        den = At @ W + 1e-30
        cs = np.asarray(A.sum(axis=0)).ravel() + 1e-30
        x = 0.01 * num / (den * cs / np.maximum(np.asarray((A > 0).sum(axis=0)).ravel(), 1))
    else:
        x = np.asarray(x0, float).copy()
    x = np.maximum(x, 1e-30)
    for _ in range(iters):
        M = A @ x + eps
        num = At @ (W * V * M ** (beta - 2.0))
        den = At @ (W * M ** (beta - 1.0)) + 1e-30
        x *= num / den
    return x


def importance(A, targets, xs):
    """Each column's share of the weighted targets it explains, summed over the channels (the metric is in dB, so a
    quiet band's cells count as much as the loud ones)."""
    return sum(xc * (A.T @ (W.ravel() / np.maximum(V.ravel(), 1e-20))) for (V, W, *_r), xc in zip(targets, xs))


def prune(A, targets, xs, groups, budgets, iters=150, final_iters=300):
    """Sparse selection by iterative pruning: from the full solutions xs (one per channel), halve each group's active
    columns by importance (never below its budget) and refit every channel from where it was, until every group is
    within its budget; then refit once more. One-shot pruning of the full solution keeps columns that only worked
    alongside the ones it drops (pedalU1 at 256 columns: 6.3 dB incoherent error one-shot, 1.9 dB iterative).
    groups: each column's group; budgets: {group: max columns}, every group present. -> (column indices, weights)."""
    groups = np.asarray(groups)
    idx = np.arange(A.shape[1])
    xk = [np.asarray(x, float) for x in xs]
    while True:
        Ak = A[:, idx]
        imp = importance(Ak, targets, xk)
        parts, over = [], False
        for g, b in budgets.items():
            sel = np.flatnonzero(groups[idx] == g)
            if len(sel) > b:
                over = True
                sel = sel[np.argsort(-imp[sel])[:max(b, len(sel) // 2)]]
            parts.append(sel)
        if not over:
            break
        keep = np.sort(np.concatenate(parts))
        idx = idx[keep]
        xk = [fit_weights(A[:, idx], V.ravel(), W.ravel(), iters=iters, x0=xc[keep]) for (V, W, *_r), xc in zip(targets, xk)]
    xk = [fit_weights(A[:, idx], V.ravel(), W.ravel(), iters=final_iters, x0=xc) for (V, W, *_r), xc in zip(targets, xk)]
    return idx, xk


def divergence(V, M, W, beta=0.5, eps=1e-20):
    V, M = np.maximum(V, eps), np.maximum(M, eps)
    d = (V ** beta + (beta - 1) * M ** beta - beta * V * M ** (beta - 1)) / (beta * (beta - 1))
    return float(np.sum(W * d) / max(np.sum(W), 1e-30))


def sine_phase(n, rng):
    """(n, 2) complex unit amplitudes: sine phase (-j) with a random sign per mode and channel."""
    return -1j * rng.choice([-1.0, 1.0], size=(n, 2))


def synth(freq, decay, start, amp, n, extra=None):
    """sum_i Re amp_i exp((-decay_i + j 2 pi freq_i)(t - start_i) - extra_i stair_time(t - start_i)) for t >= start_i
    (start in samples, n samples)."""
    y = np.zeros(n)
    extra = np.zeros(len(freq)) if extra is None else extra
    for f, s, t0, a, e in zip(freq, decay, start, amp, extra):
        t0 = int(t0)
        if t0 >= n or a == 0:
            continue
        tt = np.arange(n - t0) / FS
        y[t0:] += np.real(a * np.exp((-s + 2j * math.pi * f) * tt - e * stair_time(tt)))
    return y


_BAND_OF_BIN = np.full(len(_BINS), -1)
for _b in range(NB):
    _BAND_OF_BIN[(_BINS >= EDGES[_b]) & (_BINS < EDGES[_b + 1])] = _b


FACTORS = (-1.0, 0.7071, 1.4142)
G_MIN, G_MAX = 1.0 / 16.0, 4.0


def optimise_signs(freq, decay, start, mag, target_db, mask, n, signs, passes=4, halfbins=6, batch=64, extra=None):
    """Greedy polish of sine-phase modes (Re -j g |a| exp(lambda (t - start)), t >= start) so the gate's band levels of
    their sum over n samples match target_db (NB, frames) on mask: energies fitted under the incoherent assumption
    still interfere inside a band and frame (two modes of one band beat; one pole started twice adds coherently), up
    to several dB. Each mode in turn (loudest first) takes the best of: its sign flipped, its gain g times 0.71 or
    1.41 (|g| within [1/16, 4]), or no change, judged on the real sum's band levels (mean |dB error|, the gate's own
    measure). Each mode's STFT is kept within +-halfbins of its frequency.
    -> (g, mean |dB error| before, after) for one channel (g starts as the given signs)."""
    K = target_db.shape[1]
    J = len(freq)
    signs = np.asarray(signs, float).copy()
    if J == 0:
        return signs, 0.0, 0.0
    lo = np.clip(np.rint(np.asarray(freq) / (FS / NPERSEG)).astype(int) - halfbins, 0, len(_BINS) - 1)
    hi = np.clip(lo + 2 * halfbins + 1, 1, len(_BINS))
    parts = []
    Ztot = np.zeros((len(_BINS), K), complex)
    nn = np.arange(n)
    for b0 in range(0, J, batch):
        sl = slice(b0, min(J, b0 + batch))
        tt = (nn[None, :] - np.asarray(start)[sl, None]) / FS
        on = tt >= 0
        ex = (np.zeros(J) if extra is None else np.asarray(extra))[sl, None]
        x = np.where(on, np.asarray(mag)[sl, None] * np.exp(-np.asarray(decay)[sl, None] * np.maximum(tt, 0)
                                                           - ex * stair_time(np.maximum(tt, 0)))
                     * np.sin(2 * math.pi * np.asarray(freq)[sl, None] * tt), 0.0)
        _f, _t, Z = signal.stft(x, FS, nperseg=NPERSEG, noverlap=NPERSEG - HOP, axis=-1)
        Z = Z[:, :, :K]
        for i, j in enumerate(range(sl.start, sl.stop)):
            zj = Z[i, lo[j]:hi[j]].copy()
            parts.append(zj)
            Ztot[lo[j]:hi[j]] += signs[j] * zj
    E = IND @ (np.abs(Ztot) ** 2)
    T = target_db
    w = mask.astype(float)

    def cost_cells(Eb, rows):
        return np.abs(10 * np.log10(Eb + 1e-14) - T[rows]) * w[rows]

    before = float((cost_cells(E, slice(None)).sum()) / max(w.sum(), 1))
    order = np.argsort(-np.asarray(mag))
    for _p in range(passes):
        changed = 0
        for j in order:
            bands = _BAND_OF_BIN[lo[j]:hi[j]]
            ok = bands >= 0
            if not ok.any():
                continue
            Zs = Ztot[lo[j]:hi[j]]
            bb = bands[ok]
            ub, first = np.unique(bb, return_index=True)
            base = cost_cells(E[ub], ub).sum()
            best = (-1e-9, None, None, None)
            for c in FACTORS:
                g = signs[j] * c
                if not (G_MIN <= abs(g) <= G_MAX):
                    continue
                Zn = Zs + (g - signs[j]) * parts[j]
                d = (np.abs(Zn) ** 2 - np.abs(Zs) ** 2)[ok]
                Enew = np.maximum(E[ub] + np.add.reduceat(d, first, axis=0), 0.0)
                delta = cost_cells(Enew, ub).sum() - base
                if delta < best[0]:
                    best = (delta, g, Zn, Enew)
            if best[1] is not None:
                Ztot[lo[j]:hi[j]] = best[2]
                E[ub] = best[3]
                signs[j] = best[1]
                changed += 1
        if changed == 0:
            break
    E = IND @ (np.abs(Ztot) ** 2)          # fresh sums (no drift)
    after = float((cost_cells(E, slice(None)).sum()) / max(w.sum(), 1))
    return signs, before, after
