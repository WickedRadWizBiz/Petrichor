#!/usr/bin/env python3
"""
Builds the blind A/B listening page out/petrichor-abtest.html ("which one is the recording?").

    python3 Tools/abtest/build_abtest.py [--lite] [--inline] [--seed 20261210]
        [--renderer build-engine/PetrichorRender] [--baseline-renderer build-baseline/PetrichorRender]
        [--samples /home/user/sfzinstruments/salamandergrandpiano] [--out out]

Output (default): out/petrichor-abtest.html plus the stimuli as out/abtest/<id>.flac (the page loads them by
relative URL, so serve out/ over http, e.g. `python3 -m http.server -d out`, a browser blocks file:// fetches).
--inline embeds every stimulus as base64 in the one HTML file (opens from disk, larger). --lite builds
out/petrichor-abtest-lite.html: 8 notes at one velocity, 1 passage, fewer controls, at most 8 MB inline.
out/ is git-ignored; the Salamander audio is never committed. Deterministic given --seed.

Stimuli (research/piano-resynthesis.md section 4; plans/piano-i-resynthesis.md B15):
  real pairs   the 8 gate keys (A0 C2 F#3 C4 A4 D#5 C6 A7) at the centres of velocity layers 6 and 13 (3 s), and the
               3 passages in Tools/abtest/passages/ (6.5 to 9.5 s): recording vs the synthesis renderer;
  control 1    recording vs the BASELINE engine (build-baseline/PetrichorRender, via --note), expected to be detected;
  control 2    the identical recording twice (chance).
The controls use other keys, so a recording never appears in two different pairs. The recording is played from the
SFZ's rules by Tools/abtest/sfz_reference.py (for this page only, never for the instrument).

Per pair (all measured on the final 48 kHz 16-bit data, see abaudio.py):
  * onset aligned: onset = first sample above -40 dB re peak after a 16 Hz high-pass; both clips are cut so the onset
    sits 5 ms after the start (difference 0 to 1 sample), a 2 ms fade-in removes the cut click;
  * equal length; both faded out together over 0.3 s starting where the recording's 100 ms RMS envelope comes within
    10 dB of its own noise floor after the last note-on (else 0.3 s before the end of the nominal length), and the clip
    ends there. This hides the recordings' hiss, which would otherwise identify them (the page says so);
  * loudness matched to the recording by ITU-R BS.1770-4 integrated loudness (K-weighted, gated), within 0.1 dB, both
    then scaled together to -23 LUFS (or lower if the peak would pass -0.5 dBFS);
  * 16-bit FLAC, file names and ids are random from the seed; nothing in the page names the role of a stimulus (the
    answer key is scrambled and read only when the results are computed).
"""

import argparse
import base64
import hashlib
import json
import os
import random
import shlex
import subprocess
import sys
import tempfile

import numpy as np
import soundfile as sf

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, "..", ".."))
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.join(ROOT, "Tools", "hybrid"))
import abaudio  # noqa: E402
import sfz_reference as sfz  # noqa: E402
from analyse_salamander import LAYER_RANGES, note_key  # noqa: E402

FS = 48000
PRE = int(0.005 * FS)            # onset sits 5 ms after the clip start
FADE_IN = int(0.002 * FS)
FADE_OUT = 0.3
TARGET_LUFS = -23.0
PEAK_LIMIT = 10 ** (-0.5 / 20)

GATE_KEYS = ["A0", "C2", "F#3", "C4", "A4", "D#5", "C6", "A7"]
GATE_LAYERS = [6, 13]
PASSAGES = [("chords", 9.5), ("bass_melody", 8.0), ("treble_run", 6.5)]
# (key, layer) of the control stimuli: other keys than the gate's so no recording appears twice.
BASE_CONTROLS = [("F#1", 9), ("A2", 4), ("F#4", 11), ("F#5", 7), ("F#6", 14), ("D#7", 5)]
SAME_CONTROLS = [("C3", 8), ("D#4", 12), ("A5", 3), ("E7", 10)]

LABELS = ["real pairs (recording against the new synthesis)",
          "control: recording against the earlier synthesis (should be heard)",
          "control: the same recording twice (chance)"]


def layer_velocity(layer):
    return int(0.5 * sum(LAYER_RANGES[layer - 1]))


def key_number(name):
    return note_key(name)


def spec_note(key, layer, length=3.0):
    k, v = key_number(key), layer_velocity(layer)
    return {"events": [(0.0, k, v, 10.0)], "length": length, "note": (k, v), "name": f"{key} L{layer}"}


def spec_passage(name, length):
    return {"events": sfz.parse_events(os.path.join(HERE, "passages", name + ".txt")), "length": length,
            "note": None, "name": name}


def stimuli_plan(lite):
    """[(category, spec)] with category 0 = real pair, 1 = baseline control, 2 = identical control."""
    plan = []
    if lite:
        for key in GATE_KEYS:
            plan.append((0, spec_note(key, 6, 2.5)))
        plan.append((0, spec_passage("chords", 6.5)))
        for key, layer in BASE_CONTROLS[:3]:
            plan.append((1, spec_note(key, layer, 2.5)))
        for key, layer in SAME_CONTROLS[:2]:
            plan.append((2, spec_note(key, layer, 2.5)))
        return plan, {0: 4, 1: 2, 2: 2}
    for key in GATE_KEYS:
        for layer in GATE_LAYERS:
            plan.append((0, spec_note(key, layer)))
    for name, length in PASSAGES:
        plan.append((0, spec_passage(name, length)))
    for key, layer in BASE_CONTROLS:
        plan.append((1, spec_note(key, layer)))
    for key, layer in SAME_CONTROLS:
        plan.append((2, spec_note(key, layer)))
    return plan, {0: 2, 1: 1, 2: 1}


# ---------------------------------------------------------------------------------------------- rendering
def run(cmd):
    r = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    if r.returncode != 0:
        raise RuntimeError(f"{' '.join(cmd)} failed:\n{r.stderr}")


def render_synth(renderer, spec, seconds, wav, baseline):
    if baseline:                                   # the baseline build has no --events: a single held note
        k, v = spec["note"]
        run(shlex.split(renderer) + ["--note", str(k), str(v), f"{seconds:.3f}", wav])
    else:
        ev = wav + ".events.txt"
        with open(ev, "w") as f:
            for t, k, v, d in spec["events"]:
                f.write(f"{t:.4f} {k} {v} {d:.4f}\n")
        run(shlex.split(renderer) + ["--events", ev, f"{seconds:.3f}", wav])
    x, fs = sf.read(wav, dtype="float64", always_2d=True)
    assert fs == FS and x.shape[1] == 2
    return x


def cut(x, onset, n):
    start = onset - PRE
    seg = np.zeros((n, 2))
    lo = max(start, 0)
    take = x[lo:lo + n - (lo - start)]
    seg[lo - start:lo - start + len(take)] = take
    return seg


def fade_start_seconds(rec, spec, floor_rms):
    """Seconds from the clip start at which the shared fade-out begins."""
    L = spec["length"]
    t_env, env = abaudio.envelope_db(rec)
    t_env = t_env + 0.05                                         # window centre
    t0 = min(e[0] for e in spec["events"])
    t_last = PRE / FS + max(e[0] for e in spec["events"]) - t0
    floor_db = 20 * np.log10(max(floor_rms, 1e-9)) + 10.0
    ok = np.where((t_env > t_last + 0.1) & (env <= floor_db))[0]
    t = t_env[ok[0]] if len(ok) else L
    return float(max(min(t, L - FADE_OUT), min(1.0, L - FADE_OUT)))


def shift(x, d):
    """x moved d samples later (d < 0: earlier), zero filled, same length."""
    y = np.zeros_like(x)
    if d >= 0:
        y[d:] = x[:len(x) - d]
    else:
        y[:len(x) + d] = x[-d:]
    return y


def process_pair(spec, synth, baseline_flag, samples):
    """Returns (recording clip, other clip or None), final-length float arrays, aligned and loudness matched."""
    L = spec["length"]
    rec_full, info = sfz.render(spec["events"], L + 0.5, samples)
    n = int(round(L * FS))
    rec = cut(rec_full, abaudio.onset_index(rec_full), n)
    n_out = int(round((fade_start_seconds(rec, spec, info["noise_floor_rms"]) + FADE_OUT) * FS))
    nf = int(round(FADE_OUT * FS))
    fade = np.ones(n_out)
    fade[-nf:] = 0.5 * (1 + np.cos(np.pi * np.arange(nf) / nf))
    fade_in = np.ones(n_out)
    fade_in[:FADE_IN] = 0.5 * (1 - np.cos(np.pi * np.arange(FADE_IN) / FADE_IN))
    rec = rec[:n_out] * fade[:, None]
    other = None
    if synth is not None:
        with tempfile.TemporaryDirectory() as td:
            x = render_synth(synth, spec, L + 0.5, os.path.join(td, "s.wav"), baseline_flag)
        other = cut(x, abaudio.onset_index(x), n)[:n_out] * fade[:, None]
        for _ in range(6):            # onset of the final clips (peak of the cut clip), to the sample
            d = abaudio.onset_index(rec) - abaudio.onset_index(other)
            if d == 0:
                break
            other = shift(other, d)
        assert d == 0, "onset alignment did not converge"
    rec = rec * fade_in[:, None]
    if other is not None:
        other = other * fade_in[:, None]
    # Level: BS.1770 gating makes loudness non-linear in gain for quiet clips, so match at the final level. The
    # recording goes to the target, the other clip is matched to it, and both are lowered together if a peak passes
    # the limit (then matched again); repeated until both conditions hold.
    rec = rec * 10 ** ((TARGET_LUFS - abaudio.loudness_lufs(rec)) / 20)
    for _ in range(12):
        if other is not None:
            for _ in range(4):
                other = other * 10 ** ((abaudio.loudness_lufs(rec) - abaudio.loudness_lufs(other)) / 20)
        peak = max(abs(rec).max(), abs(other).max() if other is not None else 0.0)
        if peak <= PEAK_LIMIT:
            break
        rec = rec * (PEAK_LIMIT / peak)
        if other is not None:
            other = other * (PEAK_LIMIT / peak)
    return rec, other


def write_flac(path, x):
    sf.write(path, np.clip(x, -1, 1), FS, subtype="PCM_16", format="FLAC")


# ------------------------------------------------------------------------------------------------- scrambling
def hash32(text):
    h = 0x811c9dc5
    for ch in text:
        h = ((h ^ ord(ch)) * 0x01000193) & 0xFFFFFFFF
    return h


def mulberry32(a):
    """Same generator as page.js (state advances per call); yields floats in [0, 1)."""
    while True:
        a = (a + 0x6D2B79F5) & 0xFFFFFFFF
        t = ((a ^ (a >> 15)) * (1 | a)) & 0xFFFFFFFF
        t = ((t + (((t ^ (t >> 7)) * (61 | t)) & 0xFFFFFFFF)) & 0xFFFFFFFF) ^ t
        yield ((t ^ (t >> 14)) & 0xFFFFFFFF) / 4294967296.0


def scramble(obj, token):
    """JSON of the answer key XOR a mulberry32 keystream seeded from the build token (obscuring, not secret)."""
    data = json.dumps(obj, separators=(",", ":")).encode()
    rng = mulberry32(hash32("key:" + token))
    return base64.b64encode(bytes(b ^ int(next(rng) * 256) for b in data)).decode()


# ------------------------------------------------------------------------------------------------------ build
def build(args):
    rng = random.Random(args.seed)
    plan, reps = stimuli_plan(args.lite)
    out = os.path.abspath(args.out)
    sub = "abtest-lite" if args.lite else "abtest"
    page_name = "petrichor-abtest-lite.html" if args.lite else "petrichor-abtest.html"
    os.makedirs(out, exist_ok=True)
    if not args.inline:
        os.makedirs(os.path.join(out, sub), exist_ok=True)
        for f in os.listdir(os.path.join(out, sub)):
            os.remove(os.path.join(out, sub, f))

    used = set()

    def new_id():
        while True:
            s = "%010x" % rng.getrandbits(40)
            if s not in used:
                used.add(s)
                return s

    stim = {}                        # id -> (n frames, flac bytes)
    pairs = []
    for cat, spec in plan:
        sys.stderr.write(f"  {['real', 'baseline', 'same'][cat]:9s} {spec['name']}\n")
        if cat == 0:
            rec, other = process_pair(spec, args.renderer, False, args.samples)
        elif cat == 1:
            rec, other = process_pair(spec, args.baseline_renderer, True, args.samples)
        else:
            rec, other = process_pair(spec, None, False, args.samples)
        ids = []
        for clip in ([rec, other] if other is not None else [rec]):
            sid = new_id()
            path = os.path.join(tempfile.gettempdir(), f"abt_{os.getpid()}_{sid}.flac")
            write_flac(path, clip)
            stim[sid] = (len(clip), open(path, "rb").read())
            os.remove(path)
            ids.append(sid)
        rec_id = ids[0]
        other_id = ids[1] if other is not None else ids[0]
        x, y = (rec_id, other_id) if rng.random() < 0.5 else (other_id, rec_id)
        pairs.append({"x": x, "y": y, "c": cat, "r": rec_id if cat < 2 else None})

    order = list(range(len(pairs)))
    rng.shuffle(order)
    pairs = [pairs[i] for i in order]
    key = [{"c": p["c"], "r": p["r"]} for p in pairs]
    token = "%08x" % rng.getrandbits(32)
    trials = [i for i, p in enumerate(pairs) for _ in range(reps[p["c"]])]
    build_id = hashlib.sha256((token + ",".join(sorted(stim))).encode()).hexdigest()[:8]

    ids_sorted = sorted(stim, key=lambda s: hashlib.sha256((token + s).encode()).hexdigest())
    manifest = {
        "build": build_id,
        "token": token,
        "stimuli": [{"id": s, "n": stim[s][0], "src": None if args.inline else f"{sub}/{s}.flac"} for s in ids_sorted],
        "pairs": [{"x": p["x"], "y": p["y"]} for p in pairs],
        "trials": trials,
        "key": scramble({"pairs": key, "labels": LABELS}, token),
        "fs": FS,
    }
    html = open(os.path.join(HERE, "page.html")).read()
    js = open(os.path.join(HERE, "page.js")).read()
    blocks = []
    if args.inline:
        for s in ids_sorted:
            blocks.append(f'<script type="text/plain" id="a-{s}">{base64.b64encode(stim[s][1]).decode()}</script>')
    else:
        for s in ids_sorted:
            with open(os.path.join(out, sub, f"{s}.flac"), "wb") as f:
                f.write(stim[s][1])
    html = html.replace("<!--MANIFEST-->", '<script type="application/json" id="manifest">'
                        + json.dumps(manifest, separators=(",", ":")) + "</script>\n" + "\n".join(blocks))
    html = html.replace("<!--SCRIPT-->", "<script>\n" + js + "\n</script>")
    html = html.replace("{{LITE}}", "Lite build. " if args.lite else "")
    page = os.path.join(out, page_name)
    with open(page, "w") as f:
        f.write(html)
    total = os.path.getsize(page)
    if not args.inline:
        total += sum(len(v[1]) for v in stim.values())
    print(f"built {page}: {len(plan)} pairs ({len(stim)} clips), {len(trials)} trials, page {os.path.getsize(page)/1e6:.2f} MB, "
          f"with stimuli {total/1e6:.2f} MB, build {build_id}")
    return page


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--lite", action="store_true")
    ap.add_argument("--inline", action="store_true")
    ap.add_argument("--seed", type=int, default=20261210)
    ap.add_argument("--renderer", default=os.path.join(ROOT, "build-engine", "PetrichorRender"))
    ap.add_argument("--baseline-renderer", default=os.path.join(ROOT, "build-baseline", "PetrichorRender"))
    ap.add_argument("--samples", default=sfz.DEFAULT_SAMPLES)
    ap.add_argument("--out", default=os.path.join(ROOT, "out"))
    build(ap.parse_args())


if __name__ == "__main__":
    main()
