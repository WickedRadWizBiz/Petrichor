"""
The in-memory Piano I model and its intermediate on-disk format (plan sections 2.1, 2.5, 2.8).

    from resynth import model
    m = model.Model.load("build-analysis/model")       # every anchor found there
    y = m.render(key=60, velocity=92, seconds=5.0)       # (n, 2) float64 at 48 kHz, strings only for now

Every sound is x_ch(t) = Re sum_i A_ch,i exp((-s_i + j 2 pi f_i) t) for t >= t_on, in four classes:

    S strings   per anchor: poles shared by its 16 layers and 2 channels; complex amplitudes per layer and channel
    G global    poles shared by every key (body, case, room, undamped strings, the room's noise floor); amplitudes
                per anchor (B5, resynth/body.py)
    K strike    per anchor: poles, onset delay per mode, amplitudes at all 16 layers (B6, resynth/strike.py): mode
                i starts at onset(v) - pre + delay_i (pre = meta strike_pre, 2 ms), its amplitude is given at its start
    R release   damper rates, release and pedal modes (B11)

Time base: the common onset frame of the anchor. Layer l's own onset (the gate's 1 % rule) lies at `onset[l]`
seconds in that frame; its modes are silent before it. Amplitudes are absolute (recording units), not normalised.

On disk (directory, default build-analysis/model):
    manifest.json        format version, provenance, the list of anchors, which classes are present
    <note>.npz           one anchor: meta (JSON string), strings s_*, strike k_*, release r_* arrays
    global.npz           class G (when present): freq, decay (P,), band (P,) the gate band of each pole, kind (P,)
                         [0 body pole (pooled ESPRIT), 1 seeded undamped-string pole, 2 noise-floor pole (decay 0)],
                         velocity ('rank1' or 'free4': which per-anchor form plays), ref_layer, meta (JSON)
                         per anchor (<note>.npz, prefix g_): amp (16, 2, P) complex free amplitudes per layer
                         (common frame; floor poles: the free forms' floor), amp_ref (2, P) the rank-1 form's
                         reference row (layer ref_layer's LS amplitudes; floor poles: the rank-1 floor), gain_db
                         (16, NB) the rank-1 gains per layer and band, floor_db (2, NB) the rank-1 floor band levels
                         (gate dB), err_free / err_rank1 / rel_err (fit information)
Writing the engine blob from this is B7's job (Tools/hybrid/resynth/blob.py).

Velocity (plan 2.5, B20: the whole-layer crossfade, KeyModel.crossfade): layer centres are the gate's integer layer
velocities (io.layer_centre_velocity). At a centre the layer's own fit plays exactly; below layer 1, layer 1 scaled by
the Salamander SFZ's velocity gain re layer 1's centre (sfz_gain, amp_veltrack 73 %); above layer 16, layer 16.
Between two centres j and j + 1 (a = the position between them) the note is (1 - w_b) x layer j + w_b x layer j + 1,
each layer whole - its strings, body and strike modes, each from its own onset in the anchor's common frame - with a
weight per third-octave band b (XF_BANDS from 31.25 Hz; a mode's band from its frequency in the anchor's frame).
B20 round 3: the weights come from the band's coherent powers as the strict velocity test measures them (a Hann
window over the first 0.5 s, both channels; resynth/xfade.py): P_b(w) = (1 - w)^2 Gaa + w^2 Gbb + 2 w (1 - w) Gab,
the two layers' powers and their cross power in the band (the Gram over the band's modes, cross terms included), and
w_b(a) is the point of that curve at the fraction a of its length (xf_arc_weight): the length of the path
(10 log10 P_b(w), kappa w), so a band's level moves in equal dB steps and crosses a dip between the layers (their modes
partly cancelling) evenly instead of in one velocity step. kappa = XF_KAPPA x the centres' distance (dB) keeps
part of the path linear in w: the test's band also holds the window's leakage from the neighbouring bands, which the
band's own Gram does not see, and a band that follows its own curve alone moved by up to 2.3 dB in one step there
(C7 and C4 at 50 Hz; kappa 0: 60, 96 and 105 failed by 0.01-0.5 dB, 0.25: 96 by 0.19, 1.0: 60 by 0.02).
The sound starts at the instant p = (1 - t) o_j + t o_j+1 between the layers' onsets, t = xf_pivot_t(a)
(the dominant layer's onset; KeyModel.start_at): the earlier layer plays from there on (advanced, its first
milliseconds unplayed), the later from its own onset. The Grams are taken from both onsets and interpolated by t.
(Round 2: w_b = (r_b^a - 1) / (r_b - 1), r_b the layers' amplitude ratio from incoherent energies, from the earliest
onset: bands whose modes cancel moved by more than their share in one step. B19 blended every mode's log-magnitude and
phase instead: that cancellation held at the centres only, and the level rose and fell between them by up to 5 dB.)
The log-magnitude / shortest-arc blend (log_arc) remains the rule of class G between its stored layers (free4).

Unsampled keys: the nearest anchor in the model (ties to the lower one, as the SFZ zones), transposed by d semitones
as resampling does, about one pivot p, the sound's first instant (B20; KeyModel.start_at: a layer centre's onset, as each recording
does; one pivot for both parts of a crossfade keeps them coherent - each about its own onset turned them apart by
omega (1 - r) dt and the crossfade dipped 7 dB at G#7): with r = 2^(d / 12) a string mode's frequency and decay x r
and its amplitude (common frame) x exp(lambda (1 - r) p), so the transposed strings are x(p + r (t - p)) of the
anchor's, and a part's strings start at p + (o - p) / r. Class G is NOT transposed (plan 2.5): the nearest
anchor's amplitudes play on the fixed poles; neither are the strike modes that are build-up companions of class G
poles (a frequency equal to a G pole's, within G_COMPANION_TOL). Every other strike mode is transposed with the
strings (B20): frequency and decay x r, start p + (t_i - p) / r, the same amplitude at its start. They correct the
strings' first milliseconds and cancel part of them, which an untransposed strike broke (G#7 and A#7 peaked 7.5 dB
over the transposed recording at V 124); since every strike mode starts at or after its part's onset o >= p
(delay >= pre), the transposed ones start at or after that part's transposed onset.

Class G velocity (plan 2.3): 'rank1' = the reference layer's (v12) complex amplitudes x a real gain per layer and
band, the gain interpolated in dB between layer centres (below layer 1: - 20 log10(v1 / v)); 'free4' = free complex
amplitudes at layers 4, 8, 12, 16, interpolated as the strings between those four centres (below v4: x v / v4 down
to layer 1's centre, then the SFZ gain as the strings).
Noise-floor poles do not depend on velocity (the reference layer's amplitude at every velocity).
"""

import json
import math
import os

import numpy as np

from . import io as rio

FS = rio.FS
FORMAT_VERSION = 1
LAYERS = 16
CENTRES = np.array([rio.layer_centre_velocity(l) for l in range(1, LAYERS + 1)], float)
SFZ_VELTRACK = 0.73        # the Salamander SFZ's amp_veltrack (100 % - 100 % x curve 2 (1 - x) of set_hdcc99 = 0.73)
XFADE_SECONDS = 0.5        # s: the window of the crossfade's band Grams (resynth/xfade.py), the strict test's
XF_BAND_LOW = 31.25        # Hz: the crossfade's third-octave bands start here (band 0 also takes everything below)
XF_BANDS = 27              # up to 16 kHz (the last band also takes everything above)
XF_ARC_STEPS = 64          # the weight's arc (xf_arc_weight) in equal steps of w
XF_KAPPA = 0.5             # dB per velocity of the centres' distance: the arc's w term (xf_weights)
G_COMPANION_TOL = 1e-6     # relative: a strike mode this close to a class G pole's frequency is that pole's companion


def xf_band(freq):
    """The crossfade band of a frequency (Hz, the anchor's frame): floor(3 log2(f / XF_BAND_LOW)) in [0, XF_BANDS).
    PianoModel::crossfadeBand mirrors it."""
    f = np.maximum(np.asarray(freq, float), 1e-9)
    return np.clip(np.floor(3.0 * np.log2(f / XF_BAND_LOW)), 0, XF_BANDS - 1).astype(int)


def xf_pivot_t(a):
    """Where the sound starts between the two parts' onsets, as the fraction t of the way from the lower layer's onset
    to the upper's at the position a between their centres: a^2 / ((1 - a)^2 + a^2), the dominant layer's onset (each
    layer sounds from its own onset at its centre; the window the test measures from then holds it as there).
    PianoModel::crossfadePosition mirrors it."""
    a = float(a)
    return a * a / ((1.0 - a) ** 2 + a * a)


def xf_arc_weight(gaa, gbb, gab, a, kappa):
    """The upper layer's weight w in a band at the position a: the point at the fraction a of the length of the path
    (10 log10 P(w), kappa w), P(w) = (1 - w)^2 gaa + w^2 gbb + 2 w (1 - w) gab, w from 0 to 1 in XF_ARC_STEPS equal
    steps (linear between them); a when either layer is silent in the band. PianoModel::crossfadeArcWeight mirrors it."""
    if not (gaa > 0.0 and gbb > 0.0):
        return float(a)
    n = XF_ARC_STEPS
    w = np.arange(n + 1) / n
    P = (1.0 - w) ** 2 * gaa + w * w * gbb + 2.0 * w * (1.0 - w) * gab
    D = 10.0 * np.log10(np.maximum(P, 1e-300))
    s = np.concatenate([[0.0], np.cumsum(np.sqrt(np.diff(D) ** 2 + (kappa / n) ** 2))])
    if not s[-1] > 0.0:
        return float(a)
    return float(np.interp(a * s[-1], s, w))


def xf_weights(G, a, distance):
    """(XF_BANDS,) upper weights from a pair's Grams G (XF_BANDS, 3) [Gaa, Gbb, Gab] at the position a; `distance`:
    the centres' distance in velocity (the arc's w term: XF_KAPPA x distance dB)."""
    G = np.asarray(G, float)
    kappa = XF_KAPPA * float(distance)
    return np.array([xf_arc_weight(g[0], g[1], g[2], a, kappa) for g in G])


def g_companions(freq, glob):
    """(K,) bool: the strike modes at a class G pole's frequency (build-up companions of the body, strike.py's
    body_companion_candidates), which stay with the body when a key is transposed."""
    f = np.asarray(freq, float)
    if glob is None or not len(f) or not len(glob.get("freq", ())):
        return np.zeros(len(f), bool)
    gf = np.sort(np.asarray(glob["freq"], float))
    i = np.clip(np.searchsorted(gf, f), 0, len(gf) - 1)
    near = np.minimum(np.abs(gf[i] - f), np.abs(gf[np.maximum(i - 1, 0)] - f))
    return near <= G_COMPANION_TOL * f


def sfz_gain(velocity):
    """The SFZ's velocity gain (linear amplitude) at amp_veltrack t: 1 + t ((v / 127)^2 - 1) (sfz default amp_velcurve,
    v^2). Below layer 1's centre the model follows it relative to that centre (B19: the sampler's level inside its
    softest layer moves ~1 dB from V1 to V26; the old 20 log10 (v / v1) taper made V1 23 dB below V14)."""
    v = min(max(float(velocity), 1e-3), 127.0) / 127.0
    return 1.0 + SFZ_VELTRACK * (v * v - 1.0)


def below_first_scale(velocity):
    """Amplitude scale of layer 1 below its centre (v < v1): sfz_gain(v) / sfz_gain(v1)."""
    return sfz_gain(velocity) / sfz_gain(CENTRES[0])


def log_arc(A0, A1, a):
    """THE velocity rule of every class (B19), between two layers' complex amplitudes in the anchor's common frame:
    log-magnitude linear, phase by the shortest arc (a = 0 at A0). A side that is exactly 0 counts as 1e-300 (with
    a silent side the phase stays arg A0); both 0 stays 0. PianoModel.cpp mirrors it."""
    m0, m1 = np.abs(A0), np.abs(A1)
    lm = (1 - a) * np.log(np.maximum(m0, 1e-300)) + a * np.log(np.maximum(m1, 1e-300))
    dphi = np.angle(A1 * np.conj(A0))                     # shortest arc, in (-pi, pi]
    ph = np.angle(A0) + a * dphi
    out = np.exp(lm) * np.exp(1j * ph)
    return np.where((m0 == 0) & (m1 == 0), 0, out)


def _empty_modes(n_layers):
    return dict(freq=np.zeros(0), decay=np.zeros(0), amp=np.zeros((n_layers, 2, 0), complex))


class KeyModel:
    """One anchor key.

    strings: partial (K,) int16, flags (K,) uint8 [bit 0: frequency found in the spectrum; bit 1: a picked treble
             line more than 2.5 % off the inharmonicity law], freq (K,) Hz, decay (K,) 1/s, amp (16, 2, K) complex,
             lifetime (K,) s (expected at layer v10; modes are stored longest first)
    strike:  freq, decay, delay (K,) s, amp (4, 2, K) complex, layers (4,) (filled by B6)
    release: dict of arrays (filled by B11)
    """

    def __init__(self, note, key=None):
        self.note = note
        self.key = rio.note_key(note) if key is None else key
        self.meta = dict(note=note, key=self.key)
        self.onset = np.zeros(LAYERS)
        self.strings = dict(partial=np.zeros(0, np.int16), flags=np.zeros(0, np.uint8), lifetime=np.zeros(0),
                            **_empty_modes(LAYERS))
        self.strike = dict(delay=np.zeros(0), layers=np.array([4, 8, 12, 16]), **_empty_modes(4))
        self.release = {}
        self.body = {}          # class G amplitudes (prefix g_), see the module doc
        self.xfade = None       # (LAYERS - 1, 2, XF_BANDS, 3) int16: the crossfade's band Grams (resynth/xfade.py)

    # --- persistence
    def save(self, path):
        arrays = {"onset": self.onset, "meta": np.array(json.dumps(self.meta))}
        for prefix, d in (("s_", self.strings), ("k_", self.strike), ("r_", self.release), ("g_", self.body)):
            for k, v in d.items():
                arrays[prefix + k] = np.asarray(v)
        tmp = path + ".tmp.npz"
        np.savez_compressed(tmp, **arrays)
        os.replace(tmp, path)

    @classmethod
    def load(cls, path):
        z = np.load(path, allow_pickle=False)
        meta = json.loads(str(z["meta"]))
        m = cls(meta["note"], meta["key"])
        m.meta = meta
        m.onset = z["onset"]
        for prefix, d in (("s_", m.strings), ("k_", m.strike), ("r_", m.release), ("g_", m.body)):
            for name in z.files:
                if name.startswith(prefix):
                    d[name[len(prefix):]] = z[name]
        return m

    # --- velocity
    def layer_weights(self, velocity):
        """[(layer index, weight, scale)] for a MIDI velocity: one or two layers (see module doc)."""
        v = float(velocity)
        if v <= CENTRES[0]:
            return [(0, 1.0, below_first_scale(v))]
        if v >= CENTRES[-1]:
            return [(LAYERS - 1, 1.0, 1.0)]
        j = int(np.searchsorted(CENTRES, v, side="right")) - 1
        if v == CENTRES[j]:
            return [(j, 1.0, 1.0)]
        a = (v - CENTRES[j]) / (CENTRES[j + 1] - CENTRES[j])
        return [(j, 1.0 - a, 1.0), (j + 1, a, 1.0)]

    def amplitudes_at(self, amp, velocity):
        """(2, K) complex amplitudes at `velocity` from a (16, 2, K) table, and the onset time (s)."""
        w = self.layer_weights(velocity)
        if len(w) == 1:
            j, _, scale = w[0]
            return amp[j] * scale, float(self.onset[j])
        (j0, w0, _), (j1, a, _) = w
        return log_arc(amp[j0], amp[j1], a), float((1 - a) * self.onset[j0] + a * self.onset[j1])

    def gain_at(self, gain_db, velocity):
        """(NB,) dB gains at `velocity` from a (16, NB) table: linear in dB between layer centres."""
        w = self.layer_weights(velocity)
        if len(w) == 1:
            j, _, scale = w[0]
            return gain_db[j] + 20.0 * math.log10(scale)
        (j0, w0, _), (j1, a, _) = w
        return w0 * gain_db[j0] + a * gain_db[j1]

    def onset_at(self, velocity):
        w = self.layer_weights(velocity)
        return float(sum(wt * self.onset[j] for j, wt, _ in w))

    def crossfade_grams(self, glob):
        """(LAYERS - 1, 2, XF_BANDS, 3) float64 [Gaa, Gbb, Gab]: every neighbouring pair's band Grams from the lower
        layer's onset (window 0) and from the upper's (1), as quantised in xfade.npz and the blob (xfade.dequantise).
        Computed here (resynth/xfade.py, slow) when the model directory holds no table for this anchor."""
        from . import xfade
        if self.xfade is None:
            self.xfade = xfade.quantise(xfade.anchor_grams(self, glob))
        return xfade.dequantise(self.xfade)

    def crossfade(self, velocity, glob):
        """[(velocity the part plays at, (XF_BANDS,) amplitude weights per crossfade band, layer index)]: one part
        (a centre, below layer 1 or above layer 16: the velocity itself, weight 1) or two (the neighbouring
        centres, 1 - w_b and w_b; see the module doc: xf_weights of the pair's Grams interpolated at xf_pivot_t)."""
        lw = self.layer_weights(velocity)
        if len(lw) == 1:
            return [(float(velocity), np.ones(XF_BANDS), lw[0][0])]
        (j, _, _), (j1, a, _) = lw
        G = self.crossfade_grams(glob)[j]
        t = xf_pivot_t(a)
        w = xf_weights((1.0 - t) * G[0] + t * G[1], a, CENTRES[j1] - CENTRES[j])
        return [(float(CENTRES[j]), 1.0 - w, j), (float(CENTRES[j1]), w, j1)]

    def start_at(self, velocity):
        """The sound's first instant in the anchor's frame (s), and a transposed key's pivot: the onset at one part,
        between two (1 - t) onset_j + t onset_j+1, t = xf_pivot_t(a)."""
        lw = self.layer_weights(velocity)
        if len(lw) == 1:
            return float(self.onset[lw[0][0]])
        (j, _, _), (j1, a, _) = lw
        t = xf_pivot_t(a)
        return float((1.0 - t) * self.onset[j] + t * self.onset[j1])

    def body_amplitudes(self, glob, velocity, form=None):
        """(2, P) complex class G amplitudes at `velocity` (common frame) in the form `form` (default: the global
        file's), and the onset (s)."""
        form = form or str(glob.get("velocity", "rank1"))
        amp = self.body["amp"]
        kind = np.asarray(glob["kind"])
        floor = kind == 2
        ref = int(glob.get("ref_layer", 12)) - 1
        row = self.body_reference(form, ref)
        if form == "rank1":
            g = self.gain_at(self.body["gain_db"], velocity)                    # (NB,)
            band = np.asarray(glob["band"])
            out = row * (10.0 ** (g[np.clip(band, 0, len(g) - 1)] / 20.0))[None, :]
        elif form == "free4":
            out, _ = KeyModel4(self).amplitudes_at(amp[[3, 7, 11, 15]], velocity)
        elif form == "free16":
            out, _ = self.amplitudes_at(amp, velocity)
        else:
            raise ValueError(form)
        out = np.where(floor[None, :], row, out)
        return out, self.onset_at(velocity)

    def body_reference(self, form, ref):
        """(2, P) the reference row of class G for a form: rank1 uses amp_ref when stored (the reference layer's LS
        amplitudes with the rank-1 floors), the free forms amp[ref] (their floors)."""
        if form == "rank1" and "amp_ref" in self.body:
            return self.body["amp_ref"]
        return self.body["amp"][ref]

    def strike_modes(self, velocity, semitones=0.0, glob=None, pivot=None):
        """(freq, decay, amp (2, K) complex at each mode's own start, start time (K,) in the common frame) of class K
        at a velocity, transposed by `semitones` (B20: every mode but the class G companions, g_companions(glob), as
        resampling about the pivot p (default: the onset): frequency and decay x 2^(d / 12), start
        p + (t_i - p) / 2^(d / 12), the amplitude at the start unchanged). Between two centres the renderer plays the layers' crossfade (crossfade); the blend below is B19's
        rule, still exact at the centres: the rule of every class (log_arc between the layer centres, layer 1 x below_first_scale
        under its centre), applied in the common frame as the strings' and the body's: layer l's amplitude B_l at its
        start t_l = onset_l - pre + delay is A_l = B_l exp(-lambda t_l) there, A(v) = log_arc(A_j, A_j+1, a) and
        B(v) = A(v) exp(lambda t(v)), t(v) = onset(v) - pre + delay. In closed form (as PianoModel.cpp computes it):
        |B(v)| = |B_j|^(1-a) |B_j+1|^a (the decay terms cancel, onset(v) being linear) and arg B(v) = arg B_j +
        a (wrap(arg B_j+1 - arg B_j - omega dt) + omega dt), dt = onset_j+1 - onset_j. (Complex-linear in its own
        start frame until B19: a K mode then slid against the S and G modes it cancels by omega x the onset change,
        and its fitted cancellation held at the layer centres only.) Mode i starts at onset(v) - pre + delay_i. Not
        transposed (plan 2.5: the strike and body do not change with the key)."""
        k = self.strike
        if len(k.get("freq", ())) == 0:
            return np.zeros(0), np.zeros(0), np.zeros((2, 0), complex), np.zeros(0)
        assert [int(x) for x in k["layers"]] == list(range(1, LAYERS + 1)), "class K must store all 16 layers"
        B = np.asarray(k["amp"])
        f = np.asarray(k["freq"], float)
        w = self.layer_weights(velocity)
        if len(w) == 1:
            j, _, scale = w[0]
            amp = B[j] * scale
        else:
            (j0, _, _), (j1, a, _) = w
            m0, m1 = np.abs(B[j0]), np.abs(B[j1])
            lm = (1 - a) * np.log(np.maximum(m0, 1e-300)) + a * np.log(np.maximum(m1, 1e-300))
            wdt = 2 * np.pi * f * (float(self.onset[j1]) - float(self.onset[j0]))
            d = np.angle(B[j1] * np.conj(B[j0]) * np.exp(-1j * wdt)[None, :])        # wrap(dphi - omega dt)
            d = np.where((m0 == 0) | (m1 == 0), 0.0, d) + wdt[None, :]
            amp = np.exp(lm) * np.exp(1j * (np.angle(B[j0]) + a * d))
            amp = np.where((m0 == 0) & (m1 == 0), 0, amp)
        pre = float(self.meta.get("strike_pre", 0.002))
        start = self.onset_at(velocity) - pre + np.asarray(k["delay"], float)
        decay = np.asarray(k["decay"], float)
        if semitones != 0:
            r = 2.0 ** (semitones / 12.0)
            o = self.onset_at(velocity) if pivot is None else float(pivot)
            t = ~g_companions(f, glob)
            f, decay = np.where(t, f * r, f), np.where(t, decay * r, decay)
            start = np.where(t, o + (start - o) / r, start)
        return f, decay, amp, start

    def string_modes(self, velocity, semitones=0.0, pivot=None):
        """(freq, decay, amp (2, K), onset) of the string modes at a velocity, transposed by `semitones` about the
        pivot p (B20; default: the onset o): frequency and decay x r, amplitude x exp(lambda (1 - r) p),
        lambda = -decay + j 2 pi f, onset p + (o - p) / r."""
        r = 2.0 ** (semitones / 12.0)
        amp, onset = self.amplitudes_at(self.strings["amp"], velocity)
        f, s = np.asarray(self.strings["freq"], float), np.asarray(self.strings["decay"], float)
        if semitones != 0:
            p = onset if pivot is None else float(pivot)
            amp = amp * np.exp((-s + 2j * np.pi * f) * (1.0 - r) * p)[None, :]
            onset = p + (onset - p) / r
        return f * r, s * r, amp, onset


class KeyModel4(KeyModel):
    """The velocity rule over the four layers 4, 8, 12, 16 only (class G 'free4'), on the parent's onsets."""

    def __init__(self, parent):
        self.onset = np.asarray(parent.onset)[[3, 7, 11, 15]]

    def layer_weights(self, velocity):
        c = CENTRES[[3, 7, 11, 15]]
        v = float(velocity)
        if v <= c[0]:
            # below v4: x v / v4 down to layer 1's centre, then the strings' rule below it (B19)
            if v >= CENTRES[0]:
                return [(0, 1.0, v / c[0])]
            return [(0, 1.0, CENTRES[0] / c[0] * below_first_scale(v))]
        if v >= c[-1]:
            return [(3, 1.0, 1.0)]
        j = int(np.searchsorted(c, v, side="right")) - 1
        if v == c[j]:
            return [(j, 1.0, 1.0)]
        a = (v - c[j]) / (c[j + 1] - c[j])
        return [(j, 1.0 - a, 1.0), (j + 1, a, 1.0)]


def strike_inputs(km, body_hash):
    """Digest of what an anchor's class K was fitted against (B19): its strings fit, the body bank, and its own class
    G fields (amp, amp_ref, gain_db; the joint stage changes them after a strike pass). blob.build compares it with
    the digest the strike stage stored, so a blob never pairs K with S or G it was not fitted on."""
    import hashlib
    h = hashlib.sha256(f"{km.meta.get('strings_hash')}:{body_hash}".encode())
    for name in ("amp", "amp_ref", "gain_db"):
        if name in km.body:
            h.update(name.encode() + np.ascontiguousarray(np.asarray(km.body[name])).tobytes())
    return h.hexdigest()[:16]


class Model:
    """All anchors (and later the global classes)."""

    def __init__(self):
        self.keys = {}          # midi key -> KeyModel
        self.global_modes = None
        self.manifest = dict(format=FORMAT_VERSION)

    @classmethod
    def load(cls, directory):
        m = cls()
        man = os.path.join(directory, "manifest.json")
        if os.path.exists(man):
            with open(man) as f:
                m.manifest = json.load(f)
        for name in sorted(os.listdir(directory)):
            if name.endswith(".npz") and name != "global.npz" and not name.endswith(".tmp.npz"):
                km = KeyModel.load(os.path.join(directory, name))
                m.keys[km.key] = km
        g = os.path.join(directory, "global.npz")
        if os.path.exists(g):
            m.global_modes = dict(np.load(g, allow_pickle=False))
        m.attach_xfade(directory)
        return m

    def attach_xfade(self, directory):
        """Each anchor's crossfade Grams from <directory>/xfade/xfade.npz (resynth/xfade.py), when present and made
        from the anchor as it is now (its inputs digest); otherwise KeyModel.crossfade_grams computes them."""
        from . import xfade
        path = xfade.table_path(directory)
        if not os.path.exists(path):
            return
        z = np.load(path, allow_pickle=False)
        for i, k in enumerate(np.asarray(z["keys"]).tolist()):
            km = self.keys.get(int(k))
            if km is not None and str(z["inputs"][i]) == xfade.inputs_digest(km, self.global_modes):
                km.xfade = np.asarray(z["gram"][i])

    @classmethod
    def load_nearest(cls, directory, key):
        """Only the anchor nearest to `key` (fast path for the renderer); same choice as anchor_for()."""
        names = [n[:-4] for n in os.listdir(directory)
                 if n.endswith(".npz") and n != "global.npz" and not n.endswith(".tmp.npz")]
        if not names:
            raise RuntimeError(f"no model in {directory}: run Tools/hybrid/build_model.py first")
        ks = np.array(sorted(rio.note_key(n) for n in names))
        a = int(ks[np.argmin(np.abs(ks - key))])
        name = next(n for n in names if rio.note_key(n) == a)
        m = cls()
        km = KeyModel.load(os.path.join(directory, name + ".npz"))
        m.keys[km.key] = km
        g = os.path.join(directory, "global.npz")
        if os.path.exists(g):
            m.global_modes = dict(np.load(g, allow_pickle=False))
        m.attach_xfade(directory)
        return m

    def check_fresh(self):
        """Raises AssertionError unless every class was built from the others as they are now (B19): the body bank
        covers every anchor and was fitted on each anchor's current strings fit; each anchor's class G fields come
        from this bank; each anchor's class K from its current S and G (strike_inputs)."""
        classes = self.manifest.get("classes", {})
        g = self.global_modes
        gmeta = json.loads(str(g["meta"])) if g is not None and "meta" in g else {}
        if classes.get("body"):
            assert g is not None and len(g["freq"]), "manifest says class G is present but global.npz is empty"
            missing = sorted({km.note for km in self.keys.values()} - set(gmeta.get("anchors", ())))
            assert not missing, f"body bank fitted without anchors {missing}"
            hashes = gmeta.get("strings_hashes", {})
            for km in self.keys.values():
                assert hashes.get(km.note) == km.meta.get("strings_hash"), \
                    f"{km.note}: body bank fitted on another strings fit (stale global.npz)"
                assert km.meta.get("body_hash") == gmeta.get("body_hash"), \
                    f"{km.note}: class G fields from another body bank"
        if classes.get("strike"):
            for km in self.keys.values():
                assert len(km.strike.get("freq", ())), f"{km.note}: manifest says class K is present but it is empty"
                want = strike_inputs(km, gmeta.get("body_hash"))
                assert km.meta.get("strike_inputs") == want, \
                    f"{km.note}: class K fitted on other S/G fields (stale; rerun the strike stage)"

    def save_manifest(self, directory, extra=None):
        os.makedirs(directory, exist_ok=True)
        man = dict(self.manifest)
        man.update(extra or {})
        man["anchors"] = sorted(km.note for km in self.keys.values())
        with open(os.path.join(directory, "manifest.json"), "w") as f:
            json.dump(man, f, indent=1, sort_keys=True)

    def anchor_for(self, key):
        """Nearest anchor present (ties to the lower key) and the transposition in semitones."""
        if not self.keys:
            raise RuntimeError("empty model")
        ks = np.array(sorted(self.keys))
        d = np.abs(ks - key)
        a = int(ks[np.argmin(d)])
        return self.keys[a], key - a

    def render(self, key, velocity, seconds, pre=0.010, body=True, floor=True, form=None, strike=None):
        """Stereo render (n, 2) of the strings and (when present and asked for) class G, without the noise-floor
        poles if not `floor`, and class K (`strike`, default: as `body`; body=False is the strings alone): the
        common onset frame's t = 0 at `pre` seconds. Between two layer centres, their crossfade (KeyModel.crossfade)
        from the sound's first instant p (KeyModel.start_at, also a transposed key's pivot): nothing before it, the
        earlier part advanced to it (B20 round 3)."""
        km, d = self.anchor_for(int(key))
        n = int(round(seconds * FS))
        parts = km.crossfade(velocity, self.global_modes)
        if len(parts) == 1:
            return self.render_part(km, d, parts[0][0], n, pre, body, floor, form, strike)
        pivot = km.start_at(velocity)
        y = np.zeros((n, 2))
        for vel, weight, _ in parts:
            y += self.render_part(km, d, vel, n, pre, body, floor, form, strike, pivot, weight, first=pivot)
        return y

    def render_part(self, km, d, velocity, n, pre, body=True, floor=True, form=None, strike=None, pivot=None,
                    weight=None, first=None):
        """One part of render(): anchor km transposed by d semitones (about `pivot`, default its onset) at
        `velocity` (a layer centre, or a velocity outside the centres' span), every mode x `weight` (XF_BANDS,) of
        its crossfade band (default 1), nothing before model time `first` (default: no limit), (n, 2)."""
        def wb(freq):
            return 1.0 if weight is None else np.asarray(weight, float)[xf_band(freq)][None, :]

        def from_(t):
            return t if first is None else max(float(t), float(first))
        f, s, A, onset = km.string_modes(velocity, d, pivot)
        A = A * wb(np.asarray(km.strings["freq"], float))
        ok = f < 0.49 * FS                     # a far transposition must not alias
        y = synth(f[ok], s[ok], A[:, ok], n, t_start=from_(onset), t0=pre)
        g = self.global_modes
        if body and g is not None and "amp" in km.body:
            Ab, onset_b = km.body_amplitudes(g, velocity, form)
            Ab = Ab * wb(np.asarray(g["freq"], float))
            sel = np.ones(len(g["freq"]), bool) if floor else np.asarray(g["kind"]) != 2
            y += synth(np.asarray(g["freq"])[sel], np.asarray(g["decay"])[sel], Ab[:, sel], n, t_start=from_(onset_b),
                       t0=pre)
        if body if strike is None else strike:
            y += render_strike(km, velocity, n, pre, d, g, pivot, weight, first)
        return y


def strike_weights(velocity, layers=(4, 8, 12, 16)):
    """(S,) real weights of class K's stored layers at a velocity: complex-linear in velocity between their layer
    centres (A = (1 - a) A_j + a A_j+1), below the first: the first x v / v_first, above the last: the last. Linear,
    so strike.joint_solve fits every layer through it."""
    c = CENTRES[np.asarray(layers, int) - 1]
    v = float(velocity)
    w = np.zeros(len(c))
    if v <= c[0]:
        w[0] = max(v, 1e-3) / c[0]
    elif v >= c[-1]:
        w[-1] = 1.0
    else:
        j = int(np.searchsorted(c, v, side="right")) - 1
        a = (v - c[j]) / (c[j + 1] - c[j])
        w[j] = 1.0 - a
        if a > 0:
            w[j + 1] = a
    return w


def render_strike(km, velocity, n, pre, semitones=0.0, glob=None, pivot=None, weight=None, first=None):
    """Class K of an anchor at a velocity, transposed by `semitones` about `pivot` (strike_modes), every mode x
    `weight` of its crossfade band (anchor frame; default 1), (n, 2): each start-time group synthesised from its own
    start, or from model time `first` when it starts earlier (advanced; default: no limit)."""
    f, s, A, start = km.strike_modes(velocity, semitones, glob, pivot)
    if weight is not None and len(f):
        A = A * np.asarray(weight, float)[xf_band(np.asarray(km.strike["freq"], float))][None, :]
    y = np.zeros((n, 2))
    if not len(f):
        return y
    ok = f < 0.49 * FS                         # a transposed mode must not alias
    f, s, A, start = f[ok], s[ok], A[:, ok], start[ok]
    lam = -s + 2j * np.pi * f
    for t in np.unique(start):
        sel = start == t
        y += synth(f[sel], s[sel], A[:, sel] * np.exp(-lam[sel] * t)[None, :], n,
                   t_start=t if first is None else max(float(t), float(first)), t0=pre)
    return y


def synth(freq, decay, amp, n, t_start=0.0, t0=0.0, block=4096):
    """sum_i Re(amp[ch, i] exp((-s_i + j 2 pi f_i) t)) for t >= t_start; output sample m is time t = m / FS - t0.

    amp: (2, K) complex. Returns (n, 2) float64."""
    y = np.zeros((n, 2))
    K = len(freq)
    if K == 0 or n == 0:
        return y
    lam = -np.asarray(decay, float) + 2j * np.pi * np.asarray(freq, float)
    m0 = int(math.ceil((t_start + t0) * FS - 1e-9))         # first sample at or after t_start
    m0 = max(m0, 0)
    if m0 >= n:
        return y
    tb = np.arange(block) / FS
    E = np.exp(np.outer(lam, tb))                              # (K, block)
    A = np.asarray(amp, complex)
    for a in range(m0, n, block):
        b = min(n, a + block)
        ta = a / FS - t0
        state = A * np.exp(lam * ta)[None, :]                  # (2, K)
        y[a:b] = np.real(state @ E[:, : b - a]).T
    return y


def lifetime(decay, amp_ref, floor_db=-60.0):
    """Expected lifetime (s): time until each mode falls `floor_db` below the strongest mode's start amplitude."""
    a = np.abs(amp_ref)
    ref = a.max() if a.size else 1.0
    lvl = 20 * np.log10(np.maximum(a, 1e-300) / ref) - floor_db
    return np.maximum(lvl, 0.0) / (8.686 * np.maximum(decay, 1e-9))


def write_wav24(path, y):
    """Stereo 24-bit PCM WAV, exactly as Tools/WavWriter.h writes it (clip to [-1, 1], lrint(x * 8388607))."""
    import struct
    y = np.clip(np.asarray(y, np.float32), -1.0, 1.0)
    v = np.rint(y.astype(np.float32) * np.float32(8388607.0)).astype(np.int32)
    frames = v.shape[0]
    b = np.empty((frames, 2, 3), np.uint8)
    b[..., 0] = v & 0xFF
    b[..., 1] = (v >> 8) & 0xFF
    b[..., 2] = (v >> 16) & 0xFF
    data = b.tobytes()
    hdr = b"RIFF" + struct.pack("<I", 36 + len(data)) + b"WAVE" + b"fmt " + struct.pack("<IHHIIHH", 16, 1, 2, FS, FS * 6, 6, 24) \
        + b"data" + struct.pack("<I", len(data))
    with open(path, "wb") as f:
        f.write(hdr)
        f.write(data)
