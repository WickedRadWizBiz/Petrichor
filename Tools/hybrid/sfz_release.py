#!/usr/bin/env python3
"""
The Salamander SFZ's release protocol, rendered from the recordings (plan 2.6, item B18): what the sampler plays
after a key comes up, in the recordings' units (the note at its recorded level).

    python3 Tools/hybrid/sfz_release.py <key> <velocity> <hold_s> <seconds> <out.wav> [--parts note rel harm v3]
                                        [--samples DIR] [--pre S]

writes <seconds> of stereo audio from `pre` seconds before the release on (default 0: from the release), 48 kHz,
float WAV. A key is played as the sampler plays it (Salamander Grand Piano V3.sfz with its Data/*.txt, and sfizz's
rules for the opcodes, read from sfizz's source: ADSREnvelope.cpp, RegionStateful.cpp, Synth.cpp, ModMatrix.cpp):

  note   the key's zone sample at its velocity layer ({note}v{layer}.flac, lovel/hivel of Data/notes.txt), from file
         sample 0 (offset_oncc98 is 0 at the default CC98 = 0), at unit gain, held `hold_s` and then faded by the
         amplitude EG's release: every sample after the release the gain is multiplied by exp(-9 / (T fs))
         (sfizz secondsToExpRate: -78.2 dB at T), until it reaches 1e-4 (config::egReleaseThreshold), then a linear
         fade to 0 over 50 ms (egTransitionTime). T = the region's ampeg_release (default 0.001 s; 3 for keys 89-94
         and 4 from key 95, Data/region.txt) + ampeg_release_oncc72 2 x CC72 0.5 (set_hdcc72) = 1.001 s below key 89
         (the CC modifier adds to the region's value: EGDescription::getRelease).
  rel    rel<key - 20>.flac (Data/hammer.txt, trigger=release), from file sample 0 at the release.
  harm   the key's zone of the release string resonances (Data/str_res.txt, trigger=release): harmL from velocity 45,
         harmS below, each group's volume, amp_veltrack and rt_decay.
  v3     harmV3 of the zone (its own polyphony group 5, no velocity limits: it plays at every release).

Level: the sampler's gain for a region is 10^(volume / 20) x (1 - vt (1 - (v / 127)^2)) (sfizz velocityCurve; the
release-triggered regions take the note-on velocity, Synth::hdNoteOff) x 10^(-rt_decay x age / 20) for the
release-triggered regions (RegionStateful baseVolumedB; age = the time from note-on to note-off). The notes' own
amp_veltrack is 100 - 27 = 73 % (amp_veltrack_oncc99 -100 on curve 2 at CC99 0.73), and Piano I plays the recorded
layers without it, so every region here is divided by the notes' factor: the note itself plays at unit gain, as
recorded, which is how the engine plays it. The master levels (amplitude_oncc7, pan, the STR_RES / HAMMER CC
amplitudes at their defaults: 0.5 x 200 % = 100 %) are common to every region and cancel.

The hold time is sample-exact: the release falls on sample round(hold_s x 48000) of the note's file, as the
engine's --events renders it (note-on at a sample, note-off hold_s later). Needs numpy and soundfile.
"""

import argparse
import math
import os
import sys

import numpy as np
import soundfile as sf

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from resynth import io as rio      # noqa: E402

FS = 48000
NOTE_VELTRACK = 0.73                 # 100 % - 27 % (amp_veltrack_oncc99 = -100, curve 2 = 1 - x, CC99 = 0.73)
RELEASE_CC_SECONDS = 2.0 * 0.5       # ampeg_release_oncc72 = 2 at CC72 = 0.5 (set_hdcc72)
EG_RELEASE_DEFAULT = 0.001           # sfizz Default::egRelease
EG_RELEASE_THRESHOLD = 1.0e-4        # sfizz config::egReleaseThreshold
EG_TRANSITION_S = 50.0e-3            # sfizz config::egTransitionTime
EG_MIN_SECONDS = 6.0e-3              # sfizz secondsToExpRate's floor (Default::offTime)

# Data/hammer.txt
REL = dict(volume=-37.0, veltrack=0.82, rt_decay=2.0)
# Data/str_res.txt: (lokey, hikey, volume dB, amp_veltrack, rt_decay dB/s) per group; zones are 3 keys wide around
# the anchors A0 .. D#6 (the first is 21-22).
HARM_L = [(21, 28, -4.0, 0.94, 6.0), (29, 37, -4.0, 0.94, 7.0), (38, 49, -4.0, 0.90, 8.0), (50, 88, -4.0, 0.90, 9.0)]
HARM_S = [(21, 43, 0.0, 0.95, 7.0), (44, 88, 0.0, 0.90, 7.0)]
HARM_V3 = [(21, 88, 0.0, 0.96, 2.0)]
HARM_LOVEL = 45                      # harmL lovel=45, harmS hivel=44
FIRST_HARM_KEY, LAST_HARM_KEY = 21, 88
NAMES = ("C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B")


def note_name(key):
    return f"{NAMES[key % 12]}{key // 12 - 1}"


def zone_centre(key):
    """The pitch_keycenter of the key's zone in Data/notes.txt (21-22 -> 21, then every 3 keys, 107-108 -> 108)."""
    if key <= 22:
        return 21
    if key >= 107:
        return 108
    return 24 + 3 * int(round((key - 24) / 3.0))


def layer_of(velocity):
    for i, (lo, hi) in enumerate(rio.LAYER_RANGES):
        if lo <= velocity <= hi:
            return i + 1
    raise ValueError(f"velocity {velocity} outside 1..127")


def release_seconds(key):
    """The note region's amplitude-EG release time T (s): its ampeg_release plus the CC72 modifier."""
    region = 4.0 if key >= 95 else 3.0 if key >= 89 else EG_RELEASE_DEFAULT
    return region + RELEASE_CC_SECONDS


def release_envelope(key, n):
    """n samples of the amplitude EG from the release on: r^1, r^2, ... (sfizz multiplies before it outputs),
    then the 50 ms linear fade from the last value above the threshold."""
    T = max(EG_MIN_SECONDS, release_seconds(key))
    lr = -9.0 / (T * FS)
    k = np.arange(1, n + 1)
    env = np.exp(lr * k)
    below = np.flatnonzero(env <= EG_RELEASE_THRESHOLD)
    if len(below):
        j = int(below[0])
        last = env[j - 1] if j > 0 else 1.0
        step = max(EG_RELEASE_THRESHOLD, last) / (FS * EG_TRANSITION_S)
        fade = last - step * np.arange(1, n - j + 1)
        env[j:] = np.maximum(fade, 0.0)
    return env


def veltrack_gain(vt, velocity):
    v = velocity / 127.0
    return 1.0 - vt * (1.0 - v * v)


def group_of(table, key):
    for lo, hi, vol, vt, rt in table:
        if lo <= key <= hi:
            return vol, vt, rt
    return None


def harm_zone(key):
    """The harm* zone's anchor note of a key (the same 3-key zones as the notes), or None above the last zone."""
    if not FIRST_HARM_KEY <= key <= LAST_HARM_KEY:
        return None
    return note_name(zone_centre(key))


def rule_gain(volume_db, veltrack, rt_decay, velocity, hold_s):
    """A release-triggered region's gain relative to the note's (the note plays at unit gain)."""
    return (10.0 ** (volume_db / 20.0) * veltrack_gain(veltrack, velocity) / veltrack_gain(NOTE_VELTRACK, velocity)
            * 10.0 ** (-rt_decay * hold_s / 20.0))


def harm_regions(key, velocity, hold_s):
    """[(file stem, gain)] of the release string resonances the sampler plays for this release."""
    zone = harm_zone(key)
    if zone is None:
        return []
    out = []
    table, st = (HARM_L, "L") if velocity >= HARM_LOVEL else (HARM_S, "S")
    vol, vt, rt = group_of(table, key)
    out.append((f"harm{st}{zone}", rule_gain(vol, vt, rt, velocity, hold_s)))
    vol, vt, rt = group_of(HARM_V3, key)
    out.append((f"harmV3{zone}", rule_gain(vol, vt, rt, velocity, hold_s)))
    return out


def load(samples, stem):
    x, fs = sf.read(os.path.join(samples, stem + ".flac"), dtype="float64", always_2d=True)
    assert fs == FS and x.shape[1] == 2, stem
    return x


def place(out, x, at):
    """Adds x into out from sample `at` (either may be cut)."""
    if at >= len(out):
        return
    lo = max(0, -at)
    n = min(len(x) - lo, len(out) - max(at, 0))
    if n > 0:
        out[max(at, 0):max(at, 0) + n] += x[lo:lo + n]


def render(samples, key, velocity, hold_s, seconds, parts=("note", "rel", "harm", "v3"), pre_s=0.0):
    """(n, 2) float64: the sampler's output from pre_s before the release on, for `seconds`."""
    n = int(round(seconds * FS))
    rel_at = int(round(hold_s * FS))                 # the release, in note-file samples
    start = rel_at - int(round(pre_s * FS))          # the first output sample, in note-file samples
    out = np.zeros((n, 2))
    if "note" in parts:
        centre = zone_centre(key)
        if centre != key:
            raise ValueError(f"key {key} is not a zone centre ({centre}): the note part is only rendered untransposed")
        x = load(samples, f"{note_name(key)}v{layer_of(velocity)}")
        g = np.ones(len(x))
        if rel_at < len(x):
            g[rel_at:] = release_envelope(key, len(x) - rel_at)
        place(out, x * g[:, None], -start)
    if "rel" in parts and 21 <= key <= 108:
        place(out, load(samples, f"rel{key - 20}") * rule_gain(REL["volume"], REL["veltrack"], REL["rt_decay"],
                                                                 velocity, hold_s), rel_at - start)
    for stem, gain in harm_regions(key, velocity, hold_s):
        if ("harm" in parts and not stem.startswith("harmV3")) or ("v3" in parts and stem.startswith("harmV3")):
            place(out, load(samples, stem) * gain, rel_at - start)
    return out


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[1])
    ap.add_argument("key", type=int)
    ap.add_argument("velocity", type=int)
    ap.add_argument("hold", type=float, help="seconds from note-on to note-off")
    ap.add_argument("seconds", type=float)
    ap.add_argument("out")
    ap.add_argument("--parts", nargs="*", default=["note", "rel", "harm", "v3"])
    ap.add_argument("--samples", default=rio.DEFAULT_SAMPLES)
    ap.add_argument("--pre", type=float, default=0.0, help="seconds before the release to start at")
    a = ap.parse_args()
    y = render(a.samples, a.key, a.velocity, a.hold, a.seconds, tuple(a.parts), a.pre)
    sf.write(a.out, y.astype(np.float32), FS, subtype="FLOAT")
    for stem, gain in harm_regions(a.key, a.velocity, a.hold):
        print(f"{stem}: {20 * math.log10(gain):+.2f} dB re the note")
    print(f"rel{a.key - 20}: {20 * math.log10(rule_gain(REL['volume'], REL['veltrack'], REL['rt_decay'], a.velocity, a.hold)):+.2f} dB; "
          f"note release T = {release_seconds(a.key):.3f} s")


if __name__ == "__main__":
    main()
