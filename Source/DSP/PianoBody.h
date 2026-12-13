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
    int    anchor = -1;               // PianoModel anchor (the body belongs to it: not transposed)
    float  velocity = 0.0f;           // MIDI velocity of the strike
    // B20: what the velocity plays (PianoModel::crossfade): one layer, or two layers crossfaded, each part whole at
    // its own velocity (a layer centre between two), weight per crossfade band and onset in the anchor's common
    // frame (s).
    static constexpr int kBands = 27;  // PianoModel::kCrossfadeBands: a mode's weight is its band's
    int    parts = 1;
    float  partVelocity[2] { 0.0f, 0.0f };
    float  partWeight[2][kBands] {};
    double partOnset[2] { 0.0, 0.0 };
    double onsetSeconds = 0.0;        // the sound's first instant (s): the crossfade's pivot, between the parts' onsets
    double onsetSample = 0.0;         // ceil(onsetSeconds fs - 1e-9): the strings' first sample in that frame
    int    delaySamples = 0;          // from sample 0 to that first sample (the hammer's 0..1 ms jitter)
    // 2^(d / 12) of a transposed key: the strike modes that are not class G companions follow the strings
    // (PianoModel::strikeFollowsBody), as resampling about the pivot onsetSeconds (one for both parts, so that
    // they stay coherent); class G is not transposed.
    double transpose = 1.0;
    float  gain = 0.0f;               // (1 - c) x Piano I's global gain: recording units -> output
    float  absorbingDistance = 0.0f;  // m: every mode's drive is weighted by exp(-alpha(f) x)
    // Hammer revoicing F_cur / F_meas: both gamma pulses F(s) = impulse (1 + s theta)^(-kappa).
    float  impulseRatio = 1.0f, thetaCur = 0.0f, thetaMeas = 0.0f, order = 2.0f;
    // The hammer-string contact's taps (the first contact and the soft re-contacts): delay after the first
    // contact (samples), gain, and the one-pole low-pass y += a (x - y) that darkens it (a = 1: none).
    int    taps = 0;
    int    tapDelay[kMaxTaps] {};
    float  tapGain[kMaxTaps] {}, tapCoef[kMaxTaps] {};
    // B18: whose strike this is (the engine's voice slot), so its damper can take its share of the class G bank
    // out again; -1: nobody's. `fresh`: a new note on that voice (its share starts from zero); false: a re-strike
    // of the sounding string, whose share it adds to.
    int    owner = -1;
    bool   fresh = true;
};

/** What a Piano I release hands to the body (PianoVoice::getBodyRelease()): the key's release noise (RELS) and
    release string resonance (HARM, B18: the SFZ's regions for the key and velocity), each at the level of the
    SFZ's rule for its region (volume, velocity tracking, rt_decay over the note's age, see age()), x (1 - c) x
    Piano I's global gain. Time 0 is the next sample the engine renders. */
struct BodyRelease
{
    static constexpr int kMaxHarm = 2;   // harmL or harmS, and harmV3

    bool  valid = false;
    int   key = 0;
    float gain = 0.0f;                // rel<n>: recording units -> output, the SFZ's rule included
    float absorbingDistance = 0.0f;   // m: every mode's amplitude is weighted by exp(-alpha(f) x)
    float ageDbPerSecond = 0.0f;      // rel<n>'s rt_decay
    int   harmCount = 0;
    int   harm[kMaxHarm] {};          // HARM tables (PianoModel::harmTablesFor)
    float harmGain[kMaxHarm] {};      // each table's level, as `gain`
    float harmAgeDbPerSecond[kMaxHarm] {};

    /** The note is `seconds` old: every part's rt_decay applied to its level. */
    void age (double seconds) noexcept
    {
        gain *= (float) std::pow (10.0, -(double) ageDbPerSecond * seconds / 20.0);
        for (int i = 0; i < harmCount && i < kMaxHarm; ++i)
            harmGain[i] *= (float) std::pow (10.0, -(double) harmAgeDbPerSecond[i] * seconds / 20.0);
    }
};

/**
    Piano I's body (plan 2.7): the parts of the measured sound that are not the struck strings, shared by
    every voice, so their cost is paid once and not per voice.

    CLASS G, the global bank: the soundboard, case and undamped-string poles of PianoModel's GLOB section,
    shared by every key, with two complex states per pole (L, R). Each part of a strike (B20: one layer, or the
    two layers of a crossfade, BodyStrike::parts) adds the anchor's amplitudes at its velocity x its weight in
    the pole's band, at
    its own onset sample, times exp(-alpha(f) x) (distance), F_cur / F_meas (hammer
    hardness and una corda against the recorded hammer) and (1 - c); each re-contact of the hammer adds a
    delayed copy, scaled by its gain and its low-pass at the pole. Never the crack (it is in the strings'
    force). Poles are sorted slowest first; the active count shrinks from the end as the fast ones fall
    silent, and the bank is idle (free) once everything is silent. Noise-floor poles (kind 2) are not played.

    CLASS K, the strike modes: a pool of kPoolSlots damped sinusoids (pole + L/R state) for the hammer,
    action and key-bottom transients of PianoModel's STRK section. Mode i of a strike's part starts at its own
    sample, t_i = onset_part - pre + delay_i in the anchor's frame, exactly on the sample grid (its value at
    its first sample is computed analytically, as the reference renderer does); each re-contact gets its own
    delayed copy, x its part's weight in the mode's band. On a transposed key the modes that are not class G
    companions follow the strings, resampled about the strike's pivot p (BodyStrike::onsetSeconds; frequency and
    decay x r = 2^(d / 12), start p + (t_i - p) / r). When the pool is full the quietest slots are recycled.

    CLASS R, the release (plan 2.6): a key's release noise (PianoModel's RELS) is atoms on the class G poles
    plus a few local modes. An atom adds its amplitude to its pole's state at its own start (the shared bank:
    nothing more to render). An atom with an extra decay e fades faster than its pole: it is played as its own
    mode in the class K pool, on the pole's frequency at the pole's decay + e (an exact exponential; sharing the
    pole would mean modulating the shared state). Local modes go into the pool too, and so does the sustain
    pedal's own sound (PEDL). Up to kMaxReleases tables inject at once (the oldest is cut when a new one needs
    its slot). The release string resonance (HARM, B18) is tables of the same form, played the same way.

    THE DAMPER ON THE BANK (B18): the SFZ fades the whole held note at the release, its body too. Each owner's
    (voice's) share of the class G states is kept exactly beside the bank (every contact it injected, carried to
    a common sample on the exact poles); when its damper lands, damp() moves that share out of the bank into the
    pool at each pole's decay + the key's damper rate (the poles carrying all but kFadeResidual of the share's
    damping benefit, at most kMaxFade), so only the other strings' and the release tables' shares ring on.

    Output: the bank's side is scaled by stereo_width / 0.7 (0.7, the default, is as recorded; 0 is mono).
    Real-time safe after prepare(): no allocation, no locks; everything here is noexcept.
*/
class PianoBody
{
public:
    static constexpr int kLanes = 8;
    static constexpr int kChunk = 32;          // samples per inner block (the engine's control period)
    static constexpr int kPoolSlots = 1024;    // class K transient pool
    static constexpr int kMaxPending = 1024;   // class G injections waiting for their sample (strike x part x tap)
    static constexpr int kMaxReleases = 192;   // class R tables in flight (release noise, string resonance): 64 x 3
    static constexpr int kMaxOwners = 64;      // owners of class G shares (the engine's voices)
    static constexpr int kMaxFade = 256;       // class G poles one damper moves into the pool
    static constexpr double kEndRate = 100.0;  // 1/s: a release table's fade where its recording ends (-43 dB in 50 ms)

    void prepare (double sampleRate);
    void clear() noexcept;

    /** Which classes play (tests and tools; both by default). */
    void setClasses (bool global, bool strike) noexcept { playGlobal = global; playStrike = strike; }
    /** Whether the release noise and the pedal's sound play (tests and tools; both by default). */
    void setNoises (bool release, bool pedal) noexcept { playRelease = release; playPedal = pedal; }
    /** Whether the release string resonance plays and the dampers take the owners' shares of the bank (tests and
        tools; both by default). */
    void setReleaseResonance (bool harm, bool damp) noexcept { playHarm = harm; dampBank = damp; }
    void setStereoWidth (float width) noexcept;

    /** A Piano I strike (ignored when !s.valid). Its sample 0 is the next sample render() produces. */
    void strike (const BodyStrike& s) noexcept;

    /** H1c: a strike set up ahead of its sample (the engine's stolen voices, during the old note's fade): its strike
        modes are staged and its contacts' values on the bank computed now; commitStrike() then plays it exactly as
        strike() would have at that moment (bit for bit). Returns a handle, kNothingPrepared when strike() would do
        nothing, or -1 when there is no room (the caller strikes as usual then). */
    int prepareStrike (const BodyStrike& s) noexcept;
    /** Computes the next of a prepared strike's contacts' values (false: all are); the ones still missing at
        commitStrike() are computed when they land, as strike()'s are. */
    bool prepareContact (int handle) noexcept;
    /** The contacts of a prepared strike whose values are not computed yet (0 for an invalid handle). */
    int  contactsLeft (int handle) const noexcept
    {
        return handle >= 0 && handle < kMaxPrepared && prepared[handle].used ? prepared[handle].contacts - prepared[handle].contactsDone : 0;
    }
    void commitStrike (int handle) noexcept;
    void cancelStrike (int handle) noexcept;
    /** H1e: whether prepareStrike() has room now for a strike of anchor `anchor` with `parts` x `taps` contacts (a
        free handle, the contacts' slots, the arena's room for its strike modes at most): the engine asks before it
        strikes a stand-in, so that no strike is computed for nothing. */
    bool canPrepare (int anchor, int parts, int taps) const noexcept;
    static constexpr int kNothingPrepared = -2;
    static constexpr int kMaxPrepared = 24, kMaxPreparedContacts = 48, kPreparedStaging = 8192;

    /** A key's release noise and string resonance (ignored when !r.valid, when the blob has none or they are
        switched off). `streamed` (H1c, a release past the engine's per-tick budget): each table's pool modes are
        staged at their own starts (at the control tick that holds them) instead of all at once; the same sound
        but for the pool's slot order and which of its modes give way when it is full. */
    void release (const BodyRelease& r, bool streamed = false) noexcept;

    /** The damper of `owner`'s key lands now: its share of the class G bank leaves the bank and rings on in the
        pool at each pole's decay + PianoModel::damperRate (key, f); contacts of its strike that land later are
        moved at once. Nothing happens for an undamped key. */
    void damp (int owner, int key) noexcept;
    /** damp() past the engine's per-tick budget (H1c): the damper is noted now (later contacts are moved at once), and
        the share leaves the bank on one of the next kDamperDelaySeconds' control ticks, summed with the other late
        dampers of that tick per pole and rate, with the decay it would have had since now (exact from then on). */
    void dampLater (int owner, int key) noexcept;
    /** Admits the pool modes the streamed releases staged since the last call (the engine calls it before it renders
        after its events). */
    void flushStaged() noexcept;
    /** Set-up work since the last call (H1c, the engine's per-tick measure; units of about 1 us here). */
    int takeWork() noexcept { const int w = work; work = 0; return w; }
    /** The longest a late damper waits (s; it moves at a control tick, at most this long after it lands; at least one tick). */
    static constexpr double kDamperDelaySeconds = 0.002;
    // Work units for the engine's deterministic per-tick measure: about 1 us each on the reference machine (a 4-core
    // x86-64 VM, where a 32-sample tick of 64 voices takes about 400 us), measured per step (callgrind and timing).
    static constexpr int kWorkTable = 20, kWorkStreamTable = 1, kWorkDamp = 35, kWorkLateDamp = 8, kWorkFlushDamp = 30,
                         kWorkContact = 80, kWorkStrike = 20, kWorkEnd = 20, kWorkAdmitFull = 12, kWorkCommit = 2;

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

    /** Pulls the bank and the strike modes back onto their exact poles for the samples rendered since the last
        pull. render() does it each kChunk samples; the engine calls it at the end of each control tick, so the
        pulls land on the same samples however a host splits its blocks. */
    void correctPoles() noexcept;

    bool isIdle() const noexcept { return activeGroups == 0 && pendingCount == 0 && poolCount == 0 && releaseCount == 0; }
    int  getActiveGlobalPoles() const noexcept { return activeGroups * kLanes; }
    int  getGlobalPoles() const noexcept { return numPoles; }
    int  getActiveStrikeModes() const noexcept { return poolCount; }
    int  getActiveReleases() const noexcept { return releaseCount; }

private:
    struct Staged;
    struct LateDamp;
    struct Pending
    {
        int64_t when = 0;                      // absolute sample of the injection
        int tap = 0;
        int part = 0;                          // the crossfade's part (BodyStrike::parts)
        int prepared = -1;                     // H1c: its values' contact slot (prepareStrike()); -1: computed when it lands
        BodyStrike s;
    };

    // Class R: one release in flight, injecting its atoms (those without an extra decay) into the bank at their
    // starts (the key's atoms are in start order).
    struct Release
    {
        bool    on = false;
        int     key = 0;
        int     table = -1;                    // -1: the key's RELS table; else a HARM table
        int     step = 256;                    // samples per start step of that table
        int64_t start = 0;                     // absolute sample of the release's time 0
        int64_t next = 0;                      // absolute sample of its next atom's start (or of its end)
        int64_t end = INT64_MAX;               // absolute sample where its recording ends (INT64_MAX: never)
        bool    ending = false;                // every atom is in: the next event is the end
        int     atom = 0, atoms = 0;           // next atom, the table's atom count
        float   gain = 0.0f, distance = 0.0f;
        // H1c, a streamed table: its pool modes (local modes, atoms with an extra decay) are staged at their starts.
        bool    streamed = false;
        int     streamNext = 0, streamEnd = 0; // its entries in streamEntries still to stage
    };

    void renderChunk (float* left, float* right, int n) noexcept;
    int64_t nextEvent() const noexcept;
    void runReleases (int64_t at) noexcept;
    void stepRelease (int slot, int64_t at) noexcept;      // at: the sample the bank is at
    /** Moves a release's cursor past the atoms that do not go to the bank, and sets its next event (or ends it). */
    void seekRelease (Release& e) noexcept;
    /** One release table from now: RELS of `key` (table -1) or HARM table `table`, at `gain`. */
    void playTable (int key, int table, float gain, double distance, bool streamed = false) noexcept;
    /** Ends release slot `slot` at absolute sample `at` (the sampler's region stops with its recording): its pool
        modes fade at kEndRate from there, its atoms on the bank leave the bank, and the slot is free. */
    void endTable (int slot, int64_t at) noexcept;
    /** Carries owner o's share of the bank to absolute sample `at` (exact poles). */
    void advanceShare (int o, int64_t at) noexcept;
    /** damp() at absolute sample `at` (the bank's state is that sample's: between chunks `now`, inside one the
        contact's sample). */
    void dampAt (int owner, int key, int64_t at) noexcept;
    /** A pool pole: the float pole nearest to exp((-sigma + j omega) / fs) and log(z_exact / z_float) per sample. */
    struct Pole
    {
        float zr = 0.0f, zi = 0.0f, cr = 0.0f, ci = 0.0f;
    };
    /** Stages one mode for the pool (sigma 1/s, omega rad/s; its value at its first sample; start in samples). */
    void stage (int& count, double sigma, double omega, std::complex<float> l, std::complex<float> r, int start,
                unsigned char tag = 0) noexcept;
    void stage (int& count, const Pole& pole, std::complex<float> l, std::complex<float> r, int start,
                unsigned char tag = 0) noexcept;
    /** The precomputed poles (prepare()): a release table's local mode i (key's RELS for table < 0), a pedal mode, an
        atom's with extra decay `extra` on bank slot g, the damper's at `rate` on slot g, the end fade's on slot g. */
    Pole localPole (int key, int table, int i, double sigma, double omega) const noexcept;
    Pole pedalPole (int table, int i, double sigma, double omega) const noexcept;
    Pole extraPole (int g, float extra) const noexcept;
    Pole damperPole (int g, float rate) const noexcept;
    Pole endPole (int g) const noexcept;
    void buildPoleCache();
    /** Moves `count` staged modes (of `from`, the strike staging by default) into the pool, recycling its quietest
        slots when it is full. */
    void admitStaged (int count) noexcept { admitStaged (staged.data(), count); }
    void admitStaged (const Staged* from, int count) noexcept;
    /** Stages one mode into the streamed staging (flushStaged() admits it), flushing first when it is full. */
    void stageLater (const Pole& pole, std::complex<float> l, std::complex<float> r, int start, unsigned char tag) noexcept;
    /** A streamed table's pool modes that start before absolute sample `until`, staged with their offsets from now. */
    void streamTable (int slot, int64_t until) noexcept;
    /** A free release slot (the oldest ends at once when every slot is busy). */
    int takeReleaseSlot() noexcept;
    /** playTable() for a streamed table. */
    void playStreamed (int key, int table, float gain, double distance) noexcept;
    /** The release slot is free. */
    void releaseOff (Release& e) noexcept;
    /** The streamed tables whose recordings have ended by now end together (controlTick(): at most a control tick
        after their ends; their bank atoms' values at the end are precomputed, endEntries). */
    void endStreamed() noexcept;
    /** endTable()'s last step: the atoms' sums in endL / endR (`touched` slots) leave the bank, the largest (up to
        `maxKeep`) into the pool from `start` at decay + kEndRate. */
    void moveEnded (int touched, int start, int maxKeep) noexcept;
    /** The late dampers due by this tick and those the spread gives it, then their sums into the pool (controlTick()). */
    void runLateDampers() noexcept;
    /** A late damper: its owner's share (carried to now by the power table) into the sums, damped since its sample. */
    void lateDamp (const LateDamp& d) noexcept;
    /** Removes owner o's late damper from the queue (an exact damper takes its share instead). */
    void unqueueLate (int owner) noexcept;
    /** Carries owner o's share to `at` with the power table (float; the late dampers): its first `count` slots (the
        others are left as they are). */
    void advanceShareFast (int o, int64_t at, int count) noexcept;
    void renderGlobal (int from, int to) noexcept;
    /** Samples [from, to) of the pool in a chunk of n (kStart counts from the chunk's start; at to == n the starts move
        on to the next chunk). */
    void renderPool (int from, int to, int n) noexcept;
    /** H1e: whether the class G events due by absolute sample `at` (inside a chunk) act on the pool: a contact that
        lands after its key's damper (dampAt()) or an exact table's end (endTable()). The pool is then rendered up to
        `at` first, so that they act on its state there, wherever the host's blocks split the tick. */
    bool eventsTouchPool (int64_t at) const noexcept;
    /** Adds contact e to the bank's states (and to its owner's share), which are those of absolute sample `at`. */
    void inject (const Pending& e, int64_t at) noexcept;
    /** strike()'s steps: the strike as played (false: nothing to play), the owner's share, a contact's offset from
        the strike's sample 0, its strike modes staged into `out`, a strike mode's pole, a contact's values on the bank
        into contact slot c (kMaxPreparedContacts: the live one). */
    bool normalise (const BodyStrike& in, BodyStrike& s) const noexcept;
    void startShare (const BodyStrike& s) noexcept;
    int contactOffset (const BodyStrike& s, int part, int tap) const noexcept;
    int stageStrike (const BodyStrike& s, Staged* out, int capacity) noexcept;
    Pole strikePole (int anchor, int i, double r, double sigma, double omega) const noexcept;
    void contactValues (const BodyStrike& s, int part, int tap, int c) noexcept;
    void computeContactValues (const BodyStrike& s, int part, int tap, int c) noexcept;
    void freePrepared (int handle) noexcept;
    /** log of tap k's factor g_k H_k(z) F_cur / F_meas at a pole (sigma 1/s, omega rad/s): real and imaginary part. */
    struct TapConstants
    {
        double gainLog = 0.0, ratioLog = 0.0;  // log g_k, log of F_cur / F_meas's impulse ratio
    };
    static TapConstants tapConstants (const BodyStrike& s, int k) noexcept;
    /** (zInv, if given: e^(-lambda / fs) at this pole, as computed here: the bank's poles keep theirs, gZinvRe/Im.) */
    void tapFactor (const BodyStrike& s, int k, const TapConstants& tc, double sigma, double omega, double& logRe,
                    double& logIm, const std::complex<double>* zInv = nullptr, const double* pulse = nullptr) const noexcept;
    /** H1e: tapFactor()'s F_cur / F_meas term at omega (the same for every tap: tc.ratioLog is the strike's), into
        re / im, as tapFactor() adds it (pulse, if given there: this pair); false when it adds none. */
    static bool hasTapPulse (const BodyStrike& s) noexcept { return s.impulseRatio != 1.0f || s.thetaCur != s.thetaMeas; }
    static void tapPulse (const BodyStrike& s, const TapConstants& tc, double omega, double& re, double& im) noexcept;
    /** The first of anchor a's strike poles transposed by r in strikeShiftedPoles (-1: not cached). */
    int shiftedFirst (int a, double r) const noexcept;

    double fs = 48000.0;
    int64_t now = 0;                           // absolute sample of the next rendered sample
    int uncorrected = 0;                       // samples rendered since the last correctPoles()
    bool playGlobal = true, playStrike = true, playRelease = true, playPedal = true;
    float width = 1.0f;                        // stereo_width / 0.7

    // Class G (structure of arrays, slowest pole first, padded to whole lane groups).
    int numPoles = 0, numGroups = 0, activeGroups = 0;
    std::vector<int> poleIndex;                // the blob's pole index of each slot (-1: padding)
    std::vector<float> gZr, gZi, gCr, gCi;     // float pole, and log(z_exact / z_float) per sample
    std::vector<float> gLr, gLi, gRr, gRi;     // states
    std::vector<double> gSigma, gOmega;        // 1/s, rad/s
    std::vector<double> gZinvRe, gZinvIm;      // H1e: z^-1 = e^(-lambda / fs) per pole, for the taps' one-pole (tapFactor())
    // H1e: advanceShare()'s per-pole step e^(lambda d / fs) for d = 1..kShareSteps samples (a contact landing soon after
    // its strike), as it computes it: c, s = g cos, g sin (row d - 1, padded per row), and whether g is negligible.
    static constexpr int kShareSteps = 64;
    std::vector<double> shareStepC, shareStepS;
    std::vector<std::uint8_t> shareStepZero;
    std::vector<float> gAlpha;                 // air absorption coefficient alpha(f), Np/m
    std::vector<std::uint8_t> gBand;           // the pole's crossfade band (PianoModel::bodyCrossfadeBand)
    std::vector<float> bandGains;              // rank1 scratch
    std::vector<float> logScratch, phaseScratch;   // contactValues(): each pole's log amplitude and phase, L and R
    std::vector<std::uint8_t> okScratch;
    // H1e: contactValues()'s bodyLogAmplitudes() for the last kAmpCache (anchor, part velocity) pairs (the values
    // are a function of the pair alone: the taps of a part, and the keys of an anchor at one velocity, share them).
    // Entry e holds its poles' values at e x 2 x numPoles (log, phase) and e x numPoles (ok); round-robin, from
    // prepare() on.
    static constexpr int kAmpCache = 4;
    // H1e: the values of the last kContactCache contacts, by everything they depend on (the keys of an anchor struck
    // at one velocity share them): a contact with the same inputs copies them (only the poles it sets). Round-robin.
    struct ContactKey
    {
        int anchor = -1;
        double tOn = 0.0;
        float partVelocity = 0.0f, weight[BodyStrike::kBands] {}, distance = 0.0f, gain = 0.0f;
        float tapGain = 0.0f, tapCoef = 0.0f, impulseRatio = 0.0f, thetaCur = 0.0f, thetaMeas = 0.0f, order = 0.0f;
        bool operator== (const ContactKey& o) const noexcept;
    };
    static constexpr int kContactCache = 16;
    ContactKey contactKey[kContactCache];
    std::vector<float> cacheLr, cacheLi, cacheRr, cacheRi;   // kContactCache x padded
    std::vector<std::uint8_t> cacheOk;
    int contactNext = 0;
    // H1e: each bank pole's tapPulse() for the hammer pulses' key below (pulseStamp[i] == pulseGeneration: current).
    std::vector<double> pulseRe, pulseIm;
    std::vector<std::uint32_t> pulseStamp;
    std::uint32_t pulseGeneration = 0;
    float pulseKey[4] {};   // impulseRatio, thetaCur, thetaMeas, order
    int ampAnchor[kAmpCache] { -1, -1, -1, -1 };
    float ampVelocity[kAmpCache] {};
    int ampNext = 0;
    std::vector<Pending> pending;
    int pendingCount = 0;

    // Class K pool (structure of arrays; slots [0, poolCount) are in use).
    int poolCount = 0;
    std::vector<float> kZr, kZi, kCr, kCi, kLr, kLi, kRr, kRi, kInjLr, kInjLi, kInjRr, kInjRi;
    std::vector<int> kStart;                   // samples from the chunk's start to the first sample; -1 once started
    int poolAt = 0;                            // H1e: inside a chunk, the samples of it the pool has rendered (0 between chunks)
    std::vector<unsigned char> kTag;           // kTagPedalDown: the pedal-down sound's mode (damped by liftPedal());
                                               // kTagRelease + s: a mode of release slot s (faded by endTable())
    static constexpr unsigned char kTagPedalDown = 1, kTagRelease = 2;
    static_assert (kTagRelease + kMaxReleases <= 255, "a release slot's tag must fit a byte");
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

    // Class R (allocated in prepare): the bank slot of each GLOB pole (-1: not played), the release slots and the
    // start grid (samples per RELS start step).
    std::vector<int> slotOfPole;
    Release releases[kMaxReleases];
    int releaseCount = 0, releaseStepSamples = 256, harmStepSamples = 512;
    bool playHarm = true, dampBank = true;
    // A table's end: its atoms' values on the bank, summed per slot (endTable() scratch, zero between uses).
    std::vector<std::complex<double>> endL, endR;
    std::vector<unsigned char> endMark;
    std::vector<int> endSlots;

    // H1c: streamed releases' staging (admitted by flushStaged()), the late dampers' queue and sums, the power table
    // (z^(2^b) per bank slot, float) and the work counter.
    std::vector<Staged> later;
    int laterCount = 0;
    // A streamed table's pool modes, per RELS key and HARM table in start order (prepare(): the modes playTable()
    // would stage, with their poles; amplitudes before the table's gain and the distance's absorption).
    struct StreamEntry
    {
        int start = 0;                         // samples from the table's time 0
        Pole pole;
        std::complex<float> l, r;
        float alpha = 0.0f;                    // absorption coefficient alpha(f), Np/m
    };
    std::vector<StreamEntry> streamEntries;
    std::vector<int> relStreamFirst, harmStreamFirst;
    // A table's bank atoms at its recording's end, summed per slot (sum of amp z^(length - start), before the table's
    // gain and absorption), per RELS key and HARM table.
    struct EndEntry
    {
        int slot = 0;
        std::complex<double> l, r;
    };
    std::vector<EndEntry> endEntries;
    std::vector<int> relEndFirst, harmEndFirst;
    unsigned char endingTag[256] {};
    int streamingCount = 0;                    // releases still streaming
    int releaseHigh = 0;                       // the release slots in use are below this
    int64_t tickEnd = 0;                       // the next control tick's sample (controlTick())
    struct LateDamp
    {
        int owner = -1, key = 0;
        int64_t at = 0;                        // the damper's sample
        int64_t dueTick = 0;                   // the control tick by which it is moved
        int64_t queuedTick = 0;                // tickCount when it was queued (the tick before the next)
    };
    LateDamp lateQueue[kMaxOwners];
    int lateCount = 0;
    int64_t tickCount = 0;                     // control ticks since clear()
    int lateDelaySamples = 88;                 // floor (kDamperDelaySeconds fs), at least kChunk
    // The late dampers' sums per rate and slot ([rate * padded + slot]): A, damped as the pool mode starts; B, as the
    // bank holds it.
    std::vector<float> lateAr, lateAi, lateAq, lateAs, lateBr, lateBi, lateBq, lateBs;
    std::vector<unsigned char> lateMark;
    std::vector<int> lateList;
    int lateListCount = 0;
    static constexpr int kPowBits = 32;
    std::vector<float> powZr, powZi;           // [b * padded + slot]: z^(2^b), z the slot's exact pole
    std::vector<std::uint8_t> slotAboveSplit;  // the slot's frequency is at or above PianoModel::damperSplitHz()
    int work = 0;
    static constexpr int kMaxLateFade = 2 * kMaxFade;   // the late dampers' sums one tick moves into the pool

    // H1c: prepared strikes (prepareStrike()): their contacts' values (slot kMaxPreparedContacts: the live contact's)
    // and their strike modes (an arena, free again once nothing is prepared).
    struct PreparedStrike
    {
        static constexpr int kMaxContacts = 2 * BodyStrike::kMaxTaps;
        bool used = false, global = false, strikeModes = false;
        BodyStrike s;
        int contacts = 0, contactsDone = 0;
        int contact[kMaxContacts] {};
        int stagedFirst = 0, stagedCount = 0;
    };
    PreparedStrike prepared[kMaxPrepared];
    int preparedCount = 0, stagingUsed = 0;
    std::vector<Staged> preparedStaging;
    std::vector<float> contactLr, contactLi, contactRr, contactRi;
    std::vector<unsigned char> contactOk;     // bit 0: the left channel's value, bit 1: the right's
    unsigned char contactUsed[kMaxPreparedContacts] {};
    std::vector<Pole> strikePoles;            // the anchors' strike modes' poles, untransposed
    std::vector<int> strikeFirst;
    std::vector<Pole> strikeShiftedPoles;     // ... transposed by the shifts the keys use
    std::vector<int> shiftFirst;              // [anchor x (2 maxShift + 1) + shift + maxShift]
    int maxShift = 0, numShiftAnchors = 0;

    // H1c: the pool poles a release's, a damper's, an end's and the pedal's set-up needs, computed once per sample rate
    // (makePole()'s complex log is most of their staging). A pole whose cr is NaN was not precomputed (computed then).
    static constexpr int kMaxRates = 8;
    double cacheFs = 0.0;
    std::vector<Pole> relLocalPoles, harmLocalPoles, pedalPoles, extraPoles, damperPoles, endPoles;
    std::vector<int> relLocalFirst, harmLocalFirst, pedalFirst;     // each key's / table's first entry
    float extraRates[kMaxRates] {}, damperRates[kMaxRates] {};
    int extraRateCount = 0, damperRateCount = 0;

    // The damper on the bank (B18): each owner's share of the class G states (owner-major, padded slots), as at
    // sample shareAt[o]; the key whose damper has landed on it (-1: none; its later contacts are moved at once).
    std::vector<float> sLr, sLi, sRr, sRi;
    int64_t shareAt[kMaxOwners] {};
    int dampedKey[kMaxOwners] {};
    struct FadeRank
    {
        float benefit;                         // the share's energy the damper takes off a slot, integrated
        float rate;                            // 1/s
        int slot;
    };
    std::vector<FadeRank> fadeRank;            // damp() scratch, per slot
    std::vector<FadeRank> lateRank;            // runLateDampers() scratch, per rate and slot (slot: rate x padded + slot)
    static constexpr double kFadeResidual = 1.0e-4;   // the damper leaves at most this share of the benefit

    alignas (32) float accL[kChunk][kLanes] {};
    alignas (32) float accR[kChunk][kLanes] {};
};

} // namespace petrichor
