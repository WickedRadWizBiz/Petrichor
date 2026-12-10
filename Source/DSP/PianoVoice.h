#pragma once

#include <vector>
#include "Atmosphere.h"
#include "KolmogorovNoise.h"
#include "PianoBody.h"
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
    float rumbleLevel     = 0.5f;    // 0..1, rumble aftertouch: -38 + 24 x level dB under the note (0 = off)
    float rumbleSeconds   = 3.5f;    // rumble aftertouch time scale T (s), x (0.5 + 0.5 d)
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
    the soft re-contacts, and every mode's drive is weighted by exp(-alpha(f) x). Below middle C a
    gentle rumble "aftertouch" follows: a low-frequency force on the string with thunder's rumble
    spectrum |HP1 LP2|, one tone per partial below 400 Hz (f_r = A m(t) sum_g b_g cos(W_g t + phi_g)),
    through the same drives, so it reaches the output only through the string's own modes. Its level
    A is set open loop at the strike, from the predicted rumble and note powers, so the rumble stays a
    fixed number of dB under the note (see startRumble()). The damper stops it.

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
    /** Rumble aftertouch of the latest strike: true while its force runs, the number of modes it drives,
        and the time (s after the strike) its force ends. */
    bool  isRumbling() const noexcept          { return rumble.on; }
    int   getRumbleModeCount() const noexcept  { return rumble.on ? rumble.count : rumble.lastCount; }
    float getRumbleSeconds() const noexcept    { return rumble.endSeconds; }
    /** True when the latest strike came from PianoModel (Piano I or the I <-> II morph). */
    bool usesModel() const noexcept        { return modelStrike; }
    /** What the latest strike hands to the shared body (classes G and K); invalid for Piano II and the fallback.
        Its sample 0 is the voice's next rendered sample. */
    const BodyStrike& getBodyStrike() const noexcept { return bodyStrike; }

    // Exposed for tests / visualisation.
    static float inharmonicity (int midiKey) noexcept;
    static float stretchCents (int midiKey) noexcept;
    static float promptT60 (int midiKey) noexcept;

    /** Piano I's one global gain from the model's recording units to the output (dB); see PianoVoice.cpp. */
    static float modelGainDb() noexcept;

    /** How strongly thunder's register overlaps a key: 0 from middle C up, rising to 1 at A0 (for the rumble aftertouch). */
    static float thunderKeyWeight (int midiKey) noexcept;

    /** The rumble aftertouch's level across the keys below middle C (amplitude, 1 at A0); 0 from middle C up. */
    static float rumbleKeyGain (int midiKey) noexcept;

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
    void  startRumble (const StrikeSettings& s, int midiKey) noexcept;
    void  renderRumble (int n) noexcept;
    void  endRumble() noexcept;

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
    // The complex state the latest strike leaves in each mode (open loop): the note the rumble is measured against.
    alignas (32) float noteRe[kMaxModes] {};
    alignas (32) float noteIm[kMaxModes] {};
    int numModes = 0;
    bool poleCorrection = false;

    // Rumble level prediction scratch (kept off the stack, allocated in prepare()). Modes closer than
    // 4 Hz form a cluster (a partial's unison components): within one the note's and the rumble's
    // components add coherently (beats included), and clusters add as powers.
    struct RumbleScratch
    {
        int   order[kMaxModes] {}, cluster[kMaxModes] {}, candidates[kMaxModes] {}, tone[kMaxModes] {};
        float score[kMaxModes] {};
        float aRe[kMaxModes] {}, aIm[kMaxModes] {}, eRe[kMaxModes] {}, eIm[kMaxModes] {}; // note: c s, its step
        float crackP[kMaxModes] {}, crackQ[kMaxModes] {};   // the crack's expected output power per mode, its step
        float sRe[kMaxModes] {}, sIm[kMaxModes] {};    // rumble: each driven mode's state per unit A
        float qRe[kMaxModes] {}, qIm[kMaxModes] {};    // z^N (one grid step)
        float kRe[kMaxModes] {}, kIm[kMaxModes] {};    // what one step of its tone at unit m and phase 0 adds
        float cRe[kMaxModes] {}, cIm[kMaxModes] {};    // mono output coefficient
    };
    std::vector<RumbleScratch> rumbleScratch; // one element, allocated in prepare()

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
    // The latest contact's taps (gain, delay in samples, one-pole coefficient), for the rumble's note prediction.
    int   tapCount = 0;
    int   tapDelay[8] {};
    float tapGain[8] {}, tapCoef[8] {};
    BodyStrike bodyStrike;       // the latest strike's hand-over to PianoBody

    // Per-chunk scratch for the block inner loop.
    alignas (32) float accL[kChunk][kLanes] {};
    alignas (32) float accR[kChunk][kLanes] {};
    alignas (32) float chunkForce[kChunk] {}, chunkDiff[kChunk] {}, chunkCrack[kChunk] {}, chunkStep[kChunk] {};
    alignas (32) float chunkRumble[kChunk] {};
    alignas (32) float monoL[kChunk] {}, monoR[kChunk] {};

    // State
    bool active = false, damping = false, released = false, stealing = false, modelStrike = false;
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
    // The rumble aftertouch's envelope m(t) = min(r(t), 1.2).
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
    float windSwell = 1.0f;

    // The rumble aftertouch: a force on the string, f_r = A m(t) sum_g b_g cos(W_g t + phi_g): thunder's
    // low-frequency rumble (spectrum |HP1|^2 |LP2|^2) at the string's own clusters g below 400 Hz, where alone
    // a string answers a force, each with a random phase from its own generator (voice seed x strike count
    // x key, so no other random sequence moves). By superposition it runs as a small bank beside the main
    // one: the driven modes' rumble states start at zero, step with the main bank's poles (wind pitch,
    // damper, pole correction) and output coefficients, and are added into the main states when the force
    // ends. Only modes within 40 dB of the most strongly driven one get a lane. So the extra cost is only
    // for the driven modes while the rumble lasts, and with the rumble off the main bank is exactly what it was.
    static constexpr int kMaxRumbleModes = 128;   // 16 lane groups
    static constexpr int kMaxRumbleTones = 32;
    struct Rumble
    {
        bool  on = false;
        int   count = 0, lastCount = 0;           // driven modes (lanes past count are idle)
        int   top = 0;                            // the main bank keeps modes [0, top) while the rumble runs
        int   sample = 0, endSample = 0;          // samples since the strike; when the force stops
        float endSeconds = 0.0f;
        float amp = 0.0f, envelope = 0.0f;        // A; m(t) at the end of the latest chunk
        int   tones = 0, toneTop = 0;             // tones; rounded up to whole lane groups (idle: b = 0)
        alignas (32) float toneRe[kMaxRumbleTones] {};     // e^(j (W t + phi))
        alignas (32) float toneIm[kMaxRumbleTones] {};
        alignas (32) float toneStepRe[kMaxRumbleTones] {}; // e^(j W)
        alignas (32) float toneStepIm[kMaxRumbleTones] {};
        alignas (32) float toneAmp[kMaxRumbleTones] {};    // b_g
        SwellTrain swells;
        Rng rng { 0x5EEDu };
        int index[kMaxRumbleModes] {};
        alignas (32) float re[kMaxRumbleModes] {}; // state per unit drive s' (the mode's rumble state is D s')
        alignas (32) float im[kMaxRumbleModes] {};
        alignas (32) float dr[kMaxRumbleModes] {}; // drive D = dII + dI (0 in idle lanes)
        alignas (32) float di[kMaxRumbleModes] {};
    } rumble;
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
