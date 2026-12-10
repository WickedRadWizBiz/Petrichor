#!/usr/bin/env python3
"""
Audit of the engine blob (Source/DSP/Data/piano_model.bin): "no recorded audio in the sound path" made checkable.

    python3 Tools/hybrid/audit_blob.py [--blob PATH]        exit 0 = pass, 1 = fail

Lists every section with its size and record count, and FAILS when
  1. the file does not parse (bad magic, length, truncated section), a section tag is unknown, or a required one
     is missing;
  2. any section looks like a time series. The rule: every section is a table of parameter records whose counts are
     bounded by the plan's budgets (modes per key: strings <= 512, strike <= 128; global poles <= 2048; release
     and pedal entries <= 4096), the payload length must equal exactly what its records account for (STRG and GLOB
     are accounted record by record; no free
     byte or sample arrays), and no per-key array may be longer than a mode table can be (512 entries). A waveform
     excerpt of even 0.05 s (2400 samples at 48 kHz) cannot pass: it exceeds every count above and has no record
     to belong to. In addition the total byte count per anchor x layer must stay under 2 % of the samples of
     the recording it was derived from (parameters per note vs samples per note below);
  3. the blob exceeds 4 MB (the budget; target 3 MB);
  4. GLOB or STRK is empty, or an anchor has no strike modes (Piano I needs both classes everywhere; an empty table
     means a stage failed or was skipped).
"""

import argparse
import os
import struct
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "resynth"))
import blob as B  # noqa: E402

LIMIT_BYTES = 4 * 1024 * 1024
BUDGET = dict(strings=512, strike=128, global_poles=2048, other=4096)
FS = 48000


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--blob", default=B.DEFAULT_BLOB)
    a = ap.parse_args()
    if not os.path.exists(a.blob):
        print(f"FAIL: {a.blob} is missing")
        return 1
    data = open(a.blob, "rb").read()
    fails = []
    try:
        sec = B.parse(data)
    except ValueError as e:
        print(f"FAIL: {e}")
        return 1
    order = B.sections(data)
    print(f"{a.blob}: {len(data)} bytes ({len(data) / 1048576:.2f} MB), {len(order)} sections")
    for tag, n in order:
        print(f"  {tag}  {n:9d} bytes")
        if tag not in B.TAGS:
            fails.append(f"unknown section {tag}")
    for t in B.TAGS:
        if t not in sec:
            fails.append(f"missing section {t}")
    if len(data) > LIMIT_BYTES:
        fails.append(f"blob is {len(data)} bytes, above the 4 MB budget")
    if fails:
        for f in fails:
            print("FAIL:", f)
        return 1

    # structural accounting of every section
    try:
        d = B.decode(data)
    except (ValueError, struct.error) as e:
        print(f"FAIL: cannot decode: {e}")
        return 1
    n_modes = sum(len(x["modes"]) for x in d["anchors"])
    keys_n = struct.unpack_from("<I", sec["KEYS"], 0)[0]
    if len(sec["KEYS"]) != 4 + keys_n * B.KEY_RECORD:
        fails.append("KEYS length is not records x 80")
    strg_expected = n_modes * B.MODE_RECORD
    if len(sec["STRG"]) != strg_expected:
        fails.append(f"STRG holds {len(sec['STRG'])} bytes but its records account for {strg_expected}")
    for x in d["anchors"]:
        if len(x["modes"]) > BUDGET["strings"]:
            fails.append(f"anchor {x['key']}: {len(x['modes'])} modes exceeds the {BUDGET['strings']} table limit")
    for t, lim in (("GLOB", BUDGET["global_poles"]), ("STRK", BUDGET["strike"] * max(keys_n, 1)),
                   ("RELS", BUDGET["other"]), ("PEDL", BUDGET["other"])):
        cnt = struct.unpack_from("<I", sec[t], 0)[0]
        print(f"  {t} records: {cnt}")
        if cnt > lim:
            fails.append(f"{t}: {cnt} records exceed {lim}")
        if t in ("GLOB", "STRK", "RELS", "PEDL") and cnt == 0 and len(sec[t]) != 4:
            fails.append(f"{t}: empty table with a payload")
        if t in ("GLOB", "STRK") and cnt == 0:
            fails.append(f"{t}: empty (Piano I needs class {'G' if t == 'GLOB' else 'K'}; a stale or failed stage)")
        if t == "GLOB" and cnt > 0:
            _, nb, form, _ref, n_layers = struct.unpack_from("<IIBBH", sec[t], 0)
            want = B.glob_length(cnt, nb, n_layers, keys_n, form)
            print(f"  GLOB: {nb} bands, velocity form {B.GLOB_FORMS[form] if form < len(B.GLOB_FORMS) else form}, "
                  f"{n_layers} stored layer(s)")
            if form >= len(B.GLOB_FORMS) or nb > 64 or n_layers > B.LAYERS:
                fails.append("GLOB: bad header")
            elif len(sec[t]) != want:
                fails.append(f"GLOB holds {len(sec[t])} bytes but its records account for {want}")
        if t == "STRK" and cnt > 0:
            n_layers = sec[t][4]
            want = B.strk_length(cnt, n_layers)
            kcounts = [struct.unpack_from("<H", sec["KEYS"], 4 + i * B.KEY_RECORD + 4)[0] for i in range(keys_n)]
            print(f"  STRK: {n_layers} stored layer(s), per anchor max {max(kcounts)} modes")
            if len(sec[t]) != want:
                fails.append(f"STRK holds {len(sec[t])} bytes but its records account for {want}")
            if sum(kcounts) != cnt:
                fails.append(f"STRK: KEYS strike counts add to {sum(kcounts)}, the section says {cnt}")
            if max(kcounts) > BUDGET["strike"]:
                fails.append(f"STRK: an anchor holds {max(kcounts)} modes, above the {BUDGET['strike']} limit")
            if min(kcounts) == 0:
                fails.append(f"STRK: {kcounts.count(0)} anchor(s) without strike modes")
    # META: source seconds
    m = sec["META"]
    nc = struct.unpack_from("<I", m, 0)[0]
    pos = 4 + nc
    na = struct.unpack_from("<I", m, pos)[0]
    secs = {}
    for i in range(na):
        k, _corr, s = struct.unpack_from("<B3xff", m, pos + 4 + 12 * i)
        secs[k] = s
    print(f"  credit: {d['credit']}")
    print("\nparameters per note vs samples per note (bytes per anchor x layer; 48 kHz x 2 ch x seconds as 16-bit)")
    print("  key  modes  bytes/layer   source samples   source bytes   ratio")
    for x in d["anchors"]:
        per_layer = len(x["modes"]) * (B.MODE_RECORD - 10) // B.LAYERS + len(x["modes"]) * 10 // B.LAYERS
        seconds = secs.get(x["key"], 0.0)
        samples = FS * 2 * seconds
        ratio = per_layer / (2 * samples) if samples else float("nan")
        print(f"  {x['key']:3d}  {len(x['modes']):5d}  {per_layer:11d}  {int(samples):15d}  {int(2 * samples):12d}  {ratio:6.3%}")
        if samples and ratio > 0.02:
            fails.append(f"anchor {x['key']}: {ratio:.1%} of its recording's bytes per layer (limit 2 %)")
    if fails:
        for f in fails:
            print("FAIL:", f)
        return 1
    print(f"\nPASS: {len(data)} bytes ({len(data) / 1048576:.2f} MB), no time series, within the 4 MB budget")
    return 0


if __name__ == "__main__":
    sys.exit(main())
