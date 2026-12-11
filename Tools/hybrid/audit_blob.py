#!/usr/bin/env python3
"""
Audit of the engine blob (Source/DSP/Data/piano_model.bin): "no recorded audio in the sound path" made checkable.

    python3 Tools/hybrid/audit_blob.py [--blob PATH]        exit 0 = pass, 1 = fail

Lists every section with its size and record count, and FAILS when
  1. the file does not parse (bad magic, length, truncated section), a section tag is unknown, or a required one
     is missing;
  2. any section looks like a time series. The rule: every section is a table of parameter records whose counts are
     bounded by the plan's budgets (modes per key: strings <= 512, strike <= 128; global poles <= 2048; release
     keys and pedal tables <= 4096; release atoms per key <= 512 and local modes <= 16; pedal modes <= 256 per table),
     the payload length must equal exactly what its records account for (STRG, GLOB, STRK, RELS and PEDL are
     accounted record by record; no free
     byte or sample arrays), and no per-key array may be longer than a mode table can be (512 entries). A waveform
     excerpt of even 0.05 s (2400 samples at 48 kHz) cannot pass: it exceeds every count above and has no record
     to belong to. In addition the total byte count per anchor x layer must stay under 2 % of the samples of
     the recording it was derived from (parameters per note vs samples per note below), and so must every release
     key's table (RELS: its 16-byte key record, 12 bytes per atom and 18 per local mode, against the length of its
     rel<n> recording, which the key record stores in ms) and every pedal table (PEDL: its 12-byte header and 18 bytes
     per mode, against its pedalD/U recording's seconds, stored in the header) and every release string resonance
     table (HARM: its 24-byte table record, 12 bytes per atom and 18 per local mode, against its harm* recording's
     length, which the table record stores in ms), all as 16-bit stereo at 48 kHz. A table that names no source
     length while holding records fails as well. XFAD (B20 round 3, the crossfade's band Grams) is a fixed grid per
     anchor - (layers - 1) pairs x 2 windows x the 27 crossfade bands, 3 numbers each - that must match the KEYS
     anchors exactly, and its bytes count in the anchor x layer total;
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
BUDGET = dict(strings=512, strike=128, global_poles=2048, other=4096, local=16, pedal={0: 256, 1: 256}, harm_tables=256,
              harm_atoms=2048)
FS = 48000
SOURCE_LIMIT = 0.02                     # a table's bytes against its recording's, 16-bit stereo


def source_bytes(seconds):
    return seconds * FS * 2 * 2


def audit_harm(sec, fails):
    """HARM (B18): record counts, exact length, and every table under 2 % of its recording (a table holding records
    without a source length fails)."""
    cnt = struct.unpack_from("<I", sec["HARM"], 0)[0]
    print(f"  HARM records: {cnt}")
    if cnt == 0:
        if len(sec["HARM"]) != 4:
            fails.append("HARM: empty table with a payload")
        return
    if cnt > BUDGET["harm_tables"]:
        fails.append(f"HARM: {cnt} tables exceed {BUDGET['harm_tables']}")
        return
    try:
        h = B.decode_harm(sec["HARM"])                  # raises unless the length is exactly its records
    except (ValueError, struct.error) as e:
        fails.append(f"HARM: {e}")
        return
    atoms = [len(t["atoms"]) for t in h["tables"]]
    local = [len(t["local"]) for t in h["tables"]]
    print(f"  HARM: {cnt} tables, atoms per table max {max(atoms)} (total {sum(atoms)}), local modes per table max "
          f"{max(local)}")
    if max(atoms) > BUDGET["harm_atoms"] or max(local) > BUDGET["local"]:
        fails.append(f"HARM: a table holds more than {BUDGET['harm_atoms']} atoms or {BUDGET['local']} local modes")
    worst = (0.0, None)
    for i, t in enumerate(h["tables"]):
        name = f"harm{t['set']} zone {t['zone']}"
        tb = B.harm_table_bytes(t)
        if t["source_ms"] <= 0:
            fails.append(f"HARM table {i} ({name}): {tb} bytes name no source recording length")
            continue
        src = t["source_ms"] * FS * 4 // 1000           # whole ms: exact in integers (2.05 s is not in binary)
        ratio = tb / src
        worst = max(worst, (ratio, (name, tb, t["source_ms"])))
        if tb * 50 > src:                               # above 2 %, exactly
            fails.append(f"HARM table {i} ({name}): {tb} bytes, {ratio:.3%} of its {t['source_ms']} ms recording's "
                         f"{src} (limit 2 %)")
    if worst[1] is not None:
        name, tb, ms = worst[1]
        print(f"  HARM: largest share of a source: {name}, {tb} bytes against its {ms} ms recording's "
              f"{ms * FS * 4 // 1000} (16-bit stereo): {worst[0]:.3%} (limit 2 %)")


def audit_xfad(sec, keys_n, fails):
    """XFAD (B20 round 3): one fixed grid of band records per anchor (pairs x windows x bands), exact length; -> bytes
    per anchor (0 when empty)."""
    try:
        x = B.decode_xfad(sec["XFAD"])
    except (ValueError, struct.error) as e:
        fails.append(f"XFAD: {e}")
        return 0
    if x["anchors"] == 0:
        print("  XFAD: empty")
        return 0
    grid = (B.LAYERS - 1, 2, 27)
    if x["anchors"] != keys_n or (x["pairs"], x["windows"], x["bands"]) != grid:
        fails.append(f"XFAD: {x['anchors']} anchors x {x['pairs']} x {x['windows']} x {x['bands']}, want {keys_n} x "
                     f"{grid[0]} x {grid[1]} x {grid[2]}")
        return 0
    per_anchor = grid[0] * grid[1] * grid[2] * B.XFAD_RECORD
    print(f"  XFAD: {x['anchors']} anchors x {grid[0]} pairs x {grid[1]} windows x {grid[2]} bands, {per_anchor} bytes "
          f"per anchor ({x['seconds']:.2f} s window from {x['band_low']:.2f} Hz)")
    return per_anchor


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
        if t == "RELS" and cnt > 0:
            try:
                r = B.decode_rels(sec[t])                   # raises unless the length is exactly its records
            except (ValueError, struct.error) as e:
                fails.append(f"RELS: {e}")
                continue
            atoms = [len(k["atoms"]) for k in r["keys"]]
            local = [len(k["local"]) for k in r["keys"]]
            print(f"  RELS: {cnt} keys from {r['first_key']}, first undamped {r['first_undamped']}, damper "
                  f"{min(k['damp_lo'] for k in r['keys'][:r['first_undamped'] - r['first_key']]):.1f}"
                  f"-{max(k['damp_lo'] for k in r['keys']):.1f} /s; release atoms per key max {max(atoms)} "
                  f"(total {sum(atoms)}), local modes per key max {max(local)}")
            if cnt > 128 or max(atoms) > BUDGET["strings"] or max(local) > BUDGET["local"]:
                fails.append(f"RELS: a key holds more than {BUDGET['strings']} atoms or {BUDGET['local']} local modes")
            worst = (0.0, None)
            for i, k in enumerate(r["keys"]):
                key = r["first_key"] + i
                kb = B.RELS_KEY_RECORD + len(k["atoms"]) * B.RELS_ATOM_RECORD + len(k["local"]) * B.RELS_LOCAL_RECORD
                if not k["atoms"] and not k["local"]:
                    continue
                if k["source_ms"] <= 0:
                    fails.append(f"RELS key {key}: {kb} bytes of release noise name no source recording length")
                    continue
                ratio = kb / source_bytes(k["source_ms"] / 1000.0)
                worst = max(worst, (ratio, (key, kb, k["source_ms"])))
                if ratio > SOURCE_LIMIT:
                    fails.append(f"RELS key {key}: its table is {kb} bytes, {ratio:.2%} of its {k['source_ms']} ms "
                                 f"recording's {int(source_bytes(k['source_ms'] / 1000.0))} (limit 2 %)")
            if worst[1] is not None:
                key, kb, ms = worst[1]
                print(f"  RELS: largest share of a source: key {key}, {kb} bytes against its {ms} ms release "
                      f"recording's {int(source_bytes(ms / 1000.0))} (16-bit stereo): {worst[0]:.2%} (limit 2 %)")
        if t == "PEDL" and cnt > 0:
            try:
                pd = B.decode_pedl(sec[t])
            except (ValueError, struct.error) as e:
                fails.append(f"PEDL: {e}")
                continue
            sizes = [(tb["kind"], len(tb["modes"])) for tb in pd["tables"]]
            if cnt > 8 or any(n > BUDGET["pedal"][k] for k, n in sizes if k in BUDGET["pedal"]) \
                    or any(k not in BUDGET["pedal"] for k, _n in sizes):
                fails.append("PEDL: a table exceeds its mode budget (256) or has an unknown kind")
            for i, tb in enumerate(pd["tables"]):
                tbytes = B.PEDL_TABLE_RECORD + len(tb["modes"]) * B.RELS_LOCAL_RECORD
                name = "pedal" + ("D" if tb["kind"] == 0 else "U") + str(tb["variant"])
                if tb["seconds"] <= 0:
                    print(f"  PEDL {name}: {len(tb['modes'])} modes, {tbytes} bytes, no source length")
                    if tb["modes"]:
                        fails.append(f"PEDL table {i} ({name}): {tbytes} bytes name no source recording length")
                    continue
                ratio = tbytes / source_bytes(tb["seconds"])
                print(f"  PEDL {name}: {len(tb['modes'])} modes, {tbytes} bytes against its {tb['seconds']:.3f} s "
                      f"recording's {int(source_bytes(tb['seconds']))}: {ratio:.2%} (limit 2 %)")
                if ratio > SOURCE_LIMIT:
                    fails.append(f"PEDL table {i} ({name}): {ratio:.2%} of its recording's bytes (limit 2 %)")
    audit_harm(sec, fails)
    # META: source seconds
    m = sec["META"]
    nc = struct.unpack_from("<I", m, 0)[0]
    pos = 4 + nc
    na = struct.unpack_from("<I", m, pos)[0]
    secs = {}
    for i in range(na):
        k, _corr, s = struct.unpack_from("<B3xff", m, pos + 4 + 12 * i)
        secs[k] = s
    xfad_bytes = audit_xfad(sec, keys_n, fails)
    print(f"  credit: {d['credit']}")
    print("\nparameters per note vs samples per note (bytes per anchor x layer, strings and XFAD; 48 kHz x 2 ch x seconds"
          " as 16-bit)")
    print("  key  modes  bytes/layer   source samples   source bytes   ratio")
    for x in d["anchors"]:
        per_layer = (len(x["modes"]) * (B.MODE_RECORD - 10) // B.LAYERS + len(x["modes"]) * 10 // B.LAYERS
                     + xfad_bytes // B.LAYERS)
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
