#!/usr/bin/env python3
"""
Offline "sampler" that plays an events file from the Salamander Grand Piano V3 recordings by the SFZ's own
rules. It exists ONLY to give the blind A/B page (Tools/abtest) a recording to compare against; the instrument
never plays recordings and nothing here is part of it.

    python3 Tools/abtest/sfz_reference.py <events.txt> <seconds> <out.wav> [--samples DIR]

Same events file and the same first three arguments as `PetrichorRender --events`: one line per note,
`time_s key velocity duration_s` (note-off after duration_s), `#` starts a comment. DIR defaults to
/home/user/sfzinstruments/salamandergrandpiano (override with --samples or $SALAMANDER).

SFZ rules followed (read from the instrument's Data/region.txt, Data/tune_nat.txt, Data/hammer.txt and the .sfz):
  * region by key: lokey..hikey, sample pitch_keycenter; the played sample is transposed by resampling
    (polyphase, rational ratio) by (key - pitch_keycenter) semitones plus the region's tune (cents, Natural tuning);
  * velocity layer by the LAYER ranges (lovel..hivel; LAYER_RANGES from Tools/hybrid/analyse_salamander.py), no
    interpolation between layers;
  * amplitude: amp_veltrack = 27 % (the default 100 % moved by amp_veltrack_oncc99 = -100 at cc99 = 0.73), applied as
    40 log10(v/127) * 0.27 dB; the master volume is left alone (the page matches loudness anyway);
  * note-off: the voice is released over the region's ampeg_release (3 s or 4 s on the undamped treble regions,
    otherwise 0) plus 2 s * cc72 (0.5) = 1 s, as a straight line in dB (to -72 dB, then cut);
  * the release sample rel<key-20> starts at note-off at -37 dB, minus rt_decay 2 dB per second the key was held,
    with amp_veltrack 82 % of the note-on velocity (hammer-noise CC left at its default, i.e. unity);
  * note_polyphony = 1 with off_time = 0.5: striking a key that still sounds fades the old voice over 0.5 s.

Skipped (documented, not hidden): the sustain pedal and its pedalD/pedalU noises, the string-resonance (harm*)
release samples, the retuned keyswitch (Natural is used), sample offset (cc98 = 0), pan and cc7 (centre, master
level normalised by the page), the veltrack curve shape, and sample-accurate ARIA envelope curves.

As a module: render(events, seconds, samples_dir) -> (stereo float64 array [n, 2] at 48 kHz, info), where
info["noise_floor_rms"] is the median RMS (linear) of the quietest 50 ms windows at the tail of the played sample
files, which the page builder uses to place the shared fade-out.
"""

import os
import re
import sys
from fractions import Fraction
from functools import lru_cache

import numpy as np
import soundfile as sf
from scipy import signal

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "hybrid"))
from analyse_salamander import LAYER_RANGES, note_key  # noqa: E402

FS = 48000
DEFAULT_SAMPLES = os.environ.get("SALAMANDER", "/home/user/sfzinstruments/salamandergrandpiano")
AMP_VELTRACK = 0.27
REL_VELTRACK = 0.82
REL_VOLUME_DB = -37.0
REL_RT_DECAY_DB_S = 2.0
CC72_RELEASE = 2.0 * 0.5       # ampeg_release_oncc72 = 2 at cc72 = 0.5
OFF_TIME = 0.5
RELEASE_FLOOR_DB = -72.0


def parse_events(path):
    ev = []
    with open(path) as f:
        for line in f:
            line = line.strip()
            if not line or line.startswith("#"):
                continue
            t, k, v, d = line.split()[:4]
            ev.append((float(t), int(k), int(v), float(d)))
    return ev


def layer_of(velocity):
    for i, (lo, hi) in enumerate(LAYER_RANGES):
        if lo <= velocity <= hi:
            return i + 1
    return len(LAYER_RANGES)


@lru_cache(maxsize=None)
def regions(root):
    """[(lokey, hikey, keycenter, name, tune_cents, release_s)] from Data/region.txt and Data/tune_nat.txt."""
    tune = {m.group(1): float(m.group(2))
            for m in re.finditer(r"#define \$TUNE(\d+)\s+(-?[\d.]+)", open(os.path.join(root, "Data/tune_nat.txt")).read())}
    out = []
    for line in open(os.path.join(root, "Data/region.txt")):
        if not line.startswith("<region>"):
            continue
        g = lambda key: re.search(key + r"=(\S+)", line)
        lab = g("region_label").group(1)
        rel = g("ampeg_release")
        out.append((int(g("lokey").group(1)), int(g("hikey").group(1)), int(g("pitch_keycenter").group(1)),
                    re.match(r"(.+?)\$VEL", g("sample").group(1)).group(1), tune.get(lab, 0.0),
                    (float(rel.group(1)) if rel else 0.0) + CC72_RELEASE))
    return out


@lru_cache(maxsize=128)
def load(path):
    x, fs = sf.read(path, dtype="float64", always_2d=True)
    assert fs == FS, path
    return x


def noise_floor_rms(x):
    """RMS of the quietest 50 ms windows (10th percentile) in the last 1.5 s of a mono mix."""
    m = x.mean(axis=1)[-int(1.5 * FS):]
    w = int(0.05 * FS)
    n = len(m) // w
    r = np.sqrt((m[:n * w].reshape(n, w) ** 2).mean(axis=1))
    return float(np.percentile(r, 10))


def transposed(x, semitones, need):
    """First `need` output samples of x played `semitones` higher (resampling), as float64 [need, 2]."""
    ratio = 2.0 ** (semitones / 12.0)
    if abs(ratio - 1.0) < 1e-9:
        return x[:need]
    frac = Fraction(1.0 / ratio).limit_denominator(4000)    # output rate / input rate
    src = x[: int(need * ratio) + 4096]
    y = signal.resample_poly(src, frac.numerator, frac.denominator, axis=0)
    return y[:need]


def db_ramp(n, seconds):
    """Linear-in-dB release gain over `seconds`, as n samples (zero beyond the end)."""
    t = np.arange(n) / FS
    g = 10.0 ** (RELEASE_FLOOR_DB * np.minimum(t / max(seconds, 1e-6), 1.0) / 20.0)
    g[t >= seconds] = 0.0
    return g


def veltrack_gain(v, vt):
    return 10.0 ** (40.0 * np.log10(max(v, 1) / 127.0) * vt / 20.0)


def render(events, seconds, samples_dir=DEFAULT_SAMPLES):
    n = int(round(seconds * FS))
    out = np.zeros((n, 2))
    regs = regions(samples_dir)
    floors = []
    sd = os.path.join(samples_dir, "Samples")
    voices = {}                                   # key -> (start_sample, gain_curve_applied_end) for polyphony cut
    order = sorted(events, key=lambda e: e[0])
    for (t, key, vel, dur) in order:
        reg = next((r for r in regs if r[0] <= key <= r[1]), None)
        if reg is None:
            continue
        lo, hi, kc, name, tune, rel_s = reg
        x = load(os.path.join(sd, f"{name}v{layer_of(vel)}.flac"))
        floors.append(noise_floor_rms(x))
        start = int(round(t * FS))
        off = int(round((t + dur) * FS))
        if start >= n:
            continue
        # sample played from `start`, held until `off`, then released
        need = min(n - start, off - start + int((rel_s + 0.05) * FS))
        y = transposed(x, (key - kc) + tune / 100.0, need)
        g = np.ones(len(y))
        held = max(min(off - start, len(y)), 0)
        if held < len(y):
            g[held:] = db_ramp(len(y) - held, rel_s)
        # a voice already sounding on this key is cut over off_time (note_polyphony = 1)
        prev = voices.get(key)
        if prev is not None:
            ps, py, pg = prev
            fade = db_ramp(max(0, len(py) - (start - ps)), OFF_TIME)
            seg = slice(start, min(n, ps + len(py)))
            cutlen = seg.stop - seg.start
            if cutlen > 0:
                out[seg] -= (py * pg[:, None])[start - ps:start - ps + cutlen] * (1.0 - fade[:cutlen])[:, None]
        yy = y * g[:, None] * veltrack_gain(vel, AMP_VELTRACK)
        out[start:start + len(yy)] += yy
        voices[key] = (start, y * veltrack_gain(vel, AMP_VELTRACK), g)
        # release sample
        relpath = os.path.join(sd, f"rel{key - 20}.flac")
        if off < n and os.path.exists(relpath):
            r = load(relpath)
            held_s = max(dur, 0.0)
            gain_db = REL_VOLUME_DB - REL_RT_DECAY_DB_S * held_s + 40.0 * np.log10(max(vel, 1) / 127.0) * REL_VELTRACK
            seg = r[: n - off]
            out[off:off + len(seg)] += seg * 10.0 ** (gain_db / 20.0)
    info = {"noise_floor_rms": float(np.median(floors)) if floors else 0.0}
    return out, info


def main(argv):
    if len(argv) < 4 or argv[1].startswith("-"):
        print(__doc__)
        return 2
    samples = DEFAULT_SAMPLES
    if "--samples" in argv:
        i = argv.index("--samples")
        samples = argv[i + 1]
        del argv[i:i + 2]
    out, _ = render(parse_events(argv[1]), float(argv[2]), samples)
    sf.write(argv[3], out, FS, subtype="PCM_24")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
