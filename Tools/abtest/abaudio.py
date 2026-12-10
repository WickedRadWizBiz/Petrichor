"""
Audio measurements shared by build_abtest.py and check_abtest.py (numpy/scipy only, 48 kHz stereo float arrays [n, 2]).

loudness_lufs(x)   integrated loudness after ITU-R BS.1770-4: K-weighting (the standard's 48 kHz pre-filter shelf and
                   RLB high-pass, applied per channel), 400 ms blocks every 100 ms, mean square summed over L and R
                   (weights 1), absolute gate -70 LKFS, relative gate 10 LU below the mean of the blocks that pass,
                   L = -0.691 + 10 log10(sum). Clips shorter than one block use a single block.
onset_index(x)     index of the first sample whose |mid| exceeds -40 dB re the clip's peak after a 16 Hz 2nd-order
                   Butterworth high-pass (mid = mean of the channels).
envelope_db(x)     100 ms RMS envelope (hop 10 ms) of the mid signal, in dB re full scale.
"""

import numpy as np
from scipy import signal

FS = 48000

# BS.1770-4 K-weighting, 48 kHz coefficients from the standard (Tables 1 and 2).
_SHELF = (np.array([1.53512485958697, -2.69169618940638, 1.19839281085285]),
          np.array([1.0, -1.69065929318241, 0.73248077421585]))
_RLB = (np.array([1.0, -2.0, 1.0]), np.array([1.0, -1.99004745483398, 0.99007225036621]))


def k_weight(x):
    y = signal.lfilter(*_SHELF, x, axis=0)
    return signal.lfilter(*_RLB, y, axis=0)


def loudness_lufs(x):
    x = np.asarray(x, dtype=np.float64)
    if x.ndim == 1:
        x = x[:, None]
    z = k_weight(x)
    blk, hop = int(0.4 * FS), int(0.1 * FS)
    if len(z) < blk:
        ms = np.array([(z ** 2).mean(axis=0).sum()])
    else:
        c = np.concatenate([np.zeros((1, z.shape[1])), np.cumsum(z ** 2, axis=0)])
        starts = np.arange(0, len(z) - blk + 1, hop)
        ms = ((c[starts + blk] - c[starts]) / blk).sum(axis=1)
    with np.errstate(divide="ignore"):
        lk = -0.691 + 10.0 * np.log10(np.maximum(ms, 1e-20))
    keep = lk > -70.0
    if not keep.any():
        return -70.0
    rel = -0.691 + 10.0 * np.log10(ms[keep].mean()) - 10.0
    keep = lk > max(-70.0, rel)
    if not keep.any():
        return -70.0
    return float(-0.691 + 10.0 * np.log10(ms[keep].mean()))


_HP16 = signal.butter(2, 16.0, btype="highpass", fs=FS, output="sos")


def onset_index(x):
    m = np.asarray(x, dtype=np.float64)
    m = m.mean(axis=1) if m.ndim == 2 else m
    h = np.abs(signal.sosfilt(_HP16, m))
    thr = h.max() * 10.0 ** (-40.0 / 20.0)
    return int(np.argmax(h > thr))


def envelope_db(x, win_s=0.1, hop_s=0.01):
    m = np.asarray(x, dtype=np.float64)
    m = m.mean(axis=1) if m.ndim == 2 else m
    w, h = int(win_s * FS), int(hop_s * FS)
    c = np.concatenate([[0.0], np.cumsum(m ** 2)])
    starts = np.arange(0, max(len(m) - w, 1), h)
    r = np.sqrt((c[np.minimum(starts + w, len(m))] - c[starts]) / w)
    return starts / FS, 20.0 * np.log10(np.maximum(r, 1e-9))
