#!/usr/bin/env python3
"""
Piano I's release (plan 2.6, B11) against the Salamander recordings, scored with the gate's own third-octave
metric (trimmed, band_levels, third_octave and level_gain imported from compare_to_recordings.py, unchanged):

  R1  release noise: `PetrichorRender --body-release <key>` (PianoBody alone, in recording units: rendered at
      RENDER_GAIN and scaled back, so a synthesis that peaks over full scale is not clipped by the WAV, from the release
      on) against rel<key - 20>, trimmed as the gate trims a recording; the synthesis is aligned at the release and cut
      to the recording's length, and scored at its own level (gain 0) over KEYS_R1 (12 keys across the keyboard). Since
      B18 a table's starts include its recording's lead-in (the SFZ plays rel<n> from sample 0; release.py
      rel_lead_steps), so the synthesis is cut from there: the instant its fit is aligned to the trim point.
  R2  the pedal's sound: `--body-pedal <table>` against pedalD1/2 and pedalU1/2, the same way.
  R3  the release as the SFZ plays it (item B18): a note held HOLD_R3 at V in VELOCITIES_R3 and released, the engine
      (`--events`: the damped strings and the body ringing on, the release noise and the release string resonance
      harm*, all at their rules; recording units: the render divided by Piano I's global gain, `--model-gain`) from the
      release on, against sfz_release.py's reference (the note's velocity layer with its amplitude-EG release fade,
      plus rel<n> and the harm* zone by the SFZ's rule, from the recordings), both high-passed as the gate trims and
      cut to SECONDS_R3 from the release. Every harm zone's centre key (A0 .. D#6), V 40 (harmS) and V 100 (harmL),
      held 0.5 and 2 s. Scored at gain 0 (both are in recording units); pass: mean <= LIMIT_DB, worst <= WORST_R3_DB.

Each item's distance is the mean of the gate's windows that hold scored cells (attack 0-0.25 s, early 0.25-1 s,
late 1 s on). A check passes when the mean over its items is within LIMIT_DB (R3: and its worst within WORST_R3_DB).

    python3 Tools/hybrid/compare_release.py [--render build-engine/PetrichorRender] [--samples DIR] [--json OUT]
                                            [--only R1 R2 R3] [--keys 21 33 ...] [--jobs N]
Exit status 0 when every check run passes.
"""

import argparse
import json
import math
import os
import subprocess
import sys
import tempfile

import numpy as np
import soundfile as sf

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import compare_to_recordings as C          # noqa: E402  (the gate's metric, used as is)
import sfz_release as SR                   # noqa: E402  (the SFZ's release protocol, from the recordings)
from resynth import io as rio              # noqa: E402
from resynth import release as rrel        # noqa: E402  (the rel<n> lead-in the RELS starts include)

FS = 48000
LIMIT_DB = 3.0
KEYS_R1 = [int(round(k)) for k in np.linspace(21, 108, 12)]
PEDAL_TABLES = ["pedalD1", "pedalD2", "pedalU1", "pedalU2"]      # the blob's PEDL order (resynth/pedal.py)
KEYS_R3 = list(range(SR.FIRST_HARM_KEY, SR.LAST_HARM_KEY + 1, 3))      # every harm zone's centre, A0 .. D#6
VELOCITIES_R3 = (40, 100)             # harmS (below 45), harmL
HOLDS_R3 = (0.5, 2.0)
SECONDS_R3 = 1.5
WORST_R3_DB = 4.5
PRE_R3 = 0.010                        # --events' note-on time (s)
STEP = 256                            # RELS's start grid (samples)
RENDER_GAIN = 0.25                    # --body-release / --body-pedal render level (scaled back by 1 / RENDER_GAIN)
INFO_ONLY = ()


def floors_of(x):
    return [np.percentile(C.band_levels(x[:, ch])[1], 5, axis=1) for ch in range(2)]


def distance(scores):
    v = [scores[k] for k in ("attack", "early", "late") if k in scores and not math.isnan(scores[k])]
    return float(np.mean(v)) if v else float("nan")


def score(rec, syn, aligned):
    """Gate metric of a synthesis against a trimmed recording, both starting at the same instant."""
    syn = syn[:len(rec)]
    if len(syn) < len(rec):
        syn = np.concatenate([syn, np.zeros((len(rec) - len(syn), 2))])
    fl = floors_of(rec)
    g = C.level_gain(rec, syn)
    third0 = C.third_octave(rec, syn, 0.0, fl)
    thirdA = C.third_octave(rec, syn, g, fl)
    out = dict(gain0=third0, aligned=thirdA, level_gain=g)
    out["distance"] = distance(thirdA if aligned else third0)
    return out


def load(samples, name):
    x, fs = sf.read(os.path.join(samples, name + ".flac"), dtype="float64", always_2d=True)
    assert fs == FS
    return x


def render(cmd, env=None):
    e = dict(os.environ)
    e.update(env or {})
    subprocess.run(cmd, check=True, env=e, stdout=subprocess.DEVNULL)


def check_r1(renderer, samples, tmp):
    rows = []
    for key in KEYS_R1:
        rec = C.trimmed(load(samples, f"rel{key - 20}"))
        lead = rrel.rel_lead_steps(samples, key) * STEP     # the table plays from the file's sample 0 (B18)
        out = os.path.join(tmp, f"rel{key}.wav")
        render([renderer, "--body-release", str(key), str((lead + len(rec)) / FS + 0.05), out, str(RENDER_GAIN)])
        syn = sf.read(out, dtype="float64", always_2d=True)[0][lead:] / RENDER_GAIN
        rows.append(dict(item=f"rel{key - 20} (key {key})", **score(rec, syn, aligned=False)))
    return rows


def check_r2(renderer, samples, tmp):
    rows = []
    for t, name in enumerate(PEDAL_TABLES):
        rec = C.trimmed(load(samples, name))
        out = os.path.join(tmp, f"{name}.wav")
        render([renderer, "--body-pedal", str(t), str(len(rec) / FS + 0.05), out, str(RENDER_GAIN)])
        syn = sf.read(out, dtype="float64", always_2d=True)[0] / RENDER_GAIN
        rows.append(dict(item=name, **score(rec, syn, aligned=False)))
    return rows


def r3_pair(renderer, samples, key, velocity, hold, tmp, model_gain_db, env=None, parts=None):
    """(reference, engine) from the release on, SECONDS_R3 long, recording units, high-passed as the gate trims."""
    margin = 0.25
    ref = SR.render(samples, key, velocity, hold, SECONDS_R3 + 2 * margin, pre_s=margin,
                    **({} if parts is None else dict(parts=parts)))
    ref = rio.highpass(ref)[int(margin * FS):][:int(SECONDS_R3 * FS)]
    ev = os.path.join(tmp, f"ev{key}_{velocity}_{hold}.txt")
    with open(ev, "w") as f:
        f.write(f"{PRE_R3} {key} {velocity} {hold}\n")
    out = os.path.join(tmp, f"r3_{key}_{velocity}_{hold}.wav")
    render([renderer, "--events", ev, str(PRE_R3 + hold + SECONDS_R3 + margin), out], env=env)
    syn = sf.read(out, dtype="float64", always_2d=True)[0] * 10 ** (-model_gain_db / 20)
    off = int(round((PRE_R3 + hold) * FS))
    syn = rio.highpass(syn)[off:][:int(SECONDS_R3 * FS)]
    return ref, syn


def model_gain(renderer):
    return float(subprocess.run([renderer, "--model-gain"], check=True, capture_output=True, text=True).stdout.split()[0])


def _r3_item(args):
    renderer, samples, key, velocity, hold, tmp, g = args
    ref, syn = r3_pair(renderer, samples, key, velocity, hold, tmp, g)
    st = "L" if velocity >= SR.HARM_LOVEL else "S"
    return dict(item=f"key {key:3d} ({SR.note_name(key)}, harm{st}) V {velocity:3d} held {hold} s",
                key=key, velocity=velocity, hold=hold, **score(ref, syn, aligned=False))


def check_r3(renderer, samples, tmp, keys=None, jobs=1):
    g = model_gain(renderer)
    items = [(renderer, samples, k, v, h, tmp, g) for k in (keys or KEYS_R3) for v in VELOCITIES_R3 for h in HOLDS_R3]
    if jobs > 1:
        import multiprocessing as mp
        with mp.get_context("fork").Pool(jobs) as pool:
            return list(pool.imap(_r3_item, items))
    return [_r3_item(i) for i in items]


def report(name, rows, what, worst_limit=None):
    d = [r["distance"] for r in rows]
    mean, worst = float(np.nanmean(d)), float(np.nanmax(d))
    ok = mean <= LIMIT_DB and (worst_limit is None or worst <= worst_limit)
    print(f"{name}: {what}")
    for r in rows:
        w = " ".join(f"{k} {r['gain0'][k]:5.2f}" for k in ("attack", "early", "late") if k in r["gain0"])
        print(f"  {r['item']:<44} {w:<36} -> {r['distance']:5.2f} dB  (level-aligned {distance(r['aligned']):5.2f}, "
              f"level offset {r['level_gain']:+6.2f} dB)")
    rule = f"mean <= {LIMIT_DB} dB" + ("" if worst_limit is None else f", worst <= {worst_limit} dB")
    verdict = ("information only" if name in INFO_ONLY else "PASS" if ok else "FAIL") + ": " + rule
    print(f"  MEAN {mean:.2f} dB, worst {worst:.2f} dB (level-aligned mean "
          f"{float(np.nanmean([distance(r['aligned']) for r in rows])):.2f})   [{verdict}]")
    return dict(rows=rows, mean=mean, worst=worst, passed=ok, information_only=name in INFO_ONLY)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--render", default=os.path.join(HERE, "..", "..", "build-engine", "PetrichorRender"))
    ap.add_argument("--samples", default=rio.DEFAULT_SAMPLES)
    ap.add_argument("--json", default=None)
    ap.add_argument("--only", nargs="*", default=["R1", "R2", "R3"])
    ap.add_argument("--keys", type=int, nargs="*", default=None, help="R3 on these keys only (default: KEYS_R3)")
    ap.add_argument("--jobs", type=int, default=1, help="R3 items rendered in parallel")
    a = ap.parse_args()
    results = {}
    with tempfile.TemporaryDirectory() as tmp:
        if "R1" in a.only:
            results["R1"] = report("R1", check_r1(a.render, a.samples, tmp),
                                   "release noise vs rel<n>, at the fitted level (gain 0)")
        if "R2" in a.only:
            results["R2"] = report("R2", check_r2(a.render, a.samples, tmp),
                                   "pedal sound vs pedalD/U, at the fitted level (gain 0)")
        if "R3" in a.only:
            results["R3"] = report("R3", check_r3(a.render, a.samples, tmp, a.keys, a.jobs),
                                   f"the release ({SECONDS_R3} s from note-off, held {' / '.join(map(str, HOLDS_R3))} s) vs "
                                   "the SFZ's release protocol from the recordings, at gain 0", worst_limit=WORST_R3_DB)
    if a.json:
        with open(a.json, "w") as f:
            json.dump(results, f, indent=1)
    return 0 if all(r["passed"] for name, r in results.items() if name not in INFO_ONLY) else 1


if __name__ == "__main__":
    sys.exit(main())
