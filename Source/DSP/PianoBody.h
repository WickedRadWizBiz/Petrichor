#pragma once

#include <complex>
#include <cstdint>
#include <vector>
#include "DspCore.h"

namespace petrichor
{

/** What a Piano I strike hands to the body: PianoVoice::strike() fills it, PetrichorEngine passes it on.
    Times are in samples from the next sample the engine renders (the voice's and the body's sample 0). */
struct BodyStrike
{
    static constexpr int kMaxTaps = 8;

    bool   valid = false;             // a model strike (Piano I or the I <-> II morph, character < 1)
    int    anchor = -1;               // PianoModel anchor (the body and strike modes belong to it: not transposed)
    float  velocity = 0.0f;           // MIDI velocity of the model's layer blend
    double onsetSeconds = 0.0;        // onset(v) in the anchor's common frame (s)
    double onsetSample = 0.0;         // ceil(onset fs - 1e-9): the strings' first sample in that frame
    int    delaySamples = 0;          // from sample 0 to that first sample (the hammer's 0..1 ms jitter)
    float  gain = 0.0f;               // (1 - c) x Piano I's global gain: recording units -> output
    float  absorbingDistance = 0.0f;  // m: every mode's drive is weighted by exp(-alpha(f) x)
    // Hammer revoicing F_cur / F_meas: both gamma pulses F(s) = impulse (1 + s theta)^(-kappa).
    float  impulseRatio = 1.0f, thetaCur = 0.0f, thetaMeas = 0.0f, order = 2.0f;
    // The hammer-string contact's taps (the first contact and the soft re-contacts): delay after the first
    // contact (samples), gain, and the one-pole low-pass y += a (x - y) that darkens it (a = 1: none).
    int    taps = 0;
    int    tapDelay[kMaxTaps] {};
    float  tapGain[kMaxTaps] {}, tapCoef[kMaxTaps] {};
};

/** What a Piano I release hands to the body (PianoVoice::getBodyRelease()): the key's release noise at the
    level of the SFZ's rule for rel<n> (volume, velocity tracking, rt_decay over the note's age), x (1 - c) x
    Piano I's global gain. Time 0 is the next sample the engine renders. */
struct BodyRelease
{
    bool  valid = false;
    int   key = 0;
    float gain = 0.0f;                // recording units -> output, the SFZ's rule included
    float absorbingDistance = 0.0f;   // m: every mode's amplitude is weighted by exp(-alpha(f) x)
};

/**
    Piano I's body (plan 2.7): the parts of the measured sound that are not the struck strings, shared by
    every voice, so their cost is paid once and not per voice.

    CLASS G, the global bank: the soundboard, case and undamped-string poles of PianoModel's GLOB section,
    shared by every key, with two complex states per pole (L, R). A strike adds the anchor's amplitudes at
    its velocity, at the strings' onset sample, times exp(-alpha(f) x) (distance), F_cur / F_meas (hammer
    hardness and una corda against the recorded hammer) and (1 - c); each re-contact of the hammer adds a
    delayed copy, scaled by its gain and its low-pass at the pole. Never the crack (it is in the strings'
    force). Poles are sorted slowest first; the active count shrinks from the end as the fast ones fall
    silent, and the bank is idle (free) once everything is silent. Noise-floor poles (kind 2) are not played.

    CLASS K, the strike modes: a pool of kPoolSlots damped sinusoids (pole + L/R state) for the hammer,
    action and key-bottom transients of PianoModel's STRK section. Mode i of a strike starts at its own
    sample, t_i = onset(v) - pre + delay_i in the anchor's frame, exactly on the sample grid (its value at
    its first sample is computed analytically, as the reference renderer does); each re-contact gets its own
    delayed copy. When the pool is full the quietest slots are recycled.

    CLASS R, the release (plan 2.6): a key's release noise (PianoModel's RELS) is atoms on the class G poles
    plus a few local modes. An atom adds its amplitude to its pole's state at its own start; one with a
    staircase extra decay e then takes away (1 - r) of its own contribution every stair step (r = e^(-e stair)),
    so it fades faster than its pole while sharing it (its value is tracked per atom, open loop: no read-back of
    the shared state). Local modes go into the class K pool. The sustain pedal's own sound (PEDL) is pool modes
    too. Up to kMaxReleases releases run at once (the oldest is cut when a new one needs its slot).

    Output: the bank's side is scaled by stereo_width / 0.7 (0.7, the default, is as recorded; 0 is mono).
    Real-time safe after prepare(): no allocation, no locks; everything here is noexcept.
*/
class PianoBody
{
public:
    static constexpr int kLanes = 8;
    static constexpr int kChunk = 32;          // samples per inner block (the engine's control period)
    static constexpr int kPoolSlots = 1024;    // class K transient pool
    static constexpr int kMaxPending = 512;    // class G injections waiting for their sample (strike x tap)
    static constexpr int kMaxReleases = 32;    // class R release-noise events in flight

    void prepare (double sampleRate);
    void clear() noexcept;

    /** Which classes play (tests and tools; both by default). */
    void setClasses (bool global, bool strike) noexcept { playGlobal = global; playStrike = strike; }
    /** Whether the release noise and the pedal's sound play (tests and tools; both by default). */
    void setNoises (bool release, bool pedal) noexcept { playRelease = release; playPedal = pedal; }
    void setStereoWidth (float width) noexcept;

    /** A Piano I strike (ignored when !s.valid). Its sample 0 is the next sample render() produces. */
    void strike (const BodyStrike& s) noexcept;

    /** A key's release noise (ignored when !r.valid, when the blob has none or the noise is switched off). */
    void release (const BodyRelease& r) noexcept;

    /** The sustain pedal's sound: PEDL table `table` (PianoModel::pedalKind / pedalVariant) at `gain`
        (recording units -> output, the SFZ's volume included). Its time 0 is the next rendered sample. */
    void pedal (int table, float gain) noexcept;

    /** The pedal is lifted: the modes of the pedal-down sound still ringing (the strings it freed) are damped
        like a key's string (PianoModel::damperRate of the key nearest each mode). */
    void liftPedal() noexcept;

    /** Renders numSamples of the body, overwriting left and right. */
    void render (float* left, float* right, int numSamples) noexcept;

    /** Bookkeeping once per control period: trims the silent end of the bank and frees silent strike modes. */
    void controlTick() noexcept;

    bool isIdle() const noexcept { return activeGroups == 0 && pendingCount == 0 && poolCount == 0 && releaseCount == 0; }
    int  getActiveGlobalPoles() const noexcept { return activeGroups * kLanes; }
    int  getGlobalPoles() const noexcept { return numPoles; }
    int  getActiveStrikeModes() const noexcept { return poolCount; }
    int  getActiveReleases() const noexcept { return releaseCount; }

private:
    struct Pending
    {
        int64_t when = 0;                      // absolute sample of the injection
        int tap = 0;
        BodyStrike s;
    };

    // Class R: one release in flight. Its events fall on a grid of `stair` samples from its start: atoms start
    // on it (their start steps are a multiple of it) and every live staircase atom steps on it.
    struct Release
    {
        bool    on = false;
        int     key = 0;
        int64_t start = 0;                     // absolute sample of the release's time 0
        int64_t next = 0;                      // absolute sample of its next grid event
        int     atom = 0, atoms = 0;           // next atom to start, the key's atom count
        int     live = 0;                      // staircase atoms in flight (the slot's part of the stair arrays)
        float   gain = 0.0f, distance = 0.0f;
    };

    void renderChunk (float* left, float* right, int n) noexcept;
    int64_t nextEvent() const noexcept;
    void runReleases (int64_t at) noexcept;
    void stepRelease (int slot) noexcept;
    /** Stages one mode for the pool (sigma 1/s, omega rad/s; its value at its first sample; start in samples). */
    void stage (int& count, double sigma, double omega, std::complex<float> l, std::complex<float> r, int start,
                unsigned char tag = 0) noexcept;
    /** Moves `count` staged modes into the pool, recycling its quietest slots when it is full. */
    void admitStaged (int count) noexcept;
    void renderGlobal (int from, int to) noexcept;
    void renderPool (int n) noexcept;
    void inject (const Pending& e) noexcept;
    /** log of tap k's factor g_k H_k(z) F_cur / F_meas at a pole (sigma 1/s, omega rad/s): real and imaginary part. */
    void tapFactor (const BodyStrike& s, int k, double sigma, double omega, double& logRe, double& logIm) const noexcept;

    double fs = 48000.0;
    int64_t now = 0;                           // absolute sample of the next rendered sample
    bool playGlobal = true, playStrike = true, playRelease = true, playPedal = true;
    float width = 1.0f;                        // stereo_width / 0.7

    // Class G (structure of arrays, slowest pole first, padded to whole lane groups).
    int numPoles = 0, numGroups = 0, activeGroups = 0;
    std::vector<int> poleIndex;                // the blob's pole index of each slot (-1: padding)
    std::vector<float> gZr, gZi, gCr, gCi;     // float pole, and log(z_exact / z_float) per sample
    std::vector<float> gLr, gLi, gRr, gRi;     // states
    std::vector<double> gSigma, gOmega;        // 1/s, rad/s
    std::vector<float> gAlpha;                 // air absorption coefficient alpha(f), Np/m
    std::vector<float> bandGains;              // rank1 scratch
    std::vector<Pending> pending;
    int pendingCount = 0;

    // Class K pool (structure of arrays; slots [0, poolCount) are in use).
    int poolCount = 0;
    std::vector<float> kZr, kZi, kCr, kCi, kLr, kLi, kRr, kRi, kInjLr, kInjLi, kInjRr, kInjRi;
    std::vector<int> kStart;                   // samples from the next chunk to the first sample; -1 once started
    std::vector<unsigned char> kTag;           // kTagPedalDown: the pedal-down sound's mode (damped by liftPedal())
    static constexpr unsigned char kTagPedalDown = 1;
    // Staging for one strike's modes (x taps) and the recycling scratch.
    struct Staged
    {
        float zr, zi, cr, ci, lr, li, rr, ri;
        int start;
        float energy;
        unsigned char tag;
    };
    std::vector<Staged> staged;
    std::vector<float> rankEnergy;
    std::vector<int> rankIndex;
    std::vector<unsigned char> dropped;

    // Class R (allocated in prepare): the bank slot of each GLOB pole (-1: not played), the release slots and,
    // per slot (atomCapacity entries each), its live staircase atoms: bank slot, value just before its next
    // step (L, R), the per-step multiplier z^stair r, and r - 1.
    std::vector<int> slotOfPole;
    Release releases[kMaxReleases];
    int releaseCount = 0, atomCapacity = 0, stairSamples = 128, stepStairs = 2;
    std::vector<int> stairSlot;
    std::vector<float> stairLr, stairLi, stairRr, stairRi, stairMr, stairMi, stairRm1;

    alignas (32) float accL[kChunk][kLanes] {};
    alignas (32) float accR[kChunk][kLanes] {};
};

} // namespace petrichor
