#!/usr/bin/env python3
"""
Builds the Piano I resynthesis model from the Salamander recordings (plans/piano-i-resynthesis.md, section 2).

    python3 Tools/hybrid/build_model.py [--stage strings] [--keys A0,C2,...] [--samples DIR] [--out build-analysis]
                                        [--jobs 4] [--force] [--budget 320] [--opt name=value ...]
    python3 Tools/hybrid/build_model.py --stage report --keys C2,C4 [--layers 8,16]

Stages:
    strings   class S (string partials), plan 2.2, for the keys given (default: all 30 anchors A0 .. C8; 'b3' is
              the earlier range A0 .. D#5)
    body      class G (B5, resynth/body.py): the global body bank, pooled over the keys given (default and normal
              use: all 30 anchors, since the poles are shared); needs the strings stage first. Writes
              <out>/model/global.npz and the g_ fields of every anchor; skipped when global.npz was built from
              the same code, options and strings fits (--force recomputes). About 13 minutes on 4 cores.
    strike    class K (B6, resynth/strike.py): strike modes per anchor on the residual of S + G; needs the strings
              and body stages; per-anchor results in the k_ fields (skipped when up to date, --force recomputes)
    joint     B6's joint re-solve, the class G half: every anchor's band gains refitted in the gate's domain
              with the strings and class K fixed (resynth/body.joint_gains); then the strike stage again
    report    recording-minus-model residual per time window, in the prototype's (research/prototype/hrfit.py) table
              format, dB re the recording in that window; plus the mode counts per key

Output (git-ignored, build*/):
    <out>/model/<note>.npz, manifest.json     the model (resynth.model), read by Tools/hybrid/render_model.py
    <out>/cache/strings_<note>.npz            per-key cache of the strings stage; reused when the analysis code and
                                              options are unchanged (hash in the file), --force recomputes

Deterministic: no random numbers; each worker process runs single-threaded BLAS, so results do not depend on
scheduling. Uses 4 processes by default (one key per process, the slowest keys first). The full 30-key strings stage
takes about 10 minutes on 4 cores.
"""

import os

for _v in ("OMP_NUM_THREADS", "OPENBLAS_NUM_THREADS", "MKL_NUM_THREADS", "NUMEXPR_NUM_THREADS"):
    os.environ[_v] = "1"

import argparse  # noqa: E402
import hashlib  # noqa: E402
import json  # noqa: E402
import math  # noqa: E402
import sys  # noqa: E402
import time  # noqa: E402
from multiprocessing import Pool  # noqa: E402

import numpy as np  # noqa: E402

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, HERE)
from resynth import io as rio  # noqa: E402
from resynth import model as mdl  # noqa: E402
from resynth import body  # noqa: E402
from resynth import strike  # noqa: E402
from resynth import strings  # noqa: E402

B3_KEYS = [n for n in rio.anchor_notes() if rio.note_key(n) <= rio.note_key("D#5")]
# The prototype's analysis lengths (hrfit.py), used by the report.
HRFIT_SECONDS = {"A0": 8.0, "C2": 8.0, "C4": 6.0, "A4": 5.0, "C6": 3.0, "C8": 2.0}


def code_hash(opts):
    """Key of a strings fit: the code it runs (resynth io/esprit/strings/model, the shared partial estimator in
    analyse_salamander.py, and layer_level_db, whose values the cache stores) and the options (with the room lines)."""
    import inspect
    h = hashlib.sha256()
    for name in ("io.py", "esprit.py", "strings.py", "model.py"):
        with open(os.path.join(HERE, "resynth", name), "rb") as f:
            h.update(f.read())
    with open(os.path.join(HERE, "analyse_salamander.py"), "rb") as f:
        h.update(f.read())
    h.update(inspect.getsource(layer_level_db).encode())
    h.update(json.dumps(opts, sort_keys=True).encode())
    return h.hexdigest()[:16]


def room_lines(args):
    """The room's stationary lines (resynth/room.py) over all 30 anchors' tails, cached in <out>/cache (keyed by the
    recordings' path and room.py's source); the strings stage drops components that sit on them (B19)."""
    import inspect
    from resynth import room
    h = hashlib.sha256((os.path.realpath(args.samples) + inspect.getsource(room)).encode()).hexdigest()[:16]
    path = os.path.join(args.out, "cache", f"room_lines_{h}.json")
    if os.path.exists(path):
        with open(path) as f:
            return json.load(f)
    notes = rio.anchor_notes()
    tails = room.tail_spectra(args.samples, notes, {n: [0.0] * 16 for n in notes}, args.jobs)
    lines = [round(float(x), 4) for x in room.room_lines(tails)]
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w") as f:
        json.dump(lines, f)
    return lines


def _strings_job(a):
    note, samples, out, opts, force, tag = a
    t0 = time.time()
    cache = os.path.join(out, "cache", f"strings_{note}.npz")
    if not force and os.path.exists(cache):
        km = mdl.KeyModel.load(cache)
        if km.meta.get("strings_hash") == tag:
            return note, cache, km.meta.get("strings_info", {}), 0.0, True
    audio = rio.load_key(samples, note, seconds=opts.get("max_seconds", strings.DEFAULTS["max_seconds"]))
    res = strings.analyse(audio, opts, log=lambda s: print(s, file=sys.stderr, flush=True))
    st, onset, info = strings.assemble(res, audio, budget=opts.get("budget", strings.DEFAULTS["budget"]))
    km = mdl.KeyModel(note)
    km.strings.update(st)
    km.onset = onset
    info["wall_s"] = time.time() - t0
    info["fade_s"] = audio.fade
    info["layer_level_db"] = [layer_level_db(x) for x in audio.seg]
    km.meta.update(strings_hash=tag, strings_info=info, f1=info["f1"], B=info["B"],
                   level_db=info["layer_level_db"][9])
    os.makedirs(os.path.dirname(cache), exist_ok=True)
    km.save(cache)
    return note, cache, info, time.time() - t0, False


def layer_level_db(x):
    """Recorded level of a layer: RMS dB of the first 0.5 s of the mid signal after two one-pole 100 Hz high-passes
    (the measure PetrichorRender --calibrate prints)."""
    from scipy import signal
    a = math.exp(-2 * math.pi * 100.0 / rio.FS)
    y = 0.5 * (x[: rio.FS // 2, 0] + x[: rio.FS // 2, 1])
    for _ in range(2):
        y = y - signal.lfilter([1 - a], [1, -a], y)
    return float(10 * math.log10(np.mean(y ** 2) + 1e-20))


def stage_strings(args, notes, opts):
    model_dir = os.path.join(args.out, "model")
    os.makedirs(model_dir, exist_ok=True)
    tag = code_hash(opts)       # of the code this process (and its forked workers) loaded
    jobs = [(n, args.samples, args.out, opts, args.force, tag) for n in notes]
    t0 = time.time()
    results = []
    with Pool(max(1, min(args.jobs, len(jobs)))) as pool:
        for note, cache, info, wall, cached in pool.imap_unordered(_strings_job, jobs, chunksize=1):
            results.append((note, info, wall, cached))
            print(f"{note:>3}: {info.get('modes', 0):3d} modes ({info.get('partials', 0)} partials, pruned "
                  f"{info.get('pruned', 0)}), median track error {info.get('err_db_median', float('nan')):6.1f} dB, "
                  f"{'cached' if cached else f'{wall:6.1f} s'}", flush=True)
            # merge into the model: keep classes other stages wrote
            km_new = mdl.KeyModel.load(cache)
            dst = os.path.join(model_dir, f"{note}.npz")
            if os.path.exists(dst):
                km = mdl.KeyModel.load(dst)
                km.strings = km_new.strings
                km.onset = km_new.onset
                km.meta.update(km_new.meta)
            else:
                km = km_new
            km.save(dst)
    m = mdl.Model.load(model_dir)
    m.save_manifest(model_dir, dict(classes=dict(strings=True, body=False, strike=False, release=False),
                                    source="Salamander Grand Piano V3 (Alexander Holm, CC-BY 3.0)"))
    wall = time.time() - t0
    print(f"strings stage: {len(notes)} keys in {wall:.1f} s wall ({args.jobs} processes)")
    return results


def body_hash(model_dir, notes, opts, poles_from=None):
    """Code, options and the strings fits the body stage depends on (and a fixed pole set, when given)."""
    h = hashlib.sha256()
    if poles_from:
        with open(poles_from, "rb") as f:
            h.update(f.read())
    for name in ("io.py", "esprit.py", "strings.py", "model.py", "body.py", "room.py"):
        with open(os.path.join(HERE, "resynth", name), "rb") as f:
            h.update(f.read())
    h.update(json.dumps(opts, sort_keys=True).encode())
    for n in notes:
        km = mdl.KeyModel.load(os.path.join(model_dir, f"{n}.npz"))
        h.update(f"{n}:{km.meta.get('strings_hash')}".encode())
    return h.hexdigest()[:16]


# class G options that only the final amplitudes and band gains read (not the pole selection)
BODY_FINAL_OPTS = ("velocity", "reference_layer", "gain_t0", "gain_attack", "gain_iterations", "floor",
                   "gain_piano_only", "gain_hiss", "hiss_margin_db", "gain_excess", "excess_hold", "margin_seconds",
                   "env_seconds")
# the functions of resynth/body.py the pole selection (steps 1-4) runs through
BODY_POLE_FUNCS = ("band_geometry", "band_of", "anchor_length", "layer_residual", "AnchorTracks", "hankel_cov",
                   "hankel_len", "esprit_segment", "covariances", "max_order", "esprit_poles", "band_columns",
                   "band_fit", "poles_dict", "take", "concat", "fit_anchor_bands", "string_seeds", "merge_poles",
                   "novel", "counted", "job_cov", "job_rank", "candidate_poles", "room_and_cap", "run",
                   "gate_seconds")


def poles_hash(model_dir, notes, opts):
    """Key of the cached class G pole set: the code and options the pole selection depends on, and the strings fits.
    The weights of the pruning fits read env_seconds and margin_seconds, so they count too (kept in the key)."""
    import inspect
    h = hashlib.sha256()
    for name in ("io.py", "esprit.py", "strings.py", "model.py", "room.py"):
        with open(os.path.join(HERE, "resynth", name), "rb") as f:
            h.update(f.read())
    for fn in BODY_POLE_FUNCS:
        h.update(inspect.getsource(getattr(body, fn)).encode())
    h.update(repr((body.BAND_EDGES.tolist(), body.EDGE, body.GATE_SECONDS)).encode())
    sel = {k: v for k, v in opts.items() if k not in BODY_FINAL_OPTS or k in ("margin_seconds", "env_seconds")}
    h.update(json.dumps(sel, sort_keys=True).encode())
    for n in notes:
        km = mdl.KeyModel.load(os.path.join(model_dir, f"{n}.npz"))
        h.update(f"{n}:{km.meta.get('strings_hash')}".encode())
    return h.hexdigest()[:16]


def stage_body(args, notes, opts):
    model_dir = os.path.join(args.out, "model")
    for n in notes:
        if not os.path.exists(os.path.join(model_dir, f"{n}.npz")):
            sys.exit(f"{n}: no strings model; run --stage strings first")
    tag = body_hash(model_dir, notes, opts, args.poles_from)
    gpath = os.path.join(model_dir, "global.npz")
    if not args.force and os.path.exists(gpath):
        meta = json.loads(str(np.load(gpath, allow_pickle=False)["meta"]))
        if meta.get("body_hash") == tag:
            print(f"body stage: global.npz is up to date ({tag})")
            return
    t0 = time.time()
    poles_cache = os.path.join(args.out, "cache", f"body_poles_{poles_hash(model_dir, notes, opts)}.npz")
    if args.poles_from:
        # B19: keep a released pole set (other tables refer to its indices) whatever the strings fits; only the
        # amplitudes and gains are refitted
        poles_cache = args.poles_from
        print(f"body stage: pole set fixed from {poles_cache}", flush=True)
    elif args.force and os.path.exists(poles_cache):
        os.remove(poles_cache)
    poles, results, info = body.run(notes, args.samples, model_dir, opts, jobs=args.jobs,
                                    log=lambda s: print(s, flush=True), poles_cache=poles_cache)
    models = {n: mdl.KeyModel.load(os.path.join(model_dir, f"{n}.npz")) for n in notes}
    glob, per = body.finalize(poles, results, models, opts, opts["velocity"])
    info = {k: v for k, v in info.items()}
    info["wall_s"] = time.time() - t0
    k = glob["kind"]
    info["poles"] = dict(body=int((k == 0).sum()), seed=int((k == 1).sum()), floor=int((k == 2).sum()))
    info["per_band"] = [int(((glob["band"] == b) & (k != 2)).sum()) for b in range(body.NB)]
    if args.poles_from:
        info["poles_from"] = os.path.realpath(args.poles_from)
    strings_hashes = {n: mdl.KeyModel.load(os.path.join(model_dir, f"{n}.npz")).meta.get("strings_hash") for n in notes}
    body.save(model_dir, glob, per, dict(body_hash=tag, opts=opts, info=info, anchors=notes,
                                         strings_hashes=strings_hashes))
    m = mdl.Model.load(model_dir)
    m.save_manifest(model_dir, dict(classes=dict(strings=True, body=True, strike=False, release=False),
                                    source="Salamander Grand Piano V3 (Alexander Holm, CC-BY 3.0)"))
    print(f"body stage: {info['poles']} poles (counted {info['poles']['body'] + info['poles']['seed']}), "
          f"per band {info['per_band']}, velocity form {opts['velocity']}, {info['wall_s']:.0f} s wall")


def _strike_job(a):
    note, samples, model_dir, opts = a
    km = mdl.KeyModel.load(os.path.join(model_dir, f"{note}.npz"))
    gpath = os.path.join(model_dir, "global.npz")
    glob = dict(np.load(gpath, allow_pickle=False)) if os.path.exists(gpath) else None
    out, info = strike.analyse(samples, note, km, glob, opts)
    return note, out, info


def strike_hash(model_dir, notes, opts):
    """Code, options, the strings fits and the body bank the strike stage depends on (B6 r2: also each anchor's class G
    amplitudes, which the joint stage changes after a strike pass: K is fitted on the S + G residual)."""
    h = hashlib.sha256()
    for name in ("io.py", "esprit.py", "strings.py", "model.py", "body.py", "room.py", "strike.py"):
        with open(os.path.join(HERE, "resynth", name), "rb") as f:
            h.update(f.read())
    h.update(json.dumps(opts, sort_keys=True).encode())
    gpath = os.path.join(model_dir, "global.npz")
    if os.path.exists(gpath):
        h.update(str(json.loads(str(np.load(gpath, allow_pickle=False)["meta"])).get("body_hash")).encode())
    for n in notes:
        km = mdl.KeyModel.load(os.path.join(model_dir, f"{n}.npz"))
        h.update(f"{n}:{km.meta.get('strings_hash')}".encode())
        for name in ("amp", "amp_ref", "gain_db"):          # B19: every G field the strike residual reads
            if name in km.body:
                h.update(np.ascontiguousarray(np.asarray(km.body[name])).tobytes())
    return h.hexdigest()[:16]


def stage_strike(args, notes, opts):
    """Class K per anchor (resynth/strike.py); needs the strings and (normally) the body stage first."""
    model_dir = os.path.join(args.out, "model")
    for n in notes:
        if not os.path.exists(os.path.join(model_dir, f"{n}.npz")):
            sys.exit(f"{n}: no strings model; run --stage strings first")
    tag = strike_hash(model_dir, notes, opts)
    todo = []
    for n in notes:
        km = mdl.KeyModel.load(os.path.join(model_dir, f"{n}.npz"))
        if args.force or km.meta.get("strike_hash") != tag:
            todo.append(n)
    t0 = time.time()
    gpath = os.path.join(model_dir, "global.npz")
    gbody = json.loads(str(np.load(gpath, allow_pickle=False)["meta"])).get("body_hash") if os.path.exists(gpath) else None
    # the keys with the most candidates (bass: many partials) first, for load balance
    todo.sort(key=lambda n: (rio.note_key(n) >= 60, rio.note_key(n)))
    with Pool(max(1, min(args.jobs, max(1, len(todo))))) as pool:
        for note, out, info in pool.imap_unordered(_strike_job, [(n, args.samples, model_dir, opts) for n in todo]):
            path = os.path.join(model_dir, f"{note}.npz")
            km = mdl.KeyModel.load(path)
            km.strike = {k: np.asarray(v) for k, v in out.items()}
            km.meta.update(strike_hash=tag, strike_info=info, strike_pre=opts["pre"],
                           strike_inputs=mdl.strike_inputs(km, gbody))
            km.save(path)
            print(f"{note:>3}: K {info['modes']:3d}/{info['budget']} ({info['companions_kept']} companions; "
                  f"{info['candidates']} candidates), groups {', '.join(f'{g:+.2f}' for g in info['groups_ms'])} ms, "
                  f"weighted residual {info['rel_err_db']:6.1f} dB, {info['wall_s']:5.0f} s", flush=True)
    m = mdl.Model.load(model_dir)
    m.save_manifest(model_dir, dict(classes=dict(strings=True, body=m.global_modes is not None, strike=True,
                                                 release=False),
                                    source="Salamander Grand Piano V3 (Alexander Holm, CC-BY 3.0)"))
    print(f"strike stage: {len(todo)} keys analysed ({len(notes) - len(todo)} up to date) in {time.time() - t0:.0f} s")


def _joint_job(a):
    note, samples, model_dir, opts = a
    km = mdl.KeyModel.load(os.path.join(model_dir, f"{note}.npz"))
    glob = dict(np.load(os.path.join(model_dir, "global.npz"), allow_pickle=False))
    t0 = time.time()
    fields, err = body.joint_gains(samples, note, km, glob, opts)
    return note, fields, err, time.time() - t0


def stage_joint(args, notes, opts):
    """B6 joint re-solve, class G half: the band gains of every anchor (in the velocity form the model plays)
    refitted with S and K fixed (resynth/body.joint_gains); run after the strike stage, then the strike stage again
    (block coordinate)."""
    model_dir = os.path.join(args.out, "model")
    t0 = time.time()
    with Pool(max(1, min(args.jobs, len(notes)))) as pool:
        for note, fields, err, wall in pool.imap_unordered(_joint_job, [(n, args.samples, model_dir, opts) for n in notes]):
            path = os.path.join(model_dir, f"{note}.npz")
            km = mdl.KeyModel.load(path)
            km.body.update(fields)
            km.meta["body_hash"] = json.loads(str(np.load(os.path.join(model_dir, "global.npz"),
                                                          allow_pickle=False)["meta"])).get("body_hash")
            km.meta["joint_info"] = dict(objective_before=float(err[0]), objective_after=float(err[1]),
                                         passes=int(km.meta.get("joint_info", {}).get("passes", 0)) + 1)
            km.save(path)
            print(f"{note:>3}: G gains refitted with S + K fixed, gate objective {err[0]:.3f} -> {err[1]:.3f}, "
                  f"{wall:.0f} s", flush=True)
    print(f"joint stage: {len(notes)} keys in {time.time() - t0:.0f} s")


def third_oct_distance(a, b, t0, t1):
    """research/prototype/hrfit.py's distance (information column of the report)."""
    from scipy import signal
    FS = rio.FS
    f, tt, Za = signal.stft(a, FS, nperseg=2048, noverlap=1024)
    _, _, Zb = signal.stft(b, FS, nperseg=2048, noverlap=1024)
    sel = (tt >= t0) & (tt < t1)
    edges = 31.25 * 2 ** (np.arange(0, 28) / 3)
    Pa = np.array([np.sum(np.abs(Za[(f >= edges[i]) & (f < edges[i + 1])][:, sel]) ** 2, axis=0) for i in range(27)])
    Pb = np.array([np.sum(np.abs(Zb[(f >= edges[i]) & (f < edges[i + 1])][:, sel]) ** 2, axis=0) for i in range(27)])
    A = 10 * np.log10(Pa + 1e-14)
    B_ = 10 * np.log10(Pb + 1e-14)
    mask = A > A.max(axis=0, keepdims=True) - 50
    return np.mean(np.abs(A - B_)[mask])


def report_seconds(note):
    if note in HRFIT_SECONDS:
        return HRFIT_SECONDS[note]
    ks = sorted((rio.note_key(n), s) for n, s in HRFIT_SECONDS.items())
    return float(np.interp(rio.note_key(note), [k for k, _ in ks], [s for _, s in ks]))


def residual_rows(model_dir, samples, note, layers):
    FS = rio.FS
    m = mdl.Model.load(model_dir)
    km = m.keys[rio.note_key(note)]
    secs = report_seconds(note)
    out = []
    for layer in layers:
        rec, off = rio.trimmed_recording(samples, note, layer, secs)
        f, s, A, d = km.string_modes(rio.layer_centre_velocity(layer))
        # recording sample m is the layer's own time (m - off) / FS, i.e. common time (m - off) / FS + d
        y = mdl.synth(f, s, A, len(rec), t_start=d, t0=off / FS - d)
        r = rec - y

        def db(a):
            return 10 * np.log10(np.sum(a ** 2) + 1e-20)

        def seg(a, t0, t1):
            return a[int(t0 * FS): int(t1 * FS)]

        win = [(0, 0.05), (0.05, 0.3), (0.3, 2.0), (2.0, secs)]
        vals = [db(seg(r, a, b)) - db(seg(rec, a, b)) for a, b in win]
        out.append((layer, vals, third_oct_distance(rec[:, 0], y[:, 0], 0, 0.25),
                    third_oct_distance(rec[:, 0], y[:, 0], 0.25, secs - 0.2)))
    return km, out


def stage_report(args, notes):
    model_dir = os.path.join(args.out, "model")
    layers = [int(x) for x in args.layers.split(",")]
    for note in notes:
        km, rows = residual_rows(model_dir, args.samples, note, layers)
        info = km.meta.get("strings_info", {})
        print(f"== {note}: {len(km.strings['freq'])} modes, {info.get('partials', '?')} partials, median track error "
              f"{info.get('err_db_median', float('nan')):.1f} dB, analysis {info.get('wall_s', float('nan')):.0f} s")
        for layer, v, a3, s3 in rows:
            print(f"   v{layer}: residual re signal: 0-50ms {v[0]:6.1f} dB | 50-300ms {v[1]:6.1f} dB | "
                  f"0.3-2s {v[2]:6.1f} dB | 2s-end {v[3]:6.1f} dB ; 1/3-oct dist (partials only) attack {a3:4.1f} / "
                  f"sustain {s3:4.1f} dB", flush=True)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--stage", default="strings", choices=["strings", "body", "strike", "joint", "report"])
    ap.add_argument("--keys", default="all", help="comma-separated anchors (A0,C2,...), 'b3' (A0..D#5) or 'all'")
    ap.add_argument("--samples", default=rio.DEFAULT_SAMPLES)
    ap.add_argument("--out", default=os.path.join(ROOT, "build-analysis"))
    ap.add_argument("--jobs", type=int, default=4)
    ap.add_argument("--force", action="store_true")
    ap.add_argument("--budget", type=int, default=strings.DEFAULTS["budget"])
    ap.add_argument("--layers", default="8,16", help="report: layers")
    ap.add_argument("--opt", action="append", default=[], help="override an analysis option, name=value (experiments)")
    ap.add_argument("--poles-from", default=None, help="body: use this cached class G pole set (npz) as it is")
    args = ap.parse_args()
    if os.path.realpath(args.out).startswith(os.path.realpath(os.path.dirname(args.samples))):
        sys.exit("refusing to write next to the recordings")

    notes = B3_KEYS if args.keys == "b3" else rio.anchor_notes() if args.keys == "all" else args.keys.split(",")
    for n in notes:
        if n not in rio.anchor_notes():
            sys.exit(f"{n} is not a sampled anchor")
    notes = sorted(notes, key=rio.note_key)
    if args.stage == "strings":
        opts = dict(strings.DEFAULTS, budget=args.budget)
        for o in args.opt:
            k, v = o.split("=", 1)
            if k not in opts:
                sys.exit(f"unknown option {k}")
            opts[k] = type(opts[k])(json.loads(v)) if not isinstance(opts[k], (tuple, list)) else json.loads(v)
        opts["esprit_layers"] = list(opts["esprit_layers"])
        if not opts["room_lines"]:
            opts["room_lines"] = room_lines(args)
        opts["room_lines"] = [float(x) for x in opts["room_lines"]]
        print("room lines (Hz): " + " ".join(f"{x:.2f}" for x in opts["room_lines"]), flush=True)
        # slowest keys first for load balance: the peak-picked keys below F#5 (many partials at the treble's high
        # fixed order), then the inharmonicity-law keys from the bass up, then the top two octaves
        def cost(n):
            k = rio.note_key(n)
            if k >= opts["treble_key"]:
                return 3.0 if k < 78 else 1.0
            return 1.5 if k < 50 else 1.0
        notes = sorted(notes, key=lambda n: (-cost(n), rio.note_key(n)))
        stage_strings(args, notes, opts)
    elif args.stage == "report":
        stage_report(args, notes)
    elif args.stage == "body":
        opts = dict(body.DEFAULTS)
        for o in args.opt:
            k, v = o.split("=", 1)
            if k not in opts:
                sys.exit(f"unknown option {k}")
            opts[k] = json.loads(v) if isinstance(opts[k], (tuple, list)) else \
                (v if isinstance(opts[k], str) else type(opts[k])(json.loads(v)))
        opts = {k: list(v) if isinstance(v, tuple) else v for k, v in opts.items()}
        stage_body(args, notes, opts)
    elif args.stage == "strike":
        opts = dict(strike.DEFAULTS)
        for o in args.opt:
            k, v = o.split("=", 1)
            if k not in opts:
                sys.exit(f"unknown option {k}")
            opts[k] = json.loads(v) if isinstance(opts[k], (tuple, list)) else type(opts[k])(json.loads(v))
        opts = {k: list(v) if isinstance(v, tuple) else v for k, v in opts.items()}
        stage_strike(args, notes, opts)
    elif args.stage == "joint":
        opts = dict(body.DEFAULTS)
        for o in args.opt:
            k, v = o.split("=", 1)
            if k not in opts:
                sys.exit(f"unknown option {k}")
            opts[k] = json.loads(v) if isinstance(opts[k], (tuple, list)) else \
                (v if isinstance(opts[k], str) else type(opts[k])(json.loads(v)))
        stage_joint(args, notes, opts)


if __name__ == "__main__":
    main()
