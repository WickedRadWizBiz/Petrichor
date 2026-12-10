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
GLOB       class G, the global body bank (resynth/body.py); u32 poles P, and if P > 0:
             u32 bands NB, u8 velocity form (0 = rank1, 1 = free4), u8 reference layer (12), u16 stored layers S
             (rank1: 1, the reference layer; free4: 4, layers 4, 8, 12, 16)
             f32 band edges [NB + 1] (Hz; band b is [edge b, edge b+1))
             per pole (10 bytes): f32 frequency (Hz), f32 decay (1/s; 0 for a noise-floor pole), u8 band, u8 kind
               (0 body pole from the pooled fit, 1 seeded undamped-string pole, 2 noise-floor pole)
             u8 stored layer numbers [S] (1-based)
             per anchor in KEYS order, per stored layer, per channel (L, R), per pole: i16 log-magnitude, i16 phase
               (the units and the silent value of STRG; the silent floor is re the anchor's largest class G |A|)
             rank1 only: per anchor in KEYS order, 16 layers x NB: i16 band gain in 0.01 dB (layer-major)
           Amplitudes are absolute, in the anchor's common frame (the strings' time base). Not transposed for unsampled
           keys (plan 2.5). Velocity: rank1 = reference amplitude x 10^(gain(v, band) / 20), the gain linear in dB
           between layer centres, below layer 1: gain(layer 1) + the SFZ gain re its centre (B19); free4 = log-magnitude linear and
           phase by shortest arc between layers 4, 8, 12, 16, below v4: layer 4 x v / v4 down to layer 1's centre,
           below it x the SFZ gain re that centre (B19, as the strings: see KEYS/STRG). Noise-floor poles (kind 2)
           ignore velocity and the band gains: the reference layer's amplitude at every velocity.
STRK       class K, the strike modes (resynth/strike.py); u32 strike modes total M, and if M > 0:
             u8 stored layers S (16 since B6), u8 stored layer numbers [S] (1-based: 1 .. 16), u16 0,
             f32 pre (s: K's clock starts this long before the layer onset; 0.002), f32 delay step (s; 0.00025)
             per anchor in KEYS order (its count is the KEYS strike-mode field), per mode, by delay then frequency
             (10 + S x 8 bytes, 138 for S = 16):
               f32 frequency (Hz), f32 decay (1/s), u8 delay (in delay steps), u8 kind (0 ESPRIT mode of the
               residual, 1 build-up companion of a string partial or, since B6 r2, of a class G pole; information only, the
               renderer treats both alike), then S layers x 2 channels (L, R), layer-major:
               i16 log-magnitude, i16 phase (the units and the silent value of STRG; the silent floor is re the
               anchor's largest class K |A|)
           Mode i of an anchor at velocity v: x_ch(t) = Re A_ch,i(v) exp((-decay_i + j 2 pi f_i)(t - t_i)) for t >= t_i,
           t_i = onset(v) - pre + delay_i x step in the anchor's common frame (onset(v): the KEYS onsets interpolated as
           the strings'), and nothing before t_i. A is the amplitude AT the mode's own start. Velocity (B19, the rule
           of every class): log-magnitude linear and the shortest arc in the common frame between the stored layers'
           centres, |A(v)| = |A_j|^(1-a) |A_j+1|^a, arg A(v) = arg A_j + a (wrap(arg A_j+1 - arg A_j - w dt) + w dt),
           w = 2 pi f_i, dt = onset_j+1 - onset_j (the stored layers' KEYS onsets); below the first stored layer:
           that layer x sfz_gain(v) / sfz_gain(v_first), above the last: the last (model.strike_modes). Not
           transposed (plan 2.5).
RELS       u32 count (0 for now): damper rates, release modes
PEDL       u32 count (0 for now): pedal mode tables, harm* fits
META       u32 length + credit string (UTF-8), then u32 anchors, per anchor in KEYS order:
           u8 key, 3 pad, f32 L/R correlation (layer 10 amplitudes, 0..1), f32 source seconds (the recording length
           the analysis used, so audit_blob can compare parameters to samples)

Deviations from plan 2.8: HEAD/KEYS gained the layer-centre velocities and per-layer onsets (the engine needs them
for the interpolation rule of 2.5), STRG stores the log-magnitude absolutely rather than relative to a per-key peak
(so no offset field is needed), the file has a 8-byte preamble for truncation detection, and the empty later
sections carry a u32 count so they can grow without a version bump. STRK (B6): the stored layers, K's clock
offset and the delay step in its header, a mode kind, the delay in 0.25 ms steps (up to 63.75 ms), and all 16 layers
(the plan said 4; measured too few, see resynth/strike.py); B19: blended as the other classes. GLOB (B5):
27 bands (the gate's third-octave bands to 16 kHz, not 24 to 8 kHz), band gains as i16 in 0.01 dB (soft layers
sit more than 32 dB under the reference, beyond i8 at 0.25 dB), a pole kind (noise-floor poles), and the free4 alternative in the same section.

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
    m.check_fresh()                 # B19: every class fitted on the others as they are now (model.Model.check_fresh)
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
        section("GLOB", build_glob(m, keys)), section("STRK", build_strk(m, keys)),
        section("RELS", struct.pack("<I", 0)), section("PEDL", struct.pack("<I", 0)), section("META", meta)])
    return MAGIC + struct.pack("<I", 8 + len(body)) + body


STRK_STEP = 0.00025


def strk_length(M, S):
    """STRK payload bytes for M modes at S stored layers."""
    return 4 if M == 0 else 4 + 1 + S + 10 + M * (10 + S * 8)


def build_strk(m, keys):
    import numpy as np
    tabs = [m.keys[k].strike for k in keys]
    M = sum(len(t.get("freq", ())) for t in tabs)
    if M == 0:
        assert not m.manifest.get("classes", {}).get("strike"), "manifest says class K is present but it is empty"
        return struct.pack("<I", 0)
    layers = None
    pres = set()
    for k, t in zip(keys, tabs):
        if len(t.get("freq", ())):
            lt = tuple(int(x) for x in t["layers"])
            assert layers is None or lt == layers, "every anchor's class K must store the same layers"
            layers = lt
            pres.add(round(float(m.keys[k].meta.get("strike_pre", 0.002)), 9))
    assert len(pres) == 1, "one K clock offset for every anchor"
    pre = pres.pop()
    out = [struct.pack("<IB", M, len(layers)), bytes(layers), struct.pack("<Hff", 0, pre, STRK_STEP)]
    for t in tabs:
        K = len(t.get("freq", ()))
        if K == 0:
            continue
        steps = np.rint(np.asarray(t["delay"], float) / STRK_STEP)
        assert np.all(np.abs(steps * STRK_STEP - np.asarray(t["delay"], float)) < 1e-9), "delay off the 0.25 ms grid"
        assert steps.min() >= 0 and steps.max() <= 255
        q, ph = quantise(np.asarray(t["amp"]))                     # (S, 2, K)
        lost = np.where(q == SILENT, np.abs(np.asarray(t["amp"])) ** 2, 0.0).sum(axis=(1, 2))
        assert np.all(lost <= 1e-9 * np.maximum((np.abs(np.asarray(t["amp"])) ** 2).sum(axis=(1, 2)), 1e-300)), \
            "the silent floor (re the anchor's K peak) drops a layer's energy: an outsized K amplitude"
        kind = np.asarray(t.get("kind", np.zeros(K)), int)
        for i in range(K):
            out.append(struct.pack("<ffBB", float(t["freq"][i]), float(t["decay"][i]), int(steps[i]), int(kind[i])))
            out.append(np.stack([q[:, :, i], ph[:, :, i]], axis=-1).astype("<i2").tobytes())
    payload = b"".join(out)
    assert len(payload) == strk_length(M, len(layers))
    return payload


def decode_strk(payload, counts):
    """-> None (empty) or dict(layers, pre, step, anchors: [[dict(freq, decay, delay (s), kind, amp: [S][2] of
    (dB or None, rad))]]) with counts[i] modes for anchor i."""
    M = struct.unpack_from("<I", payload, 0)[0]
    if M == 0:
        return None
    S = payload[4]
    layers = list(payload[5:5 + S])
    _z, pre, step = struct.unpack_from("<Hff", payload, 5 + S)
    pos = 5 + S + 10
    assert sum(counts) == M, "KEYS strike counts do not add up to STRK's total"
    rec = 10 + S * 8
    anchors = []
    for c in counts:
        modes = []
        for _i in range(c):
            f, dec, dl, kind = struct.unpack_from("<ffBB", payload, pos)
            vals = struct.unpack_from(f"<{4 * S}h", payload, pos + 10)
            amp = [[(None if vals[4 * l + 2 * ch] == SILENT else vals[4 * l + 2 * ch] * MAG_STEP_DB,
                     vals[4 * l + 2 * ch + 1] * math.pi / 32768.0) for ch in range(2)] for l in range(S)]
            modes.append(dict(freq=f, decay=dec, delay=dl * step, steps=dl, kind=kind, amp=amp))
            pos += rec
        anchors.append(modes)
    return dict(layers=layers, pre=pre, step=step, anchors=anchors)


def verify_strk(data, m):
    """(worst dB, worst degrees, worst relative pole error, modes) of STRK against the model's class K (the delay
    steps must match exactly)."""
    import numpy as np
    sec = parse(data)
    keys = sorted(m.keys)
    counts = [len(m.keys[k].strike.get("freq", ())) for k in keys]
    st = decode_strk(sec["STRK"], counts)
    if st is None:
        assert sum(counts) == 0
        return 0.0, 0.0, 0.0, 0
    wdb = wdeg = wr = 0.0
    for k, modes in zip(keys, st["anchors"]):
        if not modes:
            continue
        t = m.keys[k].strike
        amp = np.asarray(t["amp"])
        peak = np.abs(amp).max()
        assert list(t["layers"]) == st["layers"]
        for i, mo in enumerate(modes):
            wr = max(wr, abs(mo["freq"] / t["freq"][i] - 1), abs(mo["decay"] / t["decay"][i] - 1))
            assert mo["steps"] == int(round(t["delay"][i] / STRK_STEP)), "delay step mismatch"
            assert mo["kind"] == int(t["kind"][i])
            for l in range(len(st["layers"])):
                for ch in range(2):
                    db, ph = mo["amp"][l][ch]
                    ref = amp[l, ch, i]
                    if db is None:
                        assert abs(ref) < peak * 10 ** (SILENT_FLOOR_DB / 20) * (1 + 1e-9)
                        continue
                    wdb = max(wdb, abs(db - 20 * math.log10(abs(ref))))
                    dphi = abs(math.degrees(ph - np.angle(ref)))
                    wdeg = max(wdeg, min(dphi, 360 - dphi))
    return wdb, wdeg, wr, sum(counts)


GLOB_FORMS = ("rank1", "free4")
FREE4_LAYERS = (4, 8, 12, 16)


def glob_layers(form, ref_layer):
    return (ref_layer,) if form == "rank1" else FREE4_LAYERS


def glob_table(km, form, ref, layers):
    """(S, 2, P) the stored class G amplitudes of one anchor: rank1 stores the reference row (KeyModel.body_reference),
    the free forms their layers."""
    import numpy as np
    if form == "rank1":
        return km.body_reference(form, int(ref) - 1)[None]
    return km.body["amp"][np.array(layers) - 1]


def build_glob(m, keys):
    """The GLOB payload (see the module doc) from model.global_modes and each anchor's body fields."""
    import numpy as np
    g = m.global_modes
    if g is None or len(g["freq"]) == 0 or not all("amp" in m.keys[k].body for k in keys):
        assert not m.manifest.get("classes", {}).get("body"), \
            "manifest says class G is present but global.npz or an anchor's G fields are missing"
        return struct.pack("<I", 0)
    P = len(g["freq"])
    form = str(g["velocity"])
    ref = int(g["ref_layer"])
    edges = np.asarray(g["band_edges"], "<f4")
    nb = len(edges) - 1
    layers = glob_layers(form, ref)
    out = [struct.pack("<IIBBH", P, nb, GLOB_FORMS.index(form), ref, len(layers)), edges.tobytes()]
    band = np.asarray(g["band"])
    kind = np.asarray(g["kind"])
    assert band.min() >= 0 and band.max() < nb and kind.max() < 256
    for i in range(P):
        out.append(struct.pack("<ffBB", float(g["freq"][i]), float(g["decay"][i]), int(band[i]), int(kind[i])))
    out.append(bytes(layers))
    for k in keys:
        amp = glob_table(m.keys[k], form, ref, layers)                           # (S, 2, P)
        q, ph = quantise(amp)
        out.append(np.stack([q, ph], axis=-1).astype("<i2").tobytes())         # layer, channel, pole, (mag, phase)
    if form == "rank1":
        for k in keys:
            gd = np.asarray(m.keys[k].body["gain_db"], float)
            assert gd.shape == (LAYERS, nb)
            qg = np.rint(gd / MAG_STEP_DB)
            assert np.abs(qg).max() < 32767, "band gain outside the i16 range"
            out.append(qg.astype("<i2").tobytes())
    return b"".join(out)


def glob_length(P, nb, n_layers, anchors, form):
    """Bytes a GLOB payload with these counts must have (the audit's structural rule)."""
    if P == 0:
        return 4
    n = 12 + 4 * (nb + 1) + 10 * P + n_layers + anchors * n_layers * 2 * P * 4
    if form == 0:
        n += anchors * LAYERS * nb * 2
    return n


def decode_glob(payload, anchors):
    """GLOB -> dict(poles, form, ref_layer, layers, edges, amp[anchor][layer][ch][pole] = (dB or None, rad),
    gain_db[anchor] (16 x NB lists)) or None when empty."""
    P = struct.unpack_from("<I", payload, 0)[0]
    if P == 0:
        return None
    _, nb, form, ref, S = struct.unpack_from("<IIBBH", payload, 0)
    if len(payload) != glob_length(P, nb, S, anchors, form):
        raise ValueError("GLOB length does not match its counts")
    pos = 12
    edges = list(struct.unpack_from(f"<{nb + 1}f", payload, pos))
    pos += 4 * (nb + 1)
    poles = []
    for _ in range(P):
        f, d, b, k = struct.unpack_from("<ffBB", payload, pos)
        poles.append(dict(freq=f, decay=d, band=b, kind=k))
        pos += 10
    layers = list(payload[pos:pos + S])
    pos += S
    amps = []
    for _ in range(anchors):
        vals = struct.unpack_from(f"<{S * 2 * P * 2}h", payload, pos)
        pos += S * 2 * P * 4
        a = [[[None] * P for _ in range(2)] for _ in range(S)]
        for li in range(S):
            for ch in range(2):
                for i in range(P):
                    j = ((li * 2 + ch) * P + i) * 2
                    q, p = vals[j], vals[j + 1]
                    a[li][ch][i] = (None if q == SILENT else q * MAG_STEP_DB, p * math.pi / 32768.0)
        amps.append(a)
    gains = []
    if form == 0:
        for _ in range(anchors):
            vals = struct.unpack_from(f"<{LAYERS * nb}h", payload, pos)
            pos += LAYERS * nb * 2
            gains.append([[vals[l * nb + b] * MAG_STEP_DB for b in range(nb)] for l in range(LAYERS)])
    return dict(poles=poles, form=GLOB_FORMS[form], ref_layer=ref, layers=layers, edges=edges, amp=amps, gain_db=gains)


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


def decode(data, with_glob=False):
    """Decoded tables: {head, anchors: [{key, f1, level_db, onset, modes: [dict]}], credit, glob (decode_glob, only
    `with_glob`: it is large in pure Python)}"""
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
    glob_t = decode_glob(sec["GLOB"], kp) if "GLOB" in sec and with_glob else None
    return dict(head=dict(version=version, layers=layers, anchors=n_anchors, gain=gain, step_db=step, floor_db=floor,
                          centres=centres), anchors=anchors, credit=credit, glob=glob_t)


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
    gw = verify_glob(open(a.blob, "rb").read(), m)
    kw = verify_strk(open(a.blob, "rb").read(), m)
    worst_db, worst_deg = max(worst_db, gw[0], kw[0]), max(worst_deg, gw[1], kw[1])
    worst_rel = max(worst_rel, gw[2], kw[2])
    print(f"verify: {len(d['anchors'])} anchors, worst magnitude error {worst_db:.5f} dB, phase {worst_deg:.5f} deg, "
          f"frequency/decay relative {worst_rel:.2e} (GLOB: {gw[3]} poles, STRK: {kw[3]} modes, delays exact)")
    if worst_db > 0.0051 or worst_deg > 0.0052 or worst_rel > 1e-6:
        sys.exit("verify: quantisation error above spec")


def verify_glob(data, m):
    """(worst dB, worst degrees, worst relative pole error, poles) of GLOB against the model's class G."""
    import numpy as np
    sec = parse(data)
    keys = sorted(m.keys)
    gt = decode_glob(sec["GLOB"], len(keys))
    if gt is None:
        assert m.global_modes is None or len(m.global_modes["freq"]) == 0
        return 0.0, 0.0, 0.0, 0
    g = m.global_modes
    wr = 0.0
    for i, p in enumerate(gt["poles"]):
        wr = max(wr, abs(p["freq"] / g["freq"][i] - 1))
        if g["decay"][i] > 0:
            wr = max(wr, abs(p["decay"] / g["decay"][i] - 1))
        assert p["band"] == g["band"][i] and p["kind"] == g["kind"][i]
    wdb = wdeg = 0.0
    for ai, k in enumerate(keys):
        amp = glob_table(m.keys[k], gt["form"], gt["ref_layer"], gt["layers"])
        peak = np.abs(amp).max()
        for li in range(len(gt["layers"])):
            for ch in range(2):
                for i in range(len(gt["poles"])):
                    db, ph = gt["amp"][ai][li][ch][i]
                    ref = amp[li, ch, i]
                    if db is None:
                        assert abs(ref) < peak * 10 ** (SILENT_FLOOR_DB / 20) * (1 + 1e-9)
                        continue
                    wdb = max(wdb, abs(db - 20 * math.log10(abs(ref))))
                    dphi = abs(math.degrees(ph - np.angle(ref)))
                    wdeg = max(wdeg, min(dphi, 360 - dphi))
        if gt["form"] == "rank1":
            wdb = max(wdb, float(np.max(np.abs(np.array(gt["gain_db"][ai]) - m.keys[k].body["gain_db"]))))
    return wdb, wdeg, wr, len(gt["poles"])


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
