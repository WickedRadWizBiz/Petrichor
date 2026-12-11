#!/usr/bin/env python3
"""
Every velocity of Piano I against its recordings (plan item B19, check V1): each anchor key x MIDI velocity 1..127,
the engine's bare note and/or the Python reference renderer on the same model, measured as the recordings are
(build_model.layer_level_db: the first 0.5 s from the note's onset, mid signal, two one-pole 100 Hz high-passes).

    python3 Tools/hybrid/check_velocity.py --model-dir DIR [--renderer build-engine/PetrichorRender]
        [--engine] [--python] [--keys all|33,105] [--jobs 2] [--json out.json]

Per key and renderer it FAILS when
  1. a layer centre's level is more than 1.0 dB from that layer's recorded level;
  2. a velocity between centres is more than 1.5 dB from the recorded levels interpolated linearly in velocity (below
     layer 1: layer 1's level moved by the Salamander SFZ's velocity gain, amp_veltrack 73 %, re its centre; above
     the last centre: the last layer's level);
  3. the level falls where the recordings do not, or by more than they do (B20 round 3, the strict velocity test's
     rule): a step v - 1 -> v may lower the level only inside a segment between two layer centres whose recorded
     levels fall, and neither that step nor the segment's falls together by more than the recorded fall + 0.1 dB
     (below layer 1 and above the last centre: 0.1 dB);
  4. the render's peak (both channels, recording units) exceeds the recorded peak of the key's loudest layer by more
     than PEAK_MARGIN_DB (B20: 1.0 dB).
Keys that are not anchors (e.g. 32 or 104) are checked against their nearest anchor's recordings, rules 3 and 4
only (a transposed anchor has no recording of its own).

The engine renders with PetrichorRender --note <key> <vel> 0.6 <wav> 0 0 0.7 1 -12 (weather and resonance off, the
recorded width, the master 12 dB down) divided by Piano I's gain and the master's (as null_test.py), its level from
its first sound; the Python reference is resynth.model.Model.render, its level from its first instant (B20: between
two layer centres the crossfade's start between the two layers' onsets, KeyModel.start_at).
Exit status 0 when every key passes.
"""

import argparse
import json
import math
import os
import subprocess
import sys
import tempfile
from concurrent.futures import ProcessPoolExecutor

for _v in ("OMP_NUM_THREADS", "OPENBLAS_NUM_THREADS", "MKL_NUM_THREADS", "NUMEXPR_NUM_THREADS"):
    os.environ.setdefault(_v, "1")             # one core per job (--jobs sets the parallelism)

import numpy as np  # noqa: E402

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, HERE)
from resynth import io as rio  # noqa: E402
from resynth import model as mdl  # noqa: E402

FS = 48000
PRE = 0.010            # s skipped before the engine note
PY_PRE = 0.030         # s before the common frame's t = 0 in the Python render (onsets reach -0.019 s, A7)
MASTER_DB = -12.0
PEAK_MARGIN_DB = 1.0   # rule 4: the render's peak may exceed the loudest layer's recorded peak by this much (B20)


def level_db(x):
    """build_model.layer_level_db on a stereo signal starting at the onset."""
    from scipy import signal
    a = math.exp(-2 * math.pi * 100.0 / FS)
    y = 0.5 * (x[: FS // 2, 0] + x[: FS // 2, 1])
    for _ in range(2):
        y = y - signal.lfilter([1 - a], [1, -a], y)
    return float(10 * math.log10(np.mean(y ** 2) + 1e-20))


def read_wav(path):
    import wave
    with wave.open(path, "rb") as w:
        n, ch = w.getnframes(), w.getnchannels()
        raw = np.frombuffer(w.readframes(n), np.uint8).reshape(-1, 3)
    v = (raw[:, 0].astype(np.int32) | (raw[:, 1].astype(np.int32) << 8) | (raw[:, 2].astype(np.int32) << 16))
    v = np.where(v >= 1 << 23, v - (1 << 24), v)
    return (v / 8388607.0).reshape(-1, ch)                       # Tools/WavWriter.h scale


def engine_job(a):
    renderer, key, vel, gain, tmp = a
    path = os.path.join(tmp, f"k{key}v{vel}.wav")
    subprocess.run([renderer, "--note", str(key), str(vel), "0.6", path, "0", "0", "0.7", "1", f"{MASTER_DB:g}"],
                   check=True, stdout=subprocess.DEVNULL)
    e = read_wav(path)[int(round(PRE * FS)):] / gain
    os.remove(path)
    nz = np.nonzero(np.abs(e).max(axis=1) > 0)[0]
    on = int(nz[0]) if len(nz) else 0
    return key, vel, level_db(e[on:]), float(np.abs(e).max())


_MODELS = {}


def python_job(a):
    model_dir, key, vel = a
    if key not in _MODELS:
        _MODELS.clear()
        _MODELS[key] = mdl.Model.load_nearest(model_dir, key)
    m = _MODELS[key]
    km, _ = m.anchor_for(key)
    y = np.asarray(m.render(key, vel, 0.6 + PY_PRE, pre=PY_PRE, body=True, floor=False), float)
    on = int(round((PY_PRE + km.start_at(vel)) * FS))
    return key, vel, level_db(y[on:]), float(np.abs(y).max())


def recorded(samples, note):
    """(layer levels dB (16), the loudest layer's peak) of an anchor's recordings."""
    audio = rio.load_key(samples, note, seconds=1.0)
    lv = [level_db(x) for x in audio.seg]
    loud = int(np.argmax(lv))
    x, _ = rio.load_layer(samples, note, loud + 1)
    return np.array(lv), float(np.abs(x).max())


def sfz_db(v):
    """The Salamander SFZ's velocity gain in dB, amp_veltrack 73 % (as resynth.model.sfz_gain)."""
    x = min(max(float(v), 1e-3), 127.0) / 127.0
    return 20 * math.log10(1.0 + 0.73 * (x * x - 1.0))


def reference_curve(rec):
    """The recorded level at every velocity 1..127 (index v - 1)."""
    c = np.array(mdl.CENTRES, float)
    out = np.interp(np.arange(1, 128), c, rec)
    for v in range(1, int(c[0])):
        out[v - 1] = rec[0] + sfz_db(v) - sfz_db(c[0])
    return out


def check(levels, peaks, rec, peak_rec, anchor):
    """-> (ok, summary dict) for one key's 127 levels and peaks."""
    L = np.asarray(levels)
    ref = reference_curve(rec)
    centres = np.asarray(mdl.CENTRES).astype(int) - 1
    s = {}
    fails = []
    if anchor:
        dc = L[centres] - rec
        s["centre_max_db"] = float(np.max(np.abs(dc)))
        if s["centre_max_db"] > 1.0:
            i = int(np.argmax(np.abs(dc)))
            fails.append(f"layer {i + 1} (V {int(mdl.CENTRES[i])}) {dc[i]:+.2f} dB from its recording")
        d = L - ref
        s["between_max_db"] = float(np.max(np.abs(d)))
        if s["between_max_db"] > 1.5:
            v = int(np.argmax(np.abs(d))) + 1
            fails.append(f"V {v} {d[v - 1]:+.2f} dB from the interpolated recording ({ref[v - 1]:.1f} dB)")
    # rule 3: a fall only where the recordings fall, by at most their fall + 0.1 dB (per step and per segment)
    c = np.asarray(mdl.CENTRES).astype(int)
    fallen = {}
    worst_fall = 0.0
    for v in range(2, 128):
        dl = L[v - 1] - L[v - 2]
        if dl >= 0.0:
            continue
        seg = int(np.searchsorted(c, v, side="left")) - 1          # c[seg] < v <= c[seg + 1]; -1 below, 15 above
        allowed = float(rec[seg] - rec[seg + 1]) if 0 <= seg < len(c) - 1 and rec[seg + 1] < rec[seg] else 0.0
        fallen[seg] = fallen.get(seg, 0.0) - dl
        excess = max(-dl, fallen[seg]) - allowed
        worst_fall = max(worst_fall, -dl)
        if excess > 0.1 and not any(f.startswith(f"V {v} ") for f in fails):
            fails.append(f"V {v} falls {-dl:.2f} dB (segment {fallen[seg]:.2f}) where the recordings fall {allowed:.2f}")
    s["max_drop_db"] = float(worst_fall)
    s["peak_ratio_db"] = float(20 * math.log10(max(peaks) / peak_rec))
    if max(peaks) > peak_rec * 10 ** (PEAK_MARGIN_DB / 20):
        v = int(np.argmax(peaks)) + 1
        fails.append(f"peak {max(peaks):.3f} at V {v} more than {PEAK_MARGIN_DB:g} dB above the loudest layer's "
                     f"recorded peak {peak_rec:.3f}")
    s["worst_step_db"] = float(np.max(np.abs(np.diff(L))))
    return not fails, s, fails


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--model-dir", required=True)
    ap.add_argument("--renderer", default=os.path.join(ROOT, "build-engine", "PetrichorRender"))
    ap.add_argument("--samples", default=rio.DEFAULT_SAMPLES)
    ap.add_argument("--engine", action="store_true")
    ap.add_argument("--python", action="store_true")
    ap.add_argument("--keys", default="all")
    ap.add_argument("--jobs", type=int, default=2)
    ap.add_argument("--json")
    args = ap.parse_args()
    if not args.engine and not args.python:
        args.engine = args.python = True
    anchors = {rio.note_key(n): n for n in rio.anchor_notes()}
    keys = sorted(anchors) if args.keys == "all" else [int(k) for k in args.keys.split(",")]

    def nearest(k):
        return anchors[min(anchors, key=lambda a: (abs(a - k), a))]

    recs = {k: recorded(args.samples, nearest(k)) for k in keys}
    results = {}
    ok = True
    with tempfile.TemporaryDirectory() as tmp, ProcessPoolExecutor(args.jobs) as pool:
        which = []
        if args.engine:
            gdb = float(subprocess.run([args.renderer, "--model-gain"], check=True, capture_output=True, text=True).stdout)
            gain = 10 ** ((gdb + MASTER_DB) / 20)
            which.append(("engine", engine_job, lambda k, v: (args.renderer, k, v, gain, tmp)))
        if args.python:
            which.append(("python", python_job, lambda k, v: (args.model_dir, k, v)))
        for name, job, mk in which:
            print(f"{name}: level (0.5 s from the onset) and peak per key, V 1..127", flush=True)
            for k in keys:
                out = {v: (lv, pk) for _, v, lv, pk in pool.map(job, [mk(k, v) for v in range(1, 128)], chunksize=8)}
                levels = [out[v][0] for v in range(1, 128)]
                peaks = [out[v][1] for v in range(1, 128)]
                rec, peak_rec = recs[k]
                good, s, fails = check(levels, peaks, rec, peak_rec, k in anchors)
                ok &= good
                results.setdefault(name, {})[k] = dict(levels=levels, peaks=peaks, recorded=rec.tolist(),
                                                       recorded_peak=peak_rec, summary=s, fails=fails)
                tag = f"{anchors[k]:>3}" if k in anchors else f"{k:3d}"
                print(f"  {tag} (key {k:3d}): centres {s.get('centre_max_db', float('nan')):5.2f} dB, between "
                      f"{s.get('between_max_db', float('nan')):5.2f} dB, worst drop {s['max_drop_db']:5.2f} dB, worst step "
                      f"{s['worst_step_db']:5.2f} dB, peak {s['peak_ratio_db']:+6.1f} dB re the loudest layer  "
                      + ("ok" if good else "FAIL: " + "; ".join(fails)), flush=True)
    if args.json:
        with open(args.json, "w") as f:
            json.dump(results, f)
    print("PASS" if ok else "FAIL")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
