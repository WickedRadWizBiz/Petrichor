#pragma once

#include <vector>
#include "Atmosphere.h"
#include "KolmogorovNoise.h"
#include "PianoBody.h"
#include "PianoModel.h"
#include "StormWind.h"
#include "TineLevelTable.h"

namespace petrichor
{

/** Settings captured when a key is struck. */
struct StrikeSettings
{
    float a4Hz            = 440.0f;
    float hammerHardness  = 0.5f;    // 0..1, felt stiffness
    float decayScale      = 1.0f;    // multiplies every string T60
    float unisonCents     = 1.2f;    // mistuning between the unison strings (I: 1.2 = as recorded)
    float maxDistanceM    = 1200.0f; // distance of a velocity-1 strike
    float absorption      = 0.5f;    // 0..1, scales alpha(f): how strongly distance darkens the strike
    float crackLevel      = 0.5f;    // broadband crack S(t) = A e^(-t/tau) n(t) in the hammer force
    float multipath       = 0.2f;    // 0..1, rolling multipath in the hammer-string contact
    float rumbleLevel     = 0.5f;    // 0..1, rumble modulation depth below C4 (0 = off): sag and darkening scale with it
    float rumbleSeconds   = 3.5f;    // rumble swell train's time scale T (s), x (0.5 + 0.5 d)
    float character       = 0.0f;    // 0 = I, the Salamander grand (Yamaha C5) synthesised; 1 = II, Rhodes-style tine piano
    float stereoWidth     = 0.7f;    // 0..1; I: 0.7 = as recorded, 0 = mono; II: key pan and mode-pair width
    bool  softPedal       = false;   // una corda
};

/** Wind fused into the note, read every control tick. */
struct VoiceWindSettings
{
    float fuse   = 1.0f;  // 0 = overlay only (note untouched), 1 = fully fused
    float pitch  = 0.35f; // how far the note's pitch follows the wind, like an Aeolian tone (f ~ U)
    float timbre = 0.4f;  // gust-driven brightness tilt + resonant band-pass sweep, level-neutral
};

/**
    One piano key, synthesised modally, in stereo.

    Every mode i is a complex one-pole resonator with state s_i (s <- z s + drive), and the voice
    outputs yL = sum Re(cL_i s_i), yR = sum Re(cR_i s_i): the state carries the mode's channel-RMS
    amplitude and cL, cR carry how it reaches each channel, so everything that works in state units
    (fused rain, the crack, the reference energy, voice stealing) keeps its meaning.

    PIANO I IS SYNTHESISED FROM PianoModel: up to kMaxModes string modes of the nearest sampled key
    of the Salamander Grand Piano V3 (Yamaha C5, Alexander Holm, CC BY 3.0) - frequencies, decays and
    complex L/R amplitudes fitted to the recordings, transposed by the semitone distance d (frequency
    and decay x 2^(d/12), both parts about one pivot, the sound's first instant), at a layer centre that layer,
    between two the crossfade of both (B20, PianoModel::crossfade: weights per third-octave band from the layers'
    coherent band powers, the sound starting between the parts' onsets at the dominant one's; the earlier part is
    advanced to that start, the later one's part is masked until its own onset),
    at the recorded tuning x a4/440 and the
    recorded key balance (one global gain). No recorded audio: only poles and amplitudes. At default
    settings the voice reproduces the fitted model exactly: at the strike each mode's state is set to
    its fitted amplitude, and everything the current strike does differently from the recorded one
    (hammer hardness, re-contacts, una corda) arrives as the difference force (f_cur - f_meas) through
    the complex drive d = A / F_meas(z), where F_meas is the transform of the sampled default-hardness
    pulse at the mode's pole. So the free response is A F_cur / F_meas, with phase.

    PIANO II stays synthetic (a tine through a pickup), mono with a key pan and a prompt-minus-
    aftersound side, all expressed as per-mode cL, cR with exactly the numbers it always had.
    I <-> II morphs per partial: the strongest measured component into II's prompt mode, the second
    into its aftersound (frequencies and decays geometric, amplitudes linear), the rest fade out.

    THUNDER IS THE HAMMER-STRING INTERACTION: velocity is distance, the force carries the crack and
    the soft re-contacts, and every mode's drive is weighted by exp(-alpha(f) x). Below middle C the
    rumble follows as a modulation that adds no sound: during each swell m(t) of thunder's swell train
    the string's pitch sags a few cents and its tone darkens toward thunder's rumble spectrum |HP1 LP2|,
    level-neutral (see startThunder() and controlTick()). The damper stops it.

    THE FUSED STORM CHANGES CHARACTER, NOT LEVEL. WIND (fused) bends the string modes (f ~ U^delta) and
    recolours them with a band-pass sweep and a brightness tilt, normalised to the strike's open-loop
    predicted output (startReference()), so the level holds. RAIN (fused) lands as small decaying detune
    kicks on the partials in each drop's impact band, so the upper partials shimmer. Nothing fused adds
    energy to the modes.
*/
class PianoVoice
{
public:
    static constexpr int kMaxPartials     = 96;
    static constexpr int kModesPerPartial = 2;      // II (and the analytic fallback): prompt and aftersound
    static constexpr int kLanes           = 8;
    static constexpr int kMaxModes        = 320;    // 40 groups of 8
    static constexpr int kChunk           = 32;     // samples per inner block (the engine's control period)

    void prepare (double sampleRate, uint32_t seed);

    /** Strike (or re-strike) the string. velocity01 = MIDI velocity / 127. */
    void strike (int midiKey, float velocity01, const StrikeSettings& settings);

    /** Key released with no pedal: the dampers add a decay rate to every string mode (keys from F#6 up have none).
        Piano I's rates are the measured ones (PianoModel::damperRate, two per key); II keeps its own law. Only the
        first call after a strike acts (isReleased()). */
    void startDamper() noexcept;

    /** Piano I's release noise for the latest strike, at the SFZ's level for rel<n> at this moment (velocity
        tracking and rt_decay over the time since the strike) x (1 - c) x the global gain; invalid for Piano II,
        the analytic fallback or a blob without release data. */
    BodyRelease getBodyRelease() const noexcept;

    /** Silences the voice at once (all-sound-off). Real-time safe. */
    void kill() noexcept;

    /** Fade out quickly so the voice can be reused (voice stealing). */
    void beginSteal() noexcept;

    /** H1c: this voice stands in for `from`, a voice being stolen, so that the stolen voice's next note can be struck
        here during the fade: everything `from` holds, as the fade will leave it (endFade()). The engine then strikes
        this one and, when the fade has ended, takes `from`'s wind LFO (takeWindLfo(), it runs on during the fade) and
        puts this voice in `from`'s place: the note is the one `from` would have played (bit for bit). */
    void standInFor (const PianoVoice& from) noexcept;
    void takeWindLfo (const PianoVoice& from) noexcept { lfo = from.lfo; lfoValue = from.lfoValue; }

    /** Called every control period. rainKickCents is the fused rain's detune kick for a drop of typical
        strength (cents, 0 = no fused rain); the drops themselves arrive through rainDrop(). */
    void controlTick (const WindState& wind, const VoiceWindSettings& settings, float rainKickCents, float dt) noexcept;

    /** Stereo width (0..1), read at control rate; see StrikeSettings::stereoWidth. */
    void setStereoWidth (float width) noexcept;

    /** A raindrop lands on this string: a detune kick of strength x the latest rainKickCents on the partials
        in its impact band (signed: + sharp, - flat), decaying over kRainKickSeconds. Adds no energy. */
    void rainDrop (float strength, float impactCentreHz) noexcept;

    /** Renders numSamples of stereo output, overwriting left and right. */
    void render (float* left, float* right, int numSamples) noexcept;

    /** Renders the mid signal (L + R) / 2, overwriting out (tests and analysis). */
    void render (float* out, int numSamples) noexcept;

    /** Pulls I's modes back onto their exact poles for the samples rendered since the last pull. render() does it
        each kChunk samples; the engine calls it at the end of each control tick, so the pulls land on the same
        samples however a host splits its blocks. */
    void correctPoles() noexcept;

    bool  isActive() const noexcept            { return active; }
    bool  isStealing() const noexcept          { return stealing; }
    /** H1c: about how many samples the steal's fade has left (0 when not stealing): the engine's schedule only. */
    int   stealSamplesLeft() const noexcept    { return stealing && stealStep > 0.0f ? (int) std::ceil (stealGain / stealStep) : 0; }
    bool  isDamped() const noexcept            { return damping; }
    bool  isReleased() const noexcept          { return released; }
    int   getKey() const noexcept              { return key; }
    float getDistanceFraction() const noexcept { return distanceFraction; }
    float getStrikeDistance() const noexcept   { return strikeDistance; }
    float getVelocity() const noexcept         { return velocity; }
    float getFundamentalHz() const noexcept    { return fundamentalHz; }

    /** Current kinetic-energy estimate of the string (sum of |mode|^2), used for voice stealing. */
    float getEnergy() const noexcept { return energy; }

    /** Smoothed output level for the UI. */
    float getLevel() const noexcept { return level; }

    /** Current local turbulence (unit variance) and wind pitch ratio, for tests and the visualiser. */
    float getWindLfo() const noexcept    { return lfoValue; }
    float getPitchRatio() const noexcept { return currentRatio; }

    int getNumActiveModes() const noexcept { return numModes; }
    int getForceLength() const noexcept    { return forceLength; }
    const float* getForce() const noexcept { return force.data(); }
    /** Frequency of mode i (Hz; 0 for an unused slot), i < getNumActiveModes(). */
    float getModeHz (int i) const noexcept { return i >= 0 && i < kMaxModes ? modeHz[i] : 0.0f; }
    /** Thunder's rumble modulation of the latest strike: true while it runs, its current depth x envelope
        D m(t) (0..1.2), and the time (s after the strike) its swell train ends. */
    bool  isRumbling() const noexcept          { return thunder.on; }
    float getRumbleEnvelope() const noexcept   { return thunder.current; }
    float getRumbleSeconds() const noexcept    { return thunder.endSeconds; }
    /** Fused rain: the current detune of mode i (cents). */
    float getModeDetuneCents (int i) const noexcept { return i >= 0 && i < kMaxModes ? detune[i] * kCentsPerFraction : 0.0f; }
    /** True when the latest strike came from PianoModel (Piano I or the I <-> II morph). */
    bool usesModel() const noexcept        { return modelStrike; }
    /** What the latest strike hands to the shared body (classes G and K); invalid for Piano II and the fallback.
        Its sample 0 is the voice's next rendered sample. */
    const BodyStrike& getBodyStrike() const noexcept { return bodyStrike; }

    /** H1e: what a strike of `midiKey` at `velocity01` with `s` will hand the body, known before striking: its anchor,
        the crossfade's parts and the most re-contact taps it can have (1 + round (4 multipath d), at most
        BodyStrike::kMaxTaps; the 20 ms span can only drop some). parts 0: it hands the body nothing (Piano II, or no
        model). */
    struct BodyStrikeShape
    {
        int anchor = -1, parts = 0, taps = 0;
        int contacts() const noexcept { return parts * taps; }
    };
    static BodyStrikeShape bodyStrikeShape (int midiKey, float velocity01, const StrikeSettings& s) noexcept;

    // Exposed for tests / visualisation.
    static float inharmonicity (int midiKey) noexcept;
    static float stretchCents (int midiKey) noexcept;
    static float promptT60 (int midiKey) noexcept;

    /** Piano II's level (dB) for a key and velocity, applied to its drive (prompt, aftersound, bell, crack, knock): a
        table fitted by Tools/fit_tine_level.py so that II's ISO 532-1 loudness follows Piano I's smoothed curve plus
        one global offset (TineLevelTable.h, generated). */
    static float tineLevelDb (int midiKey, float velocity01) noexcept;

    /** Piano I's one global gain from the model's recording units to the output (dB); see PianoVoice.cpp. */
    static float modelGainDb() noexcept;

    /** How strongly thunder's register overlaps a key: 0 from middle C up, rising to 1 at A0 (for the rumble). */
    static float thunderKeyWeight (int midiKey) noexcept;

    /** The rumble modulation's depth D = mix x (0.6 + 0.4 d) x w (0..1): 0 from middle C up or at mix 0.
        At the swell envelope m the pitch sags kRumbleSagCents x D x m cents and the darkening exponent is
        kRumbleDarken x D x m (see startThunder()). */
    static float rumbleDepth (int midiKey, float mix, float distanceFraction) noexcept;

    /** Thunder's rumble modulation at full depth (D = 1, m = 1): pitch sag (cents), and the exponent on
        thunder's rumble spectrum |HP1 LP2|(f) / |HP1 LP2|(f1) that darkens each mode's weight. */
    static constexpr float kRumbleSagCents = 20.0f;
    static constexpr float kRumbleDarken   = 0.45f;
    /** Fused wind: its pitch bend grows in over a voice's first strike, a smoothstep over this time (s), so
        the strings stay in phase with the body's unbent strike modes (class K) through the attack. */
    static constexpr float kWindPitchOnset = 0.25f;
    /** Fused rain: a drop's detune kick decays with this time constant (s). */
    static constexpr float kRainKickSeconds = 0.04f;
    static constexpr float kCentsPerFraction = 1731.2340f; // 1200 / ln 2: a small frequency fraction in cents

private:
    struct HammerSetup
    {
        float corner = 0, cornerMeasured = 0, cornerRef = 0, order = 2.0f, orderRef = 2.0f;
        float impulse = 0, impulseMeasured = 0, feltRef = 0, strikePoint = 0.12f, kNorm = 0;
        float tineLevelDb = 0, tineGain = 1.0f;   // II's level (tineLevelDb()), in its drive
    };

    void  strikeLegacy (int midiKey, int k, float v, float c, const HammerSetup& h, const StrikeSettings& s,
                        float absorbingDistance, float& hammerEnergy) noexcept;
    void  strikeModel (int midiKey, int k, float v, float c, const HammerSetup& h, const StrikeSettings& s,
                       float absorbingDistance, float& hammerEnergy) noexcept;
    void  buildForce (const StrikeSettings& s, const HammerSetup& h, bool withMeasured);
    void  makePulse (float corner, float order, float impulse, float* out, int& length) const noexcept;
    void  pulseTransform (const float* pulse, int length, int count, float* outRe, float* outIm) const noexcept;
    void  renderChunk (float* left, float* right, int n) noexcept;
    void  renderMask (int n) noexcept;
    void  applyPitchRatio (float bend, float glide) noexcept;
    void  updateWeights (float centreHz, float emphasis, float tilt, float darken) noexcept;
    void  updateCoefficients() noexcept;
    void  trimSilentModes() noexcept;
    void  startThunder (const StrikeSettings& s, int midiKey) noexcept;
    /** The state a stolen voice's fade leaves (renderChunk() at its end). */
    void  endFade() noexcept;
    void  startReference (bool continuing) noexcept;
    void  updateClusterPower() noexcept;
    void  flushReference() noexcept;

    float fs = 48000.0f;

    // Mode bank (structure of arrays, 8 lanes, so the inner loops vectorise).
    alignas (32) float re[kMaxModes] {};
    alignas (32) float im[kMaxModes] {};
    alignas (32) float zr[kMaxModes] {};
    alignas (32) float zi[kMaxModes] {};
    alignas (32) float zr0[kMaxModes] {};
    alignas (32) float zi0[kMaxModes] {};
    alignas (32) float omega[kMaxModes] {};
    // Drives: dII on the current force (II's own drive), dI on the difference force f_cur - f_meas
    // (I: A / F_meas), and the step S that sets I's fitted amplitude at the onset sample.
    alignas (32) float dIIr[kMaxModes] {};
    alignas (32) float dIIi[kMaxModes] {};
    alignas (32) float dIr[kMaxModes] {};
    alignas (32) float dIi[kMaxModes] {};
    alignas (32) float stepRe[kMaxModes] {};
    alignas (32) float stepIm[kMaxModes] {};
    alignas (32) float crackDrive[kMaxModes] {}; // how the crack's broadband force reaches each mode
    alignas (32) float weight[kMaxModes] {};
    alignas (32) float modeHz[kMaxModes] {};
    alignas (32) float octaves[kMaxModes] {};    // log2(f_mode / f1), for the brightness tilt
    // Fused storm, all open loop. The level reference of every recolouring: the complex state the strikes
    // leave in each mode (refRe/Im, never the live state), turning at the mode's base pole once per
    // 32-sample control period (refStep = z0^32); modes within 4 Hz form a cluster (a partial's unison and
    // its fitted components, which can nearly cancel), whose output adds coherently, and clusters add as
    // powers (clusterPower: the mid's, clusterSide: the side's, at weight 1). Also thunder's darkening shape
    // ln(|H_r(f_i)| / |H_r(f1)|) and fused rain's detune (fraction of the mode's frequency).
    alignas (32) float refRe[kMaxModes] {};
    alignas (32) float refIm[kMaxModes] {};
    alignas (32) float refStepRe[kMaxModes] {};
    alignas (32) float refStepIm[kMaxModes] {};
    alignas (32) float thunderShape[kMaxModes] {};
    alignas (32) float detune[kMaxModes] {};
    alignas (32) float clusterOmega[kMaxModes] {}; // the mode's cluster centre (rad/sample): storm bends move a cluster as a whole
    int   clusterOf[kMaxModes] {}, clusterLead[kMaxModes] {};
    float clusterPower[kMaxModes] {}, clusterSide[kMaxModes] {}, clusterRe[4][kMaxModes] {};
    // The recolouring's level hold: one gain on the output's mid (L + R) / 2 and one on its side (L - R) / 2,
    // so the mono sum and both channels keep their predicted power (1 and 1 when nothing is recoloured).
    float gainMid = 1.0f, gainSide = 1.0f;
    int   clusterCount = 0, clusterAge = 1 << 20;
    int   refPending = 0;   // control periods the reference has not been turned by yet (flushReference())
    float refDamp = 1.0f;   // and the damper's decay over them
    // Output coefficient blocks: cL = w (mI + width sI + pl mII + width sII), cR = w (mI - width sI + pr mII - width sII).
    alignas (32) float mIr[kMaxModes] {};
    alignas (32) float mIi[kMaxModes] {};
    alignas (32) float sIr[kMaxModes] {};
    alignas (32) float sIi[kMaxModes] {};
    alignas (32) float mIIr[kMaxModes] {};
    alignas (32) float mIIi[kMaxModes] {};
    alignas (32) float sIIr[kMaxModes] {};
    alignas (32) float sIIi[kMaxModes] {};
    alignas (32) float cLr[kMaxModes] {};
    alignas (32) float cLi[kMaxModes] {};
    alignas (32) float cRr[kMaxModes] {};
    alignas (32) float cRi[kMaxModes] {};
    // I's pole correction per sample, log(z_exact / z_float): the float pole is the nearest float to the
    // model's exact one, and this keeps a slow mode's phase and decay true over many seconds.
    alignas (32) float corrRe[kMaxModes] {};
    alignas (32) float corrIm[kMaxModes] {};
    // The complex state the latest strike leaves in each mode (open loop): the level reference (refRe/Im).
    alignas (32) float noteRe[kMaxModes] {};
    alignas (32) float noteIm[kMaxModes] {};
    int numModes = 0;
    bool poleCorrection = false;
    int uncorrected = 0;   // samples rendered since the last correctPoles()
    // B20, the crossfade's later layer: the strings play both layers' sum from the earlier layer's onset, and this
    // mask takes the later one's part out again until its own onset (exact per channel). Mode i's mask is
    // Re((mid + width side) u) on L, Re((mid - width side) u) on R (x the mode's weight and the level hold's
    // gains, as cL / cR), u = 1 at sample maskStart, x z per sample, until maskEnd (samples since the strike).
    alignas (32) float maskMr[kMaxModes] {};
    alignas (32) float maskMi[kMaxModes] {};
    alignas (32) float maskSr[kMaxModes] {};
    alignas (32) float maskSi[kMaxModes] {};
    alignas (32) float maskUr[kMaxModes] {};
    alignas (32) float maskUi[kMaxModes] {};
    int maskStart = 0, maskEnd = 0, maskPos = 0;

    // Strike scratch (kept off the stack): the model's modes before they are laid out.
    struct ModelScratch
    {
        // the anchor's modes (index i, the model's order)
        double freq[kMaxModes] {};
        float sigma[kMaxModes] {}, energy[kMaxModes] {}, scale[kMaxModes] {};
        float aLr[kMaxModes] {}, aLi[kMaxModes] {}, aRr[kMaxModes] {}, aRi[kMaxModes] {};
        float xLr[kMaxModes] {}, xLi[kMaxModes] {}, xRr[kMaxModes] {}, xRi[kMaxModes] {};   // the later layer's part (B20)
        int   partial[kMaxModes] {}, role[kMaxModes] {};
        int   dominant[256] {}, second[256] {};
        float centre[256] {}, centreWeight[256] {};
        // the laid-out modes (index m): which model mode (-1: none), which II partial and slot
        // (0 prompt, 1 aftersound; -1 none), decay, I's gain into state units, the pulse transforms
        int   source[kMaxModes] {}, iiPartial[kMaxModes] {}, iiSlot[kMaxModes] {};
        double hz[kMaxModes] {};
        float decay[kMaxModes] {}, gainI[kMaxModes] {};
        float fmRe[kMaxModes] {}, fmIm[kMaxModes] {}, fcRe[kMaxModes] {}, fcIm[kMaxModes] {};
    };
    /** H1e: a buffer each strike writes before it reads (over the lengths it then uses), so a copy of the voice
        (standInFor()) does not copy it: the stand-in keeps its own, of the same size (prepare()). A copy
        construction still copies it. */
    template <typename T>
    struct StrikeBuffer : std::vector<T>
    {
        StrikeBuffer() = default;
        StrikeBuffer (const StrikeBuffer&) = default;
        StrikeBuffer& operator= (const StrikeBuffer&) noexcept { return *this; }
    };
    StrikeBuffer<ModelScratch> model;   // one element, allocated in prepare()

    // Hammer-string contact: the full excitation force, built at strike time (allocated in prepare).
    StrikeBuffer<float> force, forceDiff, scratch, measured;
    StrikeBuffer<float> crackForce, crackScratch; // the crack, kept apart: it drives the modes by their shape
    int maxExcitation = 0, maxForce = 0;
    int forceLength = 0, forcePos = 0, stepAt = -1, measuredLength = 0, currentPulseLength = 0;
    int forceOrigin = 0; // the first contact's sample in the force (the jitter): the reference's time origin
    // The latest contact's taps (gain, delay in samples, one-pole coefficient), handed to the body.
    int   tapCount = 0;
    int   tapDelay[8] {};
    float tapGain[8] {}, tapCoef[8] {};
    BodyStrike bodyStrike;       // the latest strike's hand-over to PianoBody

    // Per-chunk scratch for the block inner loop.
    alignas (32) float accL[kChunk][kLanes] {};
    alignas (32) float accR[kChunk][kLanes] {};
    alignas (32) float chunkForce[kChunk] {}, chunkDiff[kChunk] {}, chunkCrack[kChunk] {}, chunkStep[kChunk] {};
    alignas (32) float monoL[kChunk] {}, monoR[kChunk] {};

    // State
    bool active = false, damping = false, released = false, stealing = false, modelStrike = false;
    int key = 60;
    float velocity = 0.0f;
    float fundamentalHz = 261.6f;
    float dampCoef = 1.0f;
    float stealGain = 1.0f, stealStep = 0.0f;
    bool useAvx = false;   // the crack's deposit in AVX vectors (the CPU has them; the same values either way)
    float energy = 0.0f, level = 0.0f;
    float outputGain = 1.0f;
    float distanceFraction = 0.0f, strikeDistance = 0.0f;
    float timeSinceStrike = 0.0f;
    float windAge = 0.0f; // s since the voice's first strike (the wind bend's onset)
    float glideDepth = 0.0f;
    float currentRatio = 1.0f, currentBend = 1.0f, currentGlide = 1.0f; // total = bend x glide
    float lastCentre = -1.0f, lastEmphasis = -1.0f, lastTilt = 0.0f, lastDarken = 0.0f;
    int   weightAge = 0;    // control ticks since the weights were last renormalised
    float rainKick = 0.0f;  // fused rain: kick of a typical drop (cents), from the latest control tick
    bool  detuning = false; // fused rain: some mode carries a detune
    float character = 0.0f; // I (0) .. II (1) of the latest strike
    float stereoWidth = 0.7f, panL = 0.70710678f, panR = 0.70710678f;
    float attackGain = 1.0f, attackCoef = 1.0f; // II's soft onset
    // Open-loop reference envelope of the strike (captured after contact, decays at the string's
    // slowest rate): what fused rain chooses its strings by, never the live energy.
    float referenceEnergy = 0.0f, referenceDecay = 0.0f;
    float strikeEnergy = 0.0f; // expected energy of the latest strike, until the contact has delivered it

    // Wind
    KolmogorovNoise lfo;
    float lfoValue = 0.0f;

    // Irregular swells t_k, width tau_k, height a_k: r(t) = sum a_k (u/tau_k) e^(1 - u/tau_k), u = t - t_k.
    // The rumble modulation's envelope m(t) = min(r(t), 1.2).
    struct SwellTrain
    {
        static constexpr int kMaxSwells = 5;
        int   count = 0;
        float time[kMaxSwells] {}, width[kMaxSwells] {}, height[kMaxSwells] {};

        /** 2..4 swells over `seconds` (longer for distant strikes d in 0..1). */
        void build (Rng& r, float seconds, float d) noexcept
        {
            count = 2 + (int) (r.uniform() * 3.0f);
            float t = 0.03f + 0.07f * r.uniform();
            for (int i = 0; i < count; ++i)
            {
                time[i] = t;
                width[i] = (0.12f + 0.25f * r.uniform()) * (0.7f + 0.3f * d);
                height[i] = (i == 0 ? 1.0f : (0.55f + 0.45f * r.uniform()) * std::exp (-0.5f * t / seconds));
                t += seconds / (float) count * (0.6f + 0.8f * r.uniform());
            }
        }

        float value (float tSinceStrike) const noexcept
        {
            float acc = 0.0f;
            for (int i = 0; i < count; ++i)
            {
                const float u = tSinceStrike - time[i];
                if (u > 0.0f)
                {
                    const float x = u / width[i];
                    acc += height[i] * x * std::exp (1.0f - x);
                }
            }
            return acc;
        }

        /** When the train has faded: every swell is 8 widths past its start (x e^(1-x) < 0.008, -43 dB). */
        float end() const noexcept
        {
            float t = 0.0f;
            for (int i = 0; i < count; ++i)
                t = std::max (t, time[i] + 8.0f * width[i]);
            return t;
        }
    };
    // Thunder's rumble modulation (below middle C): adds no sound. During each swell m(t) the pitch sags
    // kRumbleSagCents x D x m cents and every mode's weight is darkened by exp(kRumbleDarken x D x m x
    // thunderShape_i), then renormalised to the open-loop level; the damper fades it out in ~50 ms.
    // Its own generator (voice seed x strike count x key), so no other random sequence moves.
    struct Thunder
    {
        bool  on = false;
        float depth = 0.0f;            // D = mix x (0.6 + 0.4 d) x w
        float endSeconds = 0.0f;       // the swell train's end, s after the strike
        float time = 0.0f;             // s since the strike
        float fade = 1.0f;             // 1, falling to 0 after the damper
        float current = 0.0f;          // D m(t) x fade at the latest control tick
        SwellTrain swells;
        Rng rng { 0x5EEDu };
    } thunder;
    uint32_t voiceSeed = 0, strikeCount = 0;

    // II's soundboard knock that accompanies the strike (heard directly, panned with the key).
    struct Thump
    {
        bool  active = false;
        float re = 0.0f, im = 0.0f, zr = 0.0f, zi = 0.0f;
        int   samplesLeft = 0, delay = 0;
    } thump;
    float tickThump() noexcept;

    Rng rng;
};

} // namespace petrichor
