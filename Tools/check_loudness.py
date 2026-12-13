#!/usr/bin/env python3
"""
Piano II matches Piano I in perceived loudness (plan L1): measures both instruments with ISO 532-1 (Zwicker) and
BS.1770 (Tools/loudness.py) and gates the match. Exit status 0 when every gate passes, 1 when one fails, 2 when a
dependency (mosqito 1.2.1, matplotlib: Tools/requirements-loudness.txt) or the renderer is missing.

    python3 Tools/check_loudness.py [--offset T] [--renderer PATH] [--json out.json] [--jobs N]
    python3 Tools/check_loudness.py --reference      re-measure Piano I into Tools/data/piano1_loudness.json

The target is Piano I's smoothed loudness (local-linear over +-6 keys) plus the global offset T (phon; default the
one in Source/DSP/TineLevelTable.h, which Tools/fit_tine_level.py --offset sets). Gates:
  L1  V80, every key: |II - (smoothed I + T)| <= 1.0 phon
  L2  V30 / 50 / 110 / 127, every 3rd key: <= 2.0 phon (a key whose V127 peak sits at the cap is listed, peak-limited)
  L3  morph, character 0.25 / 0.5 / 0.75 (V80 every 6th key, V30 and V127 every 12th): loudness minus the straight
      line between the ends within 1.5 phon
  L4  playback calibration 90 and 110 dB SPL (V80, every 6th key): |gap| <= 2.0 phon
  L5  every II V127 single note's per-channel peak at width 0.7 <= Piano I's loudest (its V127 notes, same width)
  L6  three passages (Tools/loudness.py PASSAGES; width 0, below the knee): Z = ISO 532-1 N5 over the passage
      (phon), B = BS.1770 ungated mean (LUFS); |mean Z gap + mean B gap| <= 1.0 (T is the two models' midpoint)
  L7  the chord C3 E3 G3 C4 E4 G4 at V110 and V127 (width 0.7, the factory master -2 dB, before the knee): II's peak
      <= Piano I's, and II's time above the knee (0.8) in the first 2 s <= max (Piano I's, 30 ms)
Information only: BS.1770 momentary maximum (single notes), the late loudness (mean N over 1-2 s).
Piano I's reference is re-checked at keys 21, 60 and 108 (V80): "stale reference" (FAIL) if one moved > 0.05 phon.
"""

import argparse
import datetime
import json
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import loudness as L  # noqa: E402  (exits 2 without mosqito 1.2.1)
import numpy as np  # noqa: E402
from fit_tine_level import Table, REFERENCE  # noqa: E402

FACTORY_MASTER_DB = -2.0
KNEE = 0.8
MORPH_C = (0.25, 0.5, 0.75)


def measure_reference(r):
    """Piano I (character 0): every key at V30/50/80/110/127."""
    keys = L.KEYS
    pts = [(k, v) for v in L.VELOCITIES for k in keys]
    sts = {p: r.note(p[0], p[1], 0.0) for p in pts}
    pw = {p: L.third_octave_power(L.mono(sts[p])[:L.FS]) for p in pts}
    order = list(pts) + [(k, 80, g) for g in (-10.0, 10.0) for k in keys]
    res = L.zwicker_many([pw[(p[0], p[1])] for p in order], [p[2] if len(p) > 2 else 0.0 for p in order])
    n5 = {p: L.n5_phon(N) for p, N in zip(order, res)}
    late2 = L.zwicker_many([L.third_octave_power(L.mono(sts[(k, 80)])[:2 * L.FS]) for k in keys])
    out = {"metric": "ISO 532-1 (mosqito 1.2.1, free field) N5 over the first 1.0 s, mono sum at width 0, 0 dBFS RMS = "
                     "100 dB SPL; late = phon of mean N over 1-2 s; mmax = BS.1770 momentary max (<= 1.4 s, LUFS)",
           "date": datetime.date.today().isoformat(), "renderer": r.hash, "keys": keys,
           "n5": {}, "smoothed": {}, "mmax": {}, "late80": [], "n5_80_90": [], "n5_80_110": [],
           "smoothed_80_90": [], "smoothed_80_110": [], "peak127_w07": []}
    for v in L.VELOCITIES:
        vals = [n5[(k, v)] for k in keys]
        out["n5"][str(v)] = vals
        out["smoothed"][str(v)] = L.smooth_keys(keys, vals).tolist()
        out["mmax"][str(v)] = [L.bs1770_momentary_max(sts[(k, v)]) for k in keys]
    out["late80"] = [float(L.sone_to_phon(N[(L.frame_times(N) >= 1.0)].mean())) for N in late2]
    for g, tag in ((-10.0, "90"), (10.0, "110")):
        vals = [n5[(k, 80, g)] for k in keys]
        out["n5_80_" + tag] = vals
        out["smoothed_80_" + tag] = L.smooth_keys(keys, vals).tolist()
    out["peak127_w07"] = [float(np.abs(r.note(k, 127, 0.0, width=0.7)).max()) for k in keys]
    out["peak127_w07_max"] = max(out["peak127_w07"])
    return out


def passage_levels(r, c):
    Z, B = {}, {}
    sts = {name: r.events(name.split()[0], L.event_lines(ev), L.PASSAGE_SECONDS, c, 0.0, L.PASSAGE_MASTER_DB)
           for name, ev in L.PASSAGES.items()}
    res = L.zwicker_many([L.third_octave_power(L.mono(st)) for st in sts.values()])
    for (name, st), N in zip(sts.items(), res):
        Z[name] = L.n5_phon(N)
        B[name] = L.bs1770_mean(st)
    return Z, B


def chord(r, c, vel):
    st = r.events(f"chord{vel}", L.chord_lines(vel), 2.0, c, 0.7, L.PASSAGE_MASTER_DB) * 10 ** (FACTORY_MASTER_DB / 20)
    return float(np.abs(st).max()), L.time_above(st, KNEE)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--reference", action="store_true", help="re-measure Piano I into " + os.path.relpath(REFERENCE))
    ap.add_argument("--offset", type=float, default=None, help="global offset T (phon); default: TineLevelTable.h's")
    ap.add_argument("--renderer", default=None)
    ap.add_argument("--json", default=None, help="write every measured value here")
    ap.add_argument("--jobs", type=int, default=1, help="accepted for symmetry; the batched analysis runs in one process")
    args = ap.parse_args()

    r = L.Renderer(args.renderer)
    if args.reference:
        out = measure_reference(r)
        os.makedirs(os.path.dirname(REFERENCE), exist_ok=True)
        with open(REFERENCE, "w") as f:
            json.dump(out, f, indent=1)
        print(f"wrote {os.path.relpath(REFERENCE)} (renderer {r.hash}); Piano I's loudest V127 single note "
              f"{out['peak127_w07_max']:.3f} per channel at width 0.7")
        return 0

    if not os.path.exists(REFERENCE):
        print(f"check_loudness: FAIL: no Piano I reference ({REFERENCE}); run --reference")
        return 1
    ref = json.load(open(REFERENCE))
    keys = ref["keys"]
    ix = {k: i for i, k in enumerate(keys)}
    table = Table.read()
    T = table.offset if args.offset is None else args.offset
    print(f"renderer {r.path} ({r.hash}); Piano I reference of {ref['date']} ({ref['renderer']}); offset T = {T:+.2f} phon")
    fails = []
    report = {"offset": T}

    # stale reference
    spot = [(21, 80), (60, 80), (108, 80)]
    spot_pw = [L.third_octave_power(L.mono(r.note(k, v, 0.0))[:L.FS]) for k, v in spot]

    # Piano II single notes and the morph
    every3 = list(range(21, 109, 3))
    every6 = list(range(21, 109, 6))
    every12 = list(range(21, 109, 12))
    pts = [(k, 80, 1.0) for k in keys] + [(k, v, 1.0) for v in (30, 50, 110, 127) for k in every3]
    pts += [(k, 80, c) for c in MORPH_C for k in every6] + [(k, v, c) for v in (30, 127) for c in MORPH_C for k in every12]
    sts = {p: r.note(*p) for p in pts}
    pw = {p: L.third_octave_power(L.mono(sts[p])[:L.FS]) for p in pts}
    batch = [(p, 0.0) for p in pts] + [((k, 80, 1.0), g) for g in (-10.0, 10.0) for k in every6]
    res = L.zwicker_many(spot_pw + [pw[p] for p, _ in batch], [0.0] * len(spot) + [g for _, g in batch])
    spot_n5 = [L.n5_phon(N) for N in res[:len(spot)]]
    n5 = {(p, g): L.n5_phon(N) for (p, g), N in zip(batch, res[len(spot):])}

    stale = [(k, v, a, ref["n5"][str(v)][ix[k]]) for (k, v), a in zip(spot, spot_n5) if abs(a - ref["n5"][str(v)][ix[k]]) > 0.05]
    if stale:
        for k, v, a, b in stale:
            print(f"stale reference: Piano I key {k} V{v} measures {a:.2f} phon, the reference {b:.2f}")
        fails.append("stale reference")

    def target(k, v):
        return ref["smoothed"][str(v)][ix[k]] + T

    # L1
    print("\nL1  V80, every key: Piano I, smoothed I + T, II, gap (II - target), dB to close; information: late (1-2 s) "
          "I / II, BS.1770 momentary max II - I (LU)")
    late = L.zwicker_many([L.third_octave_power(L.mono(sts[(k, 80, 1.0)])[:2 * L.FS]) for k in keys])
    worst1 = (0, 0.0)
    rows1 = []
    for k, N in zip(keys, late):
        ii = n5[((k, 80, 1.0), 0.0)]
        gap = ii - target(k, 80)
        lt = float(L.sone_to_phon(N[L.frame_times(N) >= 1.0].mean()))
        mm = L.bs1770_momentary_max(sts[(k, 80, 1.0)]) - ref["mmax"]["80"][ix[k]]
        rows1.append(dict(key=k, I=ref["n5"]["80"][ix[k]], target=target(k, 80), II=ii, gap=gap, late_I=ref["late80"][ix[k]],
                          late_II=lt, bs1770=mm))
        if abs(gap) > abs(worst1[1]):
            worst1 = (k, gap)
        print(f"  {k:3d} {L.name(k):4s} {ref['n5']['80'][ix[k]]:6.1f} {target(k, 80):6.1f} {ii:6.1f} {gap:+5.2f} {-gap:+5.1f}"
              f"   late {ref['late80'][ix[k]]:5.1f} / {lt:5.1f}   BS.1770 {mm:+5.1f}")
    ok1 = abs(worst1[1]) <= 1.0
    print(f"L1 {'PASS' if ok1 else 'FAIL'}: worst |gap| {abs(worst1[1]):.2f} phon at {worst1[0]} ({L.name(worst1[0])}), limit 1.0")
    bs = [x["bs1770"] for x in rows1]
    print(f"    information: BS.1770 momentary max II - I at V80: median {np.median(bs):+.1f} LU (range {min(bs):+.1f} .. "
          f"{max(bs):+.1f}); late gap II - I median {np.median([x['late_II'] - x['late_I'] for x in rows1]):+.1f} phon")
    report["L1"] = rows1
    if not ok1:
        fails.append("L1")

    # L5 first (L2 lists keys at the cap)
    cap = ref["peak127_w07_max"]
    peaks = {k: float(np.abs(r.note(k, 127, 1.0, width=0.7)).max()) for k in keys}
    kp = max(peaks, key=peaks.get)

    # L2
    print("\nL2  V30 / 50 / 110 / 127, every 3rd key: gap II - (smoothed I + T) (phon)")
    print("  key      " + "".join(f"  V{v:<5d}" for v in (30, 50, 110, 127)))
    worst2 = (0, 0, 0.0)
    limited = []
    rows2 = []
    for k in every3:
        row = f"  {k:3d} {L.name(k):4s}"
        for v in (30, 50, 110, 127):
            gap = n5[((k, v, 1.0), 0.0)] - target(k, v)
            rows2.append(dict(key=k, vel=v, II=n5[((k, v, 1.0), 0.0)], target=target(k, v), gap=gap))
            row += f"  {gap:+6.2f}"
            at_cap = v == 127 and peaks[k] >= 0.99 * cap
            if abs(gap) > 2.0 and at_cap and gap < 0:
                limited.append((k, gap))
            elif abs(gap) > abs(worst2[2]):
                worst2 = (k, v, gap)
        print(row)
    ok2 = abs(worst2[2]) <= 2.0
    print(f"L2 {'PASS' if ok2 else 'FAIL'}: worst |gap| {abs(worst2[2]):.2f} phon at {worst2[0]} ({L.name(worst2[0])}) "
          f"V{worst2[1]}, limit 2.0" + ("".join(f"; peak-limited {k} ({L.name(k)}) {g:+.2f}" for k, g in limited)))
    report["L2"] = rows2
    if not ok2:
        fails.append("L2")

    # L3 morph
    print("\nL3  morph: loudness minus the line between I (c 0) and II (c 1), phon, at c = 0.25 / 0.5 / 0.75")
    worst3 = (0, 0, 0, 0.0)
    rows3 = []
    for v, ks in ((80, every6), (30, every12), (127, every12)):
        for k in ks:
            e0, e1 = ref["n5"][str(v)][ix[k]], n5[((k, v, 1.0), 0.0)]
            dev = [n5[((k, v, c), 0.0)] - (e0 + c * (e1 - e0)) for c in MORPH_C]
            rows3.append(dict(key=k, vel=v, I=e0, II=e1, dev=dev))
            for c, d in zip(MORPH_C, dev):
                if abs(d) > abs(worst3[3]):
                    worst3 = (k, v, c, d)
            print(f"  V{v:<3d} {k:3d} {L.name(k):4s} I {e0:5.1f} II {e1:5.1f}  " + " ".join(f"{d:+5.2f}" for d in dev))
    mid = [x["dev"][1] for x in rows3]
    med = float(np.median(mid))
    ok3 = abs(worst3[3]) <= 1.5
    print(f"L3 {'PASS' if ok3 else 'FAIL'}: worst |deviation| {abs(worst3[3]):.2f} phon at {worst3[0]} ({L.name(worst3[0])}) "
          f"V{worst3[1]} c {worst3[2]}, limit 1.5; median at c 0.5 {med:+.2f} phon (a morph lift mu = "
          f"{10 ** (-med / 20) - 1:+.3f} would centre it)")
    report["L3"] = rows3
    if not ok3:
        fails.append("L3")

    # L4 calibration
    print("\nL4  playback calibration, V80 every 6th key: gap at 90 / 110 dB SPL (phon)")
    worst4 = (0, 0, 0.0)
    for k in every6:
        g90 = n5[((k, 80, 1.0), -10.0)] - (ref["smoothed_80_90"][ix[k]] + T)
        g110 = n5[((k, 80, 1.0), 10.0)] - (ref["smoothed_80_110"][ix[k]] + T)
        print(f"  {k:3d} {L.name(k):4s}  {g90:+5.2f}  {g110:+5.2f}")
        for lev, g in ((90, g90), (110, g110)):
            if abs(g) > abs(worst4[2]):
                worst4 = (k, lev, g)
    ok4 = abs(worst4[2]) <= 2.0
    print(f"L4 {'PASS' if ok4 else 'FAIL'}: worst |gap| {abs(worst4[2]):.2f} phon at {worst4[0]} ({L.name(worst4[0])}) "
          f"{worst4[1]} dB SPL, limit 2.0")
    if not ok4:
        fails.append("L4")

    # L5 peaks
    ok5 = peaks[kp] <= cap
    print(f"\nL5 {'PASS' if ok5 else 'FAIL'}: II's loudest V127 single note {peaks[kp]:.3f} per channel at width 0.7 "
          f"({kp} {L.name(kp)}); Piano I's {cap:.3f}")
    report["L5"] = {"peaks": peaks, "cap": cap}
    if not ok5:
        fails.append("L5")

    # L7 chord headroom
    print(f"\nL7  chord {' '.join(L.name(k) for k in L.CHORD)} at the factory master ({FACTORY_MASTER_DB:+.0f} dB), width 0.7, "
          f"before the knee: peak and time above {KNEE}")
    ok7 = True
    margins = []
    rows7 = {}
    for vel in (110, 127):
        pI, tI = chord(r, 0.0, vel)
        pII, tII = chord(r, 1.0, vel)
        good = pII <= pI and tII <= max(tI, 0.030)
        margins.append(pI / max(pII, 1e-9))
        ok7 &= good
        rows7[vel] = dict(peak_I=pI, peak_II=pII, above_I=tI, above_II=tII)
        print(f"  V{vel}: peak I {pI:.3f} II {pII:.3f}; above {KNEE}: I {tI * 1000:.0f} ms, II {tII * 1000:.0f} ms"
              f"  {'ok' if good else 'FAIL'}")
    print(f"L7 {'PASS' if ok7 else 'FAIL'}")
    report["L7"] = rows7
    if not ok7:
        fails.append("L7")

    # L6 passages
    zI, bI = passage_levels(r, 0.0)
    zII, bII = passage_levels(r, 1.0)
    print("\nL6  passages (width 0, master 0 below the knee): Z = ISO 532-1 N5 (phon), B = BS.1770 ungated mean (LUFS)")
    gz, gb = [], []
    for name in L.PASSAGES:
        gz.append(zII[name] - zI[name])
        gb.append(bII[name] - bI[name])
        print(f"  {name:10s}  Z I {zI[name]:6.2f} II {zII[name]:6.2f} gap {gz[-1]:+5.2f}   "
              f"B I {bI[name]:7.2f} II {bII[name]:7.2f} gap {gb[-1]:+5.2f}")
    mz, mb = float(np.mean(gz)), float(np.mean(gb))
    # Amendment A2: if the chord gate L7 binds (II's chord peak within 4 % of Piano I's), T was lowered below the midpoint
    # until L7 held: "headroom-limited", with the residual printed. Otherwise T must be the models' midpoint.
    headroom = (mz + mb) < -1.0 and min(margins) <= 1.04 and ok7
    ok6 = abs(mz + mb) <= 1.0 or headroom
    state = "PASS" if abs(mz + mb) <= 1.0 else ("PASS (headroom-limited)" if headroom else "FAIL")
    print(f"L6 {state}: mean gaps Z {mz:+.2f} phon, B {mb:+.2f} LU; |sum| {abs(mz + mb):.2f}, limit 1.0 "
          f"(the models' disagreement +-{abs(mz - mb) / 2:.2f}; the midpoint offset would be T = {T - (mz + mb) / 2:+.2f})")
    if headroom:
        print(f"    headroom-limited: L7 (the chord's peak and time above the knee, II <= I) holds only up to T = {T:+.2f}; "
              f"the midpoint of the two models would be {T - (mz + mb) / 2:+.2f}; the residual |Z gap + B gap| = {abs(mz + mb):.2f}")
    report["L6"] = {"Z_I": zI, "Z_II": zII, "B_I": bI, "B_II": bII, "mean_Z_gap": mz, "mean_B_gap": mb}
    if not ok6:
        fails.append("L6")

    if args.json:
        with open(args.json, "w") as f:
            json.dump(report, f, indent=1)
    print("\ncheck_loudness: " + ("PASS" if not fails else "FAIL: " + ", ".join(fails)))
    return 0 if not fails else 1


if __name__ == "__main__":
    sys.exit(main())
