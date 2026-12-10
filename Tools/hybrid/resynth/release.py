"""
Class R, the release (plan 2.6, B11): what the Salamander recordings say happens when a key comes up.

    python3 Tools/hybrid/resynth/release.py [--model-dir M] [--samples S] [--keys 21 60 ...] [--report out.json] [--jobs N]
                                            [--protocol-only]

writes <model-dir>/release/release.npz (read by blob.py into the RELS section; a subdirectory, so Model.load, which
reads every .npz beside the anchors, never sees it):

  DAMPER   Two added decay rates per key (1/s), for the string modes below and above DAMPER_SPLIT_HZ, keys 21-108
           (0 from the first undamped key up): the SFZ's release protocol (B18). The sampler fades the held note
           with its amplitude EG, every sample times exp(-9 / (T fs)) from the release (sfizz's secondsToExpRate),
           T = the region's ampeg_release + ampeg_release_oncc72 2 x CC72 0.5 (sfz_release.release_seconds: 1.001 s
           below key 89, 4 s at 89): the rate 9 / T on every string mode, 8.99 /s, the same below and above the
           split. What the dampers do on top of that fade (the key's own partials falling 50-130 dB/s onto the
           sympathetic strings and the room) is in the harm* recordings, which the SFZ plays at the release beside
           the faded note: they are the HARM tables (resynth/harm.py), so a measured fall in the rates as well
           would count it twice. B11's measurement from harm{L,S} is kept as evidence (fit_damper, --report): per
           partial (narrow-band track, median-filtered) from its peak in the first 0.5 s, the time t20 of its first
           crossing 20 dB down (it must reach 26 dB over its tail), sigma_obs = 20 / (8.686 t20), minus the model's
           natural rate of that partial; per key a span-weighted median below and above the split, then a 3-zone
           median in log and interpolation across the keys (5.4-12.5 /s below 1 kHz, 2.5-9.3 above). The rel<n>
           recordings were checked for the same remnant and hold none (the key's partials are 0 +- 2-3 dB against
           the neighbouring keys' rel noise at the same frequencies, every key 21-108): they are the action's noise
           alone. `--protocol-only` rewrites the rates (and the lead-in, below) of an existing release.npz and keeps
           its noise as fitted.

  UNDAMPED The first key without a damper, from the data: 90 (F#6). Its f1 line still rings 10-24 dB over the
           neighbouring spectrum 0.3-3.8 s into a note's tail in the median over all 16 layers (keys 90, 91, 93,
           94 the same) while key 89 and below sit at the noise level (+1 to +5 dB, the method's bias), and rel70
           (key 90) is the only release recording whose own f1 rings before the release noise starts (-66.9 dB
           against -92.7 dB off the line): with the key up, only a string without a damper can ring. The SFZ's
           "notes without dampers" region starts at 89 because its zones are 3 keys wide (89-91, centre 90).

  NOISE    The release noise of each key (rel<n>, n = key - 20), as modes: at most N_GLOBAL atoms on the global poles
           (class G, the shared bank: a pole, a start on the 256-sample grid up to NOISE_ONSET_MAX_S and, from
           EXTRA_MIN_HZ up, an optional extra decay of EXTRA_DECAYS, since the bank's mid-range poles ring for seconds
           and the noise there falls in a tenth of that; the engine plays such an atom as its own mode in the
           transient pool, at its pole's frequency and decay + extra, exactly) plus at most N_LOCAL local modes
           (third-octave centres x LOCAL_DECAYS, own poles in the transient pool). The fit is in the gate's own terms (resynth/bandfit.py):
           non-negative weights on the third-octave band energies of the gate's STFT frames, each mode's energy
           profile computed exactly from its STFT, by multiplicative updates (beta = 0.5); pruned to the budgets
           iteratively (bandfit.prune: halve, refit, repeat); then each atom's sign and gain polished on the real
           sum's band levels (bandfit.optimise_signs). Every mode starts in sine phase with a seeded random sign (the
           frames cannot see phase; a step start would click). Rows past the recording's end ask for 30 dB under its
           last frames, so slow poles do not ring on. Amplitudes are in recording units at full scale, as rel<n> was
           recorded; the engine applies the SFZ's rule (volume -37 dB, amp_veltrack 82 against the notes' 73,
           rt_decay 2 dB/s of note age). Budget: a key's table (16 + 12 N_GLOBAL + 18 N_LOCAL bytes) stays under 2 %
           of its recording (0.456 s, 16-bit stereo: 87,552 bytes), audit_blob's rule for every table derived from a
           recording: N_LOCAL = 16 and N_GLOBAL = 120 atoms (1,744 bytes) for the 0.456 s recordings, 102 and 105
           for rel76 and rel81 (keys 96 and 101, 0.40 and 0.41 s). RELS stores each recording's length for the audit.
           Timing (B18): the fit's time origin is the gate's trim point (3 ms before the 1 % onset), but the SFZ
           plays rel<n> from its sample 0 at the release, 2-50 ms earlier (median 24 ms); every start of a key's
           table moves on by its lead-in rounded to the grid (rel_lead_steps, stored as lead_steps), so the engine's
           noise lands where the sampler's does (within 128 samples). R1 scores the table from that point.

Everything here runs from the recordings and the model directory (global.npz for the poles, the anchors for the
natural string rates); it never edits the S/G/K content. Needs numpy, scipy and soundfile.
"""

import argparse
import json
import math
import os
import sys

import numpy as np
import soundfile as sf
from scipy import signal

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
from resynth import io as rio            # noqa: E402
from resynth import model as rmodel      # noqa: E402
import sfz_release as SR                 # noqa: E402  (the SFZ's release protocol)

FS = rio.FS
FIRST_KEY, LAST_KEY = 21, 108
FIRST_UNDAMPED_KEY = 90
DAMPER_SPLIT_HZ = 1000.0
HARM_NOTES = ["A0", "C1", "D#1", "F#1"] + [f"{n}{o}" for o in range(1, 7) for n in ("A", "C", "D#", "F#")
                                         if not (o == 1 and n in ("C", "D#", "F#")) and not (o == 6 and n in ("F#", "A"))]
HARM_SETS = ("L", "S")            # V3 sits 30 dB lower, mostly at the room tail: too close to read a fall

# SFZ rules (Data/hammer.txt, Data/pedal.txt, Salamander Grand Piano V3.sfz): the engine applies these.
REL_VOLUME_DB = -37.0
REL_VELTRACK = 0.82
NOTE_VELTRACK = 0.73
REL_AGE_DB_PER_S = 2.0

DROP_DB = 20.0


# ----------------------------------------------------------------------------------------------- damper
def _track(x, f, f1, hop=240):
    """Narrow-band level (dB) of x (mono) at f: the peak of a Hann STFT within +-0.3 f1 (at most +-3 bins)."""
    win = int(min(4096, max(1024, 2 ** math.ceil(math.log2(2.5 * FS / f1)))))
    fr, t, Z = signal.stft(x, FS, window="hann", nperseg=win, noverlap=win - hop, boundary=None, padded=False)
    A = np.abs(Z)
    half = min(0.3 * f1, 3.0 * FS / win)
    sel = (fr > f - half) & (fr < f + half)
    if not sel.any():
        return t, None
    return t + 0.0, 20 * np.log10(A[sel].max(axis=0) + 1e-12)


def _natural_rate(km, n):
    """The natural decay (1/s) a partial shows after a 1.5 s hold: its two modes' rate weighted by their level then."""
    s = km.strings
    idx = np.flatnonzero(np.asarray(s["partial"]) == n)
    if len(idx) == 0:
        return None
    a = np.abs(np.asarray(s["amp"])[11, :, idx]).max(axis=1) * np.exp(-np.asarray(s["decay"])[idx] * 1.5)
    if a.max() <= 0:
        return None
    return float(np.asarray(s["decay"])[idx[np.argmax(a)]])


def fit_damper_file(path, km, max_partials=40):
    """[(f Hz, partial, sigma_obs, sigma_nat, span dB, peak dB)] of one harm file."""
    x, _ = sf.read(path, dtype="float64", always_2d=True)
    x = rio.highpass(x)
    mid = 0.5 * (x[:, 0] + x[:, 1])
    s = km.strings
    f1 = float(km.meta["f1"])
    parts = sorted(set(int(p) for p in np.asarray(s["partial"]) if 0 < int(p) <= max_partials))
    out = []
    for n in parts:
        idx = np.flatnonzero(np.asarray(s["partial"]) == n)
        f = float(np.median(np.asarray(s["freq"])[idx]))
        if f > 16000:
            continue
        t, L = _track(mid, f, f1)
        if L is None or len(t) < 20:
            continue
        L = signal.medfilt(L, 5)                     # 25 ms: the track's frame-to-frame scatter
        early = t < 0.5
        ip = int(np.argmax(np.where(early, L, -np.inf)))
        peak = L[ip]
        tail = float(np.median(L[t > t[-1] - 0.5]))
        if peak - tail < DROP_DB + 6.0:
            continue
        # The damper's first DROP_DB from the peak: the first crossing, interpolated (the fall is fast at first and
        # then meets the slower sympathetic and room tail, so a line through the whole fall would read too slow).
        below = np.flatnonzero(L[ip:] < peak - DROP_DB)
        if len(below) == 0:
            continue
        j = ip + int(below[0])
        frac = (L[j - 1] - (peak - DROP_DB)) / max(L[j - 1] - L[j], 1e-9)
        t20 = t[j - 1] + frac * (t[j] - t[j - 1]) - t[ip]
        if t20 <= 0.0:
            continue
        sn = _natural_rate(km, n)
        if sn is None:
            continue
        out.append((f, n, DROP_DB / (20 * math.log10(math.e)) / t20, sn, float(peak - tail), float(peak)))
    return out


def _wmedian(v, w):
    o = np.argsort(v)
    v, w = np.asarray(v)[o], np.asarray(w)[o]
    c = np.cumsum(w)
    return float(v[np.searchsorted(c, 0.5 * c[-1])])


def fit_damper(samples, m, verbose=True):
    """-> (rates (88, 2) 1/s for keys 21..108, evidence dict)."""
    per_key = {}
    for note in HARM_NOTES:
        key = rio.note_key(note)
        km, d = m.anchor_for(key)
        assert d == 0, f"harm{note} has no anchor"
        rows = []
        for st in HARM_SETS:
            p = os.path.join(samples, f"harm{st}{note}.flac")
            if os.path.exists(p):
                rows += [(st,) + r for r in fit_damper_file(p, km)]
        lo = [(r[3] - r[4], r[5]) for r in rows if r[1] < DAMPER_SPLIT_HZ]
        hi = [(r[3] - r[4], r[5]) for r in rows if r[1] >= DAMPER_SPLIT_HZ]
        rlo = _wmedian([a for a, _ in lo], [w for _, w in lo]) if len(lo) >= 2 else None
        rhi = _wmedian([a for a, _ in hi], [w for _, w in hi]) if len(hi) >= 2 else None
        per_key[key] = dict(note=note, lo=rlo, hi=rhi, n_lo=len(lo), n_hi=len(hi),
                            partials=[dict(set=r[0], f=r[1], n=r[2], sigma=r[3], natural=r[4], span=r[5]) for r in rows])
        if verbose:
            print(f"  damper {note:4s} key {key:3d}: below 1 kHz {rlo if rlo is None else round(rlo, 1)} /s ({len(lo)} partials), "
                  f"above {rhi if rhi is None else round(rhi, 1)} /s ({len(hi)})")
    # Over the keys: log rate, smoothed over neighbouring zones (3-point median then linear in key between zones);
    # a band with no partials (above 1 kHz in the deep bass is rare; below 1 kHz from C6) takes the other band's rate.
    zk = np.array(sorted(per_key))
    rates = np.zeros((LAST_KEY - FIRST_KEY + 1, 2))
    for b, name in enumerate(("lo", "hi")):
        other = "hi" if name == "lo" else "lo"
        v = np.array([per_key[k][name] if per_key[k][name] is not None else per_key[k][other] for k in zk], float)
        v = np.log(np.maximum(v, 0.5))
        sm = v.copy()
        for i in range(len(v)):
            sm[i] = np.median(v[max(0, i - 1):i + 2])
        keys = np.arange(FIRST_KEY, LAST_KEY + 1)
        rates[:, b] = np.exp(np.interp(keys, zk, sm))
    rates[FIRST_UNDAMPED_KEY - FIRST_KEY:] = 0.0
    return rates, per_key


def protocol_damper():
    """-> rates (88, 2) 1/s for keys 21..108: the SFZ's amplitude-EG release fade of the held note, 9 / T on every
    string mode (sfz_release.release_envelope multiplies each sample by exp(-9 / (T fs))), 0 from the first
    undamped key."""
    keys = np.arange(FIRST_KEY, LAST_KEY + 1)
    r = np.array([9.0 / SR.release_seconds(int(k)) for k in keys])
    rates = np.stack([r, r], axis=1)
    rates[FIRST_UNDAMPED_KEY - FIRST_KEY:] = 0.0
    return rates


# ----------------------------------------------------------------------------------------------- release noise
NOISE_TAIL_S = 1.2           # rows to 1.2 s: past the recording (0.46 s) they ask for its floor
NOISE_ONSET_MAX_S = 0.36     # start times on the grid up to here (the sub-events of rel<n> lie within 0.35 s)
NOISE_Q_STRIDE = 2           # start grid: every 2 x 256 samples (10.7 ms; the gate's hop is 21.3 ms)
TAIL_DROP_DB = 30.0          # past the recording: 30 dB under its last frames
REL_SECONDS = 0.456          # every rel<n> recording (two are shorter: 0.41, 0.40 s)
TABLE_LIMIT = 0.02           # audit_blob: a table's bytes under 2 % of its recording's (16-bit stereo)
N_LOCAL = 16                 # local modes per key


def rel_ms(samples, key):
    """The length of rel<key - 20> as recorded (whole ms, floored): the source its table is measured against."""
    return int(sf.info(os.path.join(samples, f"rel{key - 20}.flac")).frames * 1000 // FS)


def atom_budget(ms):
    """Atoms a key's table may hold beside N_LOCAL local modes under the 2 % rule (RELS: 16 bytes per key, 12 per
    atom, 18 per local mode, against 16-bit stereo of the recording's length)."""
    return int((TABLE_LIMIT * ms / 1000.0 * FS * 4 - 16 - 18 * N_LOCAL) // 12)


N_GLOBAL = atom_budget(int(REL_SECONDS * 1000))   # 120 (rel76 and rel81, keys 96 and 101, are shorter: 102 and 105)
LOCAL_DECAYS = (20.0, 40.0, 80.0, 160.0)
EXTRA_MIN_HZ = 500.0
EXTRA_DECAYS = (25.0, 60.0)


def trim_point(x):
    """compare_to_recordings.trimmed's first sample: 3 ms before the 1 % onset of the 16 Hz high-passed signal."""
    a = np.abs(rio.highpass(x)).max(axis=1)
    onset = int(np.argmax(a > 0.01 * a.max()))
    return max(0, onset - int(0.003 * FS))


def trimmed(x):
    """compare_to_recordings.trimmed: high-pass 16 Hz, from 3 ms before the 1 % onset."""
    return rio.highpass(x)[trim_point(x):]


def rel_lead_steps(samples, key):
    """The lead-in of rel<key - 20> on the start grid (bandfit's 256 samples, rounded): the SFZ plays the file from
    sample 0 at the release, and the noise was fitted from the trim point, so every start moves on by this much."""
    from resynth import bandfit as bf
    x, fs = sf.read(os.path.join(samples, f"rel{key - 20}.flac"), dtype="float64", always_2d=True)
    return int(round(trim_point(x) / bf.STEP))


def load_rel(samples, key):
    x, fs = sf.read(os.path.join(samples, f"rel{key - 20}.flac"), dtype="float64", always_2d=True)
    assert fs == FS and x.shape[1] == 2
    return trimmed(x)


def noise_targets(x, frames):
    """Per channel: target V (NB, frames), weights W (NB, frames), floors (NB,) for a trimmed recording.

    Frames whose window lies inside the recording are targets (weight 1 where the gate would score the cell, 0.2
    elsewhere); the two frames the recording's end cuts are not fitted (the comparison cuts the synthesis at the same
    length); later frames ask for TAIL_DROP_DB under the last whole frames, so slow poles do not ring on."""
    from resynth import bandfit as bf
    out = []
    k = min(len(x) // bf.HOP, frames)
    for ch in range(2):
        E = bf.band_energy(x[:, ch])
        floors = np.percentile(E, 5, axis=1)
        V = np.empty((bf.NB, frames))
        W = np.zeros((bf.NB, frames))
        V[:, :k] = E[:, :k]
        dB = 10 * np.log10(E[:, :k] + 1e-14)
        mask = (dB > dB.max(axis=0, keepdims=True) - 50) & (dB > 10 * np.log10(floors + 1e-14)[:, None] + 10)
        W[:, :k] = np.where(mask, 1.0, 0.2)
        last = E[:, max(0, k - 3):k].mean(axis=1)
        V[:, k:] = np.maximum(last * 10 ** (-TAIL_DROP_DB / 10), floors)[:, None]
        W[:, k + 2:] = 0.3
        out.append((V, W, floors))
    return out


class NoiseDictionary:
    """The atoms a release noise is built from, as band-energy profiles over `frames` frames:
      global: a class G pole (kinds 0 and 1, below 16.5 kHz), as it rings (extra 0) or, from EXTRA_MIN_HZ up, with
              an extra decay of EXTRA_DECAYS (1/s) on top of the pole's (the bank's mid-range poles ring for seconds,
              the noise there falls in a tenth of that; the engine plays such an atom as its own pool mode);
      local:  third-octave centre frequencies x LOCAL_DECAYS (own poles, in the transient pool)."""

    def __init__(self, glob, frames):
        from resynth import bandfit as bf
        g_f = np.asarray(glob["freq"], float)
        g_d = np.asarray(glob["decay"], float)
        kind = np.asarray(glob["kind"])
        gidx = np.flatnonzero((kind != 2) & (g_f < 16500.0) & (g_d > 0))
        gp, ex = [], []
        for e in (0.0,) + tuple(EXTRA_DECAYS):
            sel = gidx if e == 0.0 else gidx[g_f[gidx] >= EXTRA_MIN_HZ]
            gp.append(sel)
            ex.append(np.full(len(sel), e))
        self.gpole = np.concatenate(gp)                 # class G pole index of each global atom
        self.gextra = np.concatenate(ex)
        lf, ld = np.meshgrid(bf.CENTRES, LOCAL_DECAYS, indexing="ij")
        self.local_f, self.local_d = lf.ravel(), ld.ravel()
        self.nglob = len(self.gpole)
        self.dic = bf.Dictionary(np.concatenate([g_f[self.gpole], self.local_f]),
                                 np.concatenate([g_d[self.gpole], self.local_d]), frames,
                                 extra=np.concatenate([self.gextra, np.zeros(len(self.local_f))]))
        self.frames = frames

    def pole(self, i):
        return (float(self.dic.freq[i]), float(self.dic.decay[i]))


def fit_noise(x, nd, q_max, n_global=N_GLOBAL, n_local=N_LOCAL, iters=300, q_stride=NOISE_Q_STRIDE, seed=0):
    """Fit one stereo recording: -> dict(entries: [(dictionary index, q, ampL, ampR)] for the global poles,
    local: [(f, decay, q, ampL, ampR)]) with amplitudes complex (recording units, at the mode's own start)."""
    from resynth import bandfit as bf
    K = nd.frames
    tg = noise_targets(x, K)
    qs = list(range(0, q_max + 1, q_stride))
    P = nd.nglob + len(nd.local_f)
    cols = [(p, q) for p in range(P) for q in qs]
    A = bf.build_matrix(nd.dic, cols, K, rel_floor=1e-5)
    xs = []
    for V, W, _fl in tg:
        xs.append(bf.fit_weights(A, V.ravel(), W.ravel(), iters=iters))
    # Iterative pruning to the budgets (global atoms, local modes) by each column's share of the targets.
    is_local = np.array([p >= nd.nglob for p, _q in cols])
    keep, xs2 = bf.prune(A, tg, xs, is_local.astype(int), {0: n_global, 1: n_local}, final_iters=iters)
    A2 = A[:, keep]
    rng = np.random.default_rng(seed)
    sg = np.real(1j * bf.sine_phase(len(keep), rng))                 # random signs (J, 2)
    f = np.array([nd.dic.freq[cols[c][0]] for c in keep])
    d = np.array([nd.dic.decay[cols[c][0]] for c in keep])
    st = np.array([cols[c][1] * bf.STEP for c in keep])
    ex = np.array([nd.dic.extra[cols[c][0]] for c in keep])
    mags = [np.sqrt(np.maximum(xc, 0.0)) for xc in xs2]
    sign_err = []
    for ch in range(2):
        E = bf.band_energy(x[:, ch])
        Tdb = 10 * np.log10(E + 1e-14)
        fl = 10 * np.log10(np.percentile(E, 5, axis=1) + 1e-14)
        mask = (Tdb > Tdb.max(axis=0, keepdims=True) - 50) & (Tdb > fl[:, None] + 10)
        sg[:, ch], e0, e1 = bf.optimise_signs(f, d, st, mags[ch], Tdb, mask, len(x), sg[:, ch], extra=ex)
        sign_err.append((round(e0, 2), round(e1, 2)))
    amps = np.stack([mags[ch] * (-1j) * sg[:, ch] for ch in range(2)], axis=1)
    entries, local = [], []
    for j, c in enumerate(keep):
        p, q = cols[c]
        if p < nd.nglob:
            entries.append((int(p), int(q), amps[j, 0], amps[j, 1]))
        else:
            fq, dc = nd.pole(p)
            local.append((fq, dc, int(q), amps[j, 0], amps[j, 1]))
    entries.sort(key=lambda e: (e[1], e[0]))
    local.sort(key=lambda e: (e[2], e[0]))
    fit = [bf.divergence(V.ravel(), A2 @ xc, W.ravel()) for (V, W, _f), xc in zip(tg, xs2)]
    return dict(entries=entries, local=local, divergence=fit, sign_error=sign_err)


def synth_noise(fit, nd, n):
    """Stereo (n, 2) render of a fit_noise result (start times on the STEP grid)."""
    from resynth import bandfit as bf
    y = np.zeros((n, 2))
    if fit["entries"]:
        f = np.array([nd.dic.freq[e[0]] for e in fit["entries"]])
        d = np.array([nd.dic.decay[e[0]] for e in fit["entries"]])
        s = np.array([e[1] * bf.STEP for e in fit["entries"]])
        ex = np.array([nd.dic.extra[e[0]] for e in fit["entries"]])
        for ch in range(2):
            y[:, ch] += bf.synth(f, d, s, [e[2 + ch] for e in fit["entries"]], n, extra=ex)
    if fit["local"]:
        for ch in range(2):
            y[:, ch] += bf.synth([e[0] for e in fit["local"]], [e[1] for e in fit["local"]],
                                 [e[2] * bf.STEP for e in fit["local"]], [e[3 + ch] for e in fit["local"]], n)
    return y


# ----------------------------------------------------------------------------------------------- output
def save(path, rates, fits, nd, glob, stats, ms, lead):
    """release.npz: the damper rates, the SFZ rule and every key's noise atoms (concatenated, with per-key offsets;
    starts on the 256-sample grid from the release, the key's lead-in `lead` included)."""
    from resynth import bandfit as bf
    keys = list(range(FIRST_KEY, LAST_KEY + 1))
    g_off, l_off = [0], [0]
    gp, gq, ge, ga, lf, ld, lq, la = [], [], [], [], [], [], [], []
    for k in keys:
        fit = fits.get(k, dict(entries=[], local=[]))
        d = lead.get(k, 0)
        for e in fit["entries"]:
            gp.append(int(nd.gpole[e[0]]))
            gq.append(e[1] + d)
            ge.append(float(nd.gextra[e[0]]))
            ga.append((e[2], e[3]))
        for e in fit["local"]:
            lf.append(e[0]); ld.append(e[1]); lq.append(e[2] + d); la.append((e[3], e[4]))
        g_off.append(len(gp))
        l_off.append(len(lf))
    gp = np.asarray(gp, np.int32)
    arrays = dict(
        first_key=FIRST_KEY, first_undamped_key=FIRST_UNDAMPED_KEY, damper_split_hz=DAMPER_SPLIT_HZ,
        damper_rates=np.asarray(rates, float),
        rel_volume_db=REL_VOLUME_DB, rel_veltrack=REL_VELTRACK, note_veltrack=NOTE_VELTRACK,
        rel_age_db_per_s=REL_AGE_DB_PER_S, step=bf.STEP, extra_decays=np.asarray(EXTRA_DECAYS),
        g_offset=np.asarray(g_off, np.int64), g_pole=gp, g_q=np.asarray(gq, np.int32), g_extra=np.asarray(ge, float),
        g_amp=np.asarray(ga, complex).reshape(-1, 2),
        g_pole_freq=np.asarray(glob["freq"], float)[gp] if len(gp) else np.zeros(0),
        g_pole_decay=np.asarray(glob["decay"], float)[gp] if len(gp) else np.zeros(0),
        l_offset=np.asarray(l_off, np.int64), l_freq=np.asarray(lf, float), l_decay=np.asarray(ld, float),
        l_q=np.asarray(lq, np.int32), l_amp=np.asarray(la, complex).reshape(-1, 2),
        rel_ms=np.asarray([ms.get(k, 0) for k in keys], np.int32),
        lead_steps=np.asarray([lead.get(k, 0) for k in keys], np.int32),
        stats=np.array(json.dumps(stats)))
    tmp = path + ".tmp.npz"
    np.savez_compressed(tmp, **arrays)
    os.replace(tmp, path)


def score_noise(x, y):
    """The gate's third-octave distance of a synthesised release (aligned at the release, cut to the recording's
    length) against the trimmed recording: at the fitted level (gain 0) and level-aligned (the gate's level_gain)."""
    sys.path.insert(0, os.path.dirname(HERE))
    import compare_to_recordings as C
    y = y[:len(x)]
    floors = [np.percentile(C.band_levels(x[:, ch])[1], 5, axis=1) for ch in range(2)]
    g = C.level_gain(x, y)
    return dict(gain0=C.third_octave(x, y, 0.0, floors), level_gain=g, aligned=C.third_octave(x, y, g, floors))


# ----------------------------------------------------------------------------------------------- main
_WORK = {}


def _fit_key(k):
    """One key's noise fit (a worker of main's pool: the dictionary is the parent's, shared by fork)."""
    nd, q_max, samples = _WORK["nd"], _WORK["q_max"], _WORK["samples"]
    x = load_rel(samples, k)
    fit = fit_noise(x, nd, q_max, n_global=min(N_GLOBAL, atom_budget(rel_ms(samples, k))), seed=k)
    return k, fit, score_noise(x, synth_noise(fit, nd, len(x)))


def main():
    from resynth import bandfit as bf
    p = argparse.ArgumentParser(description=__doc__.split("\n")[1])
    p.add_argument("--model-dir", default=os.path.join(rio.__file__.rsplit("/Tools/", 1)[0], "build-analysis", "model"))
    p.add_argument("--samples", default=rio.DEFAULT_SAMPLES)
    p.add_argument("--keys", type=int, nargs="*", default=None, help="fit the noise of these keys only (tests)")
    p.add_argument("--out", default=None, help="default: <model-dir>/release/release.npz")
    p.add_argument("--report", default=None, help="write the fit evidence as JSON")
    p.add_argument("--jobs", type=int, default=1, help="keys fitted in parallel (each key's fit is seeded by its key: "
                                                       "the result does not depend on this)")
    p.add_argument("--protocol-only", action="store_true", help="rewrite the SFZ protocol's parts of the existing "
                   "release.npz (the damper rates and the starts' lead-in) and keep its noise as fitted")
    a = p.parse_args()
    out = a.out or os.path.join(a.model_dir, "release", "release.npz")
    os.makedirs(os.path.dirname(os.path.abspath(out)), exist_ok=True)
    rates = protocol_damper()
    print("damper rates (1/s, the SFZ's release fade 9 / T): %.2f (keys 21-88), %.2f (89), none from %d" % (
        rates[0, 0], rates[88 - FIRST_KEY + 1, 0], FIRST_UNDAMPED_KEY))
    if a.protocol_only:
        z = dict(np.load(out, allow_pickle=False))
        z["damper_rates"] = rates
        keys = list(range(FIRST_KEY, LAST_KEY + 1))
        new = np.asarray([rel_lead_steps(a.samples, k) for k in keys], np.int32)
        old = np.asarray(z.get("lead_steps", np.zeros(len(keys), np.int32)), np.int32)
        for off, q in (("g_offset", "g_q"), ("l_offset", "l_q")):
            o = np.asarray(z[off])
            z[q] = np.asarray(z[q], np.int32) + np.repeat(new - old, np.diff(o)).astype(np.int32)
        z["lead_steps"] = new
        tmp = out + ".tmp.npz"
        np.savez_compressed(tmp, **z)
        os.replace(tmp, out)
        print(f"wrote {out} (the protocol's parts only: damper rates; lead-in {new.min()}-{new.max()} steps)")
        return
    m = rmodel.Model.load(a.model_dir)
    if m.global_modes is None:
        sys.exit("release: the model has no class G (global.npz): the noise is projected onto its poles")
    measured, ev = fit_damper(a.samples, m)
    print("dampers measured from harm{L,S} (evidence, not used): below 1 kHz %.1f .. %.1f, above %.1f .. %.1f /s "
          "(keys 21-89)" % (measured[:69, 0].min(), measured[:69, 0].max(), measured[:69, 1].min(), measured[:69, 1].max()))
    K = bf.gate_frames(int(NOISE_TAIL_S * FS))
    nd = NoiseDictionary(m.global_modes, K)
    q_max = int(NOISE_ONSET_MAX_S * FS / bf.STEP)
    keys = a.keys or list(range(FIRST_KEY, LAST_KEY + 1))
    fits, stats = {}, {}
    _WORK.update(nd=nd, q_max=q_max, samples=a.samples)
    if a.jobs > 1:
        import multiprocessing as mp
        pool = mp.get_context("fork").Pool(a.jobs)
        results = pool.imap(_fit_key, keys)
    else:
        pool, results = None, map(_fit_key, keys)
    for k, fit, sc in results:
        fits[k] = fit
        stats[k] = dict(entries=len(fit["entries"]), local=len(fit["local"]), score=sc, polish=fit["sign_error"])
        print(f"  noise key {k}: {len(fit['entries'])} global atoms, {len(fit['local'])} local; gate distance "
              f"attack {sc['gain0'].get('attack', float('nan')):.2f} early {sc['gain0'].get('early', float('nan')):.2f} dB "
              f"(level-aligned {sc['aligned'].get('attack', float('nan')):.2f} / {sc['aligned'].get('early', float('nan')):.2f}, "
              f"gain {sc['level_gain']:+.2f} dB)", flush=True)
    if pool is not None:
        pool.close()
        pool.join()
    save(out, rates, fits, nd, m.global_modes, dict(noise=stats), {k: rel_ms(a.samples, k) for k in keys},
         {k: rel_lead_steps(a.samples, k) for k in keys})
    print(f"wrote {out}")
    if a.report:
        with open(a.report, "w") as f:
            json.dump(dict(damper=ev, noise=stats), f, indent=1)


if __name__ == "__main__":
    main()
