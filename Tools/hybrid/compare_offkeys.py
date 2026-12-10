#!/usr/bin/env python3
"""
Off-anchor key check (plan item B12): Piano I plays the 58 keys between the sampled anchors by transposing the
nearest anchor's model. The reference for such a key is what the Salamander SFZ plays for it: the zone's recording
(region.txt: lokey, hikey, pitch_keycenter; tune is 0 in tune_nat.txt) resampled by 2^((key - keycenter) / 12).

    python3 Tools/hybrid/compare_offkeys.py <Salamander dir or its Samples> build-engine/PetrichorRender [--json out.json]
        [--keys A#0 C#2 G3 C#4 A#4 B6] [--layers 4 8 12 16] [--attack]

The metric code is imported from compare_to_recordings.py (never modified): score_pair gives the third-octave
distances (information here) and the partial-envelope error (the gate: mean <= 2.0 dB per key).
--attack adds the first-50 ms third-octave spectrum of each key against the resampled reference (the listen proxy for
the strike modes, class K): the largest band difference among the bands within 40 dB of the loudest.
"""

import argparse
import json
import math
import os
import re
import subprocess
import sys
import tempfile

import numpy as np
import soundfile as sf
from scipy import signal

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import compare_to_recordings as ctr  # noqa: E402
from analyse_salamander import NAMES, note_key  # noqa: E402

FS = ctr.FS
DEFAULT_KEYS = [("A#0", 6.0), ("C#2", 6.0), ("G3", 5.0), ("C#4", 5.0), ("A#4", 4.0), ("B6", 3.0)]
LAYERS = ctr.LAYERS
_NAME_OF = {v: k for k, v in NAMES.items()}


def key_name(key):
    return f"{_NAME_OF[key % 12]}{key // 12 - 1}"


def read_zones(root):
    """The SFZ's note regions: [(lokey, hikey, pitch_keycenter, sample note name)]."""
    text = open(os.path.join(root, "Data", "region.txt")).read()
    zones = []
    for m in re.finditer(r"lokey=(\d+) hikey=(\d+) pitch_keycenter=(\d+) sample=([A-G]#?\d)", text):
        zones.append((int(m.group(1)), int(m.group(2)), int(m.group(3)), m.group(4)))
    assert len(zones) == 30, len(zones)
    return zones


def zone_of(zones, key):
    for lo, hi, centre, name in zones:
        if lo <= key <= hi:
            return centre, name
    raise ValueError(key)


def resampled_reference(samples, name, layer, shift_semitones):
    """The zone's recording played `shift_semitones` away from its pitch centre, as the sampler does (the whole
    recording resampled by 2^(-s/12): faster and higher for s > 0). Returns the trimmed stereo array and floors."""
    full, _ = sf.read(os.path.join(samples, f"{name}v{layer}.flac"), dtype="float64", always_2d=True)
    if shift_semitones != 0:
        ratio = 2.0 ** (shift_semitones / 12.0)
        n_out = int(round(len(full) / ratio))
        full = signal.resample(full, n_out, axis=0)
    full = ctr.trimmed(full)
    floors = []
    for ch in range(2):
        _, F = ctr.band_levels(full[:, ch])
        floors.append(np.percentile(F, 5, axis=1))
    return full, floors


def attack_bands(x, n=int(0.05 * FS)):
    """Third-octave levels (dB) of the first 50 ms of a trimmed stereo note (Hann window, channel power summed)."""
    seg = x[:n]
    sp = sum(np.abs(np.fft.rfft(seg[:, c] * np.hanning(len(seg)), 8192)) ** 2 for c in range(seg.shape[1]))
    f = np.fft.rfftfreq(8192, 1 / FS)
    edges = 31.25 * 2 ** (np.arange(0, 30) / 3)
    edges = edges[edges <= 16500]
    L = np.array([sp[(f >= edges[i]) & (f < edges[i + 1])].sum() for i in range(len(edges) - 1)])
    return 10 * np.log10(L + 1e-14), edges


def attack_diff(rec, syn, gain_db):
    A, edges = attack_bands(rec)
    B, _ = attack_bands(syn)
    B = B + gain_db
    sel = A > A.max() - 40
    d = np.abs(A - B)
    worst = int(np.argmax(np.where(sel, d, -1)))
    return float(d[sel].mean()), float(d[sel].max()), float(edges[worst])


def render(renderer, key, velocity, seconds, tmp, character=0, resonance=0, tag="n"):
    out = os.path.join(tmp, f"{tag}.wav")
    subprocess.run([renderer, "--note", str(key), str(velocity), str(seconds + 0.1), out, str(character), str(resonance)],
                   check=True, stdout=subprocess.DEVNULL)
    syn, _ = sf.read(out, dtype="float64", always_2d=True)
    return ctr.trimmed(syn)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("samples", help="the Salamander directory (or its Samples folder)")
    ap.add_argument("renderer")
    ap.add_argument("--json")
    ap.add_argument("--keys", nargs="*", help="note names (default A#0 C#2 G3 C#4 A#4 B6)")
    ap.add_argument("--layers", nargs="*", type=int, default=LAYERS)
    ap.add_argument("--attack", action="store_true", help="also the first-50 ms third-octave comparison (listen proxy for K)")
    ap.add_argument("--limit", type=float, default=2.0, help="partials gate per key, dB")
    args = ap.parse_args()

    root = args.samples
    if os.path.basename(os.path.normpath(root)) == "Samples":
        root = os.path.dirname(os.path.normpath(root))
    samples = os.path.join(root, "Samples")
    zones = read_zones(root)
    keys = [(n, 4.0) for n in args.keys] if args.keys else DEFAULT_KEYS
    if args.keys:
        dur = dict(DEFAULT_KEYS)
        keys = [(n, dur.get(n, 4.0)) for n in args.keys]

    rows = []
    with tempfile.TemporaryDirectory() as tmp:
        for name, seconds in keys:
            key = note_key(name)
            centre, anchor_name = zone_of(zones, key)
            shift = key - centre
            for layer in args.layers:
                ref, floors = resampled_reference(samples, anchor_name, layer, shift)
                velocity = ctr.layer_velocity(layer)
                syn = render(args.renderer, key, velocity, seconds, tmp)
                n = int(seconds * FS)
                ref, syn = ref[:n], syn[:n]
                row = ctr.score_pair(ref, syn, floors, name, layer)
                row.update(anchor=anchor_name, shift=shift)
                if args.attack:
                    a_mean, a_max, a_f = attack_diff(ref, syn, row["gain_db"])
                    row.update(att50_mean=a_mean, att50_max=a_max, att50_worst_hz=a_f)
                rows.append(row)
                extra = (f" | first 50 ms: mean {row['att50_mean']:.2f} max {row['att50_max']:.2f} dB at {row['att50_worst_hz']:.0f} Hz"
                         if args.attack else "")
                print(f"{ctr.format_row(row)} | zone {anchor_name} {shift:+d}{extra}", flush=True)

    print()
    ok = True
    for name, _ in keys:
        rs = [r for r in rows if r["note"] == name]
        p = float(np.mean([r["partials"] for r in rs]))
        third = float(np.mean([np.mean([r[k] for k in ("attack", "early", "late") if k in r]) for r in rs]))
        spread = max(r["gain_db"] for r in rs) - min(r["gain_db"] for r in rs)
        verdict = "PASS" if p <= args.limit else "FAIL"
        ok &= p <= args.limit
        print(f"{name:>3}: partials {p:5.2f} dB [{verdict}, limit {args.limit}] | third-octave {third:5.2f} dB (information) "
              f"| level spread over layers {spread:4.1f} dB")
    print("OFF-ANCHOR GATE:", "PASS" if ok else "FAIL")
    if args.json:
        with open(args.json, "w") as f:
            json.dump(rows, f, indent=1)
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
