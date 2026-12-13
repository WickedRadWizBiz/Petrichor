#!/usr/bin/env python3
"""
Loudness measurement of bare PetrichorRender output (plan L1): ISO 532-1 (Zwicker, time-varying) and ITU-R BS.1770.
A module for Tools/check_loudness.py and Tools/fit_tine_level.py; not run on its own.

Metric (README "Loudness calibration"):
  - renders: `PetrichorRender --note k v 2.2 out.wav c 0 w 1 -12` (weather, crack, air absorption and resonance off,
    settled, master -12 dB so that every peak stays below the master's soft knee), multiplied back by +12 dB (the master
    is linear below the knee), the 10 ms preroll removed;
  - playback calibration: engine units at master 0 dB, 0 dBFS RMS = 100 dB SPL (sample x -> x * 2 Pa);
  - ISO 532-1:2017 time-varying loudness (mosqito 1.2.1, free field) of the mono sum (L + R) / 2 at width 0;
    N5 = the 95th percentile of N(t) over the first 1.0 s after note-on, as loudness level in phon;
    "late" = the phon of the mean N over 1-2 s (information only);
  - BS.1770-4 momentary loudness (K-weighting at 48 kHz, 400 ms window, 10 ms hop, both channels, -0.691 dB): the
    maximum over windows ending <= 1.4 s (single notes), or the ungated mean square over a whole passage (LUFS).

Speed: mosqito's nonlinear temporal decay (`_nl_loudness`) is a Python loop over 48 000 steps per second of audio and
costs ~1.5 s per second. `zwicker_many` runs the same operations, step by step, for many signals at once (stacked
rows; every operation is row-wise, so each row gets exactly the values mosqito gives it alone; `selftest` checks it).
A gain g dB is applied to the third-octave levels (the filters are linear: 10 log10((G s + tiny) / i_ref) is mosqito's
value for the signal times sqrt(G) up to rounding and its -26 dB SPL floor), so a gain solve re-filters nothing.

Dependencies: numpy, scipy, mosqito==1.2.1 and matplotlib (mosqito imports it); see Tools/requirements-loudness.txt.
A missing or different mosqito makes every tool fail with exit status 2 (never a pass).
"""

import hashlib
import os
import subprocess
import sys
import tempfile
import warnings

REQUIRED_MOSQITO = "1.2.1"


def _fail_deps(msg):
    sys.stderr.write(f"check_loudness: FAIL: {msg} (pip install -r Tools/requirements-loudness.txt)\n")
    sys.exit(2)


try:
    import numpy as np
    from scipy import signal as sg
    from scipy.io import wavfile
    import matplotlib  # noqa: F401  (mosqito imports it; checked here so the message is clear)
    import mosqito
    from mosqito.sq_metrics.loudness.loudness_zwtv._third_octave_levels import _third_octave_levels
    from mosqito.sq_metrics.loudness.loudness_zwst._main_loudness import _main_loudness
    from mosqito.sq_metrics.loudness.loudness_zwst._calc_slopes import _calc_slopes
    from mosqito.sq_metrics.loudness.loudness_zwtv._nonlinear_decay import _nl_loudness
    from mosqito.sq_metrics.loudness.loudness_zwtv._temporal_weighting import _temporal_weighting
    from mosqito.sq_metrics import loudness_zwtv
except ImportError as e:  # pragma: no cover - the dependency gate
    _fail_deps(f"needs mosqito {REQUIRED_MOSQITO} and matplotlib ({e})")
if getattr(mosqito, "__version__", "?") != REQUIRED_MOSQITO:
    _fail_deps(f"needs mosqito {REQUIRED_MOSQITO}, found {getattr(mosqito, '__version__', '?')} (results are pinned to it)")

warnings.filterwarnings("ignore")

ROOT = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
FS = 48000
PRE = 480            # --note's 10 ms preroll
MASTER_DB = -12.0    # render master for single notes (undone exactly below)
PASSAGE_MASTER_DB = -18.0
SECONDS = 2.2
LFS = 100.0          # dB SPL of a full-scale RMS signal
KEYS = list(range(21, 109))
VELOCITIES = (30, 50, 80, 110, 127)
NAMES = ["C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"]


def name(k):
    return NAMES[k % 12] + str(k // 12 - 1)


#==============================================================================
# Rendering, cached by the renderer's hash

class Renderer:
    def __init__(self, path=None, cache=None):
        self.path = os.path.abspath(path or os.environ.get("PETRICHOR_RENDER")
                                    or os.path.join(ROOT, "build-engine", "PetrichorRender"))
        if not os.path.isfile(self.path):
            sys.stderr.write(f"loudness: no renderer at {self.path} (build it: cmake -S . -B build-engine "
                             f"-DPETRICHOR_ENGINE_ONLY=ON && cmake --build build-engine)\n")
            sys.exit(2)
        h = hashlib.sha256()
        with open(self.path, "rb") as f:
            for chunk in iter(lambda: f.read(1 << 20), b""):
                h.update(chunk)
        self.hash = h.hexdigest()[:16]
        base = cache or os.environ.get("PETRICHOR_LOUDNESS_CACHE") or os.path.join(tempfile.gettempdir(), "petrichor-loudness")
        self.dir = os.path.join(base, self.hash)
        os.makedirs(self.dir, exist_ok=True)

    def note(self, key, vel, c, width=0.0, seconds=SECONDS, master=MASTER_DB):
        """Stereo, engine units at master 0 dB, preroll removed (sample 0 = note-on)."""
        out = os.path.join(self.dir, f"n{key}_v{vel}_c{c:.4f}_w{width:.2f}_s{seconds:g}_m{master:g}.wav")
        if not os.path.exists(out):
            tmp = out + f".{os.getpid()}.tmp"
            subprocess.run([self.path, "--note", str(key), str(vel), str(seconds), tmp, f"{c:.4f}", "0", f"{width:.2f}", "1",
                            f"{master:g}"], check=True, stdout=subprocess.DEVNULL)
            os.replace(tmp, out)
        fs, x = wavfile.read(out)
        assert fs == FS, fs
        return x[PRE:].astype(np.float64) / 2 ** 31 * 10 ** (-master / 20)

    def events(self, tag, lines, seconds, c, width, master):
        """A passage (`--events`, the trailing masterDb and width arguments: settled at these settings), engine units at
        master 0 dB."""
        text = "".join(l + "\n" for l in lines)
        digest = hashlib.sha256(text.encode()).hexdigest()[:10]
        ev = os.path.join(self.dir, f"e_{tag}_{digest}.txt")
        if not os.path.exists(ev):
            with open(ev, "w") as f:
                f.write(text)
        out = os.path.join(self.dir, f"e_{tag}_{digest}_c{c:.4f}_w{width:.2f}_s{seconds:g}_m{master:g}.wav")
        if not os.path.exists(out):
            tmp = out + f".{os.getpid()}.tmp"
            subprocess.run([self.path, "--events", ev, f"{seconds:g}", tmp, f"{c:.4f}", f"{master:g}", f"{width:.2f}"],
                           check=True, stdout=subprocess.DEVNULL)
            os.replace(tmp, out)
        fs, x = wavfile.read(out)
        assert fs == FS, fs
        return x.astype(np.float64) / 2 ** 31 * 10 ** (-master / 20)


def mono(st):
    return 0.5 * (st[:, 0] + st[:, 1])


#==============================================================================
# ISO 532-1 (mosqito 1.2.1), batched

def sone_to_phon(n):
    n = np.maximum(np.asarray(n, dtype=float), 1e-9)
    return np.where(n >= 1, 40 + 33.22 * np.log10(n), 40 * (n + 0.0005) ** 0.35)


def third_octave_power(x, lfs=LFS):
    """mosqito's smoothed third-octave band powers (Pa^2, 2 kHz frames) of x (engine units, full scale = lfs dB SPL),
    recovered from its levels: 10^(L/10) i_ref - tiny."""
    pfs = 2e-5 * 10 ** (lfs / 20)
    L, t, _ = _third_octave_levels(np.asarray(x, dtype=float) * pfs, FS)
    return 10 ** (L / 10) * 4e-10 - 1e-12


def _levels(power, gain_db):
    return 10 * np.log10((power * 10 ** (gain_db / 10) + 1e-12) / 4e-10)


def _nl_many(core):
    """mosqito's _nl_loudness (ISO 532-1 nonlinear temporal decay), the same operations in the same order, for a stack
    of rows. Its matrices are not materialised: each step needs only the previous column. The first step reads the
    last column (mosqito's index -1), as mosqito does: uo = the last interpolated input, u2 = 0."""
    from math import sqrt, exp
    sample_rate = 2000
    nl_iter = 24
    t_short, t_long, t_var = 0.005, 0.015, 0.075
    delta_t = 1 / (sample_rate * nl_iter)
    P = (t_var + t_long) / (t_var * t_short)
    Q = 1 / (t_short * t_var)
    lambda_1 = -P / 2 + sqrt(P * P / 4 - Q)
    lambda_2 = -P / 2 - sqrt(P * P / 4 - Q)
    den = t_var * (lambda_1 - lambda_2)
    e1 = exp(lambda_1 * delta_t)
    e2 = exp(lambda_2 * delta_t)
    B0 = (e1 - e2) / den
    B1 = ((t_var * lambda_2 + 1) * e1 - (t_var * lambda_1 + 1) * e2) / den
    B2 = ((t_var * lambda_1 + 1) * e1 - (t_var * lambda_2 + 1) * e2) / den
    B3 = (t_var * lambda_1 + 1) * (t_var * lambda_2 + 1) * (e1 - e2) / den
    B4 = exp(-delta_t / t_long)
    B5 = exp(-delta_t / t_var)

    core = np.ascontiguousarray(core, dtype=float)
    rows, T = core.shape
    delta = np.roll(core, -1, axis=1)
    delta[:, -1] = 0
    delta = (delta - core) / nl_iter
    coreT = np.ascontiguousarray(core.T)
    deltaT = np.ascontiguousarray(delta.T)
    out = np.empty((T, rows))
    # mosqito's column -1 at the first step: ui of the very last sub-step, u2 = 0
    last = coreT[-1].copy()
    for _ in range(1, nl_iter):
        last = last + deltaT[-1]
    uo_p = last
    u2_p = np.zeros(rows)
    for j in range(T):
        ui = coreT[j]
        dj = deltaT[j]
        for i in range(nl_iter):
            if i > 0:
                ui = ui + dj
            gt = uo_p > u2_p
            uo2 = uo_p * B2 - u2_p * B3
            uo = np.where(gt & (uo2 >= ui), uo2, ui)
            uo4 = uo_p * B4
            uo = np.where((uo_p <= u2_p) & (uo4 >= ui), uo4, uo)
            u22 = uo_p * B0 - u2_p * B1
            u2 = np.where((ui < uo_p) & gt & (u22 <= uo), u22, uo)
            u2_2 = (u2_p - ui) * B5 + ui
            u2 = np.where((ui >= uo_p) & ~((np.abs(ui - uo_p) < 1e-5) & (uo <= u2_p)), u2_2, u2)
            if i == 0:
                out[j] = uo
            uo_p, u2_p = uo, u2
    return out.T


def zwicker_many(powers, gains_db=None):
    """N(t) (sone, 2 ms frames, mosqito's loudness_zwtv) for each third-octave power array at its gain (dB)."""
    if gains_db is None:
        gains_db = [0.0] * len(powers)
    cores = [np.atleast_2d(_main_loudness(_levels(p, g), "free")) for p, g in zip(powers, gains_db)]
    out = [None] * len(cores)
    # stack equal lengths together
    by_len = {}
    for i, c in enumerate(cores):
        by_len.setdefault(c.shape[1], []).append(i)
    for T, idx in by_len.items():
        stack = np.vstack([cores[i] for i in idx])
        nl = _nl_many(stack)
        r = 0
        for i in idx:
            n = cores[i].shape[0]
            N, _ = _calc_slopes(nl[r:r + n])
            r += n
            out[i] = _temporal_weighting(N)[::4]
    return out


def zwicker_reference(x, lfs=LFS):
    """mosqito's own loudness_zwtv (for the self-test)."""
    pfs = 2e-5 * 10 ** (lfs / 20)
    N, _, _, t = loudness_zwtv(np.asarray(x, dtype=float) * pfs, FS, field_type="free")
    return np.asarray(N)


def n5_phon(N):
    return float(sone_to_phon(np.percentile(N, 95)))


def frame_times(N):
    return np.arange(len(N)) * 0.002


#==============================================================================
# BS.1770-4 (K-weighting with the standard's 48 kHz coefficients)

_KB1 = [1.53512485958697, -2.69169618940638, 1.19839281085285]
_KA1 = [1.0, -1.69065929318241, 0.73248077421585]
_KB2 = [1.0, -2.0, 1.0]
_KA2 = [1.0, -1.99004745483398, 0.99007225036621]


def _kweighted_power(st):
    z = 0
    for ch in (st[:, 0], st[:, 1]):
        y = sg.lfilter(_KB2, _KA2, sg.lfilter(_KB1, _KA1, ch))
        z = z + y * y
    return z


def bs1770_momentary_max(st, until=1.4):
    z = _kweighted_power(st)
    w, hop = int(0.4 * FS), int(0.01 * FS)
    cs = np.concatenate([[0], np.cumsum(z)])
    ends = np.arange(w, len(z) + 1, hop)
    ms = (cs[ends] - cs[ends - w]) / w
    m = -0.691 + 10 * np.log10(ms + 1e-20)
    return float(m[ends / FS <= until].max())


def bs1770_mean(st):
    """Ungated K-weighted mean-square loudness over the whole signal (LUFS)."""
    z = _kweighted_power(st)
    return float(-0.691 + 10 * np.log10(z.mean() + 1e-20))


#==============================================================================
# Smoothing, gain solve, peaks

def smooth_keys(keys, vals, half=6.0):
    """Local-linear regression over keys with tricube weights (1 - (|dk| / (half + 1))^3)^3, |dk| <= half."""
    keys = np.asarray(keys, float)
    vals = np.asarray(vals, float)
    out = []
    for k in keys:
        d = np.abs(keys - k) / (half + 1)
        w = np.where(d < 1, (1 - d ** 3) ** 3, 0)
        A = np.vstack([np.ones_like(keys), keys - k]).T * np.sqrt(w)[:, None]
        coef = np.linalg.lstsq(A, vals * np.sqrt(w), rcond=None)[0]
        out.append(coef[0])
    return np.array(out)


def solve_gains(powers, targets, tol=0.05, iters=6):
    """The gain (dB) that brings each signal's N5 (phon) to its target: a secant on the level, all signals stepped
    together (II alone scales with its drive, so a gain is exact). Returns (gains, phon at the gain)."""
    n = len(powers)
    g0 = np.zeros(n)
    p0 = np.array([n5_phon(N) for N in zwicker_many(powers, g0)])
    g1 = np.asarray(targets, float) - p0
    p1 = np.array([n5_phon(N) for N in zwicker_many(powers, g1)])
    for _ in range(iters):
        todo = np.abs(p1 - targets) >= tol
        if not todo.any():
            break
        slope = np.where(np.abs(p1 - p0) > 1e-9, (g1 - g0) / np.where(np.abs(p1 - p0) > 1e-9, p1 - p0, 1.0), 1.0)
        g2 = np.where(todo, g1 + (np.asarray(targets) - p1) * slope, g1)
        idx = np.nonzero(todo)[0]
        p2 = p1.copy()
        res = zwicker_many([powers[i] for i in idx], g2[idx])
        for i, N in zip(idx, res):
            p2[i] = n5_phon(N)
        g0, p0, g1, p1 = np.where(todo, g1, g0), np.where(todo, p1, p0), g2, p2
    return g1, p1


def time_above(st, level=0.8):
    return float(np.count_nonzero(np.max(np.abs(st), axis=1) > level)) / FS


#==============================================================================
# Passages (amendment A1): event lists, `time_s key velocity duration_s`

PASSAGE_SECONDS = 10.0


def _passage_bass():
    """P1: a left-hand line and fifths over A0-A2, 10 s."""
    ev = []
    line = [21, 28, 33, 31, 26, 33, 38, 36, 24, 31, 36, 40, 29, 36, 41, 45]
    vel = [96, 70, 84, 66, 92, 72, 86, 68, 100, 74, 88, 70, 94, 76, 90, 80]
    for i, (k, v) in enumerate(zip(line, vel)):
        t = 0.6 * i
        ev.append((t, k, v, 0.55))
        if i % 4 == 0:              # a fifth on the downbeat
            ev.append((t + 0.01, k + 7, v - 14, 1.1))
    ev.append((9.6, 21, 104, 0.35))
    ev.append((9.61, 28, 90, 0.35))
    return ev


def _passage_middle():
    """P2: 4-6-note chords and a line over C3-C5, 10 s."""
    chords = [(48, 52, 55, 60, 64), (45, 52, 57, 60, 64, 69), (50, 53, 57, 62, 65), (43, 50, 55, 59, 62, 67),
              (48, 55, 60, 64, 67, 72)]
    vel = [86, 74, 92, 80, 104]
    ev = []
    for i, (ch, v) in enumerate(zip(chords, vel)):
        t = 2.0 * i
        for j, k in enumerate(ch):
            ev.append((t + 0.012 * j, k, max(60, min(110, v - 4 * (j % 3))), 1.9 - 0.012 * j))
        for q, k in enumerate((ch[-1] + 2, ch[-1] - 1, ch[-1] + 3)):     # the line between the chords
            if k <= 72:
                ev.append((t + 0.9 + 0.33 * q, k, 68 + 8 * q, 0.3))
    return ev


def _passage_treble():
    """P3: a melody with thirds over C5-C7, 10 s."""
    mel = [76, 79, 84, 83, 81, 79, 77, 76, 79, 84, 88, 86, 84, 83, 81, 84, 88, 91, 89, 88, 86, 84, 83, 84]
    ev = []
    for i, k in enumerate(mel):
        t = 0.4 * i
        v = 64 + (i * 37) % 44
        ev.append((t, k, v, 0.38))
        ev.append((t + 0.005, k - 4 if k - 4 >= 72 else k + 3, max(60, v - 10), 0.38))
    ev.append((9.6, 84, 100, 0.38))
    ev.append((9.605, 88, 92, 0.38))
    ev.append((9.61, 96, 96, 0.38))
    return ev


PASSAGES = {"P1 bass": _passage_bass(), "P2 middle": _passage_middle(), "P3 treble": _passage_treble()}
CHORD = (48, 52, 55, 60, 64, 67)           # C3 E3 G3 C4 E4 G4 (amendment A2)


def event_lines(ev):
    return [f"{t:.3f} {k} {v} {d:.3f}" for t, k, v, d in ev]


def chord_lines(vel, hold=2.5):
    return [f"0.000 {k} {vel} {hold:.3f}" for k in CHORD]


def selftest(renderer):
    """The batched Zwicker against mosqito's own loudness_zwtv on two real notes, plain and at +10 dB."""
    worst = 0.0
    for k, c in ((21, 1.0), (60, 0.0)):
        x = mono(renderer.note(k, 80, c))[:FS]
        pw = third_octave_power(x)
        for g in (0.0, 10.0):
            ref = zwicker_reference(x * 10 ** (g / 20))
            mine = zwicker_many([pw], [g])[0]
            worst = max(worst, float(np.max(np.abs(ref - mine))), abs(n5_phon(ref) - n5_phon(mine)))
    return worst
