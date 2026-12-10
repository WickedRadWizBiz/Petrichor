"""
Writes the engine blob Source/DSP/Data/piano_model.bin from a model directory (plan 2.8) and decodes it back.

    python3 Tools/hybrid/resynth/blob.py write [--model-dir build-analysis/model] [--out Source/DSP/Data/piano_model.bin]
    python3 Tools/hybrid/resynth/blob.py dump  [--blob ...] [--keys A0 C4 D#5] [--text]    # decoded tables
    python3 Tools/hybrid/resynth/blob.py verify [--model-dir ...] [--blob ...]             # blob vs the npz (quantisation)

THE FORMAT (blob version 2; this docstring is the single reference, Source/DSP/PianoModel.cpp mirrors it).
Little endian, no padding, no alignment. Sample-rate independent: poles are in Hz and 1/s.

File       "PTM2" (4 bytes)  u32 total file length in bytes  then sections until the end.
Section    4-byte ASCII tag, u32 payload length in bytes, payload. A reader skips tags it does not know; the sections
           below appear once each, HEAD first. A section whose length runs past the file end invalidates the file.

HEAD       u32 version (2), u32 layers (16), u32 anchors, f32 global gain (1.0), f32 magnitude step in dB (0.01),
           f32 silent floor in dB re the anchor's peak (-150), u8 layer centre velocity [16] (the integer MIDI
           velocities at which a layer is reproduced exactly: io.layer_centre_velocity)
KEYS       u32 anchors, then per anchor (80 bytes): u8 key, u8 0, u16 string modes, u16 strike modes, u16 0,
           f32 f1 (Hz, the recorded fundamental), f32 level dB (recorded loudness, layer 10), f32 onset [16]
           (seconds: each layer's onset in the anchor's common frame), in ascending key order
STRG       per anchor, in KEYS order, per mode, longest-lived first (138 bytes):
             u8 partial index, u8 flags (bit 0: frequency found in the spectrum), f32 f / f1, f32 decay (1/s),
             then 16 layers x 2 channels (L, R), layer-major: i16 log-magnitude, i16 phase
           log-magnitude: 20 log10 |A| in units of 0.01 dB, absolute (recording units); -32768 means silent
           (|A| < 10^(-150/20) x the anchor's largest |A|, or exactly 0); the clamp keeps the weakest kept
           amplitude within 0.005 dB (the rounding) as long as it lies in [-327 dB, +327 dB], asserted by the writer.
           phase: arg A in units of pi / 32768, i16, covers [-pi, pi)
GLOB       u32 poles (0 for now), later: poles f f32, decay f32; per anchor x channel (i16, i16) per pole; band gains
STRK       u32 strike modes total (0 for now), later per anchor: f, decay, delay u8, 4 layers x 2 channels x (i16, i16)
RELS       u32 count (0 for now): damper rates, release modes
PEDL       u32 count (0 for now): pedal mode tables, harm* fits
META       u32 length + credit string (UTF-8), then u32 anchors, per anchor in KEYS order:
           u8 key, 3 pad, f32 L/R correlation (layer 10 amplitudes, 0..1), f32 source seconds (the recording length
           the analysis used, so audit_blob can compare parameters to samples)

Deviations from plan 2.8: HEAD/KEYS gained the layer-centre velocities and per-layer onsets (the engine needs them
for the interpolation rule of 2.5), STRG stores the log-magnitude absolutely rather than relative to a per-key peak
(so no offset field is needed), the file has a 8-byte preamble for truncation detection, and the empty later
sections carry a u32 count so they can grow without a version bump.

Velocity rule and nearest anchor are in resynth/model.py (layer_weights, anchor_for); PianoModel.cpp mirrors them.
"""

import argparse
import glob
import json
import math
import os
import struct
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, "..", "..", ".."))
DEFAULT_MODEL = os.path.join(ROOT, "build-analysis", "model")
DEFAULT_BLOB = os.path.join(ROOT, "Source", "DSP", "Data", "piano_model.bin")

MAGIC = b"PTM2"
VERSION = 2
LAYERS = 16
MAG_STEP_DB = 0.01
SILENT = -32768
SILENT_FLOOR_DB = -150.0
CREDIT = "Salamander Grand Piano V3 by Alexander Holm, CC BY 3.0"
KEY_RECORD = 80
MODE_RECORD = 10 + LAYERS * 2 * 4        # 138
TAGS = ("HEAD", "KEYS", "STRG", "GLOB", "STRK", "RELS", "PEDL", "META")


def section(tag, payload):
    assert len(tag) == 4
    return tag.encode("ascii") + struct.pack("<I", len(payload)) + payload


def quantise(amp):
    """(..., ) complex -> (mag i16, phase i16) arrays (numpy)."""
    import numpy as np
    a = np.abs(amp)
    peak = float(a.max()) if a.size else 1.0
    floor = peak * 10.0 ** (SILENT_FLOOR_DB / 20.0)
    with np.errstate(divide="ignore"):
        db = 20.0 * np.log10(np.where(a > 0, a, 1.0))
    q = np.rint(db / MAG_STEP_DB)
    assert q.size == 0 or (q.min() > -32767 - 1 and q.max() < 32767), "amplitude outside the i16 log range"
    q = np.where((a < floor) | (a == 0), SILENT, q).astype(np.int16)
    ph = np.rint(np.angle(amp) / math.pi * 32768.0).astype(np.int64)
    ph = ((ph + 32768) % 65536 - 32768).astype(np.int16)          # +pi wraps to -pi
    ph = np.where(q == SILENT, 0, ph).astype(np.int16)
    return q, ph


def build(model_dir):
    import numpy as np
    sys.path.insert(0, os.path.dirname(HERE))
    from resynth import io as rio
    from resynth import model as rmodel
    m = rmodel.Model.load(model_dir)
    keys = sorted(m.keys)
    assert keys, f"no anchors in {model_dir}"
    centres = [rio.layer_centre_velocity(l) for l in range(1, LAYERS + 1)]

    head = struct.pack("<IIIfff", VERSION, LAYERS, len(keys), 1.0, MAG_STEP_DB, SILENT_FLOOR_DB) + bytes(centres)
    kb, sb, mb = [struct.pack("<I", len(keys))], [], [struct.pack("<I", len(keys))]
    for k in keys:
        km = m.keys[k]
        s = km.strings
        n = len(s["freq"])
        assert n < 65536 and int(np.max(s["partial"], initial=0)) < 256 and int(np.min(s["partial"], initial=0)) >= 0
        f1 = float(km.meta["f1"])
        level = float(km.meta.get("level_db", 0.0))
        kb.append(struct.pack("<BBHHHff", k, 0, n, len(km.strike["freq"]), 0, f1, level) + np.asarray(km.onset, "<f4").tobytes())
        q, ph = quantise(s["amp"])                                  # (16, 2, n)
        ratio = np.asarray(s["freq"] / f1, "<f4")
        decay = np.asarray(s["decay"], "<f4")
        for i in range(n):
            sb.append(struct.pack("<BBff", int(s["partial"][i]), int(s["flags"][i]), ratio[i], decay[i]))
            sb.append(np.stack([q[:, :, i], ph[:, :, i]], axis=-1).astype("<i2").tobytes())   # layer, channel, (mag, phase)
        a = km.strings["amp"][9]
        num = abs(complex(np.sum(a[0] * np.conj(a[1]))))
        den = math.sqrt(float(np.sum(np.abs(a[0]) ** 2) * np.sum(np.abs(a[1]) ** 2))) or 1.0
        sec = float(km.meta.get("strings_info", {}).get("seconds", 0.0))
        mb.append(struct.pack("<B3xff", k, num / den, sec))
    credit = CREDIT.encode("utf-8")
    meta = struct.pack("<I", len(credit)) + credit + b"".join(mb)
    body = b"".join([
        section("HEAD", head), section("KEYS", b"".join(kb)), section("STRG", b"".join(sb)),
        section("GLOB", struct.pack("<I", 0)), section("STRK", struct.pack("<I", 0)),
        section("RELS", struct.pack("<I", 0)), section("PEDL", struct.pack("<I", 0)), section("META", meta)])
    return MAGIC + struct.pack("<I", 8 + len(body)) + body


# --- reading (pure Python, no numpy: also used by audit_blob and the C++ round-trip test)
def parse(data):
    """-> dict tag -> payload bytes; raises ValueError on a malformed file."""
    if len(data) < 8 or data[:4] != MAGIC:
        raise ValueError("bad magic")
    if struct.unpack_from("<I", data, 4)[0] != len(data):
        raise ValueError("length mismatch")
    out, pos = {}, 8
    while pos < len(data):
        if pos + 8 > len(data):
            raise ValueError("truncated section header")
        tag = data[pos:pos + 4].decode("ascii", "replace")
        n = struct.unpack_from("<I", data, pos + 4)[0]
        if pos + 8 + n > len(data):
            raise ValueError(f"section {tag} runs past the end")
        out[tag] = data[pos + 8:pos + 8 + n]
        pos += 8 + n
    return out


def sections(data):
    """[(tag, payload length)] in file order."""
    res, pos = [], 8
    while pos + 8 <= len(data):
        n = struct.unpack_from("<I", data, pos + 4)[0]
        res.append((data[pos:pos + 4].decode("ascii", "replace"), n))
        pos += 8 + n
    return res


def decode(data):
    """Decoded tables: {head, anchors: [{key, f1, level_db, onset, modes: [dict]}], credit, meta}"""
    sec = parse(data)
    for t in ("HEAD", "KEYS", "STRG", "META"):
        if t not in sec:
            raise ValueError("missing " + t)
    version, layers, n_anchors, gain, step, floor = struct.unpack_from("<IIIfff", sec["HEAD"], 0)
    centres = list(sec["HEAD"][24:24 + layers])
    if version != VERSION or layers != LAYERS:
        raise ValueError("unsupported version")
    kp = struct.unpack_from("<I", sec["KEYS"], 0)[0]
    anchors, pos, spos = [], 4, 0
    for _ in range(kp):
        key, _r, nm, nk, _r2, f1, level = struct.unpack_from("<BBHHHff", sec["KEYS"], pos)
        onset = list(struct.unpack_from("<16f", sec["KEYS"], pos + 16))
        pos += KEY_RECORD
        modes = []
        for _i in range(nm):
            partial, flags, ratio, decay = struct.unpack_from("<BBff", sec["STRG"], spos)
            vals = struct.unpack_from("<64h", sec["STRG"], spos + 10)
            spos += MODE_RECORD
            amp = []
            for j in range(32):
                q, p = vals[2 * j], vals[2 * j + 1]
                amp.append((None if q == SILENT else q * step, p * math.pi / 32768.0))
            modes.append(dict(partial=partial, flags=flags, ratio=ratio, decay=decay, amp=amp))   # amp[layer * 2 + ch] = (dB, rad)
        anchors.append(dict(key=key, f1=f1, level_db=level, onset=onset, modes=modes))
    m = sec["META"]
    n = struct.unpack_from("<I", m, 0)[0]
    credit = m[4:4 + n].decode("utf-8")
    return dict(head=dict(version=version, layers=layers, anchors=n_anchors, gain=gain, step_db=step, floor_db=floor,
                          centres=centres), anchors=anchors, credit=credit)


def note_key(name):
    if name.isdigit():                                     # MIDI key number
        return int(name)
    names = {"C": 0, "C#": 1, "D": 2, "D#": 3, "E": 4, "F": 5, "F#": 6, "G": 7, "G#": 8, "A": 9, "A#": 10, "B": 11}
    return 12 * (int(name[-1]) + 1) + names[name[:-1]]


def cmd_dump(a):
    d = decode(open(a.blob, "rb").read())
    want = {note_key(n) for n in a.keys} if a.keys else None
    anchors = [x for x in d["anchors"] if want is None or x["key"] in want]
    if want and len(anchors) != len(want):
        sys.exit("dump: not every requested key is an anchor in the blob")
    if a.text:
        # One line per record; amplitudes as "dB degrees" pairs, silent as "-inf 0". Read by Tests/EngineTests.cpp.
        out = [f"anchors {len(anchors)}"]
        for x in anchors:
            out.append(f"key {x['key']} {x['f1']!r} {x['level_db']!r} {len(x['modes'])}")
            for mo in x["modes"]:
                parts = [str(mo["partial"]), str(mo["flags"]), repr(mo["ratio"]), repr(mo["decay"])]
                for db, ph in mo["amp"]:
                    parts += ["-inf" if db is None else repr(db), repr(math.degrees(ph))]
                out.append(" ".join(parts))
        sys.stdout.write("\n".join(out) + "\n")
    else:
        json.dump(dict(head=d["head"], credit=d["credit"], anchors=anchors), sys.stdout, indent=None)
        sys.stdout.write("\n")


def cmd_verify(a):
    import numpy as np
    sys.path.insert(0, os.path.dirname(HERE))
    from resynth import model as rmodel
    d = decode(open(a.blob, "rb").read())
    m = rmodel.Model.load(a.model_dir)
    worst_db = worst_deg = worst_rel = 0.0
    for x in d["anchors"]:
        km = m.keys[x["key"]]
        s = km.strings
        assert len(x["modes"]) == len(s["freq"])
        peak = np.abs(s["amp"]).max()
        for i, mo in enumerate(x["modes"]):
            worst_rel = max(worst_rel, abs(mo["ratio"] * x["f1"] / s["freq"][i] - 1), abs(mo["decay"] / s["decay"][i] - 1))
            for j, (db, ph) in enumerate(mo["amp"]):
                ref = s["amp"][j // 2, j % 2, i]
                if db is None:
                    assert abs(ref) < peak * 10 ** (SILENT_FLOOR_DB / 20) * (1 + 1e-9)
                    continue
                worst_db = max(worst_db, abs(db - 20 * math.log10(abs(ref))))
                dphi = abs(math.degrees(ph - np.angle(ref)))
                worst_deg = max(worst_deg, min(dphi, 360 - dphi))
    print(f"verify: {len(d['anchors'])} anchors, worst magnitude error {worst_db:.5f} dB, phase {worst_deg:.5f} deg, "
          f"frequency/decay relative {worst_rel:.2e}")
    if worst_db > 0.0051 or worst_deg > 0.0052 or worst_rel > 1e-6:
        sys.exit("verify: quantisation error above spec")


def cmd_write(a):
    blob = build(a.model_dir)
    os.makedirs(os.path.dirname(os.path.abspath(a.out)), exist_ok=True)
    with open(a.out, "wb") as f:
        f.write(blob)
    print(f"wrote {a.out}: {len(blob)} bytes, sections " + ", ".join(f"{t} {n}" for t, n in sections(blob)))


def main():
    p = argparse.ArgumentParser(description=__doc__.split("\n")[1])
    sub = p.add_subparsers(dest="cmd", required=True)
    w = sub.add_parser("write")
    w.add_argument("--model-dir", default=DEFAULT_MODEL)
    w.add_argument("--out", default=DEFAULT_BLOB)
    w.set_defaults(fn=cmd_write)
    d = sub.add_parser("dump")
    d.add_argument("--blob", default=DEFAULT_BLOB)
    d.add_argument("--keys", nargs="*", help="note names or MIDI numbers, e.g. A0 C4 D#5 or 21 60 75 (default: all anchors)")
    d.add_argument("--text", action="store_true", help="line-based format for the C++ test instead of JSON")
    d.set_defaults(fn=cmd_dump)
    v = sub.add_parser("verify")
    v.add_argument("--model-dir", default=DEFAULT_MODEL)
    v.add_argument("--blob", default=DEFAULT_BLOB)
    v.set_defaults(fn=cmd_verify)
    a = p.parse_args()
    a.fn(a)


if __name__ == "__main__":
    main()
