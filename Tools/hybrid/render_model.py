#!/usr/bin/env python3
"""
Reference renderer of the Piano I resynthesis model (numpy), with exactly PetrichorRender's bare-note command line,
so the gate and score_all can score the model directly:

    Tools/hybrid/render_model.py --note <key> <velocity> <seconds> <out.wav> [character] [resonance]

    python3 Tools/hybrid/compare_to_recordings.py <Salamander>/Samples Tools/hybrid/render_model.py --resonance 0.5
    python3 Tools/hybrid/score_all.py --renderer Tools/hybrid/render_model.py --keys A0,C2 --resonance 0.5

Writes 48 kHz stereo 24-bit PCM WAV (the same writer as Tools/WavWriter.h). `character` and `resonance` are accepted
and ignored: the model is Piano I (character 0) and has no sympathetic-string comb (the measured body will carry that
bloom, plan 2.6). What is rendered, from build-analysis/model (or $PETRICHOR_MODEL_DIR):
  * the string modes (class S) of the nearest anchor, transposed by the semitone distance d (frequency and decay
    rate x 2^(d / 12)), as the Salamander SFZ plays its zones;
  * velocity per plan 2.5 (model.KeyModel.layer_weights): log-magnitude linear and phase by shortest arc between the
    layer centres, the layer's own fit at a centre, 20 log10(v / v1) below layer 1;
  * absolute amplitudes, no normalisation; the model's t = 0 (common onset frame) at 10 ms into the file.
  * class G (the global body bank, resynth/body.py) when the model has global.npz: the nearest anchor's
    amplitudes on the fixed global poles, NOT transposed (plan 2.5), in the velocity form the model names.
  * class K (the strike modes, resynth/strike.py) when the anchor has them: amplitudes interpolated over layers 4,
    8, 12, 16, each mode starting at onset(v) - 2 ms + its delay, NOT transposed.
Class R joins with B11.

Experiment switches (environment; the defaults are the model as built):
  PETRICHOR_BODY=off | nofloor        no class G | class G without noise-floor poles (models built before B6)
  PETRICHOR_STRIKE=off                no class K
  PETRICHOR_BODY_FORM=rank1 | free4 | free16    override the class G velocity form
"""

import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, HERE)

USAGE = "usage: render_model.py --note <key> <velocity> <seconds> <out.wav> [character] [resonance]"


def main(argv):
    if len(argv) < 6 or argv[1] != "--note":
        sys.exit(USAGE)
    try:
        key, velocity, seconds = int(argv[2]), int(argv[3]), float(argv[4])
        path = argv[5]
        if len(argv) > 6:
            float(argv[6])          # character: accepted, ignored
        if len(argv) > 7:
            float(argv[7])          # resonance: accepted, ignored
    except ValueError:
        sys.exit(USAGE)
    if not (0 <= key <= 127 and 1 <= velocity <= 127 and seconds > 0):
        sys.exit(USAGE)
    from resynth import model as mdl
    model_dir = os.environ.get("PETRICHOR_MODEL_DIR", os.path.join(ROOT, "build-analysis", "model"))
    m = mdl.Model.load_nearest(model_dir, key)
    body = os.environ.get("PETRICHOR_BODY", "on")
    strike = os.environ.get("PETRICHOR_STRIKE", "on")
    y = m.render(key, velocity, seconds, body=body != "off", floor=body != "nofloor",
                 form=os.environ.get("PETRICHOR_BODY_FORM") or None, strike=strike != "off")
    mdl.write_wav24(path, y)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
