"""
The sustain pedal's own sound (plan 2.6, B11): pedalD1/2 (the dampers lifting, then every free string ringing for
seconds) and pedalU1/2 (the dampers falling back), as damped modes the engine injects into PianoBody's transient pool
on the pedal's edges (the SFZ: pedalD at volume -20 dB when CC64 reaches 127, pedalU at -19 dB when it reaches 0, the
two recordings of each alternating at random).

    python3 Tools/hybrid/resynth/pedal.py [--model-dir M] [--samples S] [--out M/release/pedal.npz]

The fit is resynth/bandfit.py's (the gate's third-octave band energies, non-negative weights, then a greedy polish of
signs and gains on the real sum). Every mode is the pool's own (pole, start, amplitude), so the dictionary is free:
  * the class G poles (the body as the notes excite it),
  * the strings: partials 1-3 of all 88 keys (each anchor's slower mode of the partial, transposed to the key as the
    engine plays it), which ring once the dampers lift (pedalD's tail is a comb of string fundamentals),
  * a grid of sixth-octave frequencies x GRID_DECAYS for the mechanical noise.
At most MAX_MODES[kind] modes are kept (256 for pedalD and for pedalU), and never more than the audit's 2 % rule allows
(table_budget: a PEDL table's bytes, a 12-byte header and 18 per mode, within 2 % of its recording's as 16-bit stereo,
which keeps recorded material out of the model): pedalD1/2 are not limited by it (6.4 and 6.5 s), pedalU1 (0.70 s)
keeps at most 148 modes and pedalU2 (0.56 s) 118. Amplitudes are in recording units at full scale, at each mode's own
start; start times on a 256-sample grid.

pedalD is not one transient: the dampers lift, then the mechanism keeps making noise for seconds (bursts at 0.75, 1.05,
1.5 s ... up to ~5 s, -32 to -48 dB) over the strings it freed. So every dictionary pole may start in the first
EARLY_S[kind] seconds (every 2 steps), and the grid's noise modes may also start later, up to the recording's end less
LATE_MARGIN_S (every LATE_STRIDE steps).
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
from resynth import release as rrel      # noqa: E402

FS = rio.FS
NAMES = ("pedalD1", "pedalD2", "pedalU1", "pedalU2")
MAX_MODES = {"D": 256, "U": 256}
VOLUME_DB = {"D": -20.0, "U": -19.0}
EARLY_S = {"D": 0.25, "U": 0.6}
LATE_STRIDE = 8                       # steps (2048 samples) between the late starts of the grid's noise modes
LATE_MARGIN_S = 0.25
TAIL_S = 0.5                          # rows past the recording's end, asking for 30 dB under its last frames
GRID_DECAYS = (5.0, 15.0, 40.0, 100.0)
STRING_PARTIALS = 3
ITERS = 300
TABLE_HEADER, MODE_BYTES = 12, 18    # blob.py's PEDL_TABLE_RECORD and RELS_LOCAL_RECORD


def table_budget(seconds):
    """Modes a PEDL table may hold under the 2 % rule (audit_blob.py), for a recording of `seconds`."""
    return int((rrel.TABLE_LIMIT * seconds * FS * 4 - TABLE_HEADER) // MODE_BYTES)


def string_poles(m):
    """(freq, decay) of partials 1..STRING_PARTIALS of keys 21..108, each the slower of the anchor's two modes."""
    f, d = [], []
    for key in range(21, 109):
        km, semis = m.anchor_for(key)
        s = km.strings
        ratio = 2.0 ** (semis / 12.0)
        for n in range(1, STRING_PARTIALS + 1):
            idx = np.flatnonzero(np.asarray(s["partial"]) == n)
            if len(idx) == 0:
                continue
            j = idx[np.argmin(np.asarray(s["decay"])[idx])]
            fr = float(s["freq"][j]) * ratio
            if fr < 16500.0:
                f.append(fr)
                d.append(max(float(s["decay"][j]), 0.05))
    return np.array(f), np.array(d)


def dictionary(m, frames):
    g = m.global_modes
    kind = np.asarray(g["kind"])
    gf, gd = np.asarray(g["freq"], float), np.asarray(g["decay"], float)
    sel = (kind != 2) & (gf < 16500.0) & (gd > 0)
    sf_, sd = string_poles(m)
    grid = 31.25 * 2 ** ((np.arange(0, 54) + 0.5) / 6)
    grid = grid[grid < 16500.0]
    lf, ld = np.meshgrid(grid, GRID_DECAYS, indexing="ij")
    freq = np.concatenate([gf[sel], sf_, lf.ravel()])
    decay = np.concatenate([gd[sel], sd, ld.ravel()])
    kinds = np.concatenate([np.zeros(sel.sum(), int), np.ones(len(sf_), int), np.full(lf.size, 2)])
    return bf.Dictionary(freq, decay, frames), kinds


def fit_pedal(x, dic, kinds, frames, q_early, q_late, max_modes, seed, q_stride=2):
    tg = rrel.noise_targets(x, frames)
    P = len(dic.freq)
    cols = [(p, q) for p in range(P) for q in range(0, q_early + 1, q_stride)]
    late = range(q_early + LATE_STRIDE - q_early % LATE_STRIDE, q_late + 1, LATE_STRIDE)
    cols += [(p, q) for p in np.flatnonzero(kinds == 2) for q in late]
    A = bf.build_matrix(dic, cols, frames, rel_floor=1e-5)
    xs = [bf.fit_weights(A, V.ravel(), W.ravel(), iters=ITERS) for V, W, _f in tg]
    keep, xs2 = bf.prune(A, tg, xs, np.zeros(len(cols), int), {0: max_modes}, final_iters=ITERS)
    rng = np.random.default_rng(seed)
    g = np.real(1j * bf.sine_phase(len(keep), rng))
    f = dic.freq[[cols[c][0] for c in keep]]
    d = dic.decay[[cols[c][0] for c in keep]]
    st = np.array([cols[c][1] * bf.STEP for c in keep])
    mags = [np.sqrt(np.maximum(xc, 0.0)) for xc in xs2]
    polish = []
    for ch in range(2):
        E = bf.band_energy(x[:, ch])
        Tdb = 10 * np.log10(E + 1e-14)
        fl = 10 * np.log10(np.percentile(E, 5, axis=1) + 1e-14)
        mask = (Tdb > Tdb.max(axis=0, keepdims=True) - 50) & (Tdb > fl[:, None] + 10)
        g[:, ch], e0, e1 = bf.optimise_signs(f, d, st, mags[ch], Tdb, mask, len(x), g[:, ch])
        polish.append((round(e0, 2), round(e1, 2)))
    amp = np.stack([mags[ch] * (-1j) * g[:, ch] for ch in range(2)], axis=1)
    order = np.lexsort((f, st))
    return dict(freq=f[order], decay=d[order], q=np.array([cols[c][1] for c in keep])[order], amp=amp[order],
                polish=polish)


def synth(fit, n):
    y = np.zeros((n, 2))
    for ch in range(2):
        y[:, ch] = bf.synth(fit["freq"], fit["decay"], fit["q"] * bf.STEP, fit["amp"][:, ch], n)
    return y


def main():
    p = argparse.ArgumentParser(description=__doc__.split("\n")[1])
    p.add_argument("--model-dir", default=os.path.join(rio.__file__.rsplit("/Tools/", 1)[0], "build-analysis", "model"))
    p.add_argument("--samples", default=rio.DEFAULT_SAMPLES)
    p.add_argument("--out", default=None, help="default: <model-dir>/release/pedal.npz")
    p.add_argument("--names", nargs="*", default=list(NAMES))
    p.add_argument("--max-down", type=int, default=MAX_MODES["D"], help="modes kept per pedalD table")
    p.add_argument("--max-up", type=int, default=MAX_MODES["U"], help="modes kept per pedalU table")
    a = p.parse_args()
    out = a.out or os.path.join(a.model_dir, "release", "pedal.npz")
    os.makedirs(os.path.dirname(os.path.abspath(out)), exist_ok=True)
    m = rmodel.Model.load(a.model_dir)
    if m.global_modes is None:
        sys.exit("pedal: the model has no class G (global.npz)")
    arrays, stats = {}, {}
    for i, name in enumerate(a.names):
        kind = name[5]
        x, fs = sf.read(os.path.join(a.samples, name + ".flac"), dtype="float64", always_2d=True)
        assert fs == FS
        x = rrel.trimmed(x)
        frames = bf.gate_frames(len(x) + int(TAIL_S * FS))
        dic, kinds = dictionary(m, frames)
        q_early = int(min(EARLY_S[kind], len(x) / FS) * FS / bf.STEP)
        q_late = int(max(len(x) / FS - LATE_MARGIN_S, 0.0) * FS / bf.STEP)
        seconds = sf.info(os.path.join(a.samples, name + ".flac")).duration
        budget = min(a.max_down if kind == "D" else a.max_up, table_budget(seconds))
        fit = fit_pedal(x, dic, kinds, frames, q_early, q_late, budget, seed=1000 + NAMES.index(name))
        sc = rrel.score_noise(x, synth(fit, len(x)))
        stats[name] = dict(modes=len(fit["freq"]), score=sc, polish=fit["polish"])
        print(f"  {name}: {len(fit['freq'])} modes; gate distance (gain 0) "
              + " ".join(f"{k} {v:.2f}" for k, v in sc["gain0"].items())
              + f" dB; level-aligned " + " ".join(f"{k} {v:.2f}" for k, v in sc["aligned"].items())
              + f" (gain {sc['level_gain']:+.2f}); polish {fit['polish']}", flush=True)
        for k in ("freq", "decay", "q", "amp"):
            arrays[f"{name}_{k}"] = fit[k]
        arrays[f"{name}_seconds"] = seconds
    arrays["names"] = np.array(list(a.names))
    arrays["volume_db_D"] = VOLUME_DB["D"]
    arrays["volume_db_U"] = VOLUME_DB["U"]
    arrays["step"] = bf.STEP
    arrays["stats"] = np.array(json.dumps(stats))
    tmp = out + ".tmp.npz"
    np.savez_compressed(tmp, **arrays)
    os.replace(tmp, out)
    print(f"wrote {out}")


if __name__ == "__main__":
    main()
