"""
The crossfade's band Grams (B20 round 3): per anchor and pair of neighbouring layers, the two layers' coherent powers
and cross power in each crossfade band, over the window the strict velocity test measures (a Hann window over the
first 0.5 s of the sound, both channels), from which the renderers solve the crossfade's weights
(model.KeyModel.crossfade, PianoModel::crossfade).

    python3 Tools/hybrid/resynth/xfade.py [--model-dir M] [--jobs N]     # writes M/xfade/xfade.npz (blob.py: XFAD)

Why coherent. Round 2 weighted each band by the layers' amplitude ratio from incoherent energies (sum |A|^2, no cross
terms): two layers whose modes partly cancel in a band (a strike mode and the string or body mode it corrects, or two
layers' strings at different phases) then moved that band by more than its share in one velocity step. Here a band's
power is what the test measures: the sum over its atoms (every string, class G and strike mode whose frequency lies
in the band, in the anchor's frame) of their windowed cross products.

The window. A part (layer centre velocity v) is x(t) = sum_i Re A_i exp(lambda_i (t - tau_i)), t >= tau_i (strings and
class G from the layer's onset, a strike mode from its own start, model.part_atoms' frame). Seen from a window start
T0 (u = t - T0 in [0, L], L = 0.5 s, W(u) = 0.5 - 0.5 cos(2 pi u / L)), atom i has the coefficient
c_i = A_i exp(lambda_i (T0 - tau_i)) and starts at D_i = max(0, tau_i - T0) (an atom that started before T0 is
advanced to it). Over a band's atoms, both channels, the Gram of parts q and r is

    G_qr = sum_ch Re sum_i,k c_q,i conj(c_r,k) M_ik,   M_ik = int_max(D_i, D_k)^L W(u)^2 exp((lambda_i + conj lambda_k) u) du,

in closed form (W^2 = 3/8 - cos(w u) / 2 + cos(2 w u) / 8, w = 2 pi / L). Two windows per pair: from the lower layer's
onset (index 0) and from the upper's (1); the renderers interpolate between them by the position of the sound's first
sample (model.xf_pivot_t), which starts between the two onsets.

Stored (blob section XFAD, model.XF_* for the units): per anchor, pair, window and band, the two powers as i16
10 log10 G in 0.01 dB (-32768: no atoms in the band) and the correlation Gab / sqrt(Gaa Gbb) as i16 in 1 / 32767.
The renderers read the quantised values, so model.py and the engine solve the same numbers.
"""

import argparse
import math
import os
import sys

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
from resynth import model as mdl  # noqa: E402

L = mdl.XFADE_SECONDS
OMEGA = 2.0 * math.pi / L
HM = {0: 3.0 / 8.0, 1: -1.0 / 4.0, -1: -1.0 / 4.0, 2: 1.0 / 16.0, -2: 1.0 / 16.0}   # W(u)^2 = sum h_m e^(j m w u)
PAIRS = mdl.LAYERS - 1
WINDOWS = 2
SILENT = -32768


def _phi(x):
    """(e^x - 1) / x, with its series near 0."""
    x = np.asarray(x, complex)
    small = np.abs(x) < 1e-4
    xs = np.where(small, 1.0, x)
    return np.where(small, 1.0 + x / 2.0 + x * x / 6.0, (np.exp(xs) - 1.0) / xs)


def kernel(lam, D):
    """(n, n) M_ik = int_{max(D_i, D_k)}^{L} W(u)^2 e^{(lam_i + conj lam_k) u} du."""
    Dm = np.maximum(D[:, None], D[None, :])
    ln = np.maximum(L - Dm, 0.0)
    z0 = lam[:, None] + np.conj(lam)[None, :]
    M = np.zeros(z0.shape, complex)
    for m, h in HM.items():
        z = z0 + 1j * m * OMEGA
        M += h * np.exp(z * Dm) * ln * _phi(z * ln)
    return M


def part_atoms(km, glob, velocity, T0):
    """(lam, c (2, n), D, band) of one part (a layer centre, untransposed: the anchor's frame) seen from window start
    T0: its strings, class G without the noise floor (the body's rule at the centre) and its strike modes."""
    lams, Cs, Ds, bands = [], [], [], []
    f, s, A, o = km.string_modes(velocity)
    lam = -s + 2j * np.pi * f
    lams.append(lam)
    Cs.append(A * np.exp(lam * T0)[None, :])
    Ds.append(np.full(len(f), max(0.0, o - T0)))
    bands.append(mdl.xf_band(f))
    if glob is not None and "amp" in km.body:
        Ab, ob = km.body_amplitudes(glob, velocity)
        sel = np.asarray(glob["kind"]) != 2
        fg, sg = np.asarray(glob["freq"], float)[sel], np.asarray(glob["decay"], float)[sel]
        lam = -sg + 2j * np.pi * fg
        lams.append(lam)
        Cs.append(Ab[:, sel] * np.exp(lam * T0)[None, :])
        Ds.append(np.full(len(fg), max(0.0, ob - T0)))
        bands.append(mdl.xf_band(fg))
    if len(km.strike.get("freq", ())):
        fk, sk, Ak, tk = km.strike_modes(velocity, 0.0, glob)
        lam = -sk + 2j * np.pi * fk
        lams.append(lam)
        Cs.append(Ak * np.exp(lam * (T0 - tk))[None, :])
        Ds.append(np.maximum(0.0, tk - T0))
        bands.append(mdl.xf_band(fk))
    return np.concatenate(lams), np.concatenate(Cs, axis=1), np.concatenate(Ds), np.concatenate(bands)


def band_gram(parts, T0):
    """(XF_BANDS, Q, Q) real Gram of the parts' band signals [(km, glob, velocity)] over the window from T0."""
    atoms = [part_atoms(km, glob, v, T0) for km, glob, v in parts]
    Q = len(parts)
    G = np.zeros((mdl.XF_BANDS, Q, Q))
    for b in range(mdl.XF_BANDS):
        lam, C, D, part = [], [], [], []
        for q, (l_, c_, d_, b_) in enumerate(atoms):
            sel = b_ == b
            lam.append(l_[sel])
            C.append(c_[:, sel])
            D.append(d_[sel])
            part.append(np.full(int(sel.sum()), q))
        lam, C, D, part = np.concatenate(lam), np.concatenate(C, axis=1), np.concatenate(D), np.concatenate(part)
        if not len(lam):
            continue
        M = kernel(lam, D)
        for q in range(Q):
            for r in range(Q):
                iq, ir = part == q, part == r
                G[b, q, r] = sum(float(np.real(C[ch, iq] @ M[np.ix_(iq, ir)] @ np.conj(C[ch, ir]))) for ch in range(2))
    return G


def anchor_grams(km, glob):
    """(PAIRS, WINDOWS, XF_BANDS, 3) float64 [Gaa, Gbb, Gab] of every neighbouring pair (j, j + 1), from layer j's
    onset (window 0) and from layer j + 1's (window 1)."""
    out = np.zeros((PAIRS, WINDOWS, mdl.XF_BANDS, 3))
    for j in range(PAIRS):
        c0, c1 = float(mdl.CENTRES[j]), float(mdl.CENTRES[j + 1])
        parts = [(km, glob, c0), (km, glob, c1)]
        for w, T0 in enumerate((km.onset_at(c0), km.onset_at(c1))):
            G = band_gram(parts, T0)
            out[j, w, :, 0], out[j, w, :, 1], out[j, w, :, 2] = G[:, 0, 0], G[:, 1, 1], G[:, 0, 1]
    return out


def quantise(grams):
    """(..., 3) float [Gaa, Gbb, Gab] -> (..., 3) int16 [Gaa dB x 100, Gbb dB x 100, rho x 32767]."""
    g = np.asarray(grams, float)
    out = np.zeros(g.shape, np.int16)
    for c in (0, 1):
        p = g[..., c]
        ok = np.isfinite(p) & (p > 0.0)
        q = np.rint(10.0 * np.log10(np.where(ok, p, 1.0)) * 100.0)
        out[..., c] = np.where(ok, np.clip(q, -32767, 32767), SILENT).astype(np.int16)
    both = (out[..., 0] != SILENT) & (out[..., 1] != SILENT)
    den = np.sqrt(np.where(both, g[..., 0] * g[..., 1], 1.0))
    rho = np.where(both, g[..., 2] / den, 0.0)
    out[..., 2] = np.clip(np.rint(rho * 32767.0), -32767, 32767).astype(np.int16)
    return out


def dequantise(q):
    """(..., 3) int16 -> (..., 3) float64 [Gaa, Gbb, Gab] (PianoModel::crossfadeGram mirrors it)."""
    q = np.asarray(q, np.int64)
    out = np.zeros(q.shape, float)
    for c in (0, 1):
        out[..., c] = np.where(q[..., c] == SILENT, 0.0, 10.0 ** (q[..., c] / 1000.0))
    out[..., 2] = q[..., 2] / 32767.0 * np.sqrt(out[..., 0] * out[..., 1])
    return out


def table_path(model_dir):
    return os.path.join(model_dir, "xfade", "xfade.npz")


def inputs_digest(km, glob):
    """Digest of what an anchor's Grams are computed from (its onsets, strings, strike modes, class G fields and the
    bank's poles, and the window and bands): a table made from another fit is not used (model.Model.attach_xfade)."""
    import hashlib
    h = hashlib.sha256(f"{L}:{mdl.XF_BAND_LOW}:{mdl.XF_BANDS}".encode())
    arrays = [km.onset] + [km.strings.get(n, ()) for n in ("freq", "decay", "amp")] \
        + [km.strike.get(n, ()) for n in ("freq", "decay", "delay", "amp")] \
        + [km.body.get(n, ()) for n in ("amp", "amp_ref", "gain_db")]
    if glob is not None:
        arrays += [glob.get(n, ()) for n in ("freq", "decay", "kind", "band")] + [np.asarray(str(glob.get("velocity", "")))]
    for x in arrays:
        h.update(np.ascontiguousarray(np.asarray(x)).tobytes())
    return h.hexdigest()[:16]


def _one(args):
    model_dir, key = args
    m = mdl.Model.load_nearest(model_dir, key)
    km = m.keys[key]
    return key, quantise(anchor_grams(km, m.global_modes)), inputs_digest(km, m.global_modes)


def build(model_dir, jobs=1):
    """Writes <model_dir>/xfade/xfade.npz: keys (A,), gram (A, PAIRS, WINDOWS, XF_BANDS, 3) int16 (quantise's
    units), inputs (A,) the anchors' inputs digests."""
    from resynth import io as rio
    names = [n[:-4] for n in os.listdir(model_dir)
             if n.endswith(".npz") and n != "global.npz" and not n.endswith(".tmp.npz")]
    keys = sorted(rio.note_key(n) for n in names)
    work = [(model_dir, k) for k in keys]
    if jobs > 1:
        import multiprocessing as mp
        with mp.get_context("fork").Pool(jobs) as pool:
            res = {k: (g, i) for k, g, i in pool.map(_one, work)}
    else:
        res = {k: (g, i) for k, g, i in map(_one, work)}
    path = table_path(model_dir)
    os.makedirs(os.path.dirname(path), exist_ok=True)
    tmp = path + ".tmp.npz"
    np.savez(tmp, keys=np.asarray(keys, np.int32), gram=np.stack([res[k][0] for k in keys]),
             inputs=np.array([res[k][1] for k in keys]), seconds=np.float64(L), band_low=np.float64(mdl.XF_BAND_LOW))
    os.replace(tmp, path)
    print(f"wrote {path}: {len(keys)} anchors x {PAIRS} pairs x {WINDOWS} windows x {mdl.XF_BANDS} bands")
    return path


def main():
    p = argparse.ArgumentParser(description=__doc__.split("\n")[1])
    p.add_argument("--model-dir", default=os.path.join(HERE, "..", "..", "..", "build-analysis", "model"))
    p.add_argument("--jobs", type=int, default=1)
    a = p.parse_args()
    build(a.model_dir, a.jobs)


if __name__ == "__main__":
    main()
