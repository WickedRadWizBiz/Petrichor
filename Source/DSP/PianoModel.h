#pragma once

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace petrichor
{

/**
    Piano I's synthesis model: the parameters (poles and complex amplitudes) that
    Tools/hybrid/resynth fits to the Salamander Grand Piano V3 (Yamaha C5, Alexander Holm, CC BY 3.0),
    read from the embedded blob Source/DSP/Data/piano_model.bin. The blob format is documented in
    Tools/hybrid/resynth/blob.py (version 2); this class mirrors it. There is no audio in the blob.

    Parsing happens once, in instance() (call it from prepare(), never on the audio thread) or in load().
    Every lookup afterwards is noexcept and allocation-free. A missing, truncated or corrupt blob leaves
    isValid() false and every lookup returning zeros: the engine then uses its analytic model.

    Classes read: S strings (anchors, modes, 16 layers x 2 channels), G the global body bank (GLOB: poles shared
    by every key, amplitudes per anchor at the stored layers), K the strike modes (STRK: per anchor, a start
    delay per mode) and R the release (RELS: damper rates and release noise per key; PEDL: the sustain pedal's sound).
    Velocity (B20): between two layer centres the note is the crossfade of the two layers, each whole at its own
    onset, weighted per third-octave band (crossfade()); a layer centre plays its layer exactly; below layer 1's centre layer 1 x the SFZ's own
    velocity gain re that centre (1 + 0.73 ((v / 127)^2 - 1), amp_veltrack 73 %); above layer 16 layer 16. The
    per-class blends below (log-magnitude linear and phase by the shortest arc, B19) remain exact at the centres and
    are class G's rule between its stored layers. resynth/model.py is the reference.
    A GLOB, STRK, RELS or PEDL section that is present but malformed invalidates the whole blob (as any corrupt
    section does).
*/
class PianoModel
{
public:
    static constexpr int kLayers = 16;
    static constexpr int kChannels = 2;
    static constexpr int kVersion = 2;

    /** The model built from the embedded blob (parsed on first call). */
    static const PianoModel& instance();

    /** Parses `bytes` (for tests and tools); the result is invalid when the data is not a well-formed blob. */
    void load (const std::uint8_t* bytes, std::size_t size);

    bool isValid() const noexcept { return valid; }
    int  numAnchors() const noexcept { return (int) anchors.size(); }

    // --- per anchor (index 0 .. numAnchors() - 1, ascending key)
    int   anchorKey (int a) const noexcept   { return inRange (a) ? anchors[(size_t) a].key : 0; }
    float f1 (int a) const noexcept          { return inRange (a) ? anchors[(size_t) a].f1 : 0.0f; }
    float levelDb (int a) const noexcept     { return inRange (a) ? anchors[(size_t) a].levelDb : 0.0f; }
    int   modeCount (int a) const noexcept   { return inRange (a) ? anchors[(size_t) a].modes : 0; }
    /** Each layer's onset in the anchor's common time frame, seconds. */
    float onset (int a, int layer) const noexcept
    {
        return inRange (a) && layer >= 0 && layer < kLayers ? anchors[(size_t) a].onset[layer] : 0.0f;
    }

    // --- per mode of an anchor (modes are stored longest-lived first)
    int   partial (int a, int m) const noexcept  { return modeOk (a, m) ? (int) bytes[modeBase (a, m)] : 0; }
    int   flags (int a, int m) const noexcept    { return modeOk (a, m) ? (int) bytes[modeBase (a, m) + 1] : 0; }
    /** f / f1 of the mode, and its decay rate in 1/s (amplitude; T60 = 6.91 / decay). */
    float ratio (int a, int m) const noexcept    { return modeOk (a, m) ? readF32 (modeBase (a, m) + 2) : 0.0f; }
    float decay (int a, int m) const noexcept    { return modeOk (a, m) ? readF32 (modeBase (a, m) + 6) : 0.0f; }

    /** Amplitude of a mode at a layer centre and channel (0 = L, 1 = R), recording units; 0 when silent. */
    std::complex<float> amplitude (int a, int m, int layer, int channel) const noexcept;
    /** The same as log-magnitude in dB (-1000 when silent) and phase in radians, straight from the table. */
    bool amplitudeDbPhase (int a, int m, int layer, int channel, double& db, double& phase) const noexcept;

    // --- zones and velocity (plan 2.5)
    /** Nearest anchor to a MIDI key (ties to the lower one); `semitones` = key - anchor key. -1 when invalid. */
    int nearestAnchor (int midiKey, int& semitones) const noexcept;
    /** Frequency and decay-rate factor of a transposition: 2^(semitones / 12) (what resampling does). */
    static float transposeRatio (int semitones) noexcept;

    /** One or two layers to blend for a MIDI velocity: log-magnitude linear, phase by the shortest arc. */
    struct LayerBlend
    {
        int   count = 1;
        int   layer[2] { 0, 0 };
        float weight[2] { 1.0f, 0.0f };   // weight[1] is the interpolation fraction a; weight[0] = 1 - a
        float scale = 1.0f;               // below layer 1: sfzGain(v) / sfzGain(v1), else 1
    };
    /** The MIDI velocity at which a layer is reproduced exactly. */
    int layerCentre (int layer) const noexcept { return layer >= 0 && layer < kLayers ? centres[layer] : 0; }
    LayerBlend layerBlend (float velocity) const noexcept;

    /** The amplitude of mode m at a velocity (both channels' blend as above, times blend.scale). */
    std::complex<float> amplitudeAt (int a, int m, const LayerBlend& blend, int channel) const noexcept;
    /** Onset in seconds for a blend (linear between the two layers). */
    float onsetAt (int a, const LayerBlend& blend) const noexcept;

    /** B20: what a velocity plays - one part (a layer centre, below layer 1 or above layer 16: the velocity itself,
        weight 1), or the crossfade of the two neighbouring layers j and j + 1, each whole (strings, body and strike
        modes, each at its own onset) at its centre's velocity, with a weight per third-octave band (crossfadeBand() of
        a mode's frequency in the anchor's frame): 1 - w_b and w_b. Round 3: w_b from the band's coherent powers as the
        strict velocity test measures them (XFAD, crossfadeGram(): the layers' powers and cross power over a Hann
        window of the first kCrossfadeSeconds), interpolated between the windows from the two onsets at the sound's
        first instant (position), and w_b = crossfadeArcWeight() at the position a between the centres, its w term
        kappa = kCrossfadeKappa x the centres' distance. The sound starts at p = (1 - t) o_j + t o_j+1 between the two
        onsets (t = position = crossfadePosition (a)): the earlier part advanced to it, the later from its own onset.
        resynth/model.py KeyModel.crossfade and KeyModel.start_at are the reference. */
    static constexpr int kCrossfadeBands = 27;           // third octaves from 31.25 Hz to 16 kHz
    static constexpr double kCrossfadeBandLow = 31.25;   // Hz: band 0's lower edge (it also takes everything below)
    static constexpr double kCrossfadeSeconds = 0.5;     // s: the Grams' window (the strict test's)
    static constexpr int kCrossfadeArcSteps = 64;        // crossfadeArcWeight's steps of w
    static constexpr double kCrossfadeKappa = 0.5;       // dB per velocity of the centres' distance: the arc's w term
    /** floor (3 log2 (f / 31.25 Hz)) in [0, kCrossfadeBands) (model.py xf_band). */
    static int crossfadeBand (double hz) noexcept
    {
        const double b = std::floor (3.0 * std::log2 (std::max (hz, 1.0e-9) / kCrossfadeBandLow));
        return b < 0.0 ? 0 : (b >= (double) kCrossfadeBands ? kCrossfadeBands - 1 : (int) b);
    }
    struct Crossfade
    {
        int   count = 1;
        int   layer[2] { 0, 0 };
        float velocity[2] { 0.0f, 0.0f };  // the velocity each part plays at (layerBlend / bodyBlend / strikeBlend)
        float weight[2][kCrossfadeBands] {};  // per crossfade band (one part: all 1)
        double position = 0.0;             // t: the sound starts at (1 - t) onset (part 0) + t onset (part 1)
    };
    Crossfade crossfade (int a, float velocity) const noexcept;
    /** H1e: crossfade (a, velocity).count, without its weights (the set-up schedule's estimate). */
    int crossfadeCount (int a, float velocity) const noexcept { return layerBlend (velocity).count == 1 || ! inRange (a) ? 1 : 2; }
    /** t = a^2 / ((1 - a)^2 + a^2): where the sound starts between the two parts' onsets at the position a between
        their centres, the dominant part's onset (model.py xf_pivot_t). */
    static double crossfadePosition (double a) noexcept
    {
        return a * a / ((1.0 - a) * (1.0 - a) + a * a);
    }
    /** The upper weight in a band from its Grams at the position a: the point at the fraction a of the length of the
        path (10 log10 P(w), kappa w), P(w) = (1 - w)^2 gaa + w^2 gbb + 2 w (1 - w) gab, w in kCrossfadeArcSteps
        equal steps (linear between); a when either layer is silent in the band (model.py xf_arc_weight). */
    static double crossfadeArcWeight (double gaa, double gbb, double gab, double a, double kappa) noexcept;
    /** The Grams of anchor a's layers `pair` and `pair` + 1 in crossfade band `band`, over the window from the lower
        layer's onset (window 0) or the upper's (1): their powers gaa, gbb and cross power gab (XFAD, dequantised
        as resynth/xfade.py's dequantise). False (and zeros) without an XFAD section. */
    bool crossfadeGram (int a, int pair, int window, int band, double& gaa, double& gbb, double& gab) const noexcept;
    bool hasCrossfadeGrams() const noexcept { return valid && xfad.at != 0; }
    /** The crossfade band of a class G pole (crossfadeBand of its frequency). */
    int bodyCrossfadeBand (int p) const noexcept
    {
        return p >= 0 && p < (int) poleBands.size() ? (int) poleBands[(size_t) p] : 0;
    }

    const char* credit() const noexcept { return creditText.empty() ? "" : creditText.data(); }

    //==========================================================================
    // Class G: the global body bank (soundboard, case, undamped strings), poles shared by every key.
    // Velocity (blob.py, model.py): form 1 "free4" = log-magnitude linear and phase by the shortest arc between the
    // stored layers' centres, below the first: the first x v / v_first (below layer 1's centre: x (v1 / v_first) x
    // sfzGain(v) / sfzGain(v1)); form 0 "rank1" = the reference layer's
    // amplitude x 10^(gain(v, band) / 20), the gain linear in dB between the 16 layer centres (below layer 1:
    // gain(layer 1) + 20 log10 (sfzGain(v) / sfzGain(v1))). Kind 2 (noise-floor) poles ignore velocity (the reference
    // layer's amplitude).
    static constexpr int kBodyRank1 = 0, kBodyFree4 = 1;
    static constexpr int kBodyNoiseFloor = 2;       // pole kind: an undamped room-noise line (the engine skips it)

    int   bodyPoles() const noexcept               { return valid ? glob.poles : 0; }
    int   bodyForm() const noexcept                { return glob.form; }
    int   bodyBands() const noexcept               { return glob.bands; }
    int   bodyStoredLayers() const noexcept        { return glob.stored; }
    /** The 1-based layer number of stored layer i (free4: 4, 8, 12, 16; rank1: the reference layer). */
    int   bodyStoredLayer (int i) const noexcept   { return i >= 0 && i < glob.stored ? glob.layers[i] : 0; }
    float bodyFreq (int p) const noexcept          { return bodyOk (p) ? readF32 (glob.poleAt + (std::size_t) p * 10) : 0.0f; }
    float bodyDecay (int p) const noexcept         { return bodyOk (p) ? readF32 (glob.poleAt + (std::size_t) p * 10 + 4) : 0.0f; }
    int   bodyBand (int p) const noexcept          { return bodyOk (p) ? (int) bytes[glob.poleAt + (std::size_t) p * 10 + 8] : 0; }
    int   bodyKind (int p) const noexcept          { return bodyOk (p) ? (int) bytes[glob.poleAt + (std::size_t) p * 10 + 9] : 0; }
    /** Stored amplitude of pole p for anchor a at stored layer i and channel ch: dB (recording units) and phase. */
    bool  bodyDbPhase (int a, int i, int ch, int p, double& db, double& phase) const noexcept;
    /** rank1 only: the band gain (dB) of anchor a at layer index l (0..15). */
    float bodyBandGainDb (int a, int l, int band) const noexcept;
    /** A velocity blend over the stored layers (free forms) or the 16 layers (rank1 band gains). */
    struct BodyBlend
    {
        int   count = 1;
        int   index[2] { 0, 0 };     // stored layer indices (free forms) or layer indices 0..15 (rank1 gains)
        float weight[2] { 1.0f, 0.0f };
        float scale = 1.0f;          // below the first centre (see above)
    };
    BodyBlend bodyBlend (float velocity) const noexcept;
    /** Natural-log magnitude and phase of pole p's amplitude for anchor a, channel ch, at a blend; false when silent.
        rank1 needs the band gains of the blend (bodyGainsDb) in `bandGainDb` (nullptr for the free forms). */
    bool  bodyLogAmplitude (int a, int p, int ch, const BodyBlend& b, const float* bandGainDb,
                            float& logMag, float& phase) const noexcept;
    /** H1c: bodyLogAmplitude() of both channels for `count` poles at once (poles[i]: the model's pole index), into
        logMag / phase [2 i + ch] and ok[i] (bit ch: that channel sounds): the same values, without a call per pole. */
    void  bodyLogAmplitudes (int a, const int* poles, int count, const BodyBlend& b, const float* bandGainDb,
                             float* logMag, float* phase, std::uint8_t* ok) const noexcept;
    /** rank1: the blend's gain per band (dB), into out[bodyBands()]. */
    void  bodyGainsDb (int a, const BodyBlend& b, float* out) const noexcept;

    //==========================================================================
    // Class K: strike modes per anchor. Mode i at velocity v: x(t) = Re A_i(v) e^((-decay + j 2 pi f)(t - t_i)) for
    // t >= t_i, t_i = onset(v) - pre + delaySteps_i x step (the anchor's common frame), A at the mode's own start.
    // Velocity (B19): log-magnitude linear and the shortest arc in the common frame (each mode's start moves with the
    // onset, so the arc is taken on arg B - omega x onset); below the first centre: x sfzGain(v) / sfzGain(v1).
    int   strikeModeCount (int a) const noexcept   { return inRange (a) ? anchors[(size_t) a].strikeModes : 0; }
    int   strikeStoredLayers() const noexcept      { return strk.stored; }
    int   strikeStoredLayer (int i) const noexcept { return i >= 0 && i < strk.stored ? strk.layers[i] : 0; }
    double strikePre() const noexcept              { return strk.pre; }
    double strikeStep() const noexcept             { return strk.step; }
    float strikeFreq (int a, int i) const noexcept  { return strikeOk (a, i) ? readF32 (strikeBase (a, i)) : 0.0f; }
    float strikeDecay (int a, int i) const noexcept { return strikeOk (a, i) ? readF32 (strikeBase (a, i) + 4) : 0.0f; }
    int   strikeDelaySteps (int a, int i) const noexcept { return strikeOk (a, i) ? (int) bytes[strikeBase (a, i) + 8] : 0; }
    int   strikeKind (int a, int i) const noexcept  { return strikeOk (a, i) ? (int) bytes[strikeBase (a, i) + 9] : 0; }
    /** Amplitude of strike mode i at stored layer l and channel ch (recording units); 0 when silent. */
    std::complex<float> strikeAmplitude (int a, int i, int l, int ch) const noexcept;

    /** The stored layers and the interpolation fraction at a velocity (weight[1]); count 1: weight[0] is the scale. */
    struct StrikeBlend
    {
        int   count = 1;
        int   index[2] { 0, 0 };
        float weight[2] { 1.0f, 0.0f };
        int   centre = -1;           // H1e: the layer whose centre the velocity is (strikeAmplitudeAt's table), or -1
    };
    StrikeBlend strikeBlend (float velocity) const noexcept;
    std::complex<float> strikeAmplitudeAt (int a, int i, const StrikeBlend& b, int ch) const noexcept;
    /** The largest strike-mode count of any anchor (for sizing the engine's scratch). */
    int   maxStrikeModes() const noexcept;
    /** B20: whether strike mode i is a build-up companion of a class G pole (its frequency within
        kCompanionTolerance of a GLOB pole's): it stays with the body when a key is transposed; every other strike
        mode is transposed with the strings, as resampling about the pivot p, the sound's first instant (frequency
        and decay x r = 2^(d / 12), start p + (t_i - p) / r, the same amplitude at its start; the strings'
        amplitudes x exp(lambda (1 - r) p); one pivot for both parts of a crossfade keeps them coherent). */
    static constexpr double kCompanionTolerance = 1.0e-6;
    bool  strikeFollowsBody (int a, int i) const noexcept
    {
        return strikeOk (a, i) && companions[anchors[(size_t) a].strikeIndex + (size_t) i] != 0;
    }

    //==========================================================================
    // Class R, the release (RELS, B11): per key the damper's two added decay rates (string modes below and above a
    // split frequency) and the release noise, as atoms on the GLOB poles (a start time and an optional extra decay
    // each) plus local modes, in recording units at full scale; the SFZ's level rule in the header.
    // PEDL: the sustain pedal's own sound (down and up, the recordings' variants), as modes. Decoded on lookup.
    struct ReleaseRule
    {
        float volumeDb = -37.0f;          // the SFZ's volume for rel<n>
        float releaseVeltrack = 0.82f;    // amp_veltrack of the release noise
        float noteVeltrack = 0.73f;       // amp_veltrack of the notes (which Piano I plays without)
        float ageDbPerSecond = 2.0f;      // rt_decay: dB less per second of note age
    };
    struct ReleaseAtom
    {
        int   pole = 0;                   // GLOB pole index
        int   startSteps = 0;             // start after the release, in releaseStep() units
        float extra = 0.0f;               // extra decay on top of the pole's (1/s), 0 = none: the atom is then its own mode
        std::complex<float> amp[kChannels] {};
    };
    struct ReleaseMode
    {
        float freq = 0.0f, decay = 0.0f;  // Hz, 1/s
        int   startSteps = 0;
        std::complex<float> amp[kChannels] {};
    };

    bool  hasRelease() const noexcept                 { return valid && rels.keys > 0; }
    /** The first key without a damper (from the data; 128 when the blob has no RELS). */
    int   firstUndampedKey() const noexcept           { return hasRelease() ? rels.firstUndamped : 128; }
    /** The damper's added decay rate (1/s) for a string mode at `hz` of `key`; -1 when the blob has none for it. */
    float damperRate (int key, float hz) const noexcept;
    /** The frequency (Hz) that splits a key's two damper rates (damperRate: below it the first, from it the second). */
    float damperSplitHz() const noexcept              { return rels.split; }
    ReleaseRule releaseRule() const noexcept;
    double releaseStep() const noexcept               { return rels.step; }
    int   releaseAtomCount (int key) const noexcept   { return relKeyOk (key) ? rels.atoms[key - rels.firstKey] : 0; }
    ReleaseAtom releaseAtom (int key, int i) const noexcept;
    int   releaseLocalCount (int key) const noexcept  { return relKeyOk (key) ? rels.locals[key - rels.firstKey] : 0; }
    ReleaseMode releaseLocal (int key, int i) const noexcept;
    /** The length of the key's rel recording (s; 0 when the blob does not say): the sampler's region ends there. */
    double releaseSeconds (int key) const noexcept    { return relKeyOk (key) ? rels.sourceMs[key - rels.firstKey] * 1.0e-3 : 0.0; }
    int   maxReleaseAtoms() const noexcept;
    int   maxReleaseLocals() const noexcept;

    static constexpr int kPedalDown = 0, kPedalUp = 1;
    int   pedalTables() const noexcept                { return valid ? pedl.tables : 0; }
    int   pedalKind (int t) const noexcept            { return pedlOk (t) ? pedl.kind[t] : -1; }
    int   pedalVariant (int t) const noexcept         { return pedlOk (t) ? pedl.variant[t] : 0; }
    int   pedalModeCount (int t) const noexcept       { return pedlOk (t) ? pedl.modes[t] : 0; }
    float pedalVolumeDb (int t) const noexcept        { return pedlOk (t) ? pedl.volumeDb[t] : 0.0f; }
    double pedalStep() const noexcept                 { return pedl.step; }
    ReleaseMode pedalMode (int t, int i) const noexcept;
    int   maxPedalModes() const noexcept;

    //==========================================================================
    // HARM (B18): the release string resonance, the SFZ's harm{L,S,V3} recordings per 3-key zone as tables of
    // RELS's form (atoms on the GLOB poles, local modes; recording units at full scale), each with its SFZ region
    // (keys, velocities) and level rule. Decoded on lookup.
    static constexpr int kHarmL = 0, kHarmS = 1, kHarmV3 = 2;
    struct HarmRule
    {
        float volumeDb = 0.0f;            // the region's volume
        float veltrack = 0.0f;            // its amp_veltrack (the notes': harmNoteVeltrack())
        float ageDbPerSecond = 0.0f;      // its rt_decay: dB less per second of note age
    };
    int   harmTables() const noexcept                 { return valid ? harm.tables : 0; }
    int   harmSet (int t) const noexcept              { return harmOk (t) ? harm.set[t] : -1; }
    int   harmZone (int t) const noexcept             { return harmOk (t) ? harm.zone[t] : -1; }
    /** The tables a release of `key` struck at MIDI `velocity` plays (the SFZ's regions holding both), at most
        `max` of them, into `out`: their count. */
    int   harmTablesFor (int key, int velocity, int* out, int max) const noexcept;
    HarmRule harmRule (int t) const noexcept          { return harmOk (t) ? harm.rule[t] : HarmRule{}; }
    float harmNoteVeltrack() const noexcept           { return harm.noteVeltrack; }
    double harmStep() const noexcept                  { return harm.step; }
    /** Table t's recording length (s): the sampler's region ends there. */
    double harmSeconds (int t) const noexcept         { return harmOk (t) ? harm.sourceMs[t] * 1.0e-3 : 0.0; }
    int   harmAtomCount (int t) const noexcept        { return harmOk (t) ? harm.atoms[t] : 0; }
    ReleaseAtom harmAtom (int t, int i) const noexcept;
    int   harmLocalCount (int t) const noexcept       { return harmOk (t) ? harm.locals[t] : 0; }
    ReleaseMode harmLocal (int t, int i) const noexcept;
    int   maxHarmAtoms() const noexcept;
    int   maxHarmLocals() const noexcept;

private:
    struct Anchor
    {
        int key = 0, modes = 0, strikeModes = 0;
        float f1 = 0, levelDb = 0;
        float onset[kLayers] {};
        std::size_t strgOffset = 0;   // byte offset of the first mode record in `bytes`
        std::size_t strkOffset = 0;   // byte offset of the first strike-mode record
        std::size_t strikeIndex = 0;  // index of its first strike mode in `companions`
        std::size_t modeIndex = 0;    // index of its first mode in `modeAmps`
    };

    static constexpr std::size_t kModeRecord = 10 + (std::size_t) kLayers * kChannels * 4;   // 138
    static constexpr std::size_t kKeyRecord = 80;

    struct Glob
    {
        int poles = 0, bands = 0, form = kBodyFree4, refLayer = 12, stored = 0, refStored = 0;
        int layers[kLayers] {};
        std::size_t poleAt = 0, ampAt = 0, gainAt = 0;   // byte offsets in `bytes`
    };
    struct Strk
    {
        int stored = 0;
        int layers[kLayers] {};
        double pre = 0.002, step = 0.00025;
        std::size_t record = 0;                          // bytes per mode: 10 + 8 x stored
    };

    static constexpr int kMaxRelKeys = 128, kMaxExtras = 8, kMaxPedalTables = 8;
    static constexpr std::size_t kRelAtomRecord = 12, kRelModeRecord = 18;
    struct Rels
    {
        int keys = 0, firstKey = 0, firstUndamped = 128, extras = 0;
        float split = 1000.0f;
        ReleaseRule rule;
        double step = 256.0 / 48000.0;
        float extra[kMaxExtras] {};
        float damp[kMaxRelKeys][2] {};
        int atoms[kMaxRelKeys] {}, locals[kMaxRelKeys] {};
        std::size_t atomAt[kMaxRelKeys] {}, localAt[kMaxRelKeys] {};   // byte offsets in `bytes`
        int sourceMs[kMaxRelKeys] {};                                   // each key's rel recording (ms)
    };
    struct Pedl
    {
        int tables = 0;
        double step = 256.0 / 48000.0;
        int kind[kMaxPedalTables] {}, variant[kMaxPedalTables] {}, modes[kMaxPedalTables] {};
        float volumeDb[kMaxPedalTables] {};
        std::size_t modeAt[kMaxPedalTables] {};
    };

    static constexpr int kMaxHarmTables = 128;
    static constexpr std::size_t kHarmTableRecord = 24;
    struct Harm
    {
        int tables = 0, extras = 0;
        double step = 512.0 / 48000.0;
        float noteVeltrack = 0.73f;
        float extra[kMaxExtras] {};
        int set[kMaxHarmTables] {}, zone[kMaxHarmTables] {}, lokey[kMaxHarmTables] {}, hikey[kMaxHarmTables] {};
        int lovel[kMaxHarmTables] {}, hivel[kMaxHarmTables] {};
        HarmRule rule[kMaxHarmTables] {};
        int sourceMs[kMaxHarmTables] {};                       // each table's recording (ms)
        int atoms[kMaxHarmTables] {}, locals[kMaxHarmTables] {};
        std::size_t atomAt[kMaxHarmTables] {}, localAt[kMaxHarmTables] {};   // byte offsets in `bytes`
    };
    bool harmOk (int t) const noexcept { return valid && t >= 0 && t < harm.tables; }
    bool parseHarm (const std::uint8_t* p, std::size_t n, std::size_t at) noexcept;
    /** RELS's atom record at `at`, its extra decay index resolved against `extras`. */
    ReleaseAtom atomRecord (std::size_t at, const float* extras) const noexcept;

    bool relKeyOk (int key) const noexcept { return valid && rels.keys > 0 && key >= rels.firstKey && key < rels.firstKey + rels.keys; }
    bool pedlOk (int t) const noexcept { return valid && t >= 0 && t < pedl.tables; }
    bool parseRels (const std::uint8_t* p, std::size_t n, std::size_t at) noexcept;
    bool parsePedl (const std::uint8_t* p, std::size_t n, std::size_t at) noexcept;
    std::complex<float> ampAt (std::size_t at) const noexcept;
    ReleaseMode modeRecord (std::size_t at) const noexcept;

    bool bodyOk (int p) const noexcept { return valid && p >= 0 && p < glob.poles; }
    bool strikeOk (int a, int i) const noexcept { return inRange (a) && i >= 0 && i < anchors[(size_t) a].strikeModes; }
    std::size_t strikeBase (int a, int i) const noexcept
    {
        return anchors[(size_t) a].strkOffset + (std::size_t) i * strk.record;
    }
    bool parseGlob (const std::uint8_t* p, std::size_t n, std::size_t at) noexcept;
    bool parseStrk (const std::uint8_t* p, std::size_t n, std::size_t at) noexcept;
    bool parseXfad (const std::uint8_t* p, std::size_t n, std::size_t at) noexcept;
    bool inRange (int a) const noexcept { return valid && a >= 0 && a < (int) anchors.size(); }
    bool modeOk (int a, int m) const noexcept { return inRange (a) && m >= 0 && m < anchors[(size_t) a].modes; }
    std::size_t modeBase (int a, int m) const noexcept { return anchors[(size_t) a].strgOffset + (std::size_t) m * kModeRecord; }
    float readF32 (std::size_t at) const noexcept;
    std::int16_t readI16 (std::size_t at) const noexcept;
    bool parse() noexcept;
    /** The tables derived at load (after parse): the poles' crossfade bands and the strike modes' companion flags, and
        every RELS / HARM atom and local mode and every PEDL mode decoded once (H1c: a release's set-up reads them as
        copies, the same values as decoding the bytes). */
    void derive();
    // The uncached computations behind the H1e tables below (the tables hold their exact results).
    std::complex<float> computeAmplitude (int a, int m, int layer, int channel) const noexcept;
    std::complex<float> computeStrikeAmplitudeAt (int a, int i, const StrikeBlend& b, int ch) const noexcept;
    Crossfade computeCrossfade (int a, float velocity) const noexcept;

    bool valid = false;
    std::vector<std::uint8_t> bytes;     // the whole blob (STRG, GLOB and STRK are decoded on lookup)
    std::vector<Anchor> anchors;
    std::vector<std::uint8_t> poleBands;   // bodyCrossfadeBand
    std::vector<std::uint8_t> companions;  // strikeFollowsBody, per strike mode of every anchor
    // H1e: a strike's set-up reads these (derive(), once per process; ~3.3 MB with the embedded model), each the exact
    // result of its computation for the same inputs: amplitude() per mode x layer x channel (1.65 MB), strikeAmplitudeAt()
    // at each layer centre per strike mode x layer x channel (0.67 MB), and crossfade() per anchor x integer
    // velocity 0..127 (0.95 MB).
    static constexpr int kCrossfadeMemoVelocities = 128;
    std::vector<std::complex<float>> modeAmps, strikeCentreAmps;
    std::vector<Crossfade> crossfadeMemo;
    // The decoded release tables (derive()): each key's / table's entries from its base index.
    std::vector<ReleaseAtom> relAtomList, harmAtomList;
    std::vector<ReleaseMode> relLocalList, harmLocalList, pedalModeList;
    std::size_t relAtomBase[kMaxRelKeys] {}, relLocalBase[kMaxRelKeys] {};
    std::size_t harmAtomBase[kMaxHarmTables] {}, harmLocalBase[kMaxHarmTables] {};
    std::size_t pedalModeBase[kMaxPedalTables] {};
    int centres[kLayers] {};
    float magStepDb = 0.01f;
    Glob glob;
    Strk strk;
    Rels rels;
    Pedl pedl;
    Harm harm;
    struct Xfad
    {
        std::size_t at = 0;                // byte offset of anchor 0's first record in `bytes` (0: no XFAD)
    };
    static constexpr int kXfadPairs = kLayers - 1, kXfadWindows = 2;
    static constexpr std::size_t kXfadRecord = 6;   // per band: i16 Gaa, i16 Gbb (0.01 dB), i16 rho (1 / 32767)
    Xfad xfad;
    std::vector<char> creditText;   // NUL-terminated (no std::string: the WebAssembly build has no exceptions)
};

} // namespace petrichor
