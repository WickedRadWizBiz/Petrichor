#!/usr/bin/env python3
"""
How Piano I's held notes die away against their recordings (plan item B21, check D1): every anchor x layer at the
layer's centre velocity, the engine's bare note and/or the Python reference renderer on the same model, held as long
as the recording, its level at 0.5, 1, 2 and 3 s against the recording's.

    python3 Tools/hybrid/check_decay.py [--renderer build-engine/PetrichorRender] [--engine]
        [--python --model-dir DIR] [--keys all|C6,C7] [--layers 1-16|4,8] [--jobs 3] [--json out.json]

Level. The mono sum (L + R) / 2 of the recording (high-passed at 16 Hz zero-phase and cut at the gate's onset,
resynth.io.load_layer) and of the render (the same 16 Hz high-pass, from its first sound), then the project's level
filter (build_model.layer_level_db, --calibrate, check_velocity.py: two one-pole 100 Hz high-passes, from the onset
on), as RMS over a rectangular window of WINDOW = 0.2 s centred on each time t (t +- 0.1 s after the onset). A time
counts where the recording reaches it: the window must end before the recording's fade-out begins (resynth.io: every
Salamander file ends in the editor's linear ramp to zero; the key's fade is the median of its 16 layers, plus 50 ms).

Floor. P_floor is the recording's stationary room sound (the room's hiss and its hum lines; Piano I adds neither),
in the same units (mean square of the filtered mono sum), measured on the recording's tail, the last TAIL = 2 s before
its fade (from 0.5 s after the onset at the earliest):
  - the spectrum: Welch, Hann NPERSEG = 16384 (2.9 Hz), half overlap, the median over the segments (a door or a
    breath in one segment does not move it: C8 v9's and F#7 v11's tails end in such events, +10 dB);
  - the continuum: its running median over +-30 Hz (the note's lines cover a few bins of that window and do not move
    a median; at 5.9 Hz resolution a bass key's partials filled the window and read 8-17 dB high), divided by the
    estimator's mean on a seeded white noise of the same length (continuum_bias);
  - the room lines (resynth/room.py: the lines present in every recording's tail, mains hum and machines; the list is
    build_model.room_lines' cache, computed when missing): each line's power over the continuum within +-3 bins
    (a steady sinusoid: the median's chi-square correction is taken back off, welch_median_bias);
  - both weighted by the level filter's response (|H(f)|^2) and integrated;
  - each take keeps its own floor (the hum and the low rumble change from take to take: C7's 100 Hz line -80.8 to
    -90.6 dB over its 16 layers, C8's rumble below 250 Hz -73.4 to -80.2 dB; the 4-16 kHz hiss does not, C6 -100.9
    +- 0.3 dB), but no third-octave band of its continuum above the key's median over its 16 takes + CONT_CAP_DB and
    no line above that median + LINE_CAP_DB: a loud layer's short tail can still hold the note (A7 v16's tail +3 dB).
  B5/B6's estimate (resynth/room.hiss_levels: the minimum over 0.5 s windows of the median band level) does not hold
  up here: a partial that decays slower than 3 dB in 0.19 s at the recording's end is read as hiss (A0 v1's 79 Hz band:
  -60.3 dB in its tail against a continuum of -74.6 dB), so it would excuse a render that drops the partial.
  Bass keys' continua below 500 Hz still hold partial skirts (they fall further at 0.5 Hz resolution); it does not
  matter there: every bass and middle cell is >= 7.9 dB above its floor (A4 v1 at 3 s), the floor counts from A5 up.
  Last, no take's floor exceeds its quietest 0.2 s (hop QUIET_HOP, from TAIL_START to the fade): the recording holds
  the floor plus the note, so the floor cannot be louder than the recording ever gets. The short treble takes need it
  (C8 and A7 end 2-3.3 s after the onset, so their tail starts at 0.5-1.3 s and holds the note's own decay: C8 v9's
  estimate -72.6 dB against the recording's -74.8 dB at 2 s).

Events. Some takes hold a sound that is not the note's decay: C8's v8, v11, v13 and v14 a thump 0.3-0.5 s before
their fade (the key let go: 4-21 third-octave bands up by 6-10 dB at once), F#7's low rumble bursts (44-140 Hz). A
cell may be excluded for one, by a rule on the recording alone:
  - an event frame (EV_FRAME = 50 ms, hop 10 ms, the filtered mono sum) rises EV_RISE_DB (3 dB) or more above the
    maximum of the frames in the preceding EV_LOOKBACK (0.5 s), in its broadband level and in at least EV_BANDS (2)
    third-octave bands (a decaying note never exceeds its own recent past, beating or not: C6 v14 dips 7-10 dB and
    recovers every 0.55 s, and none of its frames is an event frame);
  - the cell is excluded only when the render reads below the recording (score < -LIMIT_DB; a render that is too loud
    is never excused), an event frame lies in its window or the EV_LOOKBACK before it (a thump rings on into the
    next window), and the event explains the miss: the cell passes against the recording's level over the WINDOW just
    before the first event frame (the note only decays after it, so that asks at least as much of the render).
  Every excluded cell is listed with its evidence (the rise, when, the rising bands, the level before the event). Over
  the 480 takes the rule finds events in 6 cells, all in C8 and F#7.

Score. d = 10 log10(P_render + P_floor) - L_recording (dB) per cell: the render is scored against the recording plus
nothing it should not have; where the recording sits at its floor, a quieter (clean) render scores ~0, and nothing is
added to the render's sound. A cell passes when |d| <= LIMIT_DB (1.5). The report gives the pass count, the WORST
cells, a per-key summary, per cell how far the recording is above its floor (rec - floor, dB), and the excluded cells.

Engine: PetrichorRender --note <key> <vel> <s> <wav> 0 0 0.7 1 -12 (check_velocity.py's: weather and resonance off,
the recorded width, the master 12 dB down) divided by Piano I's gain and the master's. Python: resynth.model.Model.render
(body and strike modes, no noise-floor poles), its first instant from KeyModel.start_at. Exit status 0 when every cell
passes.
"""

import argparse
import json
import math
import os
import subprocess
import sys
import tempfile
import types
from concurrent.futures import ProcessPoolExecutor

for _v in ("OMP_NUM_THREADS", "OPENBLAS_NUM_THREADS", "MKL_NUM_THREADS", "NUMEXPR_NUM_THREADS"):
    os.environ.setdefault(_v, "1")             # one core per job (--jobs sets the parallelism)

import numpy as np  # noqa: E402
from scipy import signal  # noqa: E402
from scipy.ndimage import median_filter  # noqa: E402

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, HERE)
from resynth import io as rio  # noqa: E402

FS = rio.FS
TIMES = (0.5, 1.0, 2.0, 3.0)   # s after the onset
WINDOW = 0.2                   # s, rectangular, centred on each time
LIMIT_DB = 1.5                 # pass line per cell (plan B21)
TAIL = 2.0                     # s: the floor's tail before the fade
TAIL_START = 0.5               # s after the onset: the tail starts no earlier
NPERSEG = 16384                # Welch segment of the floor's spectrum (2.93 Hz), median over the segments
MED_HZ = 30.0                  # +- Hz: the continuum's running median
LINE_BINS = 3                  # +- bins: a room line's power
CONT_CAP_DB = 3.0              # a take's continuum band may exceed the key's median by this much (the rumble varies)
LINE_CAP_DB = 6.0              # ... a room line (the hum varies more between takes)
PRE = 0.010                    # s of silence before the engine's note (PetrichorRender --note)
PY_PRE = 0.030                 # s before the Python render's common frame t = 0 (as check_velocity.py)
MASTER_DB = -12.0
EDGES = 31.25 * 2.0 ** (np.arange(0, 31) / 3.0)   # third-octave bands of the floor's per-key median (to 24 kHz)
QUIET_HOP = 0.05               # s: hop of the 0.2 s windows whose quietest caps a take's floor
EV_FRAME = 0.05                # s: frames of the event detector (hop EV_HOP)
EV_HOP = 0.01
EV_LOOKBACK = 0.5              # s: a frame is compared with the maximum of the frames in the preceding EV_LOOKBACK s
EV_RISE_DB = 3.0               # ... it is an event frame when the level rises this far above that maximum
EV_BANDS = 2                   # ... carried by at least this many third-octave bands that each rise EV_RISE_DB


def level_filter(y):
    """Two one-pole 100 Hz high-passes (build_model.layer_level_db's filter), causal, from the signal's start."""
    a = math.exp(-2 * math.pi * 100.0 / FS)
    for _ in range(2):
        y = y - signal.lfilter([1 - a], [1, -a], y)
    return y


def level_filter_power(f):
    """|H(f)|^2 of level_filter."""
    a = math.exp(-2 * math.pi * 100.0 / FS)
    _, h = signal.freqz([a, -a], [1, -a], worN=np.asarray(f, float), fs=FS)   # y = x - LP(x) = a (1 - z^-1) / (1 - a z^-1)
    return np.abs(h) ** 4


def window_levels(mono, end_s):
    """{t: level dB (mean square of the filtered mono sum over t +- WINDOW / 2)} for the TIMES that end before end_s."""
    y = level_filter(mono)
    out = {}
    for t in TIMES:
        a, b = int(round((t - WINDOW / 2) * FS)), int(round((t + WINDOW / 2) * FS))
        if (t + WINDOW / 2) <= end_s and b <= len(y):
            out[t] = float(10 * math.log10(np.mean(y[a:b] ** 2) + 1e-30))
    return out


_BIAS = {}


def _continuum(P, df):
    """The running median over +-MED_HZ of a median-averaged Welch spectrum P."""
    return median_filter(P, size=int(round(2 * MED_HZ / df)) | 1, mode="nearest")


def continuum_bias(n, nper):
    """Mean of the continuum estimate re the true PSD for a white noise of n samples (Welch segment nper, median over
    segments, then the running median over frequency): measured once per (n, nper) on a seeded white noise."""
    if (n, nper) not in _BIAS:
        x = np.random.default_rng(1).standard_normal(n)
        f, P = signal.welch(x, FS, window="hann", nperseg=nper, noverlap=nper // 2, average="median")
        N = _continuum(P, f[1] - f[0])
        sel = (f > 1000) & (f < 20000)
        _BIAS[(n, nper)] = float(np.mean(N[sel]) / (2.0 / FS))        # white noise of unit variance: PSD 2 / FS
    return _BIAS[(n, nper)]


def welch_median_bias(n_segments):
    """The factor scipy's Welch median divides by (the median / mean of a chi-square with 2 degrees of freedom, for an
    odd count; scipy.signal.welch average='median'): a room line is a steady sinusoid, not noise, so its bins are
    multiplied back by it."""
    ii = 2.0 * np.arange(1.0, (n_segments - 1) // 2 + 1)
    return 1.0 + float(np.sum(1.0 / (ii + 1.0) - 1.0 / ii))


def tail_floor_parts(mono, on, end, lines):
    """Floor parts of one recording: (continuum power per EDGES band, room line powers), both in the level filter's
    mean-square units; and the tail's own filtered mean square (information)."""
    a = max(on + int(TAIL_START * FS), end - int(TAIL * FS))
    seg = mono[a:end]
    nper = min(NPERSEG, len(seg))
    f, P = signal.welch(seg, FS, window="hann", nperseg=nper, noverlap=nper // 2, average="median")
    df = f[1] - f[0]
    Nraw = _continuum(P, df)
    N = Nraw / continuum_bias(len(seg), nper)
    H2 = level_filter_power(f)
    cont = np.array([float(np.sum((N * H2)[(f >= EDGES[i]) & (f < EDGES[i + 1])]) * df) for i in range(len(EDGES) - 1)])
    lp = []
    mb = welch_median_bias((len(seg) - nper) // (nper // 2) + 1)
    for fl in lines:
        i = int(round(fl / df))
        sl = slice(max(0, i - LINE_BINS), i + LINE_BINS + 1)
        lp.append(float(max(0.0, np.sum((P[sl] - Nraw[sl]) * H2[sl]) * df * mb)))
    tail = float(np.mean(level_filter(mono[on:end])[a - on:] ** 2))
    return cont, np.array(lp), tail


def quietest(mono, on, end):
    """The take's quietest 0.2 s (mean square of the filtered mono sum over WINDOW, hop QUIET_HOP, from TAIL_START
    after the onset to the fade): no floor can be louder than the recording ever gets."""
    y = level_filter(mono[on:end])
    w, h = int(round(WINDOW * FS)), int(round(QUIET_HOP * FS))
    a = int(round(TAIL_START * FS))
    if len(y) < a + w:
        a = max(0, len(y) - w)
    c = np.concatenate([[0.0], np.cumsum(y ** 2)])
    i = np.arange(a, len(y) - w + 1, h)
    return float(np.min((c[i + w] - c[i]) / w)) if len(i) else float(np.mean(y ** 2))


def key_floors(xs, ons, end_len, lines):
    """P_floor per layer (mean square), from the 16 recordings of a key (module doc), and the per-layer details:
    (floors, tails, uncapped floors, quietest windows)."""
    monos = [0.5 * (x[:, 0] + x[:, 1]) for x in xs]
    parts = [tail_floor_parts(m, on, on + n, lines) for m, on, n in zip(monos, ons, end_len)]
    C = np.array([p[0] for p in parts])                   # (16, bands)
    Lp = np.array([p[1] for p in parts]) if len(lines) else np.zeros((len(parts), 0))
    Cm, Lm = np.median(C, axis=0), np.median(Lp, axis=0)
    est = np.minimum(C, Cm[None] * 10 ** (CONT_CAP_DB / 10)).sum(axis=1) \
        + np.minimum(Lp, Lm[None] * 10 ** (LINE_CAP_DB / 10)).sum(axis=1)
    quiet = np.array([quietest(m, on, on + n) for m, on, n in zip(monos, ons, end_len)])
    return np.minimum(est, quiet), [p[2] for p in parts], est, quiet


def recording_events(mono, end_s):
    """Sounds in the recording that are not the note's decay (module doc, Events): {t: evidence} for the TIMES whose
    window holds an event frame or follows one within EV_LOOKBACK. An event frame (EV_FRAME, hop EV_HOP, the filtered
    mono sum) rises >= EV_RISE_DB above the maximum of the frames in the preceding EV_LOOKBACK s (a decaying note,
    beating or not, does not exceed its own recent past) in its broadband level and in at least EV_BANDS third-octave
    bands. Evidence: excess and at, the largest such rise and when; bands, the rising bands' centres (Hz); pre, the
    recording's level over the WINDOW before the first event frame (what the note was before the event)."""
    y = level_filter(mono[: int(end_s * FS)])
    nf, hop = int(round(EV_FRAME * FS)), int(round(EV_HOP * FS))
    if len(y) < nf + hop:
        return {}
    f, tc, Z = signal.stft(y, FS, window="boxcar", nperseg=nf, noverlap=nf - hop, boundary=None, padded=False)
    P = np.abs(Z) ** 2                                                    # (freq, frames); tc: frame centres (s)
    starts = np.arange(len(tc)) * hop
    c = np.concatenate([[0.0], np.cumsum(y ** 2)])
    lev = 10 * np.log10((c[starts + nf] - c[starts]) / nf + 1e-30)
    eb = EDGES[EDGES <= 16000.0]
    B = np.array([P[(f >= eb[i]) & (f < eb[i + 1])].sum(axis=0) for i in range(len(eb) - 1)])
    B = 10 * np.log10(B + 1e-30)                                          # (bands, frames)
    lb = int(round(EV_LOOKBACK / EV_HOP))
    gap = int(round(EV_FRAME / EV_HOP))                                   # compared with frames that do not overlap it
    exc = np.full(len(tc), -np.inf)
    rising = [[] for _ in tc]
    for k in range(lb, len(tc)):
        j0, j1 = k - lb, k - gap + 1
        exc[k] = lev[k] - lev[j0:j1].max()
        if exc[k] >= EV_RISE_DB:
            rise = B[:, k] - B[:, j0:j1].max(axis=1)
            rising[k] = [round(float(np.sqrt(eb[i] * eb[i + 1]))) for i in np.nonzero(rise >= EV_RISE_DB)[0]]
    ev = np.array([exc[k] >= EV_RISE_DB and len(rising[k]) >= EV_BANDS for k in range(len(tc))], bool)
    w = int(round(WINDOW * FS))
    out = {}
    for t in TIMES:
        if t + WINDOW / 2 > end_s:
            continue
        sel = np.nonzero(ev & (tc >= t - WINDOW / 2 - EV_LOOKBACK) & (tc <= t + WINDOW / 2 - EV_FRAME / 2))[0]
        if not len(sel):
            continue
        k = sel[np.argmax(exc[sel])]
        s0 = starts[sel[0]]
        pre = float(10 * math.log10((c[s0] - c[max(0, s0 - w)]) / max(1, min(w, s0)) + 1e-30))
        out[t] = dict(excess=float(exc[k]), at=float(tc[k]), first=float(tc[sel[0]]), bands=rising[k], pre=pre)
    return out


def read_wav(path):
    import wave
    with wave.open(path, "rb") as w:
        n, ch = w.getnframes(), w.getnchannels()
        raw = np.frombuffer(w.readframes(n), np.uint8).reshape(-1, 3)
    v = (raw[:, 0].astype(np.int32) | (raw[:, 1].astype(np.int32) << 8) | (raw[:, 2].astype(np.int32) << 16))
    v = np.where(v >= 1 << 23, v - (1 << 24), v)
    return (v / 8388607.0).reshape(-1, ch)                       # Tools/WavWriter.h scale


def render_engine(renderer, gain, key, vel, seconds, tmp):
    path = os.path.join(tmp, f"k{key}v{vel}.wav")
    subprocess.run([renderer, "--note", str(key), str(vel), f"{seconds + PRE:.4f}", path, "0", "0", "0.7", "1",
                    f"{MASTER_DB:g}"], check=True, stdout=subprocess.DEVNULL)
    e = read_wav(path)[int(round(PRE * FS)):] / gain
    os.remove(path)
    nz = np.nonzero(np.abs(e).max(axis=1) > 0)[0]
    return e[(int(nz[0]) if len(nz) else 0):]


def render_python(model_dir, key, vel, seconds):
    from resynth import model as mdl
    m = mdl.Model.load_nearest(model_dir, key)
    km, _ = m.anchor_for(key)
    y = np.asarray(m.render(key, vel, seconds + PY_PRE + 0.05, pre=PY_PRE, body=True, floor=False), float)
    return y[int(round((PY_PRE + km.start_at(vel)) * FS)):]


def key_job(a):
    """All layers of one anchor: (note, rows)."""
    note, layers, samples, lines, which, renderer, gain, model_dir = a
    key = rio.note_key(note)
    xs, ons = [], []
    fades = []
    for layer in range(1, rio.LAYERS + 1):
        x, on = rio.load_layer(samples, note, layer)
        xs.append(x)
        ons.append(on)
        fades.append(rio.fade_seconds(x))
    cut = int(round((float(np.median(fades)) + 0.05) * FS))
    end_len = [x.shape[0] - cut - on for x, on in zip(xs, ons)]           # samples from the onset to the fade
    floors, tails, est, quiet = key_floors(xs, ons, end_len, lines)
    rows = []
    with tempfile.TemporaryDirectory() as tmp:
        for layer in layers:
            li = layer - 1
            vel = rio.layer_centre_velocity(layer)
            x, on, n = xs[li], ons[li], end_len[li]
            rec = x[on:]
            end_s = n / FS
            mono = 0.5 * (rec[:, 0] + rec[:, 1])
            lr = window_levels(mono, end_s)
            row = dict(note=note, key=key, layer=layer, velocity=vel, end_s=end_s, floor_db=10 * math.log10(floors[li]),
                       floor_est_db=10 * math.log10(est[li]), quiet_db=10 * math.log10(quiet[li] + 1e-30),
                       tail_db=10 * math.log10(tails[li] + 1e-30), rec=lr, events=recording_events(mono, end_s), out={})
            for name in which:
                y = render_engine(renderer, gain, key, vel, rec.shape[0] / FS, tmp) if name == "engine" \
                    else render_python(model_dir, key, vel, min(rec.shape[0] / FS, max(TIMES) + WINDOW))
                y = rio.highpass(y)
                ly = window_levels(0.5 * (y[:, 0] + y[:, 1]), np.inf)
                cells = {}
                for t, r in lr.items():
                    if t not in ly:
                        continue
                    p = 10 ** (ly[t] / 10)
                    score = 10 * math.log10(p + floors[li]) - r
                    cells[t] = dict(render=ly[t], score=score, bare=ly[t] - r, excluded=excluded(row["events"].get(t), score,
                                                                                               p + floors[li]))
                row["out"][name] = cells
            rows.append(row)
    return note, rows


def excluded(ev, score, p_scored):
    """A cell is excluded (Events, module doc) when the render reads below the recording (score < -LIMIT_DB: a render
    that is too loud is never excused), the recording has an event in the cell's window or the EV_LOOKBACK before it,
    and the event explains the
    miss: the cell passes against the recording's level before the event (ev["pre"]; the note only decays after it, so
    this asks at least as much of the render)."""
    if ev is None or score >= -LIMIT_DB:
        return False
    return 10 * math.log10(p_scored) - ev["pre"] >= -LIMIT_DB


def get_room_lines(samples, jobs):
    import build_model
    args = types.SimpleNamespace(samples=samples, out=os.path.join(ROOT, "build-analysis"), jobs=jobs)
    return [float(x) for x in build_model.room_lines(args)]


def summarise(rows, name):
    """(scored cells: (|score|, row, t, cell), passing count, excluded cells)."""
    cells, excl = [], []
    for r in rows:
        for t, c in r["out"].get(name, {}).items():
            (excl if c.get("excluded") else cells).append((abs(c["score"]), r, float(t), c))
    n_pass = sum(1 for a, *_ in cells if a <= LIMIT_DB)
    return cells, n_pass, excl


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--renderer", default=os.path.join(ROOT, "build-engine", "PetrichorRender"))
    ap.add_argument("--model-dir")
    ap.add_argument("--samples", default=rio.DEFAULT_SAMPLES)
    ap.add_argument("--engine", action="store_true")
    ap.add_argument("--python", action="store_true")
    ap.add_argument("--keys", default="all")
    ap.add_argument("--layers", default="1-16")
    ap.add_argument("--jobs", type=int, default=3)
    ap.add_argument("--worst", type=int, default=20)
    ap.add_argument("--json")
    args = ap.parse_args()
    if not args.engine and not args.python:
        args.engine = True
    if args.python and not args.model_dir:
        sys.exit("--python needs --model-dir")
    notes = rio.anchor_notes() if args.keys == "all" else args.keys.split(",")
    if args.layers == "1-16":
        layers = list(range(1, rio.LAYERS + 1))
    else:
        layers = [int(v) for v in args.layers.split(",")]
    which = (["engine"] if args.engine else []) + (["python"] if args.python else [])
    gain = None
    if args.engine:
        gdb = float(subprocess.run([args.renderer, "--model-gain"], check=True, capture_output=True, text=True).stdout)
        gain = 10 ** ((gdb + MASTER_DB) / 20)
    lines = get_room_lines(args.samples, args.jobs)
    print("room lines (Hz): " + " ".join(f"{x:.1f}" for x in lines), flush=True)
    jobs = [(n, layers, args.samples, lines, which, args.renderer, gain, args.model_dir) for n in notes]
    rows = []
    with ProcessPoolExecutor(args.jobs) as pool:
        for note, rs in pool.map(key_job, jobs):
            rows.extend(rs)
    rows.sort(key=lambda r: (r["key"], r["layer"]))
    ok = True
    for name in which:
        cells, n_pass, excl = summarise(rows, name)
        ok &= n_pass == len(cells)
        print(f"\n{name}: level at {', '.join(f'{t:g}' for t in TIMES)} s (RMS over {WINDOW:g} s, mono, level filter) "
              f"against the recording; score = 10 log10(P_render + P_floor) - L_rec")
        print(f"{name}: per key (cells within {LIMIT_DB:g} dB / cells; worst score; mean score per time; worst bare "
              f"render - recording where the recording is >= 6 dB above its floor)")
        for note in notes:
            kr = [r for r in rows if r["note"] == note]
            ks = [(c["score"], t, r["layer"]) for r in kr for t, c in r["out"].get(name, {}).items()
                  if not c.get("excluded")]
            nex = sum(1 for r in kr for c in r["out"].get(name, {}).values() if c.get("excluded"))
            if not ks:
                continue
            npass = sum(1 for s, *_ in ks if abs(s) <= LIMIT_DB)
            w = max(ks, key=lambda z: abs(z[0]))
            per_t = []
            for t in TIMES:
                v = [s for s, tt, _ in ks if tt == t]
                per_t.append(f"{t:g}s {np.mean(v):+5.2f}" if v else f"{t:g}s   -- ")
            clear = [(r["out"][name][t]["bare"], t, r["layer"]) for r in kr for t in r["out"].get(name, {})
                     if r["rec"][t] - r["floor_db"] >= 6.0]
            wc = min(clear, key=lambda z: z[0]) if clear else None
            print(f"  {note:>3} (key {rio.note_key(note):3d}): {npass:2d}/{len(ks):2d}{f' (+{nex} excl)' if nex else ''}, worst {w[0]:+6.2f} dB (v{w[2]} "
                  f"{w[1]:g} s) | mean {' '.join(per_t)} | floor {np.median([r['floor_db'] for r in kr]):6.1f} dB"
                  + (f" | clear worst {wc[0]:+6.2f} (v{wc[2]} {wc[1]:g} s)" if wc else ""), flush=True)
        cells.sort(key=lambda z: -z[0])
        print(f"{name}: the {args.worst} worst cells (score; render, recording, floor, recording - floor in dB)")
        for a, r, t, c in cells[: args.worst]:
            print(f"  {r['note']:>3} v{r['layer']:<2} (V {r['velocity']:3d}) {t:3g} s: score {c['score']:+6.2f}  render "
                  f"{c['render']:7.1f}  rec {r['rec'][t]:7.1f}  floor {r['floor_db']:7.1f}  rec-floor "
                  f"{r['rec'][t] - r['floor_db']:+5.1f}")
        print(f"{name}: cells excluded for an event in the recording ({len(excl)}; score, render - recording, the "
              f"recording's largest rise over the maximum of its preceding {EV_LOOKBACK:g} s and when, the rising "
              f"bands, the recording's level over the {WINDOW:g} s before the event, the render's level)")
        for a, r, t, c in sorted(excl, key=lambda z: (z[1]["key"], z[1]["layer"], z[2])):
            ev = r["events"][t] if t in r["events"] else r["events"][str(t)]
            print(f"  {r['note']:>3} v{r['layer']:<2} {t:3g} s: score {c['score']:+6.2f}  bare {c['bare']:+6.2f}  rise "
                  f"{ev['excess']:+5.1f} dB at {ev['at']:.2f} s (from {ev['first']:.2f} s), bands "
                  f"{ev['bands'][0]}-{ev['bands'][-1]} Hz ({len(ev['bands'])})  rec {r['rec'][t]:7.1f}  before the "
                  f"event {ev['pre']:7.1f}  render {c['render']:7.1f}")
        print(f"{name}: {n_pass} of {len(cells)} cells within {LIMIT_DB:g} dB ({len(excl)} excluded)")
    if args.json:
        with open(args.json, "w") as f:
            json.dump(dict(times=TIMES, window=WINDOW, limit_db=LIMIT_DB, rows=rows), f)
    print("PASS" if ok else "FAIL")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
