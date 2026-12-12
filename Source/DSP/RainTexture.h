#pragma once

#include "Atmosphere.h"
#include "StormWind.h"

namespace petrichor
{

struct RainSettings
{
    float baseRateMMh = 8.0f;  // R when the wind is at its mean
    float coupling    = 0.6f;  // how strongly R follows the gusts, 0..1
    float level       = 0.35f; // texture amount, 0..1
    float surface     = 0.3f;  // 0 = leaves / soil, 1 = standing water (Minnaert bubbles)
    float overlay     = 1.0f;  // gain of the parallel overlay layer (Overlay <-> Fuse blend)
    float fuse        = 0.0f;  // amount of rain fused into the piano (Overlay <-> Fuse blend)
    float follow      = 0.6f;  // how much the overlay layer follows the piano's dynamics and tone
};

/** What the rain hears of the piano (measured by the engine on the dry piano bus). */
struct PianoFollow
{
    float envelope   = 0.0f; // ~1 for moderately loud playing
    float centroidHz = 0.0f; // spectral centre of the piano sound
};

/** One drop arriving during the current block. */
struct DropEvent
{
    int   offset;    // sample offset within the block
    float amount;    // impact strength (kinetic-energy based)
    float centreHz;  // spectral centre of the impact
    float diameter;  // drop diameter (mm)
};

/**
    Wind-coupled Marshall-Palmer rain, as an overlay layer and as a texture fused into the piano.

    The rainfall rate follows the absolute amplitude of the storm's wind LFO,
    R(t) = R0 (1 + I G(t))^(3 c). R sets Lambda = 4.1 R^-0.21, which fixes how many drops arrive
    (flux = integral N(D) v_T(D) dD, a Poisson process) and how big they are (diameters drawn from
    the flux-weighted spectrum). A drop's impact speed |v| = sqrt(v_T(D)^2 + U^2) sets its
    brightness, so gusts (bigger drops, more wind) shift the texture upward and lulls thin it to a
    sparse, low hiss.

    OVERLAY: each drop is a grain of band-limited noise (plus a Minnaert bubble on water) layered
    beside the piano - like a texturiser it also listens to the piano: louder playing brings
    denser, louder rain, and grain spectra lean toward the piano's own spectral centre.

    FUSE: the same drops become events the engine lands on the ringing strings as small detune kicks
    on the partials in each drop's impact band (PianoVoice::rainDrop): the rain is heard as a shimmer
    inside the notes, never as added sound or level. fusedKickCents sets a typical drop's kick so that
    the shimmer's depth follows the texture amount, not how many drops fall (more rain: more, smaller
    kicks).
*/
class RainTexture
{
public:
    static constexpr int kMaxGrains = 512;
    static constexpr int kMaxEvents = 64;

    void prepare (double sampleRate, uint32_t seed);
    void controlTick (const WindState& wind, const RainSettings& settings, const PianoFollow& piano, float dt) noexcept;

    /** Schedules the drops arriving in the next numSamples (one control tick: the engine calls it once per tick,
        so the draws do not depend on how the host splits its blocks). render() then spawns each drop on its offset
        from the start of that span, however the span is rendered in pieces. */
    int beginBlock (int numSamples) noexcept;
    const DropEvent* getEvents() const noexcept { return events; }

    /** Adds the overlay layer to left/right: the next numSamples of the span scheduled by beginBlock(). */
    void render (float* left, float* right, int numSamples) noexcept;

    float getRainRate() const noexcept        { return rainRate; }
    float getLambda() const noexcept          { return lambda; }
    float getGrainRate() const noexcept       { return grainRate; }
    float getMeanDiameter() const noexcept    { return meanDiameter; }
    float getMeanImpactSpeed() const noexcept { return meanImpactSpeed; }
    int   getActiveGrains() const noexcept    { return numGrains; }

    /** Fused rain: the detune kick (cents, at the centre of its impact band) of a drop of typical
        strength landing on a string; 0 when no rain is fused. */
    float getFusedKickCents() const noexcept  { return fusedKickCents; }

    /** Fused rain: kick size scale, k = kKickScaleCents sqrt(fuse x level x min(density, 2) / grain rate),
        so the shimmer's RMS detune ~ kKickScaleCents sqrt(fuse level min(density, 2) tau / 2) (tau the
        kick's decay) does not depend on the drop rate. */
    static constexpr float kKickScaleCents = 40.0f;

    /** Fused rain: compressed strength of one drop, ~1 for a typical drop, at most 2.5. */
    static float fusedDropStrength (float amount) noexcept
    {
        return std::sqrt (clampf (amount / kTypicalDropAmp, 0.0f, 6.25f));
    }

    /** Effective collecting area (m^2) that turns drop flux into grains per second. */
    static constexpr float kCollectorArea = 0.015f;

    /** RMS of DropEvent::amount for typical rain, used to normalise fused drops. */
    static constexpr float kTypicalDropAmp = 0.12f;

    /** Centre frequency of an impact's noise burst for a given impact speed. */
    static float impactCentreHz (float speed) noexcept;

private:
    struct Grain
    {
        // Envelope = decay - attack (a difference of exponentials): it swells in over ~0.25 ms
        // instead of switching on, which is what made the old grains click like gravel.
        float decayEnv, attackEnv, decayMul, attackMul;
        float audible;
        Svf   body;                    // the struck surface's "pat"
        OnePoleLP tick1, tick2;        // the impact's noise, darkened by distance
        float bodyMix, tickMix;
        float gainL, gainR;
        float bubblePhase, bubbleInc, bubbleChirp, bubbleEnv, bubbleAttack, bubbleDecay, bubbleAttackMul;
        int   samplesLeft;
    };

    /** Pink-ish noise (Paul Kellet's economy filter) for the distant-rain bed. */
    struct Pinker
    {
        float b0 = 0.0f, b1 = 0.0f, b2 = 0.0f;
        float process (float white) noexcept
        {
            b0 = 0.99765f * b0 + white * 0.0990460f;
            b1 = 0.96300f * b1 + white * 0.2965164f;
            b2 = 0.57000f * b2 + white * 1.0526913f;
            return (b0 + b1 + b2 + white * 0.1848f) * 0.25f;
        }
    };

    struct PendingDrop
    {
        float diameter, speed, slant, amp;
    };

    void spawnGrain (const PendingDrop& drop) noexcept;

    float fs = 48000.0f, noiseScale = 1.0f;
    Rng rng;
    Grain grains[kMaxGrains] {};
    int numGrains = 0;

    DropEvent events[kMaxEvents] {};
    PendingDrop pending[kMaxEvents] {};
    int numEvents = 0;
    int nextEvent = 0;   // first event of the span not yet spawned
    int spanPos = 0;     // samples of the span rendered so far

    float samplesToNextDrop = 0.0f;
    float rainRate = 0.0f, smoothedRate = 0.0f;
    float lambda = 4.0f, grainRate = 0.0f;
    float meanDiameter = 0.0f, meanImpactSpeed = 0.0f;
    float windSpeed = 0.0f;
    float level = 0.0f, surface = 0.0f, overlay = 1.0f;
    float followFactor = 1.0f, spectralLean = 0.0f, pianoCentroid = 0.0f;
    float fusedKickCents = 0.0f;

    // Diffuse hiss bed of the overlay layer (decorrelated left / right).
    Pinker pinkL, pinkR;
    Svf hissL, hissR;
    OnePoleHP hissHpL, hissHpR;
    Ramp hissGain;
};

} // namespace petrichor
