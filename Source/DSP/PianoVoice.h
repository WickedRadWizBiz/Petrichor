#pragma once

#include <vector>
#include "Atmosphere.h"
#include "KolmogorovNoise.h"
#include "PianoModel.h"
#include "StormWind.h"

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
    float rumbleLevel     = 0.5f;    // 0..1, rumble aftertouch level (reserved for B10: inert for now)
    float rumbleSeconds   = 3.5f;    // how long the rumble lasts (reserved for B10: inert for now)
    float character       = 0.0f;    // 0 = I, the Salamander grand (Yamaha C5) synthesised; 1 = II, Rhodes-style tine piano
    float stereoWidth     = 0.7f;    // 0..1; I: 0.7 = as recorded, 0 = mono; II: key pan and mode-pair width
    bool  softPedal       = false;   // una corda
};

/** Wind fused into the note, read every control tick. */
struct VoiceWindSettings
{
    float fuse   = 1.0f;  // 0 = overlay only (note untouched), 1 = fully fused
    float pitch  = 0.35f; // how far the note's pitch follows the wind, like an Aeolian tone (f ~ U)
    float timbre = 0.4f;  // gust-driven brightness tilt + resonant band-pass sweep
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
    and decay x 2^(d/12)), blended between velocity layers, at the recorded tuning x a4/440 and the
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
    the soft re-contacts, and every mode's drive is weighted by exp(-alpha(f) x).

    WIND (fused) bends the string modes (f ~ U) and tilts their weights; RAIN (fused) lands on the
    strings as impulses and hiss, scaled by the strike's open-loop reference energy.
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

    /** Key released with no pedal: the dampers add a decay rate to every string mode (keys from F#6 up have none). */
    void startDamper() noexcept;

    /** Silences the voice at once (all-sound-off). Real-time safe. */
    void kill() noexcept;

    /** Fade out quickly so the voice can be reused (voice stealing). */
    void beginSteal() noexcept;

    /** Called every control period. rainHiss is the fused rain-hiss level relative to the string. */
    void controlTick (const WindState& wind, const VoiceWindSettings& settings, float rainHiss, float dt) noexcept;

    /** Stereo width (0..1), read at control rate; see StrikeSettings::stereoWidth. */
    void setStereoWidth (float width) noexcept;

    /** A raindrop lands on this string. amount is relative to the string's current amplitude. */
    void rainDrop (float amount, float impactCentreHz) noexcept;

    /** Renders numSamples of stereo output, overwriting left and right. */
    void render (float* left, float* right, int numSamples) noexcept;

    /** Renders the mid signal (L + R) / 2, overwriting out (tests and analysis). */
    void render (float* out, int numSamples) noexcept;

    bool  isActive() const noexcept            { return active; }
    bool  isStealing() const noexcept          { return stealing; }
    bool  isDamped() const noexcept            { return damping; }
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
    /** True when the latest strike came from PianoModel (Piano I or the I <-> II morph). */
    bool usesModel() const noexcept        { return modelStrike; }

    // Exposed for tests / visualisation.
    static float inharmonicity (int midiKey) noexcept;
    static float stretchCents (int midiKey) noexcept;
    static float promptT60 (int midiKey) noexcept;

    /** Piano I's one global gain from the model's recording units to the output (dB); see PianoVoice.cpp. */
    static float modelGainDb() noexcept;

    /** How strongly thunder's register overlaps a key: 0 from middle C up, rising to 1 at A0 (for the rumble aftertouch). */
    static float thunderKeyWeight (int midiKey) noexcept;

private:
    struct HammerSetup
    {
        float corner = 0, cornerMeasured = 0, cornerRef = 0, order = 2.0f, orderRef = 2.0f;
        float impulse = 0, impulseMeasured = 0, feltRef = 0, strikePoint = 0.12f, kNorm = 0;
    };

    void  strikeLegacy (int midiKey, int k, float v, float c, const HammerSetup& h, const StrikeSettings& s,
                        float absorbingDistance, float& hammerEnergy) noexcept;
    void  strikeModel (int midiKey, int k, float v, float c, const HammerSetup& h, const StrikeSettings& s,
                       float absorbingDistance, float& hammerEnergy) noexcept;
    void  buildForce (const StrikeSettings& s, const HammerSetup& h, bool withMeasured);
    void  makePulse (float corner, float order, float impulse, float* out, int& length) const noexcept;
    void  pulseTransform (const float* pulse, int length, int count, float* outRe, float* outIm) const noexcept;
    void  renderChunk (float* left, float* right, int n) noexcept;
    void  applyPitchRatio (float ratio) noexcept;
    void  updateWeights (float centreHz, float emphasis, float tilt) noexcept;
    void  updateCoefficients() noexcept;
    void  trimSilentModes() noexcept;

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
    alignas (32) float partShape[kMaxModes] {};  // how a drop on the string reaches each mode
    alignas (32) float crackDrive[kMaxModes] {}; // how the crack's broadband force reaches each mode
    alignas (32) float hissDrive[kMaxModes] {};
    alignas (32) float weight[kMaxModes] {};
    alignas (32) float modeHz[kMaxModes] {};
    alignas (32) float octaves[kMaxModes] {};    // log2(f_mode / f1), for the brightness tilt
    alignas (32) float hitShape[kMaxModes] {};   // scratch for rain drops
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
    int numModes = 0;
    bool poleCorrection = false;

    // Strike scratch (kept off the stack): the model's modes before they are laid out.
    struct ModelScratch
    {
        // the anchor's modes (index i, the model's order)
        double freq[kMaxModes] {};
        float sigma[kMaxModes] {}, energy[kMaxModes] {}, scale[kMaxModes] {};
        float aLr[kMaxModes] {}, aLi[kMaxModes] {}, aRr[kMaxModes] {}, aRi[kMaxModes] {};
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
    std::vector<ModelScratch> model;   // one element, allocated in prepare()

    // Hammer-string contact: the full excitation force, built at strike time (allocated in prepare).
    std::vector<float> force, forceDiff, scratch, measured;
    std::vector<float> crackForce, crackScratch; // the crack, kept apart: it drives the modes by their shape
    int maxExcitation = 0, maxForce = 0;
    int forceLength = 0, forcePos = 0, stepAt = -1, measuredLength = 0, currentPulseLength = 0;

    // Per-chunk scratch for the block inner loop.
    alignas (32) float accL[kChunk][kLanes] {};
    alignas (32) float accR[kChunk][kLanes] {};
    alignas (32) float chunkForce[kChunk] {}, chunkDiff[kChunk] {}, chunkCrack[kChunk] {}, chunkStep[kChunk] {};
    alignas (32) float monoL[kChunk] {}, monoR[kChunk] {};

    // State
    bool active = false, damping = false, stealing = false, modelStrike = false;
    int key = 60;
    float velocity = 0.0f;
    float fundamentalHz = 261.6f;
    float dampCoef = 1.0f;
    float stealGain = 1.0f, stealStep = 0.0f;
    float energy = 0.0f, level = 0.0f;
    float outputGain = 1.0f;
    float distanceFraction = 0.0f, strikeDistance = 0.0f;
    float timeSinceStrike = 0.0f;
    float glideDepth = 0.0f;
    float currentRatio = 1.0f;
    float swellGain = 1.0f, swellTarget = 1.0f, swellStep = 0.0f;
    float lastCentre = -1.0f, lastEmphasis = -1.0f, lastTilt = 0.0f;
    float hissAmp = 0.0f;
    float character = 0.0f; // I (0) .. II (1) of the latest strike
    float stereoWidth = 0.7f, panL = 0.70710678f, panR = 0.70710678f;
    float attackGain = 1.0f, attackCoef = 1.0f; // II's soft onset
    // Open-loop reference envelope of the strike (captured after contact, decays at the string's
    // slowest rate). Rain rides on this, never on the live energy, so it cannot sustain itself.
    float referenceEnergy = 0.0f, referenceDecay = 0.0f;
    float strikeEnergy = 0.0f; // expected energy of the latest strike, until the contact has delivered it

    // Wind
    KolmogorovNoise lfo;
    float lfoValue = 0.0f;

    // Irregular swells t_k, width tau_k, height a_k: r(t) = sum a_k (u/tau_k) e^(1 - u/tau_k), u = t - t_k.
    // Used by the rumble aftertouch (B10). Not instantiated or run yet.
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
    };
    float windSwell = 1.0f;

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
