#!/usr/bin/env python3
"""
Null tests of the engine's Piano I (plan items B8 and B9), the scripted final authority for them:

  Piano I   the engine's bare note (PetrichorRender --note <key> <vel> 4 <wav> 0 0 0.7 1 -12: weather
            and sympathetic strings off, stereo width as recorded, the engine settled at these settings rather than
            gliding from the factory master level over the first ~50 ms, the master 12 dB down so a loud attack
            stays under its soft knee) divided by Piano I's global gain (PetrichorRender --model-gain) and the
            master's, against the Python reference renderer on the same model: render_model.py's own renderer
            (resynth.model.Model.render), called here in float, so the reference is never clipped (a fitted
            attack can exceed full scale in recording units: A7 at V=124 peaks at 2.5 with the 30-key model,
            C2 and D#5 at 1.2, and render_model.py's WAV writer clips at 1). Aligned by an integer number of
            samples (cross-correlation), nothing else; the residual is the energy ratio over the whole render,
            both channels: must be <= -40 dB.
            --classes full (the default, B9): the engine's whole Piano I - strings (S), the body bank (G) and the
            strike modes (K) - against Model.render(body=True, floor=False) (class G without noise-floor poles,
            which the engine never plays; the B6 model has none), K included.
            --classes strings (B8): the strings alone - the engine with PETRICHOR_BODY=off PETRICHOR_STRIKE=off
            against Model.render(body=False).
            B19: also every window after the onset - 0-50 ms (where K lives), 50-300 ms, 0.3-1 s and 1 s to the end -
            must null to <= -40 dB on its own (a whole-render figure hides a loud window beside a long quiet
            tail), and the engine's peak (recording units) must stay under the recordings' ceiling: the loudest
            recorded layer's peak of the key's anchor (B20 round 3: at a layer centre + CENTRE_PEAK_MARGIN_DB, V1's
            margin; the centres play the fitted layers, whose attack can top the loudest recording's peak). B20: a
            window whose reference is under WINDOW_FLOOR_DBFS in
            the engine's file (its RMS x Piano I's gain x the master's) is scored against that floor: there the
            residual is the 24-bit file's and the float states' own noise (A7 at V 14 is under -100 dBFS after 1 s),
            not the model's. The default velocities are layer centres and the midpoints
            between them (the blend), the default keys the 8 gate keys and two keys that are not anchors (G#1 and
            G#7, beside the soft-layer cases A1 and A7: transposed anchors).
            The hammer's 0..1 ms jitter is an integer-sample delay of the whole note, so the alignment
            absorbs it (no test-only setting is needed).
  Piano II  PetrichorRender --note <key> 90 4 <wav> 1 0 0 (character 1, no resonance, width 0, as the
            baseline's --note rendered it) against the baseline build (Tools/hybrid/build_baseline.sh),
            sample for sample: must be <= -50 dB.

    python3 Tools/hybrid/null_test.py [--renderer build-engine/PetrichorRender]
        [--baseline build-baseline/PetrichorRender] [--model-dir DIR] [--keys A0,C2,F#3,C4,A4,D#5,C6,A7,G#1,G#7]
        [--velocities 14,22,33,60,64,104,124] [--seconds 4] [--classes full|strings] [--skip-ii]
        [--samples DIR]

--model-dir (or $PETRICHOR_MODEL_DIR) is the model the reference renders; it must be the data the engine's
embedded piano_model.bin was written from. Exit status 0 when every case passes.
"""

import argparse
import os
import subprocess
import sys
import tempfile
import wave

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
NAMES = {"C": 0, "C#": 1, "D": 2, "D#": 3, "E": 4, "F": 5, "F#": 6, "G": 7, "G#": 8, "A": 9, "A#": 10, "B": 11}


BARE_PREROLL = 0.010   # s: PetrichorRender --note writes this much silence before the note (Tools/RenderDemo.cpp)
CENTRE_PEAK_MARGIN_DB = 1.0   # the peak ceiling's margin at a layer centre (check_velocity.py's PEAK_MARGIN_DB)


def note_key(name):
    """MIDI key of a note name such as A0, F#3 or D#5 (C4 = 60)."""
    pitch, octave = name[:-1], int(name[-1])
    return 12 * (octave + 1) + NAMES[pitch]


def read_wav(path):
    """Stereo 24-bit PCM WAV as float64 (n, 2), scaled as Tools/WavWriter.h wrote it."""
    with wave.open(path, "rb") as w:
        assert w.getsampwidth() == 3 and w.getnchannels() == 2, path
        raw = np.frombuffer(w.readframes(w.getnframes()), np.uint8).reshape(-1, 2, 3).astype(np.int32)
    v = raw[..., 0] | (raw[..., 1] << 8) | (raw[..., 2] << 16)
    v = np.where(v >= 1 << 23, v - (1 << 24), v)
    return v.astype(np.float64) / 8388607.0


WINDOWS = ((0.0, 0.05), (0.05, 0.3), (0.3, 1.0), (1.0, None))     # s after the onset (B19 per-window nulls)
MAX_LAG_S = 0.25            # s: the alignment's range; the engine renders this much longer than the reference
WINDOW_FLOOR_DBFS = -100.0   # B20: a window's reference energy is counted as at least this RMS level in the file


def residual_db(engine, ref, max_lag, attack=None, onset=None, floor_rms=0.0):
    """Best integer alignment of engine against ref (ref[i + lag] ~ engine[i], |lag| <= max_lag) and the
    residual energy ratio over the whole render (both channels) in dB; with attack = (start, length) also the
    ratio over ref[start:start + length] (None when not asked); with onset (a sample index of ref) the
    ratio in each of WINDOWS (a list, as the fourth value), each window's reference energy counted as at least
    floor_rms^2 per sample and channel (ref's units; B20: WINDOW_FLOOR_DBFS)."""
    n = min(len(engine), len(ref))
    a, b = engine[:n].sum(axis=1), ref[:n].sum(axis=1)
    size = 1 << int(np.ceil(np.log2(2 * n)))
    xc = np.fft.irfft(np.fft.rfft(b, size) * np.conj(np.fft.rfft(a, size)), size)
    lags = np.r_[np.arange(0, max_lag + 1), np.arange(-max_lag, 0)]
    vals = np.r_[xc[: max_lag + 1], xc[size - max_lag:]]
    lag = int(lags[np.argmax(vals)])
    shifted = np.zeros_like(ref[:n])
    if lag >= 0:
        shifted[lag:] = engine[: n - lag]
    else:
        # B21: the engine's file runs max_lag longer than the reference, so the shift never runs out of it (the
        # reference's last |lag| samples were scored against silence: C6 V30's tail, which beats back up at 4 s,
        # read -34.7 dB in the last window from those 315 samples alone, -58.8 dB without them)
        m = min(n, len(engine) + lag)
        shifted[:m] = engine[-lag:-lag + m]
    err = np.sum((shifted - ref[:n]) ** 2)
    sig = np.sum(ref[:n] ** 2)
    att = None
    if attack is not None:
        a0, a1 = attack[0], min(n, attack[0] + attack[1])
        att = 10 * np.log10(max(np.sum((shifted[a0:a1] - ref[a0:a1]) ** 2), 1e-300) / max(np.sum(ref[a0:a1] ** 2), 1e-300))
    total = 10 * np.log10(max(err, 1e-300) / max(sig, 1e-300))
    if onset is None:
        return total, lag, att
    wins = []
    for t0, t1 in WINDOWS:
        a0 = min(n, onset + int(round(t0 * 48000)))
        a1 = n if t1 is None else min(n, onset + int(round(t1 * 48000)))
        e = np.sum((shifted[a0:a1] - ref[a0:a1]) ** 2)
        r = max(np.sum(ref[a0:a1] ** 2), floor_rms ** 2 * 2 * (a1 - a0))
        wins.append(10 * np.log10(max(e, 1e-300) / max(r, 1e-300)) if a1 > a0 else -300.0)
    return total, lag, att, wins


def run(cmd, env=None):
    subprocess.run(cmd, check=True, env=env, stdout=subprocess.DEVNULL)


def first_sample(y, rel=1e-6):
    """Index of the first sample whose magnitude exceeds rel x the peak (the onset of a render)."""
    m = np.abs(y).max(axis=1)
    idx = np.nonzero(m > rel * max(m.max(), 1e-300))[0]
    return int(idx[0]) if len(idx) else 0


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--renderer", default=os.path.join(ROOT, "build-engine", "PetrichorRender"))
    ap.add_argument("--baseline", default=os.path.join(ROOT, "build-baseline", "PetrichorRender"))
    ap.add_argument("--model-dir", default=os.environ.get("PETRICHOR_MODEL_DIR"))
    ap.add_argument("--keys", default="A0,C2,F#3,C4,A4,D#5,C6,A7,G#1,G#7")   # the 8 gate keys, two off-anchor keys
    ap.add_argument("--velocities", default="14,22,33,60,64,104,124")      # centres and blend midpoints
    ap.add_argument("--samples", default="/home/user/sfzinstruments/salamandergrandpiano/Samples",
                    help="the recordings (the peak ceiling)")
    ap.add_argument("--seconds", type=float, default=4.0)
    ap.add_argument("--ii-keys", default="33,48,60,72,84,96")
    ap.add_argument("--skip-ii", action="store_true", help="Piano I only")
    ap.add_argument("--classes", choices=("full", "strings"), default="full",
                    help="full: S + G + K (B9, default); strings: S alone (B8)")
    args = ap.parse_args()

    sys.path.insert(0, HERE)
    from resynth import io as rio
    from resynth import model as mdl
    ceilings = {}

    def ceiling(key):
        """The loudest recorded layer's peak of the key's anchor (recording units)."""
        if key not in ceilings:
            anchors = {rio.note_key(n): n for n in rio.anchor_notes()}
            note = anchors[min(anchors, key=lambda a: (abs(a - key), a))]
            audio = rio.load_key(args.samples, note, seconds=1.0)
            lv = [float(np.mean((0.5 * (x[:24000, 0] + x[:24000, 1])) ** 2)) for x in audio.seg]
            x, _ = rio.load_layer(args.samples, note, int(np.argmax(lv)) + 1)
            ceilings[key] = float(np.abs(x).max())
        return ceilings[key]
    model_dir = args.model_dir or os.path.join(ROOT, "build-analysis", "model")
    master_db = -12.0
    gain_db = float(subprocess.run([args.renderer, "--model-gain"], check=True, capture_output=True, text=True).stdout)
    gain = 10 ** ((gain_db + master_db) / 20)
    ok = True
    secs = f"{args.seconds:g}"

    env = dict(os.environ)
    if args.classes == "strings":
        env.update(PETRICHOR_BODY="off", PETRICHOR_STRIKE="off")
    else:
        env.pop("PETRICHOR_BODY", None)
        env.pop("PETRICHOR_STRIKE", None)

    with tempfile.TemporaryDirectory() as tmp:
        what = "strings (S)" if args.classes == "strings" else "strings + body + strike (S + G + K)"
        print(f"Piano I, {what}: engine / {gain_db + master_db:+.2f} dB vs the model's reference render, "
              f"integer alignment (limit -40 dB)")
        worst = -1e9
        for name in args.keys.split(","):
            key = note_key(name.strip())
            for vel in (int(v) for v in args.velocities.split(",")):
                e_path = os.path.join(tmp, "e.wav")
                run([args.renderer, "--note", str(key), str(vel), f"{args.seconds + MAX_LAG_S:g}", e_path, "0", "0", "0.7", "1",
                     f"{master_db:g}"], env=env)
                m = mdl.Model.load_nearest(model_dir, key)
                if args.classes == "strings":
                    ref = m.render(key, vel, args.seconds, body=False)
                else:
                    ref = m.render(key, vel, args.seconds, body=True, floor=False)
                ref = np.asarray(ref, np.float64)
                on = first_sample(ref)
                e = read_wav(e_path)
                pre = int(round(BARE_PREROLL * 48000))   # the written-silence lead-in (Tools/RenderDemo.cpp)
                if np.any(e[:pre] != 0.0):
                    print(f"  {name:>3}: the {pre}-sample lead-in is not silent  FAIL")
                    ok = False
                db, lag, att, wins = residual_db(e[pre:] / gain, ref, int(MAX_LAG_S * 48000), (on, int(0.05 * 48000)), on,
                                                 10 ** (WINDOW_FLOOR_DBFS / 20) / gain)
                peak, ceil = float(np.abs(e[pre:] / gain).max()), ceiling(key)
                if vel in set(int(c) for c in mdl.CENTRES):
                    ceil *= 10 ** (CENTRE_PEAK_MARGIN_DB / 20)
                worst = max(worst, db, max(wins))
                good = db <= -40.0 and max(wins) <= -40.0 and peak <= ceil
                ok &= good
                print(f"  {name:>3} (key {key:3d}) V={vel:3d}: residual {db:7.1f} dB, windows "
                      + " ".join(f"{w:6.1f}" for w in wins) + f" dB, peak {peak:.3f} (ceiling {ceil:.3f}), "
                      f"lag {lag} samples  {'ok' if good else 'FAIL'}", flush=True)
        print(f"  worst {worst:.1f} dB")

        if not args.skip_ii:
            print("Piano II: character 1, V=90, width 0 vs the baseline build, no alignment (limit -50 dB)")
            if not os.path.exists(args.baseline):
                print(f"  baseline renderer missing: {args.baseline} (Tools/hybrid/build_baseline.sh)")
                ok = False
            else:
                for key in (int(k) for k in args.ii_keys.split(",")):
                    e_path, b_path = os.path.join(tmp, "e2.wav"), os.path.join(tmp, "b2.wav")
                    run([args.renderer, "--note", str(key), "90", secs, e_path, "1", "0", "0"])
                    run([args.baseline, "--note", str(key), "90", secs, b_path, "1"])
                    e, b = read_wav(e_path), read_wav(b_path)
                    # this renderer's --note writes BARE_PREROLL of silence first (the baseline's does not): the
                    # lead-in must be silent, then the two are compared sample for sample
                    pre = int(round(BARE_PREROLL * 48000))
                    if np.any(e[:pre] != 0.0):
                        print(f"  key {key:3d}: the {pre}-sample lead-in is not silent  FAIL")
                        ok = False
                    e = e[pre:]
                    n = min(len(e), len(b))
                    err = np.sum((e[:n] - b[:n]) ** 2)
                    sig = np.sum(b[:n] ** 2)
                    db = 10 * np.log10(max(err, 1e-300) / max(sig, 1e-300))
                    good = db <= -50.0
                    ok &= good
                    exact = " (bit-identical)" if err == 0 else ""
                    print(f"  key {key:3d}: residual {db:7.1f} dB{exact}  {'ok' if good else 'FAIL'}")

    print("PASS" if ok else "FAIL")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
