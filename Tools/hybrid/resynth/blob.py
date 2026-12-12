"""
Writes the engine blob Source/DSP/Data/piano_model.bin from a model directory (plan 2.8) and decodes it back.

    python3 Tools/hybrid/resynth/blob.py write [--model-dir build-analysis/model] [--out Source/DSP/Data/piano_model.bin]
    python3 Tools/hybrid/resynth/blob.py dump  [--blob ...] [--keys A0 C4 D#5] [--text]    # decoded tables
    python3 Tools/hybrid/resynth/blob.py verify [--model-dir ...] [--blob ...]             # blob vs the npz (quantisation)
    python3 Tools/hybrid/resynth/blob.py splice [--blob in.bin] [--model-dir M] [--out out.bin] [--sections XFAD ...]
                                                                       # new RELS/PEDL/HARM/XFAD (default: all four)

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
RELS       class R at the key (resynth/release.py, <model-dir>/release/release.npz); u32 keys K (0: empty), and if K > 0:
             u8 first key (21), u8 first undamped key (90: no damper from here up), u8 extra decays E, u8 0,
             f32 damper split (Hz), f32 volume (dB, the SFZ's -37), f32 release amp_veltrack (0.82), f32 note
             amp_veltrack (0.73), f32 age decay (dB per second of note age, the SFZ's rt_decay 2), f32 start step (s,
             256 / 48000), f32 extra decays [E] (1/s)
             per key, ascending from the first (16 bytes): f32 damper rate below the split (1/s), f32 above (1/s; both
               0 from the first undamped key), u32 global atoms, u16 local modes, u16 source ms (the length of the
               rel<n> recording the table was fitted to, floored to whole ms: audit_blob's 2 % rule)
             global atoms, per key in order (12 bytes): u16 GLOB pole index, u8 start (start steps), u8 extra (0: none,
               i: extra decays [i - 1]), then L, R: i16 log-magnitude, i16 phase (STRG's units; silent floor re the key's
               largest release |A|, global and local together)
             local modes, per key in order (18 bytes): f32 frequency (Hz), f32 decay (1/s), u16 start (start steps),
               then L, R: i16 log-magnitude, i16 phase
           A key's release noise: x_ch(t) = sum Re A exp((-decay - extra + j 2 pi f)(t - t_s)), t >= t_s, t_s = start x
           step after the release: a global atom without an extra decay rings on its GLOB pole (added to the shared
           bank's state); one with an extra decay is played as its own mode on that pole's frequency, at the pole's
           decay + extra (the engine's transient pool); a local mode is its own pole.
           A is in recording units at full scale (rel<n> as recorded), at the atom's own start. The engine's level is
           the SFZ's: 10^(volume / 20) x (1 - vt_rel (1 - (v / 127)^2)) / (1 - vt_note (1 - (v / 127)^2)) (the notes
           play without the SFZ's note veltrack) x 10^(-age decay x note age / 20).
PEDL       the sustain pedal's own sound (resynth/pedal.py, <model-dir>/release/pedal.npz); u32 tables T (0: empty), and if
             T > 0: f32 start step (s), then per table (12 bytes): u8 kind (0 down, 1 up), u8 variant (1, 2), u16 modes
             N, f32 volume (dB: the SFZ's -20 down, -19 up), f32 source seconds (the recording's length: audit_blob's
             2 % rule), then per table in order, N modes as RELS's local modes
HARM       the release string resonance (B18; resynth/harm.py, <model-dir>/release/harm.npz): the SFZ's harm{L,S,V3}
           recordings per 3-key zone as modal tables; u32 tables T (0: empty), and if T > 0:
             f32 start step (s, 512 / 48000), f32 note amp_veltrack (0.73), u8 extra decays E, 3 x u8 0,
             f32 extra decays [E] (1/s)
             per table (24 bytes): u8 set (0 harmL, 1 harmS, 2 harmV3), u8 zone (its anchor key), u8 lokey, u8 hikey,
               u8 lovel, u8 hivel (the SFZ's region: the table plays at the release of a key and velocity inside),
               u16 source ms (the recording's length, floored: audit_blob's 2 % rule), f32 volume (dB), f32
               amp_veltrack, f32 rt_decay (dB per second of note age), u16 global atoms, u16 local modes
             global atoms, per table in order (12 bytes, RELS's form; start in this section's steps)
             local modes, per table in order (18 bytes, RELS's form)
           A table's sound is RELS's x_ch(t) from the release; its level the SFZ's for the region: 10^(volume / 20) x
           (1 - vt (1 - (v / 127)^2)) / (1 - vt_note (1 - (v / 127)^2)) x 10^(-rt_decay x note age / 20).
XFAD       the crossfade's band Grams (B20 round 3; resynth/xfade.py, <model-dir>/xfade/xfade.npz); u32 anchors A (0:
           empty), and if A > 0 (the KEYS anchors): u8 pairs (15), u8 windows (2), u8 bands (27, the crossfade bands
           of model.xf_band), u8 0, f32 window seconds (0.5), f32 band 0's lower edge (Hz, 31.25), then per anchor in
           KEYS order, per pair j (layers j and j + 1, 0-based), per window (0: from layer j's onset, 1: from layer
           j + 1's), per band (6 bytes): i16 Gaa, i16 Gbb (10 log10 of the layer's power in the band over the window,
           in 0.01 dB; -32768: no atoms in the band), i16 Gab / sqrt(Gaa Gbb) in units of 1 / 32767
           The powers (recording units^2 x s) are the band's coherent ones, as the strict velocity test measures
           band power: both channels, a Hann window of the given length from the window's start, every string, class
           G (but noise floor) and strike mode of the layer whose frequency lies in the band, cross terms included
           (xfade.py's docstring has the closed form). The renderers solve the crossfade's weights from them
           (model.KeyModel.crossfade). Parameters of the model, not of a recording: about 160 bytes per anchor x layer.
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
RELS/PEDL (B11): the plan's "per-key amplitudes on the global poles + at most 16 local modes" for the release noise, with
a start time per atom and an optional extra decay (the bank's mid-range poles ring for seconds, the release noise
there for a tenth of that); the damper's two rates per key; the SFZ's level rule in the header. A key's table (16 +
12 atoms + 18 local modes, bytes) stays under 2 % of its rel<n> recording, like an anchor's. No time series.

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
TAGS = ("HEAD", "KEYS", "STRG", "GLOB", "STRK", "RELS", "PEDL", "HARM", "XFAD", "META")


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
    silent = (a < floor) | (a == 0)
    audible = q[~silent]
    assert audible.size == 0 or (audible.min() > -32767 - 1 and audible.max() < 32767), "amplitude outside the i16 log range"
    q = np.where(silent, SILENT, q).astype(np.int16)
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
        section("RELS", build_rels(model_dir, m)), section("PEDL", build_pedl(model_dir)),
        section("HARM", build_harm(model_dir, m)), section("XFAD", build_xfad(model_dir, keys, m)),
        section("META", meta)])
    return MAGIC + struct.pack("<I", 8 + len(body)) + body


# --- the crossfade's band Grams (B20 round 3) ------------------------------------------------------------------------
XFAD_HEADER = 16
XFAD_RECORD = 6


def build_xfad(model_dir, keys, m=None):
    """XFAD from <model_dir>/xfade/xfade.npz for the anchors `keys` (in KEYS order); every anchor's table must have
    been made from the anchor as it is in the model directory (its inputs digest), else run resynth/xfade.py."""
    import numpy as np
    sys.path.insert(0, os.path.dirname(HERE))
    from resynth import model as rmodel
    from resynth import xfade
    path = xfade.table_path(model_dir)
    assert os.path.exists(path), f"no {path}: run Tools/hybrid/resynth/xfade.py --model-dir {model_dir}"
    z = np.load(path, allow_pickle=False)
    assert [int(k) for k in z["keys"]] == [int(k) for k in keys], f"{path}: other anchors than the blob's"
    if m is None:
        m = rmodel.Model.load(model_dir)
    for i, k in enumerate(keys):
        assert str(z["inputs"][i]) == xfade.inputs_digest(m.keys[int(k)], m.global_modes), \
            f"{path}: key {k}'s table was made from another fit (rerun resynth/xfade.py)"
    gram = np.asarray(z["gram"], "<i2")
    assert gram.shape == (len(keys), xfade.PAIRS, xfade.WINDOWS, rmodel.XF_BANDS, 3), gram.shape
    head = struct.pack("<IBBBBff", len(keys), xfade.PAIRS, xfade.WINDOWS, rmodel.XF_BANDS, 0, float(xfade.L),
                       float(rmodel.XF_BAND_LOW))
    return head + gram.tobytes()


def decode_xfad(payload):
    """{anchors, pairs, windows, bands, seconds, band_low, gram: flat list of (i16, i16, i16)}; raises ValueError
    unless the payload is exactly its records."""
    count = struct.unpack_from("<I", payload, 0)[0]
    if count == 0:
        if len(payload) != 4:
            raise ValueError("XFAD: empty table with a payload")
        return dict(anchors=0, gram=[])
    _c, pairs, windows, bands, _z, seconds, low = struct.unpack_from("<IBBBBff", payload, 0)
    n = count * pairs * windows * bands
    if len(payload) != XFAD_HEADER + n * XFAD_RECORD:
        raise ValueError(f"XFAD: {len(payload)} bytes, its records account for {XFAD_HEADER + n * XFAD_RECORD}")
    vals = struct.unpack_from(f"<{3 * n}h", payload, XFAD_HEADER)
    return dict(anchors=count, pairs=pairs, windows=windows, bands=bands, seconds=seconds, band_low=low,
                gram=[vals[3 * i:3 * i + 3] for i in range(n)])


def verify_xfad(data, model_dir):
    """Number of records of XFAD equal to <model_dir>/xfade/xfade.npz (exact: both are the quantised table)."""
    import numpy as np
    sys.path.insert(0, os.path.dirname(HERE))
    from resynth import xfade
    sec = parse(data)
    if "XFAD" not in sec:
        return 0
    d = decode_xfad(sec["XFAD"])
    z = np.load(xfade.table_path(model_dir), allow_pickle=False)
    ref = np.asarray(z["gram"], np.int64).reshape(-1, 3)
    got = np.asarray(d["gram"], np.int64).reshape(-1, 3)
    assert got.shape == ref.shape and np.array_equal(got, ref), "XFAD differs from the model directory's table"
    return len(got)


# --- class R (B11): the release and the pedal ----------------------------------------------------------------------
RELS_HEADER = 32
PEDL_TABLE_RECORD = 12
RELS_KEY_RECORD = 16
RELS_ATOM_RECORD = 12
RELS_LOCAL_RECORD = 18
RELS_FS = 48000.0                      # the analysis rate: the step fields are stored in seconds


def release_dir(model_dir):
    return os.path.join(model_dir, "release")


def _amp_records(amp):
    """(J, 2) complex -> per row bytes L (mag, phase), R (mag, phase), quantised with one silent floor for the set."""
    import numpy as np
    amp = np.asarray(amp).reshape(-1, 2)
    q, ph = quantise(amp)
    return [np.stack([q[j], ph[j]], axis=-1).astype("<i2").tobytes() for j in range(len(amp))]


def build_rels(model_dir, m=None, glob_poles=None):
    """The RELS payload from <model-dir>/release/release.npz (empty when absent). The atoms name GLOB poles by index:
    the poles they were fitted on (stored in the npz) must be the ones GLOB holds, else the release must be refitted."""
    import numpy as np
    path = os.path.join(release_dir(model_dir), "release.npz")
    if not os.path.exists(path):
        return struct.pack("<I", 0)
    z = np.load(path, allow_pickle=False)
    if glob_poles is None:
        g = m.global_modes if m is not None else None
        glob_poles = None if g is None else (np.asarray(g["freq"], float), np.asarray(g["decay"], float))
    gp = np.asarray(z["g_pole"], int)
    if len(gp):
        assert glob_poles is not None, "release.npz has global atoms but the model has no class G"
        gf, gd = glob_poles
        assert gp.max() < len(gf), "release.npz names GLOB poles the model does not have: rerun resynth/release.py"
        assert np.allclose(gf[gp], z["g_pole_freq"], rtol=1e-6) and np.allclose(gd[gp], z["g_pole_decay"], rtol=1e-6), \
            "release.npz was fitted on other GLOB poles: rerun resynth/release.py on this model"
    first = int(z["first_key"])
    rates = np.asarray(z["damper_rates"], float)
    K = rates.shape[0]
    extras = [float(e) for e in np.asarray(z["extra_decays"])]
    g_off, l_off = np.asarray(z["g_offset"]), np.asarray(z["l_offset"])
    assert len(g_off) == K + 1 and len(l_off) == K + 1
    out = [struct.pack("<IBBBB6f", K, first, int(z["first_undamped_key"]), len(extras), 0,
                       float(z["damper_split_hz"]), float(z["rel_volume_db"]), float(z["rel_veltrack"]),
                       float(z["note_veltrack"]), float(z["rel_age_db_per_s"]), float(z["step"]) / RELS_FS),
           struct.pack(f"<{len(extras)}f", *extras)]
    for i in range(K):
        ng, nl = int(g_off[i + 1] - g_off[i]), int(l_off[i + 1] - l_off[i])
        assert nl < 65536
        ms = int(z["rel_ms"][i]) if "rel_ms" in z.files else 0
        assert 0 <= ms < 65536
        out.append(struct.pack("<ffIHH", float(rates[i, 0]), float(rates[i, 1]), ng, nl, ms))
    ga, la = np.asarray(z["g_amp"]).reshape(-1, 2), np.asarray(z["l_amp"]).reshape(-1, 2)
    gq, ge = np.asarray(z["g_q"], int), np.asarray(z["g_extra"], float)
    lq = np.asarray(z["l_q"], int)
    atoms, locs = [], []
    for i in range(K):
        a0, a1, b0, b1 = int(g_off[i]), int(g_off[i + 1]), int(l_off[i]), int(l_off[i + 1])
        assert np.all(np.diff(gq[a0:a1]) >= 0), "a key's atoms must be in start order (the engine walks them so)"
        if a1 == a0 and b1 == b0:
            continue
        recs = _amp_records(np.concatenate([ga[a0:a1], la[b0:b1]], axis=0))     # one silent floor per key
        for j in range(a1 - a0):
            e = ge[a0 + j]
            ei = 0 if e == 0 else 1 + int(np.argmin([abs(x - e) for x in extras]))
            assert (ei == 0 or abs(extras[ei - 1] - e) < 1e-9) and 0 <= gq[a0 + j] < 256
            atoms.append(struct.pack("<HBB", int(gp[a0 + j]), int(gq[a0 + j]), ei) + recs[j])
        for j in range(b1 - b0):
            assert 0 <= lq[b0 + j] < 65536
            locs.append(struct.pack("<ffH", float(z["l_freq"][b0 + j]), float(z["l_decay"][b0 + j]), int(lq[b0 + j]))
                        + recs[a1 - a0 + j])
    payload = b"".join(out + atoms + locs)
    assert len(payload) == rels_length(K, len(extras), len(atoms), len(locs))
    return payload


def rels_length(K, E, atoms, locals_):
    return 4 if K == 0 else RELS_HEADER + 4 * E + RELS_KEY_RECORD * K + RELS_ATOM_RECORD * atoms + RELS_LOCAL_RECORD * locals_


def build_pedl(model_dir):
    """The PEDL payload from <model-dir>/release/pedal.npz (empty when absent)."""
    import numpy as np
    path = os.path.join(release_dir(model_dir), "pedal.npz")
    if not os.path.exists(path):
        return struct.pack("<I", 0)
    z = np.load(path, allow_pickle=False)
    names = [str(n) for n in z["names"]]
    heads, tabs = [], []
    for name in names:
        kind = {"D": 0, "U": 1}[name[5]]
        variant = int(name[6:])
        f, d, q, amp = (np.asarray(z[f"{name}_{k}"]) for k in ("freq", "decay", "q", "amp"))
        n = len(f)
        assert n < 65536
        seconds = float(z[f"{name}_seconds"]) if f"{name}_seconds" in z.files else 0.0
        heads.append(struct.pack("<BBHff", kind, variant, n, float(z["volume_db_D" if kind == 0 else "volume_db_U"]), seconds))
        recs = _amp_records(amp)
        for j in range(n):
            assert 0 <= int(q[j]) < 65536
            tabs.append(struct.pack("<ffH", float(f[j]), float(d[j]), int(q[j])) + recs[j])
    return struct.pack("<If", len(names), float(z["step"]) / RELS_FS) + b"".join(heads + tabs)


def pedl_length(T, modes):
    return 4 if T == 0 else 8 + PEDL_TABLE_RECORD * T + RELS_LOCAL_RECORD * modes


def _amp_at(payload, at):
    v = struct.unpack_from("<4h", payload, at)
    return [(None if v[2 * c] == SILENT else v[2 * c] * MAG_STEP_DB, v[2 * c + 1] * math.pi / 32768.0) for c in range(2)]


def decode_rels(payload):
    """RELS -> None (empty) or dict(first_key, first_undamped, split, volume_db, rel_veltrack, note_veltrack,
    age_db_per_s, step, extras, keys: [dict(damp_lo, damp_hi, atoms: [dict(pole, start, extra, amp)],
    local: [dict(freq, decay, start, amp)])]) with amp = [(dB or None, rad)] x (L, R)."""
    K = struct.unpack_from("<I", payload, 0)[0]
    if K == 0:
        if len(payload) != 4:
            raise ValueError("empty RELS must be 4 bytes")
        return None
    first, undamped, E, _z = struct.unpack_from("<BBBB", payload, 4)
    split, vol, vtr, vtn, age, step = struct.unpack_from("<6f", payload, 8)
    extras = list(struct.unpack_from(f"<{E}f", payload, RELS_HEADER))
    pos = RELS_HEADER + 4 * E
    keys = []
    for _ in range(K):
        lo, hi, ng, nl, ms = struct.unpack_from("<ffIHH", payload, pos)
        keys.append(dict(damp_lo=lo, damp_hi=hi, n_atoms=ng, n_local=nl, source_ms=ms))
        pos += RELS_KEY_RECORD
    if len(payload) != rels_length(K, E, sum(k["n_atoms"] for k in keys), sum(k["n_local"] for k in keys)):
        raise ValueError("RELS length does not match its counts")
    for k in keys:
        k["atoms"] = []
        for _ in range(k["n_atoms"]):
            pole, st, ei = struct.unpack_from("<HBB", payload, pos)
            if ei > E:
                raise ValueError("RELS atom names an extra decay the header does not hold")
            k["atoms"].append(dict(pole=pole, start=st, extra=0.0 if ei == 0 else extras[ei - 1], amp=_amp_at(payload, pos + 4)))
            pos += RELS_ATOM_RECORD
    for k in keys:
        k["local"] = []
        for _ in range(k["n_local"]):
            f, d, st = struct.unpack_from("<ffH", payload, pos)
            k["local"].append(dict(freq=f, decay=d, start=st, amp=_amp_at(payload, pos + 10)))
            pos += RELS_LOCAL_RECORD
    return dict(first_key=first, first_undamped=undamped, split=split, volume_db=vol, rel_veltrack=vtr,
                note_veltrack=vtn, age_db_per_s=age, step=step, extras=extras, keys=keys)


def decode_pedl(payload):
    """PEDL -> None (empty) or dict(step, tables: [dict(kind, variant, volume_db, seconds, modes: [dict(freq, decay, start,
    amp)])])."""
    T = struct.unpack_from("<I", payload, 0)[0]
    if T == 0:
        if len(payload) != 4:
            raise ValueError("empty PEDL must be 4 bytes")
        return None
    step = struct.unpack_from("<f", payload, 4)[0]
    pos, tabs = 8, []
    for _ in range(T):
        kind, variant, n, vol, seconds = struct.unpack_from("<BBHff", payload, pos)
        tabs.append(dict(kind=kind, variant=variant, n=n, volume_db=vol, seconds=seconds, modes=[]))
        pos += PEDL_TABLE_RECORD
    if len(payload) != pedl_length(T, sum(t["n"] for t in tabs)):
        raise ValueError("PEDL length does not match its counts")
    for t in tabs:
        for _ in range(t["n"]):
            f, d, st = struct.unpack_from("<ffH", payload, pos)
            t["modes"].append(dict(freq=f, decay=d, start=st, amp=_amp_at(payload, pos + 10)))
            pos += RELS_LOCAL_RECORD
    return dict(step=step, tables=tabs)


def verify_release(data, model_dir):
    """(worst dB, worst degrees, atoms + modes) of RELS and PEDL against release.npz / pedal.npz."""
    import numpy as np
    sec = parse(data)
    worst = [0.0, 0.0]

    def cmp(dec, ref, peak):
        for c in range(2):
            db, ph = dec[c]
            if db is None:
                assert abs(ref[c]) < peak * 10 ** (SILENT_FLOOR_DB / 20) * (1 + 1e-9) or ref[c] == 0
                continue
            worst[0] = max(worst[0], abs(db - 20 * math.log10(abs(ref[c]))))
            dphi = abs(math.degrees(ph - np.angle(ref[c])))
            worst[1] = max(worst[1], min(dphi, 360 - dphi))

    count = 0
    rp = os.path.join(release_dir(model_dir), "release.npz")
    r = decode_rels(sec["RELS"]) if "RELS" in sec else None
    # The release data of a model directory is <model-dir>/release/ (release.py, pedal.py and harm.py write it; level_cal.py
    # copies it): a blob that holds RELS or PEDL tables must find its source there, or the check fails instead of passing blind.
    if not os.path.exists(rp):
        assert r is None or not r["keys"], f"RELS holds {len(r['keys'])} keys but {rp} does not exist"
    if os.path.exists(rp):
        assert r is not None, "release.npz present but RELS empty"
        z = np.load(rp, allow_pickle=False)
        ga, la = np.asarray(z["g_amp"]).reshape(-1, 2), np.asarray(z["l_amp"]).reshape(-1, 2)
        go, lo = np.asarray(z["g_offset"]), np.asarray(z["l_offset"])
        for i, k in enumerate(r["keys"]):
            amp = np.concatenate([ga[go[i]:go[i + 1]], la[lo[i]:lo[i + 1]]], axis=0)
            peak = np.abs(amp).max() if amp.size else 1.0
            assert abs(k["damp_lo"] - z["damper_rates"][i, 0]) <= 1e-5 * max(1.0, z["damper_rates"][i, 0])
            for j, a in enumerate(k["atoms"]):
                assert a["pole"] == int(z["g_pole"][go[i] + j]) and a["start"] == int(z["g_q"][go[i] + j])
                cmp(a["amp"], ga[go[i] + j], peak)
            for j, a in enumerate(k["local"]):
                cmp(a["amp"], la[lo[i] + j], peak)
            count += len(k["atoms"]) + len(k["local"])
    pp = os.path.join(release_dir(model_dir), "pedal.npz")
    pd = decode_pedl(sec["PEDL"]) if "PEDL" in sec else None
    if not os.path.exists(pp):
        assert pd is None or not pd["tables"], f"PEDL holds {len(pd['tables'])} tables but {pp} does not exist"
    if os.path.exists(pp):
        assert pd is not None, "pedal.npz present but PEDL empty"
        z = np.load(pp, allow_pickle=False)
        for t, name in zip(pd["tables"], [str(n) for n in z["names"]]):
            amp = np.asarray(z[f"{name}_amp"]).reshape(-1, 2)
            peak = np.abs(amp).max()
            for j, mo in enumerate(t["modes"]):
                cmp(mo["amp"], amp[j], peak)
            count += len(t["modes"])
    return worst[0], worst[1], count


# --- class R (B18): the release string resonance -------------------------------------------------------------------
HARM_HEADER = 16
HARM_TABLE_RECORD = 24
HARM_SETS = ("L", "S", "V3")


def build_harm(model_dir, m=None, glob_poles=None):
    """The HARM payload from <model-dir>/release/harm.npz (empty when absent); its atoms name GLOB poles, checked
    against the model's (or the given) poles as RELS's are."""
    import numpy as np
    path = os.path.join(release_dir(model_dir), "harm.npz")
    if not os.path.exists(path):
        return struct.pack("<I", 0)
    z = np.load(path, allow_pickle=False)
    if glob_poles is None:
        g = m.global_modes if m is not None else None
        glob_poles = None if g is None else (np.asarray(g["freq"], float), np.asarray(g["decay"], float))
    gp = np.asarray(z["g_pole"], int)
    if len(gp):
        assert glob_poles is not None, "harm.npz has global atoms but the model has no class G"
        gf, gd = glob_poles
        assert gp.max() < len(gf), "harm.npz names GLOB poles the model does not have: rerun resynth/harm.py"
        assert np.allclose(gf[gp], z["g_pole_freq"], rtol=1e-6) and np.allclose(gd[gp], z["g_pole_decay"], rtol=1e-6), \
            "harm.npz was fitted on other GLOB poles: rerun resynth/harm.py on this model"
    T = len(z["zone"])
    extras = [float(e) for e in np.asarray(z["extra_decays"])]
    g_off, l_off = np.asarray(z["g_offset"]), np.asarray(z["l_offset"])
    assert len(g_off) == T + 1 and len(l_off) == T + 1
    out = [struct.pack("<IffB3x", T, float(z["step"]) / RELS_FS, float(z["note_veltrack"]), len(extras)),
           struct.pack(f"<{len(extras)}f", *extras)]
    for i in range(T):
        ng, nl = int(g_off[i + 1] - g_off[i]), int(l_off[i + 1] - l_off[i])
        ms = int(z["source_ms"][i])
        assert ng < 65536 and nl < 65536 and 0 <= ms < 65536
        out.append(struct.pack("<BBBBBBHfffHH", int(z["set"][i]), int(z["zone"][i]), int(z["lokey"][i]), int(z["hikey"][i]),
                               int(z["lovel"][i]), int(z["hivel"][i]), ms, float(z["volume_db"][i]), float(z["veltrack"][i]),
                               float(z["rt_decay"][i]), ng, nl))
    ga, la = np.asarray(z["g_amp"]).reshape(-1, 2), np.asarray(z["l_amp"]).reshape(-1, 2)
    gq, ge, lq = np.asarray(z["g_q"], int), np.asarray(z["g_extra"], float), np.asarray(z["l_q"], int)
    atoms, locs = [], []
    for i in range(T):
        a0, a1, b0, b1 = int(g_off[i]), int(g_off[i + 1]), int(l_off[i]), int(l_off[i + 1])
        assert np.all(np.diff(gq[a0:a1]) >= 0), "a table's atoms must be in start order (the engine walks them so)"
        if a1 == a0 and b1 == b0:
            continue
        recs = _amp_records(np.concatenate([ga[a0:a1], la[b0:b1]], axis=0))     # one silent floor per table
        for j in range(a1 - a0):
            e = ge[a0 + j]
            ei = 0 if e == 0 else 1 + int(np.argmin([abs(x - e) for x in extras]))
            assert (ei == 0 or abs(extras[ei - 1] - e) < 1e-9) and 0 <= gq[a0 + j] < 256
            atoms.append(struct.pack("<HBB", int(gp[a0 + j]), int(gq[a0 + j]), ei) + recs[j])
        for j in range(b1 - b0):
            assert 0 <= lq[b0 + j] < 65536
            locs.append(struct.pack("<ffH", float(z["l_freq"][b0 + j]), float(z["l_decay"][b0 + j]), int(lq[b0 + j]))
                        + recs[a1 - a0 + j])
    payload = b"".join(out + atoms + locs)
    assert len(payload) == harm_length(T, len(extras), len(atoms), len(locs))
    return payload


def harm_length(T, E, atoms, locals_):
    return 4 if T == 0 else HARM_HEADER + 4 * E + HARM_TABLE_RECORD * T + RELS_ATOM_RECORD * atoms + RELS_LOCAL_RECORD * locals_


def harm_table_bytes(t):
    """A table's own bytes (its record, atoms and local modes): what audit_blob holds against its recording."""
    return HARM_TABLE_RECORD + RELS_ATOM_RECORD * len(t["atoms"]) + RELS_LOCAL_RECORD * len(t["local"])


def decode_harm(payload):
    """HARM -> None (empty) or dict(step, note_veltrack, extras, tables: [dict(set, zone, lokey, hikey, lovel, hivel,
    source_ms, volume_db, veltrack, rt_decay, atoms: [dict(pole, start, extra, amp)], local: [dict(freq, decay, start,
    amp)])]) with amp = [(dB or None, rad)] x (L, R)."""
    T = struct.unpack_from("<I", payload, 0)[0]
    if T == 0:
        if len(payload) != 4:
            raise ValueError("empty HARM must be 4 bytes")
        return None
    step, vtn, E = struct.unpack_from("<ffB", payload, 4)
    extras = list(struct.unpack_from(f"<{E}f", payload, HARM_HEADER))
    pos, tabs = HARM_HEADER + 4 * E, []
    for _ in range(T):
        st, zone, lok, hik, lov, hiv, ms, vol, vt, rt, ng, nl = struct.unpack_from("<BBBBBBHfffHH", payload, pos)
        if st >= len(HARM_SETS):
            raise ValueError("HARM table of an unknown set")
        tabs.append(dict(set=HARM_SETS[st], zone=zone, lokey=lok, hikey=hik, lovel=lov, hivel=hiv, source_ms=ms,
                         volume_db=vol, veltrack=vt, rt_decay=rt, n_atoms=ng, n_local=nl))
        pos += HARM_TABLE_RECORD
    if len(payload) != harm_length(T, E, sum(t["n_atoms"] for t in tabs), sum(t["n_local"] for t in tabs)):
        raise ValueError("HARM length does not match its counts")
    for t in tabs:
        t["atoms"] = []
        for _ in range(t["n_atoms"]):
            pole, st, ei = struct.unpack_from("<HBB", payload, pos)
            if ei > E:
                raise ValueError("HARM atom names an extra decay the header does not hold")
            t["atoms"].append(dict(pole=pole, start=st, extra=0.0 if ei == 0 else extras[ei - 1], amp=_amp_at(payload, pos + 4)))
            pos += RELS_ATOM_RECORD
    for t in tabs:
        t["local"] = []
        for _ in range(t["n_local"]):
            f, d, st = struct.unpack_from("<ffH", payload, pos)
            t["local"].append(dict(freq=f, decay=d, start=st, amp=_amp_at(payload, pos + 10)))
            pos += RELS_LOCAL_RECORD
    return dict(step=step, note_veltrack=vtn, extras=extras, tables=tabs)


def verify_harm(data, model_dir):
    """(worst dB, worst degrees, atoms + modes) of HARM against harm.npz."""
    import numpy as np
    sec = parse(data)
    h = decode_harm(sec["HARM"]) if "HARM" in sec else None
    path = os.path.join(release_dir(model_dir), "harm.npz")
    if not os.path.exists(path):
        assert h is None, "HARM holds tables but the model directory has no harm.npz"
        return 0.0, 0.0, 0
    assert h is not None, "harm.npz present but HARM empty"
    z = np.load(path, allow_pickle=False)
    ga, la = np.asarray(z["g_amp"]).reshape(-1, 2), np.asarray(z["l_amp"]).reshape(-1, 2)
    go, lo = np.asarray(z["g_offset"]), np.asarray(z["l_offset"])
    worst, count = [0.0, 0.0], 0
    for i, t in enumerate(h["tables"]):
        assert t["zone"] == int(z["zone"][i]) and t["source_ms"] == int(z["source_ms"][i])
        amp = np.concatenate([ga[go[i]:go[i + 1]], la[lo[i]:lo[i + 1]]], axis=0)
        peak = np.abs(amp).max() if amp.size else 1.0
        for j, a in enumerate(t["atoms"]):
            assert a["pole"] == int(z["g_pole"][go[i] + j]) and a["start"] == int(z["g_q"][go[i] + j])
        refs = [(a, ga[go[i] + j]) for j, a in enumerate(t["atoms"])] + [(a, la[lo[i] + j]) for j, a in enumerate(t["local"])]
        for a, ref in refs:
            for c in range(2):
                db, ph = a["amp"][c]
                if db is None:
                    assert abs(ref[c]) < peak * 10 ** (SILENT_FLOOR_DB / 20) * (1 + 1e-9) or ref[c] == 0
                    continue
                worst[0] = max(worst[0], abs(db - 20 * math.log10(abs(ref[c]))))
                dphi = abs(math.degrees(ph - np.angle(ref[c])))
                worst[1] = max(worst[1], min(dphi, 360 - dphi))
        count += len(refs)
    return worst[0], worst[1], count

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
    rw = verify_release(open(a.blob, "rb").read(), a.model_dir)
    worst_db, worst_deg = max(worst_db, rw[0]), max(worst_deg, rw[1])
    hw = verify_harm(open(a.blob, "rb").read(), a.model_dir)
    worst_db, worst_deg = max(worst_db, hw[0]), max(worst_deg, hw[1])
    xw = verify_xfad(open(a.blob, "rb").read(), a.model_dir)
    assert d["credit"] == CREDIT, f"META credit is {d['credit']!r}"
    present = set(parse(open(a.blob, "rb").read()))
    print("verify: sections compared with " + a.model_dir + ": " + " ".join(t for t in TAGS if t in present)
          + f" (META: the credit {CREDIT!r}); release data read from {release_dir(a.model_dir)}")
    print(f"verify: {len(d['anchors'])} anchors, worst magnitude error {worst_db:.5f} dB, phase {worst_deg:.5f} deg, "
          f"frequency/decay relative {worst_rel:.2e} (GLOB: {gw[3]} poles, STRK: {kw[3]} modes, delays exact; "
          f"RELS + PEDL: {rw[2]} atoms and modes, HARM: {hw[2]}, XFAD: {xw} band records exact)")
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


def cmd_splice(a):
    """Replace RELS, PEDL and HARM of an existing blob with the ones built from a model directory's release/, and XFAD
    with its xfade/ table (the S/G/K sections and their counts are kept byte for byte; the atoms are checked against
    the blob's own GLOB poles, the Grams against the anchors' digests, which must be the blob's anchors)."""
    import numpy as np
    data = open(a.blob, "rb").read()
    sec = parse(data)
    order = [t for t, _n in sections(data)]
    anchors = struct.unpack_from("<I", sec["KEYS"], 0)[0]
    P = struct.unpack_from("<I", sec["GLOB"], 0)[0] if "GLOB" in sec else 0
    poles = None
    if P > 0:
        nb = struct.unpack_from("<I", sec["GLOB"], 4)[0]
        at = 12 + 4 * (nb + 1)
        vals = [struct.unpack_from("<ff", sec["GLOB"], at + 10 * i) for i in range(P)]
        poles = (np.array([v[0] for v in vals], float), np.array([v[1] for v in vals], float))
    want = set(a.sections)
    if "RELS" in want:
        sec["RELS"] = build_rels(a.model_dir, glob_poles=poles)
    if "PEDL" in want:
        sec["PEDL"] = build_pedl(a.model_dir)
    if "HARM" in want:
        sec["HARM"] = build_harm(a.model_dir, glob_poles=poles)
    if "XFAD" in want:
        keys = [sec["KEYS"][4 + KEY_RECORD * i] for i in range(anchors)]
        sec["XFAD"] = build_xfad(a.model_dir, keys)
    for t in [t for t in ("RELS", "PEDL", "HARM", "XFAD") if t in sec]:
        if t not in order:
            order.insert(order.index("META") if "META" in order else len(order), t)
    body = b"".join(section(t, sec[t]) for t in order)
    blob = MAGIC + struct.pack("<I", 8 + len(body)) + body
    with open(a.out, "wb") as f:
        f.write(blob)
    print(f"spliced {a.out}: {len(blob)} bytes ({anchors} anchors, {P} GLOB poles kept), sections "
          + ", ".join(f"{t} {n}" for t, n in sections(blob)))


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
    sp = sub.add_parser("splice")
    sp.add_argument("--blob", default=DEFAULT_BLOB)
    sp.add_argument("--model-dir", default=DEFAULT_MODEL)
    sp.add_argument("--out", default=DEFAULT_BLOB)
    sp.add_argument("--sections", nargs="+", default=["RELS", "PEDL", "HARM", "XFAD"],
                    choices=["RELS", "PEDL", "HARM", "XFAD"], help="the sections to replace (the rest is kept byte for byte)")
    sp.set_defaults(fn=cmd_splice)
    a = p.parse_args()
    a.fn(a)


if __name__ == "__main__":
    main()
