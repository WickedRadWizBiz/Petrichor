"""
ESPRIT and ESTER on several complex tracks that share their poles (layers x channels of one partial).

    poles, sv = esprit(tracks, K)            # tracks: list of 1-D complex arrays at the same rate
    J = ester(tracks, Kmax)                  # ESTER criterion for orders 1..Kmax (larger is better)

Each track is normalised by its RMS before stacking, so loud and soft layers count alike. The Hankel matrices of all
tracks are stacked side by side; their dominant left singular vectors span the shared signal subspace, and the
rotational invariance of that subspace gives the poles (Roy & Kailath; Badeau, David & Richard 2006 for ESTER).
"""

import numpy as np


def _subspace(tracks, L=None, Lmax=192):
    n_min = min(len(c) for c in tracks)
    if L is None:
        L = int(max(4, min(Lmax, n_min // 3)))
    blocks = []
    for c in tracks:
        c = np.asarray(c, complex)
        r = np.sqrt(np.mean(np.abs(c) ** 2)) + 1e-30
        H = np.lib.stride_tricks.sliding_window_view(c / r, L).T  # L x (n - L + 1)
        blocks.append(H)
    Y = np.hstack(blocks)
    # Covariance route: L x L, cheap for many columns.
    R = Y @ Y.conj().T
    w, U = np.linalg.eigh(R)
    order = np.argsort(w)[::-1]
    return U[:, order], np.sqrt(np.maximum(w[order], 0.0)), L


def esprit(tracks, K, L=None, subspace=None):
    """Shared poles (discrete, per track sample) of order K. Returns (poles, singular values)."""
    U, s, L = subspace if subspace is not None else _subspace(tracks, L)
    K = int(min(K, L - 1))
    Us = U[:, :K]
    Phi = np.linalg.lstsq(Us[:-1], Us[1:], rcond=None)[0]
    return np.linalg.eigvals(Phi), s


def subspace(tracks, L=None, Lmax=192):
    """Precompute the subspace once for several orders: pass the result as `subspace=` to esprit()."""
    return _subspace(tracks, L, Lmax)


def ester(tracks, Kmax, subspace=None):
    """ESTER criterion J(p) = 1 / ||W_down(p) Phi(p) - W_up(p)||^2 for p = 1..Kmax (index 0 -> p = 1)."""
    U, s, L = subspace if subspace is not None else _subspace(tracks)
    J = []
    for p in range(1, min(Kmax, L - 1) + 1):
        W = U[:, :p]
        Phi = np.linalg.lstsq(W[:-1], W[1:], rcond=None)[0]
        E = W[:-1] @ Phi - W[1:]
        J.append(1.0 / (np.linalg.norm(E, 2) ** 2 + 1e-30))
    return np.array(J)
