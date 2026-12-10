#!/usr/bin/env python3
"""
Piano I's release (plan 2.6, B11) against the Salamander recordings, scored with the gate's own third-octave
metric (trimmed, band_levels, third_octave and level_gain imported from compare_to_recordings.py, unchanged):

  R1  release noise: `PetrichorRender --body-release <key>` (PianoBody alone, in recording units: rendered at
      RENDER_GAIN and scaled back, so a synthesis that peaks over full scale is not clipped by the WAV, from the release
      on) against rel<key - 20>, trimmed as the gate trims a recording; the synthesis is aligned at the release and cut
      to the recording's length, and scored at its own level (gain 0) over KEYS_R1 (12 keys across the keyboard).
  R2  the pedal's sound: `--body-pedal <table>` against pedalD1/2 and pedalU1/2, the same way.
  R3  information only (plan 2.6: item B18): the damped release, a note held HOLD_S at V = VELOCITY_R3 and released
      (`--events`, release noise and pedal off), from its release on, against harmL<note>. The SFZ plays harm* at the
      note's release ("Release string resonances", trigger=release): the string as the dampers land on it plus the
      undamped strings ringing in sympathy, which the engine does not model yet (B18). The harm recording is taken
      from its peak (it starts with an editing fade-in) and the comparison is level-aligned (how long and how hard the
      recorded note was held is unknown: the check is the decay's shape per band). It does not count in the exit
      status.

Each item's distance is the mean of the gate's windows that hold scored cells (attack 0-0.25 s, early 0.25-1 s,
late 1 s on). A check passes when the mean over its items is within LIMIT_DB.

    python3 Tools/hybrid/compare_release.py [--render build-engine/PetrichorRender] [--samples DIR] [--json OUT]
                                            [--only R1 R2 R3]
Exit status 0 when R1 and R2 (those run) pass.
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
from resynth import io as rio              # noqa: E402

FS = 48000
LIMIT_DB = 3.0
KEYS_R1 = [int(round(k)) for k in np.linspace(21, 108, 12)]
PEDAL_TABLES = ["pedalD1", "pedalD2", "pedalU1", "pedalU2"]      # the blob's PEDL order (resynth/pedal.py)
HARM_R3 = [("A0", 21), ("A1", 33), ("A2", 45), ("A3", 57), ("A4", 69), ("A5", 81)]
VELOCITY_R3 = 100
HOLD_S = 2.0
RENDER_GAIN = 0.25                    # --body-release / --body-pedal render level (scaled back by 1 / RENDER_GAIN)
INFO_ONLY = ("R3",)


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
        out = os.path.join(tmp, f"rel{key}.wav")
        render([renderer, "--body-release", str(key), str(len(rec) / FS + 0.05), out, str(RENDER_GAIN)])
        syn = sf.read(out, dtype="float64", always_2d=True)[0] / RENDER_GAIN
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


def check_r3(renderer, samples, tmp):
    rows = []
    for note, key in HARM_R3:
        rec = C.trimmed(load(samples, f"harmL{note}"))
        bl = C.band_levels(0.5 * (rec[:, 0] + rec[:, 1]))[1]
        peak = int(np.argmax(10 * np.log10(np.sum(10 ** (bl / 10), axis=0) + 1e-30)[: int(0.5 * FS / 1024)]))
        rec = rec[peak * 1024:]
        ev = os.path.join(tmp, f"harm{key}.txt")
        with open(ev, "w") as f:
            f.write(f"0.01 {key} {VELOCITY_R3} {HOLD_S}\n")
        out = os.path.join(tmp, f"harm{key}.wav")
        seconds = 0.01 + HOLD_S + len(rec) / FS + 0.05
        render([renderer, "--events", ev, str(seconds), out], env=dict(PETRICHOR_RELEASE="off", PETRICHOR_PEDAL="off"))
        syn, _ = sf.read(out, dtype="float64", always_2d=True)
        syn = syn[int(round((0.01 + HOLD_S) * FS)):]
        rows.append(dict(item=f"harmL{note} (key {key}, from its peak at {peak * 1024 / FS:.2f} s)",
                         **score(rec, syn, aligned=True)))
    return rows


def report(name, rows, what):
    d = [r["distance"] for r in rows]
    mean = float(np.nanmean(d))
    ok = mean <= LIMIT_DB
    print(f"{name}: {what}")
    for r in rows:
        w = " ".join(f"{k} {r['gain0' if name != 'R3' else 'aligned'][k]:5.2f}" for k in ("attack", "early", "late")
                     if k in r["gain0" if name != "R3" else "aligned"])
        print(f"  {r['item']:<44} {w:<36} -> {r['distance']:5.2f} dB  (level-aligned {distance(r['aligned']):5.2f}, "
              f"level offset {r['level_gain']:+6.2f} dB)")
    verdict = ("information only (B18)" if name in INFO_ONLY else "PASS" if ok else "FAIL") + f": mean <= {LIMIT_DB} dB"
    print(f"  MEAN {mean:.2f} dB, worst {np.nanmax(d):.2f} dB   [{verdict}]")
    return dict(rows=rows, mean=mean, worst=float(np.nanmax(d)), passed=ok, information_only=name in INFO_ONLY)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--render", default=os.path.join(HERE, "..", "..", "build-engine", "PetrichorRender"))
    ap.add_argument("--samples", default=rio.DEFAULT_SAMPLES)
    ap.add_argument("--json", default=None)
    ap.add_argument("--only", nargs="*", default=["R1", "R2", "R3"])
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
            results["R3"] = report("R3", check_r3(a.render, a.samples, tmp),
                                   f"damped release (V {VELOCITY_R3}, held {HOLD_S} s) vs harmL, from the peak, "
                                   "level-aligned (information: the release string resonance is B18)")
    if a.json:
        with open(a.json, "w") as f:
            json.dump(results, f, indent=1)
    return 0 if all(r["passed"] for name, r in results.items() if name not in INFO_ONLY) else 1


if __name__ == "__main__":
    sys.exit(main())
