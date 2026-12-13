#!/usr/bin/env python3
"""
Fits Piano II's level table (Source/DSP/TineLevelTable.h, read by PianoVoice::tineLevelDb()) so that II's ISO 532-1
loudness equals Piano I's smoothed curve plus one global offset T (plan L1, amendments A1 and A5).

    python3 Tools/fit_tine_level.py --init [--write]        today's trims, Delta = 0 (the starting table)
    python3 Tools/fit_tine_level.py [--offset T] [--write]  refit from the current table (build the engine first)
        [--renderer PATH] [--reference Tools/data/piano1_loudness.json] [--jobs N]

The table: L (k, V) = L80 (k) + Delta (k, V) dB. L80 has one value per key (21 to 108); Delta is bilinear over keys
21, 27, ..., 105, 108 and ln V at V 30 / 50 / 80 / 110 / 127, 0 at V80, held at its V30 value below V30. The fit
renders II (character 1, `PetrichorRender --note k v 2.2 out.wav 1 0 0 1 -12`) at every key at V80 and at keys 21, 24,
..., 108 at V30 / 50 / 110 / 127, and solves each point's gain to the target exactly (II alone scales with its drive).
Those gains carry the loudness model's staircase (a near-sine fundamental crossing an ISO 532-1 third-octave band
edge steps in the model, not in the ear), so they are smoothed across keys with the same local-linear smoother as
Piano I's curve before they enter the table (L80: the smoothed gains; Delta: the smoothed V - V80 gain differences,
by least squares over its piecewise-linear basis), then refined on the smoothed residual until it is within 0.1 phon.
It caps II's V127 per-channel peak at width 0.7 at Piano I's loudest single note (lowering Delta (k, 127);
"peak-limited" is printed), prints the table with its raw and smoothed residuals and, with --write, rewrites the
header. Without --offset the header's own offset is kept, so `--offset T --write` and a rebuild is the one step that
moves II's overall level (the user's ear has the last word).

Metric and calibration: Tools/loudness.py. Piano I's reference: Tools/data/piano1_loudness.json (check_loudness.py
--reference). Needs mosqito 1.2.1 (Tools/requirements-loudness.txt) except for --init; exit status 2 without it.
"""

import argparse
import datetime
import json
import os
import re
import sys

ROOT = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
HEADER = os.path.join(ROOT, "Source", "DSP", "TineLevelTable.h")
REFERENCE = os.path.join(ROOT, "Tools", "data", "piano1_loudness.json")
VEL_KEYS = list(range(21, 109, 3))   # the velocity corrections' key anchors: the 30 keys the fit measures
VEL_ANCHORS = [30, 50, 80, 110, 127]
FIT_VELS = [30, 50, 110, 127]


def todays_trim_db(k):
    """II's level before L1: keyLoudnessTrim (+9 dB from kNorm 0.35 up) plus the by-ear tine trim."""
    kn = (min(max(k, 21), 108) - 21) / 87.0
    return (9.0 * max(0.0, kn - 0.35) + 9.0 * max(0.0, 0.45 - kn) / 0.45
            - 10.0 * min(max((kn - 0.45) / 0.55, 0.0), 1.0))


#==============================================================================
# The table: read, evaluate (the C++ law), write

class Table:
    def __init__(self, step, level80, delta, offset, notes=None, vel_keys=None):
        self.vel_keys = list(vel_keys or VEL_KEYS)
        self.step = step
        self.level80 = [float(x) for x in level80]
        self.delta = [[float(x) for x in row] for row in delta]
        self.offset = float(offset)
        self.notes = notes or []

    @property
    def keys80(self):
        return list(range(21, 109, self.step))

    def level(self, k, vel):
        """PianoVoice::tineLevelDb (k, vel / 127) in double precision."""
        import math
        k = min(max(k, 21), 108)
        pos = (k - 21) / self.step
        i = min(int(pos), len(self.level80) - 2)
        l80 = self.level80[i] + (self.level80[i + 1] - self.level80[i]) * (pos - i)
        j = 0
        while j < len(self.vel_keys) - 2 and k > self.vel_keys[j + 1]:
            j += 1
        kt = (k - self.vel_keys[j]) / (self.vel_keys[j + 1] - self.vel_keys[j])
        v = min(max(vel, VEL_ANCHORS[0]), VEL_ANCHORS[-1])
        q = 0
        while q < len(VEL_ANCHORS) - 2 and v > VEL_ANCHORS[q + 1]:
            q += 1
        vt = math.log(v / VEL_ANCHORS[q]) / math.log(VEL_ANCHORS[q + 1] / VEL_ANCHORS[q])
        d0 = self.delta[j][q] + (self.delta[j + 1][q] - self.delta[j][q]) * kt
        d1 = self.delta[j][q + 1] + (self.delta[j + 1][q + 1] - self.delta[j][q + 1]) * kt
        return l80 + d0 + (d1 - d0) * vt

    @staticmethod
    def read(path=HEADER):
        text = re.sub(r"//[^\n]*", "", open(path).read())

        def arr(name):
            m = re.search(name + r"\[[^\]]*\](?:\[[^\]]*\])?\s*=\s*\{(.*?)\};", text, re.S)
            return [float(x.rstrip("f")) for x in re.findall(r"[-+]?\d+\.?\d*(?:e[-+]?\d+)?f?", m.group(1))]
        step = int(re.search(r"kKeyStep80\s*=\s*(\d+)", text).group(1))
        level80 = arr("kLevel80Db")
        flat = arr("kDeltaDb")
        vel_keys = [int(x) for x in re.search(r"kVelKeys\[[^\]]*\]\s*=\s*\{(.*?)\};", text, re.S).group(1).split(",")]
        delta = [flat[i * 5:(i + 1) * 5] for i in range(len(vel_keys))]
        offset = float(re.search(r"kOffsetPhon\s*=\s*([-+]?\d+\.?\d*)f", text).group(1))
        return Table(step, level80, delta, offset, vel_keys=vel_keys)

    def write(self, path=HEADER):
        def fl(x):
            return f"{x:+.3f}f"
        lines = []
        lines.append("// GENERATED by Tools/fit_tine_level.py - do not edit by hand (rerun the tool: README \"Loudness calibration\").")
        lines.append("// Piano II's level, PianoVoice::tineLevelDb (k, V) = L80 (k) + Delta (k, V) dB, applied to II's drive.")
        lines.append("// Fitted so that II's ISO 532-1 loudness (Zwicker, mosqito 1.2.1, N5 over the first 1 s, mono sum at width 0,")
        lines.append("// 0 dBFS RMS = 100 dB SPL, bare notes) equals Piano I's (smoothed over keys, local-linear, +-6 keys) plus kOffsetPhon,")
        lines.append("// the one global offset set from played passages (Tools/check_loudness.py, gate L6; README).")
        for n in self.notes:
            lines.append("// " + n)
        lines.append("#pragma once")
        lines.append("")
        lines.append("namespace petrichor")
        lines.append("{")
        lines.append("namespace tine")
        lines.append("{")
        lines.append(f"constexpr float kOffsetPhon = {self.offset:+.2f}f;   // the target is Piano I's smoothed loudness + this (phon)")
        lines.append(f"constexpr int kKeyStep80 = {self.step};               // L80 anchors: keys 21, 21 + step, ..., 108")
        lines.append(f"constexpr int kKeyAnchors80 = {len(self.level80)};")
        lines.append("constexpr float kLevel80Db[kKeyAnchors80] = {")
        for i in range(0, len(self.level80), 10):
            lines.append("    " + ", ".join(fl(x) for x in self.level80[i:i + 10]) + ",")
        lines.append("};")
        lines.append(f"constexpr int kVelKeyAnchors = {len(self.vel_keys)};")
        lines.append("constexpr int kVelKeys[kVelKeyAnchors] = { " + ", ".join(str(k) for k in self.vel_keys) + " };")
        lines.append(f"constexpr int kVelAnchorCount = {len(VEL_ANCHORS)};")
        lines.append("constexpr float kVelAnchors[kVelAnchorCount] = { " + ", ".join(f"{v}.0f" for v in VEL_ANCHORS) + " };")
        lines.append("constexpr float kDeltaDb[kVelKeyAnchors][kVelAnchorCount] = {   // V30, V50, V80 (0), V110, V127")
        for k, row in zip(self.vel_keys, self.delta):
            lines.append("    { " + ", ".join(fl(x) for x in row) + " },   // key " + str(k))
        lines.append("};")
        lines.append("} // namespace tine")
        lines.append("} // namespace petrichor")
        with open(path, "w") as f:
            f.write("\n".join(lines) + "\n")


LAMBDA = 6.0     # weight (phon^2 per dB^2) of L80's second difference (per key) against the smoothed-loudness mismatch
LAMBDA_V = 0.08  # the same for the velocity levels, on the 3-key grid of the points measured (x 9 for a per-key grid)


def piecewise_basis(keys, anchors):
    import numpy as np
    A = np.zeros((len(keys), len(anchors)))
    for r, k in enumerate(keys):
        j = 0
        while j < len(anchors) - 2 and k > anchors[j + 1]:
            j += 1
        t = (k - anchors[j]) / (anchors[j + 1] - anchors[j])
        A[r, j] += 1 - t
        A[r, j + 1] += t
    return A



#==============================================================================

def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--init", action="store_true", help="write the starting table: today's trims, Delta 0")
    ap.add_argument("--write", action="store_true", help="rewrite Source/DSP/TineLevelTable.h")
    ap.add_argument("--offset", type=float, default=None, help="global offset T (phon) on the target; default: the header's")
    ap.add_argument("--renderer", default=None)
    ap.add_argument("--reference", default=REFERENCE)
    ap.add_argument("--jobs", type=int, default=1)
    args = ap.parse_args()

    if args.init:
        step = 3
        t = Table(step, [todays_trim_db(k) for k in range(21, 109, step)], [[0.0] * 5 for _ in VEL_KEYS],
                  args.offset or 0.0, ["Initial table (--init): II's trims before L1 (keyLoudnessTrim + the by-ear tine trim), Delta 0."])
        print("L80:", " ".join(f"{x:+.2f}" for x in t.level80))
        if args.write:
            t.write()
            print("wrote", os.path.relpath(HEADER, ROOT))
        return 0

    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
    import numpy as np
    import loudness as L

    cur = Table.read()
    offset = cur.offset if args.offset is None else args.offset
    step = 1
    if not os.path.exists(args.reference):
        sys.stderr.write(f"fit_tine_level: no Piano I reference at {args.reference} (python3 Tools/check_loudness.py --reference)\n")
        return 2
    ref = json.load(open(args.reference))
    r = L.Renderer(args.renderer)
    print(f"renderer {r.path} ({r.hash}); offset T = {offset:+.2f} phon; L80 at every key")

    def target(k, v):
        return ref["smoothed"][str(v)][ref["keys"].index(k)] + offset

    # points: (key, velocity): V80 at every key, the other velocities at every 3rd key
    keys80 = list(range(21, 109))
    fitkeys = list(range(21, 109, 3))
    pts = [(k, 80) for k in keys80] + [(k, v) for v in FIT_VELS for k in fitkeys]
    powers = []
    for k, v in pts:
        powers.append(L.third_octave_power(L.mono(r.note(k, v, 1.0))[:L.FS]))
    targets = np.array([target(k, v) for k, v in pts])
    gains, got = L.solve_gains(powers, targets)
    newL = {p: cur.level(p[0], p[1]) + g for p, g in zip(pts, gains)}

    # The exact per-point gains carry the loudness model's staircase (a near-sine fundamental crossing a third-octave
    # band edge steps in the model, not in the ear; measured: ISO 532-1 band edges at keys 65-66 and 88-90 made
    # neighbouring keys uneven by up to 1.6 dB). Piano I's curve is smoothed over keys (+-6, local-linear) and gates
    # L1 / L2 compare smoothed II with it, so the table is the smoothest law whose smoothed loudness matches: a
    # penalised least squares. With U (k) the exact gain for key k (the table value that puts its N5 on the target; phon
    # and dB taken one for one, then refined by re-measuring), smoothed II - target = S (L - U) + (S target - target) for
    # the smoother S, and the law minimises |S (L - U) + bias|^2 + LAMBDA |second difference of L|^2.
    new = Table(1, [cur.level(k, 80) for k in keys80], [[cur.level(k, v) - cur.level(k, 80) for v in VEL_ANCHORS] for k in VEL_KEYS],
                offset, vel_keys=VEL_KEYS)

    def smoothing_matrix(keys):
        n = len(keys)
        return np.array([L.smooth_keys(keys, np.eye(n)[i], 6.0) for i in range(n)]).T

    S80, SV = smoothing_matrix(keys80), smoothing_matrix(fitkeys)

    def second_difference(n):
        return np.diff(np.eye(n), 2, axis=0)

    D80, DV = second_difference(len(keys80)), second_difference(len(fitkeys))
    tgt = {p: float(t) for p, t in zip(pts, targets)}
    t80 = np.array([tgt[(k, 80)] for k in keys80])
    bias80 = S80 @ t80 - t80

    def residuals():
        gain = [new.level(k, v) - cur.level(k, v) for k, v in pts]
        res = L.zwicker_many(powers, gain)
        return {p: L.n5_phon(N) - t for p, N, t in zip(pts, res, targets)}

    def smoothed(resid):
        """smooth (II's N5) - target, as gates L1 / L2 compute it (the target is already Piano I's smoothed curve)."""
        out = {80: dict(zip(keys80, S80 @ np.array([resid[(k, 80)] + tgt[(k, 80)] for k in keys80]) - t80))}
        for v in FIT_VELS:
            tv = np.array([tgt[(k, v)] for k in fitkeys])
            out[v] = dict(zip(fitkeys, SV @ np.array([resid[(k, v)] + tgt[(k, v)] for k in fitkeys]) - tv))
        return out

    best = None
    for it in range(5):
        resid = residuals()
        if os.environ.get("FIT_DUMP"):
            import pickle
            pickle.dump(dict(resid=resid, level80=list(new.level80), delta=new.delta, tgt=tgt, pts=pts), open(os.environ["FIT_DUMP"], "wb"))
            return 0
        sm = smoothed(resid)               # what gate L1 / L2 measure
        worst_sm = max(abs(x) for d in sm.values() for x in d.values())
        print(f"refine {it}: largest |smoothed residual| {worst_sm:.3f} phon")
        if it >= 1 and (best is None or worst_sm < best[0]):   # state 0 is the table the run started from (not smooth)
            best = (worst_sm, list(new.level80), [row[:] for row in new.delta])
        if (it >= 1 and worst_sm <= 0.1) or it == 4:
            break
        # V80
        U80 = np.array([new.level(k, 80) - resid[(k, 80)] for k in keys80])
        Mx = S80.T @ S80 + LAMBDA * D80.T @ D80
        L80 = np.linalg.solve(Mx, S80.T @ (S80 @ U80 - bias80))
        for vi, v in enumerate(VEL_ANCHORS):
            if v == 80:
                continue
            Uv = np.array([new.level(k, v) - resid[(k, v)] for k in fitkeys])
            tv = np.array([tgt[(k, v)] for k in fitkeys])
            X = np.linalg.solve(SV.T @ SV + LAMBDA_V * DV.T @ DV, SV.T @ (SV @ Uv - (SV @ tv - tv)))
            for j, k in enumerate(VEL_KEYS):
                new.delta[j][vi] = float(X[j] - L80[k - 21])
        new.level80 = [float(x) for x in L80]
    if best[1] != new.level80 or best[2] != new.delta:
        new.level80, new.delta = best[1], best[2]   # the best state seen
        print(f"refine: kept the best state, largest |smoothed residual| {best[0]:.3f} phon")

    # Peak cap: II's V127 per-channel peak at width 0.7 <= Piano I's loudest V127 single note
    cap = ref["peak127_w07_max"]
    peaks = {k: float(np.abs(r.note(k, 127, 1.0, width=0.7)).max()) for k in range(21, 109)}
    limited = {}
    for _ in range(50):
        worst = []
        for k in range(21, 109):
            pk = peaks[k] * 10 ** ((new.level(k, 127) - cur.level(k, 127)) / 20)
            if pk > cap * 0.995:
                worst.append((k, 20 * np.log10(cap * 0.995 / pk)))
        if not worst:
            break
        for k, db in worst:
            j = 0
            while j < len(VEL_KEYS) - 2 and k > VEL_KEYS[j + 1]:
                j += 1
            for jj in (j, j + 1):
                new.delta[jj][4] += db
            limited[k] = limited.get(k, 0.0) + db

    resid = residuals()
    sm = smoothed(resid)

    print("\nkey   " + "".join(f"  V{v:<3d} dB  res" for v in VEL_ANCHORS))
    for k in range(21, 109, 3):
        row = f"{k:3d} {L.name(k):4s}"
        for v in VEL_ANCHORS:
            if (k, v) in resid:
                row += f" {new.level(k, v):+7.2f} {resid[(k, v)]:+5.2f}"
            else:
                row += " " * 14
        print(row)
    worst = {v: max(abs(resid[p]) for p in resid if p[1] == v) for v in VEL_ANCHORS}
    worst_s = {v: max(abs(x) for x in sm[v].values()) for v in VEL_ANCHORS}
    print("max |raw residual| (phon): " + ", ".join(f"V{v} {worst[v]:.2f}" for v in VEL_ANCHORS))
    print("max |smoothed residual| (phon): " + ", ".join(f"V{v} {worst_s[v]:.2f}" for v in VEL_ANCHORS))
    import math
    d2 = np.diff(new.level80, 2)
    print(f"L80: largest adjacent step {np.abs(np.diff(new.level80)).max():.2f} dB, rms second difference {math.sqrt((d2 ** 2).mean()):.3f} dB")
    for k, db in sorted(limited.items()):
        print(f"peak-limited: key {k} ({L.name(k)}) V127 lowered {db:+.2f} dB, residual {resid.get((k, 127), float('nan')):+.2f} phon")
    if not limited:
        print(f"peak cap {cap:.3f} (Piano I's loudest V127 single note, per channel at width 0.7): no key limited")

    new.notes = [f"Fitted {datetime.date.today().isoformat()} against Tools/data/piano1_loudness.json; offset T = {offset:+.2f} phon.",
                 "Residuals at the fit points (phon): raw (the loudness model's staircase) "
                 + ", ".join(f"V{v} {worst[v]:.2f}" for v in VEL_ANCHORS) + "; smoothed "
                 + ", ".join(f"V{v} {worst_s[v]:.2f}" for v in VEL_ANCHORS) + "."]
    if limited:
        new.notes.append("Peak-limited at V127 (II's per-channel peak at width 0.7 <= Piano I's loudest single note): keys "
                         + ", ".join(str(k) for k in sorted(limited)) + ".")
    if args.write:
        new.write()
        print("wrote", os.path.relpath(HEADER, ROOT), "- rebuild the engine and run Tools/check_loudness.py")
    return 0


if __name__ == "__main__":
    sys.exit(main())
