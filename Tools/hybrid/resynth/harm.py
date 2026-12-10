"""
Class R, the release string resonance (plan 2.6, B18): the SFZ's harm* recordings as measured modal tables.

    python3 Tools/hybrid/resynth/harm.py [--model-dir M] [--samples S] [--zones A0 C1 ...] [--sets L S V3] [--jobs N]

writes <model-dir>/release/harm.npz (read by blob.py into the HARM section; a subdirectory, so Model.load never
sees it). One command from a model directory: the fit reads only the recordings, global.npz (the class G poles the
atoms sit on) and the anchors (the zone's string partials, candidates for the local modes), so it reruns as is
when the poles change.

  WHAT     "Release string resonances" (Data/str_res.txt, trigger=release): per 3-key zone around the anchors A0 ..
           D#6 (23 zones, keys 21-88), harmL (from velocity 45), harmS (below) and harmV3 (its own group, every
           release). Each file is what the strings do when that zone's key comes up: a transient as the dampers
           land (about 0.09 s), the key's partials falling some 20 dB in 0.3 s, then the sympathetic strings and the
           room ringing on, quietly, to the file's edit fade (2.0-2.8 s). The SFZ plays the file from sample 0 at
           the release, with the group's volume, amp_veltrack (against the notes' 73 %) and rt_decay (dB per second
           of the note's age); the engine applies the same rule (sfz_release.py renders it for R3).

  MODEL    A table is release.py's form (RELS): atoms on the class G poles, each with a start on a 512-sample grid
           (GRID; a u8 start reaches 2.72 s, the whole file) and an optional extra decay of EXTRA_DECAYS (an atom
           with an extra decay is played as its own pool mode at the pole's frequency and decay + extra, exactly;
           one without joins the shared bank's state at its start), plus at most N_LOCAL local modes: the zone's
           own string partials (the anchor's model frequencies, partials 1-32 under 16 kHz) x PARTIAL_DECAYS, and
           third-octave centres x LOCAL_DECAYS. Fitted from file sample 0 (high-passed as the gate does, not
           trimmed: the SFZ plays the file from its start) with bandfit's machinery as the release noise:
           non-negative weights on the gate's third-octave band energies (beta 0.5, multiplicative updates),
           pruning to the budgets, sine-phase starts with seeded random signs, and the sign/gain polish on the real
           sum's band levels. The starts are searched coarse to fine: every COARSE grid steps up to ONSET_MAX_S,
           every LATE grid steps after it (the slow tail), and two at each late event (a knock in the file: a
           broad rise of EVENT_RISE_DB over EVENT_LOOKBACK frames in EVENT_BANDS bands); the coarse fit keeps
           SEARCH x the budgets, each kept start is tried again +-REFINE grid steps, and the fit prunes to the
           budgets. Atoms on poles in bands the gate never scores in this file (and not next to one) are left out
           of the dictionary: they could only fit the hiss floor.

  BUDGET   Every table obeys audit_blob's 2 % rule: its bytes (HARM: 24 per table record, 12 per atom, 18 per
           local mode) under 2 % of its recording as 16-bit stereo (2.8 s: 10,752 bytes, 870 atoms beside 16
           local modes). HARM stores each recording's length (whole ms, floored) for the audit.

Amplitudes are in recording units at full scale, at each mode's own start. Needs numpy, scipy and soundfile.
"""

import argparse
import json
import os
import sys

import numpy as np
import soundfile as sf

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
from resynth import bandfit as bf        # noqa: E402
from resynth import io as rio            # noqa: E402
from resynth import model as rmodel      # noqa: E402
from resynth import release as rel       # noqa: E402
import sfz_release as SR                 # noqa: E402  (the SFZ's zones and groups)

FS = rio.FS
SETS = ("L", "S", "V3")
GROUPS = dict(L=SR.HARM_L, S=SR.HARM_S, V3=SR.HARM_V3)
VELOCITIES = dict(L=(SR.HARM_LOVEL, 127), S=(1, SR.HARM_LOVEL - 1), V3=(1, 127))
ZONES = [k for k in range(SR.FIRST_HARM_KEY, SR.LAST_HARM_KEY + 1) if SR.zone_centre(k) == k]   # 21, 24, ..., 87

TABLE_RECORD = 24            # HARM's per-table record (bytes); atoms and local modes as RELS's
ATOM_RECORD, LOCAL_RECORD = 12, 18
TABLE_LIMIT = rel.TABLE_LIMIT
N_LOCAL = 16
GRID = 2                     # a table's start grid: 2 x bandfit's 256 samples (10.7 ms; u8 starts reach 2.72 s)
SUB_GRID = bf.HOP // bf.STEP # bandfit steps per gate frame
ONSET_MAX_S = 0.36           # starts on the coarse grid up to here (the dampers land within the first 0.1 s)
COARSE = 4                   # the coarse search's start grid: every 4 grid steps (42.7 ms)
SEARCH = 3                   # the coarse search keeps 3 x the budgets for the refinement
REFINE = 2                   # the refinement tries each kept start +-2 grid steps
COARSE_ITERS = 200
LATE = 16                    # and from there on every 16 grid steps (171 ms: the slow tail's shape)
EVENT_LOOKBACK, EVENT_RISE_DB, EVENT_BANDS, EVENT_BROAD_DB = 4, 8.0, 5, 6.0
TAIL_S = 0.5                 # rows past the recording's end (asking for 30 dB under its last frames)
EXTRA_MIN_HZ = 60.0          # the recordings hold nothing below about 60 Hz
EXTRA_DECAYS = (6.0, 20.0, 60.0)     # 1/s on top of the pole's: the key's fall (~7.7 /s), and the dampers' transient
PARTIAL_DECAYS = (1.0, 3.0, 8.0, 20.0)
LOCAL_DECAYS = rel.LOCAL_DECAYS
MAX_PARTIAL = 32


def file_name(st, key):
    return f"harm{st}{SR.note_name(key)}"


def source_ms(samples, st, key):
    """The recording's length (whole ms, floored): the source its table is measured against."""
    return int(sf.info(os.path.join(samples, file_name(st, key) + ".flac")).frames * 1000 // FS)


def atom_budget(ms):
    """Atoms a table may hold beside N_LOCAL local modes under the 2 % rule."""
    return int((TABLE_LIMIT * ms / 1000.0 * FS * 4 - TABLE_RECORD - LOCAL_RECORD * N_LOCAL) // ATOM_RECORD)


def load(samples, st, key):
    x, fs = sf.read(os.path.join(samples, file_name(st, key) + ".flac"), dtype="float64", always_2d=True)
    assert fs == FS and x.shape[1] == 2
    return rio.highpass(x)


def rule(st, key):
    """(lokey, hikey, lovel, hivel, volume dB, amp_veltrack, rt_decay dB/s) of a zone's table."""
    vol, vt, rt = SR.group_of(GROUPS[st], key)
    lo, hi = (21, 22) if key == 21 else (key - 1, key + 1)
    return lo, hi, VELOCITIES[st][0], VELOCITIES[st][1], vol, vt, rt


class AtomDictionary:
    """The class G atoms every table may use (shared: built once): a pole (kinds 0 and 1, below 16.5 kHz) as it
    rings, or from EXTRA_MIN_HZ up with an extra decay of EXTRA_DECAYS."""

    def __init__(self, glob, frames):
        g_f = np.asarray(glob["freq"], float)
        g_d = np.asarray(glob["decay"], float)
        kind = np.asarray(glob["kind"])
        gidx = np.flatnonzero((kind != 2) & (g_f < 16500.0) & (g_d > 0))
        gp, ex = [], []
        for e in (0.0,) + tuple(EXTRA_DECAYS):
            sel = gidx if e == 0.0 else gidx[g_f[gidx] >= EXTRA_MIN_HZ]
            gp.append(sel)
            ex.append(np.full(len(sel), e))
        self.gpole = np.concatenate(gp)
        self.gextra = np.concatenate(ex)
        self.dic = bf.Dictionary(g_f[self.gpole], g_d[self.gpole], frames, extra=self.gextra)
        self.band = np.clip(np.searchsorted(bf.EDGES, self.dic.freq, side="right") - 1, 0, bf.NB - 1)


def local_candidates(km):
    """(freq, decay) of the local modes a zone's table may use: its own string partials x PARTIAL_DECAYS and the
    third-octave centres x LOCAL_DECAYS."""
    s = km.strings
    part = np.asarray(s["partial"])
    freq = np.asarray(s["freq"], float)
    pf = []
    for n in sorted(set(int(p) for p in part if 0 < int(p) <= MAX_PARTIAL)):
        f = float(np.median(freq[part == n]))
        if f < 16000.0:
            pf.append(f)
    a, b = np.meshgrid(pf, PARTIAL_DECAYS, indexing="ij")
    c, d = np.meshgrid(bf.CENTRES, LOCAL_DECAYS, indexing="ij")
    return np.concatenate([a.ravel(), c.ravel()]), np.concatenate([b.ravel(), d.ravel()])


def live_bands(targets):
    """Bands the gate scores in some frame of either channel, widened by one band each side."""
    live = np.zeros(bf.NB, bool)
    for V, W, _fl in targets:
        live |= (W >= 1.0).any(axis=1)
    out = live.copy()
    out[1:] |= live[:-1]
    out[:-1] |= live[1:]
    return out


def late_events(tg, n):
    """Gate frames after ONSET_MAX_S where something new starts in the recording (the late knocks some files hold:
    a damper's or a neighbour's noise at 0.4-2.2 s): at least EVENT_BANDS scored bands rising EVENT_RISE_DB over
    their quietest of the EVENT_LOOKBACK frames before, or the broadband sum rising EVENT_BROAD_DB. Merged when
    closer than EVENT_LOOKBACK frames."""
    V = sum(V for V, _W, _fl in tg)
    k_end = min(n // bf.HOP, V.shape[1])
    dB = 10 * np.log10(V[:, :k_end] + 1e-14)
    fl = 10 * np.log10(np.percentile(V[:, :k_end], 5, axis=1) + 1e-14)
    bb = 10 * np.log10(V[:, :k_end].sum(axis=0) + 1e-14)
    out = []
    for k in range(max(int(ONSET_MAX_S * FS / bf.HOP), EVENT_LOOKBACK), k_end):
        rise = dB[:, k] - dB[:, k - EVENT_LOOKBACK:k].min(axis=1)
        bands = int(np.sum((rise > EVENT_RISE_DB) & (dB[:, k] > fl + 10)))
        if bands >= EVENT_BANDS or bb[k] - bb[k - EVENT_LOOKBACK:k].min() > EVENT_BROAD_DB:
            if not out or k - out[-1] >= EVENT_LOOKBACK:
                out.append(k)
    return out


def _matrix(ad, ldic, cols, K):
    from scipy import sparse
    g = [(p, q) for kind, p, q in cols if kind == 0]
    l = [(p, q) for kind, p, q in cols if kind == 1]
    return sparse.hstack([bf.build_matrix(ad.dic, g, K, rel_floor=1e-5),
                          bf.build_matrix(ldic, l, K, rel_floor=1e-5)]).tocsc(), \
        [(0, p, q) for p, q in g] + [(1, p, q) for p, q in l]


def fit_table(x, ad, km, n_global, seed, iters=300):
    """One recording -> dict(entries: [(atom index, q, ampL, ampR)], local: [(f, decay, q, ampL, ampR)], ...); q in
    bandfit's STEP (256 samples), always on the table's grid (GRID steps).

    Coarse to fine: every candidate pole on a coarse start grid (COARSE x the grid up to ONSET_MAX_S, and two
    starts at each late event), fitted and pruned to SEARCH x the budgets; then each kept column's neighbours on
    the table's own grid (+-REFINE grid steps) are added, refitted from there and pruned to the budgets."""
    K = bf.gate_frames(len(x) + int(TAIL_S * FS))
    tg = rel.noise_targets(x, K)
    live = live_bands(tg)
    q_last = min(255 * GRID, (len(x) - 1) // bf.STEP)                    # u8 starts on the grid
    q_early = int(ONSET_MAX_S * FS / bf.STEP) // GRID * GRID
    events = late_events(tg, len(x))
    coarse = sorted(set(list(range(0, q_early + 1, COARSE * GRID)) + list(range(q_early, q_last + 1, LATE * GRID))
                        + [q for k in events for q in ((k - 2) * SUB_GRID, (k - 1) * SUB_GRID) if 0 <= q <= q_last]))
    atoms = np.flatnonzero(live[ad.band])
    lf, ld = local_candidates(km)
    ldic = bf.Dictionary(lf, ld, K)
    cols = [(0, int(p), q) for p in atoms for q in coarse] + [(1, p, q) for p in range(len(lf)) for q in coarse]
    A, cols = _matrix(ad, ldic, cols, K)
    xs = [bf.fit_weights(A, V.ravel(), W.ravel(), iters=COARSE_ITERS) for V, W, _fl in tg]
    groups = np.array([c[0] for c in cols])
    keep, xs1 = bf.prune(A, tg, xs, groups, {0: SEARCH * n_global, 1: SEARCH * N_LOCAL}, final_iters=COARSE_ITERS)
    n_coarse = len(cols)

    # Refine: the kept columns and their neighbours on the table's grid.
    parent = {}
    for j, c in enumerate(keep):
        kind, p, q = cols[c]
        for dq in range(-REFINE, REFINE + 1):
            qq = q + dq * GRID
            if 0 <= qq <= q_last:
                key = (kind, p, qq)
                w = [xc[j] * (1.0 if dq == 0 else 0.1) for xc in xs1]
                if key not in parent or parent[key][0] < w[0] + w[1]:
                    parent[key] = (w[0] + w[1], w)
    cols2 = sorted(parent)
    A, cols2 = _matrix(ad, ldic, cols2, K)
    x0 = [np.array([max(parent[c][1][ch], 1e-30) for c in cols2]) for ch in range(2)]
    xs = [bf.fit_weights(A, V.ravel(), W.ravel(), iters=iters, x0=x0[ch]) for ch, (V, W, _fl) in enumerate(tg)]
    groups = np.array([c[0] for c in cols2])
    keep, xs2 = bf.prune(A, tg, xs, groups, {0: n_global, 1: N_LOCAL}, final_iters=iters)
    A2 = A[:, keep]
    rng = np.random.default_rng(seed)
    sg = np.real(1j * bf.sine_phase(len(keep), rng))
    dics = (ad.dic, ldic)
    f = np.array([dics[cols2[c][0]].freq[cols2[c][1]] for c in keep])
    d = np.array([dics[cols2[c][0]].decay[cols2[c][1]] for c in keep])
    ex = np.array([dics[cols2[c][0]].extra[cols2[c][1]] for c in keep])
    st = np.array([cols2[c][2] * bf.STEP for c in keep])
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
        kind, p, q = cols2[c]
        if kind == 0:
            entries.append((int(p), int(q), amps[j, 0], amps[j, 1]))
        else:
            local.append((float(lf[p]), float(ld[p]), int(q), amps[j, 0], amps[j, 1]))
    entries.sort(key=lambda e: (e[1], e[0]))
    local.sort(key=lambda e: (e[2], e[0]))
    fit = [bf.divergence(V.ravel(), A2 @ xc, W.ravel()) for (V, W, _f), xc in zip(tg, xs2)]
    return dict(entries=entries, local=local, divergence=fit, sign_error=sign_err, columns=(n_coarse, len(cols2)),
                live_bands=int(live.sum()), events=[round(k * bf.HOP / FS, 3) for k in events])


def synth_table(fit, ad, n):
    """Stereo (n, 2) render of a fit_table result."""
    y = np.zeros((n, 2))
    if fit["entries"]:
        f = np.array([ad.dic.freq[e[0]] for e in fit["entries"]])
        d = np.array([ad.dic.decay[e[0]] for e in fit["entries"]])
        s = np.array([e[1] * bf.STEP for e in fit["entries"]])
        ex = np.array([ad.dic.extra[e[0]] for e in fit["entries"]])
        for ch in range(2):
            y[:, ch] += bf.synth(f, d, s, [e[2 + ch] for e in fit["entries"]], n, extra=ex)
    if fit["local"]:
        for ch in range(2):
            y[:, ch] += bf.synth([e[0] for e in fit["local"]], [e[1] for e in fit["local"]],
                                 [e[2] * bf.STEP for e in fit["local"]], [e[3 + ch] for e in fit["local"]], n)
    return y


def score(x, y):
    """The gate's third-octave distance of a table's synthesis against its recording, both from sample 0."""
    sys.path.insert(0, os.path.dirname(HERE))
    import compare_to_recordings as C
    y = y[:len(x)]
    floors = [np.percentile(C.band_levels(x[:, ch])[1], 5, axis=1) for ch in range(2)]
    g = C.level_gain(x, y)
    return dict(gain0=C.third_octave(x, y, 0.0, floors), level_gain=g, aligned=C.third_octave(x, y, g, floors))


def save(path, items, ad, glob):
    """harm.npz: per table its SFZ rule and source length, and its atoms and local modes (concatenated, offsets)."""
    names, sets, zones, rules, ms = [], [], [], [], []
    g_off, l_off = [0], [0]
    gp, gq, ge, ga, lf, ld, lq, la = [], [], [], [], [], [], [], []
    for (st, key), (fit, length) in sorted(items.items(), key=lambda kv: (SETS.index(kv[0][0]), kv[0][1])):
        names.append(file_name(st, key))
        sets.append(SETS.index(st))
        zones.append(key)
        rules.append(rule(st, key))
        ms.append(length)
        for e in fit["entries"]:
            gp.append(int(ad.gpole[e[0]]))
            assert e[1] % GRID == 0
            gq.append(e[1] // GRID)
            ge.append(float(ad.gextra[e[0]]))
            ga.append((e[2], e[3]))
        for e in fit["local"]:
            assert e[2] % GRID == 0
            lf.append(e[0]); ld.append(e[1]); lq.append(e[2] // GRID); la.append((e[3], e[4]))
        g_off.append(len(gp))
        l_off.append(len(lf))
    gp = np.asarray(gp, np.int32)
    rules = np.asarray(rules, float).reshape(-1, 7)
    arrays = dict(
        names=np.asarray(names), set=np.asarray(sets, np.int32), zone=np.asarray(zones, np.int32),
        lokey=rules[:, 0].astype(np.int32), hikey=rules[:, 1].astype(np.int32), lovel=rules[:, 2].astype(np.int32),
        hivel=rules[:, 3].astype(np.int32), volume_db=rules[:, 4], veltrack=rules[:, 5], rt_decay=rules[:, 6],
        source_ms=np.asarray(ms, np.int32), note_veltrack=SR.NOTE_VELTRACK, step=GRID * bf.STEP,
        extra_decays=np.asarray(EXTRA_DECAYS),
        g_offset=np.asarray(g_off, np.int64), g_pole=gp, g_q=np.asarray(gq, np.int32), g_extra=np.asarray(ge, float),
        g_amp=np.asarray(ga, complex).reshape(-1, 2),
        g_pole_freq=np.asarray(glob["freq"], float)[gp] if len(gp) else np.zeros(0),
        g_pole_decay=np.asarray(glob["decay"], float)[gp] if len(gp) else np.zeros(0),
        l_offset=np.asarray(l_off, np.int64), l_freq=np.asarray(lf, float), l_decay=np.asarray(ld, float),
        l_q=np.asarray(lq, np.int32), l_amp=np.asarray(la, complex).reshape(-1, 2))
    tmp = path + ".tmp.npz"
    np.savez_compressed(tmp, **arrays)
    os.replace(tmp, path)


_WORK = {}


def _fit_one(item):
    st, key = item
    ad, m, samples = _WORK["ad"], _WORK["m"], _WORK["samples"]
    x = load(samples, st, key)
    km, dist = m.anchor_for(key)
    assert dist == 0, f"zone {key} has no anchor"
    ms = source_ms(samples, st, key)
    fit = fit_table(x, ad, km, atom_budget(ms), seed=3 * key + SETS.index(st))
    return item, fit, ms, score(x, synth_table(fit, ad, len(x)))


def main():
    p = argparse.ArgumentParser(description=__doc__.split("\n")[1])
    p.add_argument("--model-dir", default=os.path.join(rio.__file__.rsplit("/Tools/", 1)[0], "build-analysis", "model"))
    p.add_argument("--samples", default=rio.DEFAULT_SAMPLES)
    p.add_argument("--zones", nargs="*", default=None, help="zone notes or keys (tests; default: all 23)")
    p.add_argument("--sets", nargs="*", default=list(SETS))
    p.add_argument("--out", default=None, help="default: <model-dir>/release/harm.npz")
    p.add_argument("--report", default=None, help="write the fit evidence as JSON")
    p.add_argument("--jobs", type=int, default=1, help="tables fitted in parallel (each is seeded by its zone and set: "
                                                       "the result does not depend on this)")
    a = p.parse_args()
    out = a.out or os.path.join(a.model_dir, "release", "harm.npz")
    os.makedirs(os.path.dirname(os.path.abspath(out)), exist_ok=True)
    m = rmodel.Model.load(a.model_dir)
    if m.global_modes is None:
        sys.exit("harm: the model has no class G (global.npz): the tables are projected onto its poles")
    zones = ZONES if not a.zones else [int(z) if z.isdigit() else rio.note_key(z) for z in a.zones]
    assert all(z in ZONES for z in zones), f"harm zones are {ZONES}"
    items = [(st, z) for st in a.sets for z in zones]
    longest = max(sf.info(os.path.join(a.samples, file_name(st, z) + ".flac")).frames for st, z in items)
    ad = AtomDictionary(m.global_modes, bf.gate_frames(longest + int(TAIL_S * FS)))
    print(f"harm: {len(items)} tables, {len(ad.gpole)} atoms in the dictionary ({ad.dic.frames} frames)", flush=True)
    _WORK.update(ad=ad, m=m, samples=a.samples)
    if a.jobs > 1:
        import multiprocessing as mp
        pool = mp.get_context("fork").Pool(a.jobs)
        results = pool.imap(_fit_one, items)
    else:
        pool, results = None, map(_fit_one, items)
    done, stats = {}, {}
    for (st, key), fit, ms, sc in results:
        done[(st, key)] = (fit, ms)
        name = file_name(st, key)
        stats[name] = dict(entries=len(fit["entries"]), local=len(fit["local"]), budget=atom_budget(ms), ms=ms,
                           columns=fit["columns"], live_bands=fit["live_bands"], score=sc, polish=fit["sign_error"])
        g0, al = sc["gain0"], sc["aligned"]
        print(f"  {name:10s} {ms:5d} ms: {len(fit['entries']):4d} atoms (budget {atom_budget(ms)}), "
              f"{len(fit["local"]):2d} local, columns {fit["columns"]}, late events {fit["events"]}; gate distance attack "
              f"{g0.get('attack', float('nan')):.2f} early {g0.get('early', float('nan')):.2f} late "
              f"{g0.get('late', float('nan')):.2f} dB (level-aligned {al.get('early', float('nan')):.2f}, gain "
              f"{sc['level_gain']:+.2f} dB)", flush=True)
    if pool is not None:
        pool.close()
        pool.join()
    save(out, done, ad, m.global_modes)
    print(f"wrote {out}")
    if a.report:
        with open(a.report, "w") as f:
            json.dump(stats, f, indent=1)


if __name__ == "__main__":
    main()
