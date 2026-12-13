#include "PianoVoice.h"

#include <complex>
#include <cstring>

namespace petrichor
{

namespace
{
    constexpr int kLowestKey  = 21;  // A0
    constexpr int kHighestKey = 108; // C8
    /** F#6 and up have no dampers. From the recordings (Tools/hybrid/resynth/release.py): the release noise of
        rel70 (key 90) already rings at its own fundamental before the noise starts, which no lower rel does; the
        fundamental's line in the tails of keys 90-94 stands 9-24 dB over its neighbours' (89 and below: within
        5 dB); and the harm* (damped release) zones end at 88. The blob's RELS carries the same key; a test checks it. */
    constexpr int kFirstUndampedKey = 90;

    /** Piano I's one global gain, from the model's recording units (the Salamander WAV scale) to the output.
        The model's amplitudes are absolute, so the key balance and velocity curve are the recorded piano's;
        this gain puts `PetrichorRender --calibrate 0` at about -32 dB mean at V = 80. */
    constexpr float kModelGainDb = -5.3f;

    /** Piano I's stereo image as recorded: stereo_width 0.7 (the default) reproduces the recorded side. */
    constexpr float kRecordedWidth = 0.7f;

    using cfloat = std::complex<float>;
    using cdouble = std::complex<double>;

#if (defined (__GNUC__) || defined (__clang__)) && (defined (__x86_64__) || defined (__i386__))
 #define PETRICHOR_CRACK_AVX 1
#endif
#if defined (__GNUC__) || defined (__clang__)
    /** H1c: the crack's deposit h_m = sum_p f[p] z_m^(L-1-p) by Horner for every mode, as startReference()'s plain
        loop does it (t = h_r a_r - h_i a_i + f; h_i = h_r a_i + h_i a_r), in explicit vectors and several independent
        groups of modes at a time (each step waits on the one before it). The same operations in the same order per
        mode, so the same values: the plain loop's 8-lane blocks, from `modes` rounded up to 8. */
    typedef float Lanes4 __attribute__ ((vector_size (4 * sizeof (float))));
    void crackDeposit (const float* zr, const float* zi, const float* force, int length, int modes, float* re,
                       float* im) noexcept
    {
        constexpr int kGroups = 8;   // x 4 lanes
        const int padded = (modes + 7) / 8 * 8;
        for (int base = 0; base < padded; base += 4 * kGroups)
        {
            const int groups = std::min (kGroups, (padded - base) / 4);
            Lanes4 ar[kGroups], ai[kGroups], hr[kGroups] {}, hq[kGroups] {};
            for (int g = 0; g < kGroups; ++g)
            {
                const int at = base + 4 * std::min (g, groups - 1);   // (a spare group repeats the last one)
                std::memcpy (&ar[g], zr + at, sizeof (Lanes4));
                std::memcpy (&ai[g], zi + at, sizeof (Lanes4));
            }
            for (int p = 0; p < length; ++p)
            {
                const float f = force[p];
                const Lanes4 fv = { f, f, f, f };
                for (int g = 0; g < kGroups; ++g)
                {
                    const Lanes4 t = hr[g] * ar[g] - hq[g] * ai[g] + fv;
                    hq[g] = hr[g] * ai[g] + hq[g] * ar[g];
                    hr[g] = t;
                }
            }
            for (int g = 0; g < groups; ++g)
            {
                std::memcpy (re + base + 4 * g, &hr[g], sizeof (Lanes4));
                std::memcpy (im + base + 4 * g, &hq[g], sizeof (Lanes4));
            }
        }
    }
#endif
#if PETRICHOR_CRACK_AVX
    /** The same in 8-lane AVX vectors (no FMA: the same roundings), where the CPU has AVX (PianoVoice::prepare()). */
    typedef float Lanes8 __attribute__ ((vector_size (8 * sizeof (float))));
    __attribute__ ((target ("avx"))) void crackDepositAvx (const float* zr, const float* zi, const float* force,
                                                           int length, int modes, float* re, float* im) noexcept
    {
        constexpr int kGroups = 4;   // x 8 lanes
        const int padded = (modes + 7) / 8 * 8;
        for (int base = 0; base < padded; base += 8 * kGroups)
        {
            const int groups = std::min (kGroups, (padded - base) / 8);
            Lanes8 ar[kGroups], ai[kGroups], hr[kGroups] {}, hq[kGroups] {};
            for (int g = 0; g < kGroups; ++g)
            {
                const int at = base + 8 * std::min (g, groups - 1);
                std::memcpy (&ar[g], zr + at, sizeof (Lanes8));
                std::memcpy (&ai[g], zi + at, sizeof (Lanes8));
            }
            for (int p = 0; p < length; ++p)
            {
                const float f = force[p];
                const Lanes8 fv = { f, f, f, f, f, f, f, f };
                for (int g = 0; g < kGroups; ++g)
                {
                    const Lanes8 t = hr[g] * ar[g] - hq[g] * ai[g] + fv;
                    hq[g] = hr[g] * ai[g] + hq[g] * ar[g];
                    hr[g] = t;
                }
            }
            for (int g = 0; g < groups; ++g)
            {
                std::memcpy (re + base + 8 * g, &hr[g], sizeof (Lanes8));
                std::memcpy (im + base + 8 * g, &hq[g], sizeof (Lanes8));
            }
        }
    }

    bool cpuHasAvx() noexcept
    {
        __builtin_cpu_init();
        return __builtin_cpu_supports ("avx") != 0;
    }
#endif

    float keyPosition (int key) noexcept
    {
        return (float) (std::clamp (key, kLowestKey, kHighestKey) - kLowestKey) / (float) (kHighestKey - kLowestKey);
    }

    /** Loudness calibration across the keyboard for the synthetic spectra (II and the analytic fallback),
        measured with `PetrichorRender --calibrate`: lifts the shorter-lived treble toward the bass and middle. */
    float keyLoudnessTrim (float kNorm) noexcept
    {
        return dbToGain (9.0f * std::max (0.0f, kNorm - 0.35f));
    }

    /** Mid-morph lift: halfway between I and II the unpaired parts of each (I's body bank and strike modes at 1 - c,
        II's extra partials at c) add as two uncorrelated halves and sag under the straight line between the ends
        (Tools/check_loudness.py L3: median deviation at c = 0.5 over V30/80/127, -1.97 phon with mu = 0 at T = 0).
        mu centres it (+0.10 phon at T = -5.6). Both shares are scaled by 1 + mu 4c (1 - c): exactly 1 at c = 0 and
        c = 1, so Piano I and the pure tine are untouched. */
    constexpr float kMorphLift = 0.144f;
    inline float morphWeight (float c) noexcept
    {
        return 1.0f + kMorphLift * 4.0f * c * (1.0f - c);
    }

    /** II's spectral law (strikeLegacy and strikeModel share it). Below C4 a tine's pickup bark and its partials'
        decay count in frequency, not in partial number: e_k = min (1, 2^((k - 60) / 12)) (0.105 at A0), so a low
        tine's bark reaches the frequencies C4's does (a Rhodes bass growl). From C4 up e_k is exactly 1: the law
        is the per-partial one II always had. */
    inline float tineExponent (int key) noexcept
    {
        return std::min (1.0f, std::exp2 ((float) (key - 60) / 12.0f));
    }

    /** A speaker cabinet's low cut on II's partials: second-order high-pass at 100 Hz, |H| = (f/100)^2 / sqrt (1 + (f/100)^4)
        (-26 dB at A0's fundamental, -0.09 dB at C4). It keeps the bass's growl out of the sub-audio. */
    inline float tineCabinet (float hz) noexcept
    {
        const float r = (hz / 100.0f) * (hz / 100.0f);
        return r / std::sqrt (1.0f + r * r);
    }

    /** II's partial n (frequency fHz) before normalisation: the bark b^((n-1) e_k) / sqrt (n), the pickup's warm 2 kHz
        roll-off and the cabinet. */
    inline float tinePartialShape (int n, float bark, float e, float fHz) noexcept
    {
        return (n == 1 ? 1.0f : std::pow (bark, (float) (n - 1) * e) / std::sqrt ((float) n))
             / std::sqrt (1.0f + (fHz / 2000.0f) * (fHz / 2000.0f)) * tineCabinet (fHz);
    }

    /** II's prompt decay rate of partial n: sigma_1 (1 + 0.9 (n - 1) e_k) (below C4 in frequency, like the bark). */
    inline float tineSigma (float sigma1, int n, float e) noexcept
    {
        return sigma1 * (1.0f + 0.9f * (float) (n - 1) * e);
    }

    /** II's partial phase: 0 for the fundamental, hashed per key above (salt 700 + n; 7, 100 + n and 300 + n are taken).
        A phase-aligned harmonic series is a pulse train: with the bass growl it peaked twice as high at the same
        loudness. Phase is not heard on resolved partials. */
    inline float tinePhase (int key, int n) noexcept
    {
        return n == 1 ? 0.0f : kTwoPi * hash01 ((uint32_t) key, 700u + (uint32_t) n);
    }

    /** Magnitude of a second-order band-pass centred on centreHz. */
    inline float bandPassMagnitude (float hz, float centreHz, float q) noexcept
    {
        const float r = hz / centreHz;
        const float x = q * (r - 1.0f / r);
        return 1.0f / std::sqrt (1.0f + x * x);
    }

    /** Key pan of the synthetic piano (player's perspective: bass left), equal-power gains. */
    void keyPanGains (int key, float width, float& l, float& r) noexcept
    {
        panGains (0.85f * clampf (width, 0.0f, 1.0f) * clampf (((float) key - 64.5f) / 43.5f, -1.0f, 1.0f), l, r);
    }

    inline cfloat unitPhase (cfloat z) noexcept
    {
        const float m = std::abs (z);
        return m > 0.0f && std::isfinite (m) ? z / m : cfloat (1.0f, 0.0f);
    }
}

//==============================================================================
float PianoVoice::inharmonicity (int midiKey) noexcept
{
    // log10(B) piecewise-linear over the keyboard, after measured grand-piano data:
    // ~3e-4 in the low bass, a minimum near the wound/plain string break, rising to ~8e-3 at C8.
    const int k = std::clamp (midiKey, kLowestKey, kHighestKey);
    const float logLow = std::log10 (3.0e-4f), logMin = -4.0f, logHigh = std::log10 (8.0e-3f);

    const float logB = (k <= 45) ? lerpf (logLow, logMin, (float) (k - kLowestKey) / 24.0f)
                                 : lerpf (logMin, logHigh, (float) (k - 45) / 63.0f);
    return std::pow (10.0f, logB);
}

float PianoVoice::stretchCents (int midiKey) noexcept
{
    // Railsback curve: octaves stretched by the strings' own inharmonicity.
    const float d = (float) (std::clamp (midiKey, kLowestKey, kHighestKey) - 69);
    return (d < 0.0f ? 2.6e-4f : 4.6e-4f) * d * d * d;
}

float PianoVoice::promptT60 (int midiKey) noexcept
{
    // ~14 s in the low bass down to ~0.6 s at C8 for the fundamental's prompt decay.
    return 14.0f * std::pow (0.045f, keyPosition (midiKey));
}

float PianoVoice::modelGainDb() noexcept
{
    return kModelGainDb;
}

float PianoVoice::tineLevelDb (int midiKey, float velocity01) noexcept
{
    // L (k, V) = L80 (k) + Delta (k, V): L80 piecewise linear over keys, Delta bilinear over its key anchors and ln V
    // (0 at V80, held at its V30 value below V30). The tables are generated (TineLevelTable.h).
    using namespace tine;
    const int k = std::clamp (midiKey, kLowestKey, kHighestKey);
    const float pos = (float) (k - kLowestKey) / (float) kKeyStep80;
    const int i = std::min ((int) pos, kKeyAnchors80 - 2);
    const float level80 = lerpf (kLevel80Db[i], kLevel80Db[i + 1], pos - (float) i);

    int j = 0;
    while (j < kVelKeyAnchors - 2 && k > kVelKeys[j + 1])
        ++j;
    const float kt = (float) (k - kVelKeys[j]) / (float) (kVelKeys[j + 1] - kVelKeys[j]);

    const float vel = clampf (velocity01 * 127.0f, kVelAnchors[0], kVelAnchors[kVelAnchorCount - 1]);
    int q = 0;
    while (q < kVelAnchorCount - 2 && vel > kVelAnchors[q + 1])
        ++q;
    const float vt = std::log (vel / kVelAnchors[q]) / std::log (kVelAnchors[q + 1] / kVelAnchors[q]);
    const float d0 = lerpf (kDeltaDb[j][q], kDeltaDb[j + 1][q], kt);
    const float d1 = lerpf (kDeltaDb[j][q + 1], kDeltaDb[j + 1][q + 1], kt);
    return level80 + lerpf (d0, d1, vt);
}

//==============================================================================
void PianoVoice::prepare (double sampleRate, uint32_t seed)
{
    fs = (float) sampleRate;
    PianoModel::instance(); // parse the model here, never on the audio thread
#if PETRICHOR_CRACK_AVX
    useAvx = cpuHasAvx();
#endif
    rng.setSeed (seed);
    voiceSeed = seed;
    strikeCount = 0;
    thunder = Thunder{};
    lfo.reset (seed * 2654435761u + 17u);
    // Room for the slowest felt pulse (~60 ms) plus 1 ms jitter, the 40 ms multipath span and a tail.
    maxExcitation = (int) std::ceil (0.06f * fs);
    maxForce = maxExcitation + (int) std::ceil (0.045f * fs) + 2;
    force.assign ((size_t) maxForce, 0.0f);
    forceDiff.assign ((size_t) maxForce, 0.0f);
    scratch.assign ((size_t) maxForce, 0.0f);
    measured.assign ((size_t) maxForce, 0.0f);
    crackForce.assign ((size_t) maxForce, 0.0f);
    crackScratch.assign ((size_t) maxForce, 0.0f);
    model.assign (1, ModelScratch{});

    std::fill (std::begin (re), std::end (re), 0.0f);
    std::fill (std::begin (im), std::end (im), 0.0f);
    numModes = 0;
    forceLength = forcePos = 0;
    stepAt = -1;
    active = damping = stealing = modelStrike = false;
    released = false;
    uncorrected = 0;
    thunder.on = false;
    thump = Thump{};
    currentRatio = currentBend = currentGlide = 1.0f;
    std::fill (std::begin (detune), std::end (detune), 0.0f);
    std::fill (std::begin (refRe), std::end (refRe), 0.0f);
    std::fill (std::begin (refIm), std::end (refIm), 0.0f);
    clusterCount = 0;
    refPending = 0;
    refDamp = 1.0f;
    detuning = false;
    rainKick = 0.0f;
    energy = level = 0.0f;
}

void PianoVoice::strike (int midiKey, float velocity01, const StrikeSettings& s)
{
    const bool continuing = active && ! stealing;
    ++strikeCount;

    if (! continuing)
    {
        std::fill (std::begin (re), std::end (re), 0.0f);
        std::fill (std::begin (im), std::end (im), 0.0f);
        thump = Thump{};
        currentRatio = currentBend = currentGlide = 1.0f;
        referenceEnergy = 0.0f;
        level = 0.0f;
        std::fill (std::begin (detune), std::end (detune), 0.0f);
        detuning = false;
        rainKick = 0.0f;
        windAge = 0.0f;
    }

    key = midiKey;
    velocity = clampf (velocity01, 0.0f, 1.0f);

    const int k = std::clamp (midiKey, kLowestKey, kHighestKey);
    const float kNorm = keyPosition (k);
    const float v = std::max (velocity, 1.0f / 127.0f);

    //==========================================================================
    // Thunder: velocity is distance, and distance is absorption: P(f, x) = P0(f) exp(-alpha(f) x).
    const float midiVelocity = v * 127.0f;
    strikeDistance   = atmos::velocityToDistance (midiVelocity, s.maxDistanceM);
    distanceFraction = clampf ((127.0f - midiVelocity) / 126.0f, 0.0f, 1.0f);
    const float absorbingDistance = strikeDistance * clampf (s.absorption, 0.0f, 1.0f);

    //==========================================================================
    // String. I <-> II: the Salamander grand (I) morphs, partial by partial, into a Rhodes-style tine (II).
    const float c = clampf (s.character, 0.0f, 1.0f);
    character = c;
    stereoWidth = clampf (s.stereoWidth, 0.0f, 1.0f);
    keyPanGains (midiKey, stereoWidth, panL, panR);

    const auto& pm = PianoModel::instance();
    modelStrike = pm.isValid() && c < 1.0f;

    // II's (and the fallback's) fundamental; Piano I plays the recorded one (x a4/440), morphing geometrically.
    const float fundamentalII = midiToHz ((float) midiKey, s.a4Hz) * std::exp2 (stretchCents (k) * (1.0f - c) / 1200.0f);
    fundamentalHz = fundamentalII;
    if (modelStrike)
    {
        int d = 0;
        const int a = pm.nearestAnchor (midiKey, d);
        const float f1I = pm.f1 (a) * PianoModel::transposeRatio (d) * (s.a4Hz / 440.0f);
        fundamentalHz = f1I * std::pow (fundamentalII / f1I, c);
    }

    //==========================================================================
    // Hammer: a gamma-shaped felt pulse F(t) ~ t^(k-1) e^(-t/theta). Its spectrum
    // (1 + (f/f_h)^2)^(-k/2) is smooth (no spectral nulls) and causal. Faster, harder strikes
    // compress the felt for less time: f_h rises with hammer speed and the slope k flattens.
    HammerSetup h;
    h.kNorm = kNorm;
    h.strikePoint = 0.122f - 0.05f * kNorm * kNorm; // ~1/8 of the speaking length
    const float hammerSpeed = 0.35f * std::pow (17.0f, v); // ~0.35 .. 6 m/s
    constexpr float referenceSpeed = 2.08f;                // mezzo-forte, V ~ 80
    const float hardness = clampf (s.hammerHardness, 0.0f, 1.0f) - (s.softPedal ? 0.25f : 0.0f);
    // I: the felt. II: a soft neoprene tip that leaves the tine's few harmonics alone; its
    // brightness comes from the pickup "bark" below instead.
    h.feltRef = 580.0f * std::exp2 (0.6f * (float) (k - 60) / 12.0f);
    const float tipRef = 1800.0f * std::exp2 (0.15f * (float) (k - 60) / 12.0f); // soft neoprene, barely brighter up top
    const float morph = std::pow (tipRef / h.feltRef, c);
    const float speedFactor = std::pow (hammerSpeed / referenceSpeed, 0.6f * (1.0f - 0.6f * c));
    h.cornerRef = h.feltRef * morph * std::exp2 ((hardness - 0.5f) * 1.6f * (1.0f - 0.6f * c));
    h.corner = h.cornerRef * speedFactor;
    h.cornerMeasured = h.feltRef * morph * speedFactor; // default hardness: the recorded hammer's own
    h.order = lerpf (2.6f - 0.9f * v, 2.4f, c);
    h.orderRef = lerpf (2.6f - 0.9f * 0.63f, 2.4f, c);
    h.impulse = v * (s.softPedal ? 0.75f : 1.0f);
    h.impulseMeasured = v;
    // II's level is in its drive (velocity-dependent, so a re-strike never rescales the old ring), fitted to Piano I's
    // ISO 532-1 loudness (tineLevelDb(), Tools/fit_tine_level.py).
    h.tineLevelDb = tineLevelDb (midiKey, v);
    h.tineGain = dbToGain (h.tineLevelDb);

    const float previousCentre = lastCentre, previousEmphasis = lastEmphasis, previousTilt = lastTilt;

    // II's level is in its drive (h.tineGain: tineLevelDb(), fitted to Piano I's ISO 532-1 loudness), not here.
    if (modelStrike)
    {
        // I's level is the model's absolute one (x the global gain, folded into its amplitudes).
        outputGain = 0.1f;
    }
    else
    {
        // The analytic fallback I keeps its by-meter key trim.
        outputGain = 0.1f * dbToGain ((1.0f - c) * gainToDb (keyLoudnessTrim (kNorm)));
    }

    //==========================================================================
    // The hammer-string contact first (crack and multipath included): the model's drives need the
    // transform of the measured pulse. Nothing before this draws from the voice's random generator.
    buildForce (s, h, modelStrike);

    float hammerEnergy = 0.0f;
    bodyStrike = BodyStrike{};
    maskStart = maskEnd = maskPos = 0;
    if (modelStrike)
        strikeModel (midiKey, k, v, c, h, s, absorbingDistance, hammerEnergy);
    else
        strikeLegacy (midiKey, k, v, c, h, s, absorbingDistance, hammerEnergy);

    // Reference envelope for fused rain: strikes add energy; it never reads the live string.
    strikeEnergy = hammerEnergy;
    referenceEnergy = (continuing ? referenceEnergy : 0.0f) + strikeEnergy;

    // The fused storm's open-loop level reference and clusters, and thunder's rumble modulation below
    // middle C (both need the poles and the output coefficient blocks; neither touches the sound by itself).
    startReference (continuing);
    startThunder (s, midiKey);

    std::copy (std::begin (zr0), std::end (zr0), std::begin (zr));
    std::copy (std::begin (zi0), std::end (zi0), std::begin (zi));
    if (std::abs (currentRatio - 1.0f) > 1.0e-7f || detuning)
    {
        const float bend = currentBend, glide = currentGlide;
        currentRatio = currentBend = currentGlide = 1.0f;
        applyPitchRatio (bend, glide);
    }

    // A re-struck string keeps its wind weighting (same key, same partials): no click. Thunder's
    // new swell train starts from zero.
    if (continuing && previousCentre >= 0.0f)
    {
        updateWeights (previousCentre, previousEmphasis, previousTilt, 0.0f);
    }
    else
    {
        lastCentre = lastEmphasis = -1.0f;
        lastTilt = lastDarken = 0.0f;
        gainMid = gainSide = 1.0f;
        updateCoefficients();
    }

    // Tension modulation: loud notes start slightly sharp and settle. II only: the measured grand (I)
    // has its real behaviour in the data.
    glideDepth = 0.0011f * v * v * c;
    timeSinceStrike = 0.0f;

    // II's soundboard knock.
    {
        // at II's level (in the drive), so the knock-to-note balance is II's own
        const float knock = std::max (s.crackLevel, 0.0f) * h.impulse * 0.3f * (1.0f - 0.6f * c)
                          * (modelStrike ? c * h.tineGain : dbToGain (c * h.tineLevelDb));
        const float tauThump = 0.035f * (1.0f - 0.5f * kNorm);
        const float thumpHz = 70.0f + 90.0f * kNorm;
        const float rho = std::exp (-1.0f / (tauThump * fs));
        thump.zr = rho * std::cos (kTwoPi * thumpHz / fs);
        thump.zi = rho * std::sin (kTwoPi * thumpHz / fs);
        thump.re += knock;
        thump.samplesLeft = (int) (fs * 7.0f * tauThump);
        thump.active = knock > 0.0f;
    }

    // II's attack swells in over a millisecond or few (longer up top) instead of clicking on.
    const float attackSeconds = c * (0.0008f + 0.0035f * kNorm);
    attackCoef = attackSeconds > 0.0f ? 1.0f - std::exp (-1.0f / (attackSeconds * fs)) : 1.0f;
    if (! continuing)
        attackGain = attackSeconds > 0.0f ? 0.0f : 1.0f;
    damping = released = false;
    stealing = false;
    stealGain = 1.0f;
    dampCoef = 1.0f;
    energy = std::max ((continuing ? energy : 0.0f) + strikeEnergy, 1.0e-6f);
    active = true;
}

//==============================================================================
// II and the analytic fallback (no model): two modes per partial, exactly as Piano II always was.
void PianoVoice::strikeLegacy (int midiKey, int k, float v, float c, const HammerSetup& h, const StrikeSettings& s,
                               float absorbingDistance, float& hammerEnergy) noexcept
{
    const float kNorm = h.kNorm;
    const float B = inharmonicity (k);
    const float f0 = fundamentalHz / std::sqrt (1.0f + B);
    const float strikePoint = h.strikePoint;
    const float fMax = std::min (0.45f * fs, 14000.0f);
    const float corner = h.corner, cornerRef = h.cornerRef, feltRef = h.feltRef;
    const float order = h.order, orderRef = h.orderRef, impulse = h.impulse;

    auto pulseShape = [order] (float hz, float cornerHz) noexcept
    {
        return std::pow (1.0f + (hz / cornerHz) * (hz / cornerHz), -0.5f * order);
    };

    const float decayScale = std::max (s.decayScale, 0.05f);

    // I without the model (fallback): the analytic stiff string.
    const float sigma1 = 6.91f / (promptT60 (k) * decayScale);
    const float b3 = 2.6e-7f / decayScale;
    const float afterDecaySynth = 0.22f;
    const float afterLevelSynth = s.softPedal ? 0.5f : 0.32f;
    const float unisonSynth = std::max (s.unisonCents, 0.0f) * (k < 32 ? 0.5f : 1.0f) * (0.6f + 0.8f * hash01 ((uint32_t) k, 7));

    // II: a tine sustains long and smooth; its pickup harmonics ("bark") fade into a near-sine.
    const float tineT60 = 10.0f * std::pow (0.25f, kNorm) * decayScale;    // ~10 s bass .. 2.5 s C8
    const float tineSigma1 = 6.91f / tineT60;
    // Bark (pickup harmonics) thins toward the treble, so high notes stay round.
    const float bark = clampf ((0.16f + 0.5f * std::pow (v, 1.5f) + 0.12f * (1.0f - kNorm)) * (1.0f - 0.45f * kNorm), 0.0f, 0.8f);
    const float bellRatio = 6.9f;                                       // tine overtone: an inharmonic "ping"
    const float bellHzNominal = bellRatio * fundamentalHz;
    const float bellLevel = (0.10f + 0.22f * v) * (1.0f - 0.75f * kNorm)
                          / std::sqrt (1.0f + (bellHzNominal / 3500.0f) * (bellHzNominal / 3500.0f));
    constexpr float tineAfterLevel = 0.18f, tineAfterDecay = 0.75f;
    const float stereoPair = 0.22f + 0.33f * c; // side of the mode pair: a little for the grand, more for the tine
    const float tineE = tineExponent (k);
    const float tineGain = h.tineGain;

    // Unit-energy references for the synthetic spectra (the tine, and I's fallback), normalised
    // against the mezzo-forte hammer spectrum of this key.
    float acousticEnergy = 0.0f, tineEnergy = 0.0f;
    for (int n = 1; n <= kMaxPartials; ++n)
    {
        const float fn = (float) n * f0 * std::sqrt (1.0f + B * (float) (n * n));
        if (fn > fMax) break;
        const float comb = 0.03f + 0.97f * std::abs (std::sin ((float) n * kPi * strikePoint));
        const float r2 = (fn / 90.0f) * (fn / 90.0f);
        const float a = comb * (r2 / (1.0f + r2)) / std::sqrt (1.0f + (fn / 6000.0f) * (fn / 6000.0f))
                      * std::pow (1.0f + (fn / feltRef) * (fn / feltRef), -0.5f * (2.6f - 0.9f * 0.63f));
        const float ft = (float) n * midiToHz ((float) midiKey, s.a4Hz);
        const float t = tinePartialShape (n, bark, tineE, ft);
        acousticEnergy += a * a;
        tineEnergy += t * t;
    }
    const float acousticNorm = 1.0f / std::sqrt (std::max (acousticEnergy, 1.0e-12f));
    const float tineNorm = 1.0f / std::sqrt (std::max (tineEnergy + bellLevel * bellLevel, 1.0e-12f));

    float refAcoustic = 0.0f, refTine = 0.0f;
    for (int n = 1; n <= kMaxPartials; ++n)
    {
        const float fn = (float) n * f0 * std::sqrt (1.0f + B * (float) (n * n));
        const float fTine = (float) n * fundamentalHz;
        if (fn > fMax && fTine > fMax) break;
        const float comb = 0.03f + 0.97f * std::abs (std::sin ((float) n * kPi * strikePoint));
        const float r2 = (fn / 90.0f) * (fn / 90.0f);
        const float acoustic = comb * (r2 / (1.0f + r2)) / std::sqrt (1.0f + (fn / 6000.0f) * (fn / 6000.0f))
                             * (0.8f + 0.4f * hash01 ((uint32_t) k, 100u + (uint32_t) n)) * acousticNorm;
        const float tine = tinePartialShape (n, bark, tineE, fTine) * tineNorm;
        const float ra = acoustic * std::pow (1.0f + (fn / cornerRef) * (fn / cornerRef), -0.5f * orderRef);
        const float rt = tine * std::pow (1.0f + (fTine / cornerRef) * (fTine / cornerRef), -0.5f * orderRef)
                       + (n == 7 ? bellLevel * tineNorm : 0.0f);
        refAcoustic += ra * ra;
        refTine += rt * rt;
    }
    const float normAcoustic = 1.0f / std::sqrt (std::max (refAcoustic, 1.0e-9f));
    const float normTine = 1.0f / std::sqrt (std::max (refTine, 1.0e-9f));

    float crackRef = 0.0f;
    float fundamentalAfterSigma = sigma1 * afterDecaySynth;
    int m = 0;

    for (int n = 1; n <= kMaxPartials; ++n)
    {
        const float fSynth = (float) n * f0 * std::sqrt (1.0f + B * (float) (n * n));
        const float fI = fSynth;
        const float fTine = (float) n * fundamentalHz;
        const float fn = fI * std::pow (fTine / fI, c);
        if (fn > fMax)
            break;

        // Synthetic spectra: I's fallback (stiff string, strike-point comb, soundboard radiation) and
        // II's pickup output. They also say how a raindrop on the string reaches each partial.
        const float comb = 0.03f + 0.97f * std::abs (std::sin ((float) n * kPi * strikePoint));
        const float r2 = (fSynth / 90.0f) * (fSynth / 90.0f);
        const float radiation = (r2 / (1.0f + r2)) / std::sqrt (1.0f + (fSynth / 6000.0f) * (fSynth / 6000.0f));
        const float soundboard = 0.8f + 0.4f * hash01 ((uint32_t) k, 100u + (uint32_t) n);
        const float acousticShape = comb * radiation * soundboard * acousticNorm;
        const float tineShape = tinePartialShape (n, bark, tineE, fTine) * tineNorm; // pickup roll-off and cabinet in it
        const float participation = (1.0f - c) * acousticShape + c * tineShape;

        // I (fallback): prompt amplitude, aftersound, decays and frequencies.
        const float aI = acousticShape * normAcoustic * impulse * pulseShape (fI, corner);
        const float afterI = afterLevelSynth;
        const float phaseI = 0.0f;
        const float sigmaIp = sigma1 + b3 * fI * fI;
        const float sigmaIa = sigmaIp * afterDecaySynth;
        const float cents = unisonSynth * (0.75f + 0.5f * hash01 ((uint32_t) k, 300u + (uint32_t) n));
        const float fIp = fI * std::exp2 (cents / 2400.0f);
        const float fIa = fI * std::exp2 (-cents / 2400.0f);
        if (n == 1)
            fundamentalAfterSigma = sigmaIa * std::pow ((tineSigma1 * tineAfterDecay) / sigmaIa, c);

        // II: the tine, at its level, in the partial's phase.
        const float aII = tineShape * normTine * impulse * pulseShape (fTine, corner) * tineGain;
        const float sigmaII = tineSigma (tineSigma1, n, tineE);
        const float phiII = tinePhase (k, n);
        const float cosII = std::cos (phiII), sinII = std::sin (phiII);
        const float centsII = 0.35f * (0.75f + 0.5f * hash01 ((uint32_t) k, 300u + (uint32_t) n));

        // Morph: amplitudes linearly (the aftersound as a complex amplitude), frequencies and decay
        // rates geometrically.
        float modeFreq[2]  = { fIp * std::pow (fTine * std::exp2 (centsII / 2400.0f) / fIp, c),
                               fIa * std::pow (fTine * std::exp2 (-centsII / 2400.0f) / fIa, c) };
        float modeSigma[2] = { sigmaIp * std::pow (sigmaII / sigmaIp, c),
                               sigmaIa * std::pow (sigmaII * tineAfterDecay / sigmaIa, c) };
        float ampRe[2] = { (1.0f - c) * aI, (1.0f - c) * aI * afterI * std::cos (phaseI) + c * aII * tineAfterLevel * cosII };
        float ampIm[2] = { c * aII * sinII, (1.0f - c) * aI * afterI * std::sin (phaseI) + c * aII * tineAfterLevel * sinII };
        ampRe[0] += c * aII * cosII;

        if (n == 7 && c > 0.0f)
        {
            // The tine's own overtone: a short, slightly inharmonic bell at the attack.
            const float bellHz = bellRatio * fundamentalHz;
            if (bellHz < fMax)
            {
                modeFreq[0]  = modeFreq[0] * std::pow (bellHz / modeFreq[0], c);
                modeSigma[0] = modeSigma[0] * std::pow ((6.91f / 0.35f) / modeSigma[0], c);
                const float bellAmp = bellLevel * tineNorm * normTine * impulse * pulseShape (bellHz, corner) * tineGain;
                ampRe[0] = (1.0f - c) * aI + c * bellAmp * cosII;
                ampIm[0] = c * bellAmp * sinII;
            }
        }

        const float afterParticipation = (1.0f - c) * afterLevelSynth + c * tineAfterLevel;
        const float crackReference = participation * std::pow (1.0f + (fn / cornerRef) * (fn / cornerRef), -0.5f * orderRef);
        crackRef += crackReference * crackReference;

        for (int j = 0; j < kModesPerPartial; ++j, ++m)
        {
            // The force delivers impulse x pulseShape(f) at each mode's frequency: the drive is the
            // target amplitude divided by it, so the mode rings at exactly the synthetic level,
            // darkened by the air.
            const float absorption = atmos::absorptionGain (modeFreq[j], absorbingDistance);
            const float delivered = std::max (impulse * pulseShape (modeFreq[j], corner), 1.0e-6f);
            const float w = kTwoPi * modeFreq[j] / fs;
            const float rho = std::exp (-modeSigma[j] / fs);
            omega[m]   = w;
            zr0[m]     = rho * std::cos (w);
            zi0[m]     = rho * std::sin (w);
            dIIr[m]    = ampRe[j] * absorption / delivered;
            dIIi[m]    = ampIm[j] * absorption / delivered;
            dIr[m] = dIi[m] = stepRe[m] = stepIm[m] = 0.0f;
            modeHz[m]  = modeFreq[j];
            octaves[m] = std::log2 (modeFreq[j] / fundamentalHz);
            weight[m]  = 1.0f;
            hammerEnergy += (ampRe[j] * ampRe[j] + ampIm[j] * ampIm[j]) * absorption * absorption;
            noteRe[m]  = ampRe[j] * absorption;
            noteIm[m]  = ampIm[j] * absorption;

            // Mono output Im(s), panned with the key; the prompt-minus-aftersound difference is the side.
            mIr[m] = mIi[m] = sIr[m] = sIi[m] = 0.0f;
            mIIr[m] = 0.0f;
            mIIi[m] = -1.0f;
            sIIr[m] = 0.0f;
            sIIi[m] = j == 0 ? -stereoPair : stereoPair;

            // The crack reaches each mode by its shape on the string.
            const float share = participation * (j == 0 ? 1.0f : afterParticipation);
            crackDrive[m] = share * absorption;
        }
    }

    numModes = ((m + kLanes - 1) / kLanes) * kLanes;
    for (int i = m; i < kMaxModes; ++i)
    {
        omega[i] = zr0[i] = zi0[i] = dIIr[i] = dIIi[i] = dIr[i] = dIi[i] = stepRe[i] = stepIm[i] = 0.0f;
        crackDrive[i] = modeHz[i] = octaves[i] = weight[i] = re[i] = im[i] = 0.0f;
        mIr[i] = mIi[i] = sIr[i] = sIi[i] = mIIr[i] = mIIi[i] = sIIr[i] = sIIi[i] = 0.0f;
        noteRe[i] = noteIm[i] = 0.0f;
    }

    // The crack excites the modes by their shape, at the level it always had against a mezzo-forte
    // felt pulse (normalised like the synthetic spectra), and at II's level (in its drive, as the knock).
    const float crackNorm = 1.0f / std::sqrt (std::max (crackRef, 1.0e-9f)) * dbToGain (c * h.tineLevelDb);
    for (int i = 0; i < m; ++i)
        crackDrive[i] *= crackNorm;

    referenceDecay = 2.0f * fundamentalAfterSigma; // energy decay rate of the slowest mode

    std::fill (std::begin (corrRe), std::end (corrRe), 0.0f);
    std::fill (std::begin (corrIm), std::end (corrIm), 0.0f);
    poleCorrection = false;
}

PianoVoice::BodyStrikeShape PianoVoice::bodyStrikeShape (int midiKey, float velocity01, const StrikeSettings& s) noexcept
{
    // strike()'s own steps: the velocity (strike()), the multipath taps (buildForce()), the crossfade (strikeModel()).
    BodyStrikeShape shape;
    const auto& pm = PianoModel::instance();
    const float c = clampf (s.character, 0.0f, 1.0f);
    if (! (pm.isValid() && c < 1.0f))
        return shape;
    const float v = std::max (clampf (velocity01, 0.0f, 1.0f), 1.0f / 127.0f);
    const float d = clampf ((127.0f - v * 127.0f) / 126.0f, 0.0f, 1.0f);
    const float depth = clampf (s.multipath, 0.0f, 1.0f) * d;
    int semitones = 0;
    shape.anchor = pm.nearestAnchor (midiKey, semitones);
    shape.parts = std::clamp (pm.crossfadeCount (shape.anchor, std::round (v * 127.0f * 1000.0f) / 1000.0f), 1, 2);
    shape.taps = std::clamp (1 + (int) std::lround (4.0f * depth), 1, BodyStrike::kMaxTaps);
    return shape;
}

//==============================================================================
// Piano I from PianoModel (and the I <-> II morph below c = 1).
void PianoVoice::strikeModel (int midiKey, int k, float v, float c, const HammerSetup& h, const StrikeSettings& s,
                              float absorbingDistance, float& hammerEnergy) noexcept
{
    const auto& pm = PianoModel::instance();
    auto& ms = model[0];

    int d = 0;
    const int a = pm.nearestAnchor (midiKey, d);
    const double tr = std::pow (2.0, (double) d / 12.0);         // frequency and decay x 2^(d/12), as resampling
    const double tune = (double) s.a4Hz / 440.0;                   // the recorded tuning, re-referenced to a4
    const double f1 = (double) pm.f1 (a);
    const float decayScale = std::max (s.decayScale, 0.05f);
    const float fLimit = 0.45f * fs;   // no mode above 0.45 fs (Nyquist guard: keys 0-20 and 109-127 transpose upward)

    // Velocity (B20): the model's crossfade at the MIDI velocity - one part (a layer centre, below layer 1 or
    // above layer 16), or the two neighbouring layers, each whole at its centre's velocity and its own onset,
    // weights 1 - w_b and w_b in each mode's third-octave band.
    const float midiVelocity = std::round (v * 127.0f * 1000.0f) / 1000.0f;
    const auto xf = pm.crossfade (a, midiVelocity);
    PianoModel::LayerBlend blend[2];
    double partOnset[2] {}, partSample[2] {};
    for (int q = 0; q < xf.count; ++q)
    {
        blend[q] = pm.layerBlend (xf.velocity[q]);
        partOnset[q] = (double) pm.onsetAt (a, blend[q]);
        partSample[q] = std::ceil (partOnset[q] * (double) fs - 1.0e-9);
    }
    // The fitted amplitudes are referenced to the anchor's common onset frame. The sound starts at the instant p
    // between the parts' onsets that the crossfade names (B20 round 3: (1 - t) o_0 + t o_1, the dominant part's
    // onset; one part: its onset), rounded up to the sample grid (as the reference renderer does), and the voice
    // places it on the contact's first sample (after the hammer jitter). The strings play both parts' sum from
    // there - the earlier part advanced to p, its first milliseconds unplayed - and the later part's share is
    // masked until its own onset (renderMask()).
    const int early = xf.count == 2 && partSample[1] < partSample[0] ? 1 : 0, late = 1 - early;
    const double pivot = xf.count == 2 ? (1.0 - xf.position) * partOnset[0] + xf.position * partOnset[1] : partOnset[0];
    const double onsetSamples = std::ceil (pivot * (double) fs - 1.0e-9);
    const double tOn = onsetSamples / (double) fs;
    // A transposed key resamples both parts about that one pivot p (so that they stay coherent): a part's strings
    // start at p + (o - p) / 2^(d/12).
    const double lateSample = std::ceil ((pivot + (partOnset[late] - pivot) / tr) * (double) fs - 1.0e-9);
    const bool masked = xf.count == 2 && lateSample > onsetSamples && stepAt >= 0;

    // The body's hand-over (PianoBody, classes G and K): the anchor and velocity (not transposed: the body and
    // the strike belong to the anchor), the strings' onset sample in the anchor's frame and where it lands
    // (the contact's first sample), and the contact itself - hammer revoicing and the re-contact taps (never
    // the crack). Absorption and (1 - c) as the strings get them.
    bodyStrike.valid = true;
    bodyStrike.anchor = a;
    bodyStrike.velocity = midiVelocity;
    bodyStrike.parts = xf.count;
    for (int q = 0; q < xf.count; ++q)
    {
        bodyStrike.partVelocity[q] = xf.velocity[q];
        for (int k = 0; k < PianoModel::kCrossfadeBands; ++k)
            bodyStrike.partWeight[q][k] = xf.weight[q][k];
        bodyStrike.partOnset[q] = partOnset[q];
    }
    bodyStrike.onsetSeconds = pivot;
    bodyStrike.onsetSample = onsetSamples;
    bodyStrike.delaySamples = std::max (stepAt, 0);
    bodyStrike.transpose = tr;
    bodyStrike.gain = (1.0f - c) * morphWeight (c) * dbToGain (kModelGainDb);
    bodyStrike.absorbingDistance = absorbingDistance;
    bodyStrike.impulseRatio = h.impulse / std::max (h.impulseMeasured, 1.0e-6f);
    bodyStrike.thetaCur = 1.0f / (kTwoPi * h.corner);
    bodyStrike.thetaMeas = 1.0f / (kTwoPi * h.cornerMeasured);
    bodyStrike.order = h.order;
    bodyStrike.taps = std::min (tapCount, BodyStrike::kMaxTaps);
    for (int t = 0; t < bodyStrike.taps; ++t)
    {
        bodyStrike.tapDelay[t] = tapDelay[t];
        bodyStrike.tapGain[t] = tapGain[t];
        bodyStrike.tapCoef[t] = tapCoef[t];
    }

    const float unisonScale = std::max (s.unisonCents, 0.0f) / 1.2f;  // 1.2 cents (default) = as recorded
    const float unaCorda = s.softPedal ? 1.5f : 1.0f;                  // one string struck: the others ring more

    //--------------------------------------------------------------------------
    // 1. The anchor's modes (longest-lived first), transposed and tuned, at this velocity.
    int n = 0;
    const int count = pm.modeCount (a);
    for (int i = 0; i < count && n < kMaxModes; ++i)
    {
        const double f = (double) pm.ratio (a, i) * f1 * tr * tune;
        if (! (f < (double) fLimit))
            continue;
        // A transposed key: resampled about the pivot p (B20), the common frame's amplitude
        // x exp(lambda (1 - 2^(d/12)) p) on the anchor's pole lambda.
        std::complex<float> rot { 1.0f, 0.0f };
        if (d != 0)
            rot = (std::complex<float>) std::exp (std::complex<double> (-(double) pm.decay (a, i), 2.0 * 3.14159265358979323846 * (double) pm.ratio (a, i) * f1)
                                                  * ((1.0 - tr) * pivot));
        // the parts' weights in the mode's crossfade band (its frequency in the anchor's frame)
        const int band = PianoModel::crossfadeBand ((double) pm.ratio (a, i) * f1);
        const auto L0 = pm.amplitudeAt (a, i, blend[0], 0) * xf.weight[0][band] * rot;
        const auto R0 = pm.amplitudeAt (a, i, blend[0], 1) * xf.weight[0][band] * rot;
        auto L = L0, R = R0;
        std::complex<float> xL, xR;                   // the later part's share (the mask)
        if (xf.count == 2)
        {
            const auto L1 = pm.amplitudeAt (a, i, blend[1], 0) * xf.weight[1][band] * rot;
            const auto R1 = pm.amplitudeAt (a, i, blend[1], 1) * xf.weight[1][band] * rot;
            L = L0 + L1;
            R = R0 + R1;
            xL = late == 1 ? L1 : L0;
            xR = late == 1 ? R1 : R0;
        }
        ms.xLr[n] = xL.real(); ms.xLi[n] = xL.imag();
        ms.xRr[n] = xR.real(); ms.xRi[n] = xR.imag();
        ms.freq[n] = f;
        ms.sigma[n] = (float) ((double) pm.decay (a, i) * tr) / decayScale;
        ms.aLr[n] = L.real(); ms.aLi[n] = L.imag();
        ms.aRr[n] = R.real(); ms.aRi[n] = R.imag();
        const float rms2 = 0.5f * (std::norm (L) + std::norm (R));
        ms.energy[n] = rms2 / (2.0f * std::max (ms.sigma[n], 1.0e-3f));
        ms.partial[n] = std::clamp (pm.partial (a, i), 0, 255);
        ms.scale[n] = 1.0f;
        ++n;
    }

    //--------------------------------------------------------------------------
    // 2. Per partial: the strongest and second-strongest component by energy, and the energy-weighted
    //    centre of the unison components (within 3 % of the strongest; phantom lines are left alone).
    for (int p = 0; p < 256; ++p)
    {
        ms.dominant[p] = ms.second[p] = -1;
        ms.centre[p] = ms.centreWeight[p] = 0.0f;
    }
    for (int i = 0; i < n; ++i)
    {
        const int p = ms.partial[i];
        int& dom = ms.dominant[p];
        int& sec = ms.second[p];
        if (dom < 0 || ms.energy[i] > ms.energy[dom]) { sec = dom; dom = i; }
        else if (sec < 0 || ms.energy[i] > ms.energy[sec]) sec = i;
    }
    for (int i = 0; i < n; ++i)
    {
        const int p = ms.partial[i];
        if (std::abs (ms.freq[i] / ms.freq[ms.dominant[p]] - 1.0) < 0.03)
        {
            ms.centre[p] += ms.energy[i] * (float) ms.freq[i];
            ms.centreWeight[p] += ms.energy[i];
        }
    }
    for (int p = 0; p < 256; ++p)
        ms.centre[p] = ms.centreWeight[p] > 0.0f ? ms.centre[p] / ms.centreWeight[p] : 0.0f;
    for (int i = 0; i < n; ++i)
    {
        const int p = ms.partial[i];
        const double centre = (double) ms.centre[p];
        // String Detune scales each component's offset from its partial's centre (1.2 cents = as recorded).
        if (unisonScale != 1.0f && centre > 0.0 && std::abs (ms.freq[i] / centre - 1.0) < 0.03)
            ms.freq[i] = centre + (ms.freq[i] - centre) * (double) unisonScale;
        // Una corda: the components that are not the partial's strongest get x 1.5.
        if (i != ms.dominant[p])
            ms.scale[i] = unaCorda;
        ms.role[i] = i == ms.dominant[p] ? 0 : (i == ms.second[p] ? 1 : 2);
    }

    //--------------------------------------------------------------------------
    // 3. Lay the modes out. I alone: the model's order (longest-lived first, so trimming works from the
    //    end). Morph: component 0 of each partial pairs with II's prompt mode, component 1 with its
    //    aftersound; II partials the model lacks get modes of their own; the rest fade with (1 - c).
    const float fMax = std::min (0.45f * fs, 14000.0f);
    const float fTine1 = midiToHz ((float) midiKey, s.a4Hz) * std::exp2 (stretchCents (k) * (1.0f - c) / 1200.0f);
    int partialsII = 0;
    if (c > 0.0f)
        while (partialsII < kMaxPartials && (float) (partialsII + 1) * fTine1 <= fMax)
            ++partialsII;

    int total = 0;
    {
        int extraII = 0;
        for (int p = 1; p <= partialsII; ++p)
            extraII += (ms.dominant[p] < 0 ? 1 : 0) + (ms.second[p] < 0 ? 1 : 0);
        int over = std::max (0, n + extraII - kMaxModes);   // over budget: the fading extras go first
        for (int i = n - 1; i >= 0 && over > 0; --i)
            if (ms.role[i] == 2)
            {
                ms.role[i] = -1;
                --over;
            }
        for (int i = 0; i < n && total < kMaxModes; ++i)
        {
            if (ms.role[i] < 0)
                continue;
            const int p = ms.partial[i];
            const bool paired = c > 0.0f && ms.role[i] <= 1 && p >= 1 && p <= partialsII;
            ms.source[total] = i;
            ms.iiPartial[total] = paired ? p : -1;
            ms.iiSlot[total] = paired ? ms.role[i] : -1;
            ++total;
        }
        for (int p = 1; p <= partialsII; ++p)
            for (int slot = 0; slot < 2; ++slot)
                if ((slot == 0 ? ms.dominant[p] : ms.second[p]) < 0 && total < kMaxModes)
                {
                    ms.source[total] = -1;
                    ms.iiPartial[total] = p;
                    ms.iiSlot[total] = slot;
                    ++total;
                }
    }

    //--------------------------------------------------------------------------
    // Synthetic shapes: how a drop on the string reaches each partial (I's analytic participation,
    // II's pickup spectrum), and II's tine, the morph partner (the same laws as strikeLegacy).
    const float kNorm = h.kNorm;
    const float B = inharmonicity (k);
    const float f0 = fTine1 / std::sqrt (1.0f + B);
    const float strikePoint = h.strikePoint;
    const float order = h.order, impulse = h.impulse;
    auto pulseShape = [order] (float hz, float cornerHz) noexcept
    {
        return std::pow (1.0f + (hz / cornerHz) * (hz / cornerHz), -0.5f * order);
    };
    const float tineT60 = 10.0f * std::pow (0.25f, kNorm) * decayScale;
    const float tineSigma1 = 6.91f / tineT60;
    const float bark = clampf ((0.16f + 0.5f * std::pow (v, 1.5f) + 0.12f * (1.0f - kNorm)) * (1.0f - 0.45f * kNorm), 0.0f, 0.8f);
    const float bellHz = 6.9f * fTine1;
    const float bellLevel = (0.10f + 0.22f * v) * (1.0f - 0.75f * kNorm) / std::sqrt (1.0f + (bellHz / 3500.0f) * (bellHz / 3500.0f));
    constexpr float tineAfterLevel = 0.18f, tineAfterDecay = 0.75f;
    const float stereoPair = 0.22f + 0.33f * c;
    const float tineE = tineExponent (k);
    const float sigma1Synth = 6.91f / (promptT60 (k) * decayScale);
    const float b3Synth = 2.6e-7f / decayScale;

    float acousticEnergy = 0.0f, tineEnergy = 0.0f, refTine = 0.0f;
    for (int p = 1; p <= kMaxPartials; ++p)
    {
        const float fn = (float) p * f0 * std::sqrt (1.0f + B * (float) (p * p));
        if (fn > fMax) break;
        const float comb = 0.03f + 0.97f * std::abs (std::sin ((float) p * kPi * strikePoint));
        const float r2 = (fn / 90.0f) * (fn / 90.0f);
        const float an = comb * (r2 / (1.0f + r2)) / std::sqrt (1.0f + (fn / 6000.0f) * (fn / 6000.0f))
                       * std::pow (1.0f + (fn / h.feltRef) * (fn / h.feltRef), -0.5f * (2.6f - 0.9f * 0.63f));
        const float ft = (float) p * midiToHz ((float) midiKey, s.a4Hz);
        const float t = tinePartialShape (p, bark, tineE, ft);
        acousticEnergy += an * an;
        tineEnergy += t * t;
    }
    const float acousticNorm = 1.0f / std::sqrt (std::max (acousticEnergy, 1.0e-12f));
    const float tineNorm = 1.0f / std::sqrt (std::max (tineEnergy + bellLevel * bellLevel, 1.0e-12f));
    auto tineShapeOf = [&] (int p) noexcept
    {
        return tinePartialShape (p, bark, tineE, (float) p * fTine1) * tineNorm;
    };
    for (int p = 1; p <= partialsII; ++p)
    {
        const float fT = (float) p * fTine1;
        const float rt = tineShapeOf (p) * std::pow (1.0f + (fT / h.cornerRef) * (fT / h.cornerRef), -0.5f * h.orderRef)
                       + (p == 7 ? bellLevel * tineNorm : 0.0f);
        refTine += rt * rt;
    }
    const float normTine = 1.0f / std::sqrt (std::max (refTine, 1.0e-9f));

    // Piano I's state units: recording units x the global gain / the voice's output gain.
    const float unitsI = dbToGain (kModelGainDb) / outputGain;

    //--------------------------------------------------------------------------
    // 4. Poles, II's drive (target / delivered, as II always had), shares, I's gain.
    float crackRef = 0.0f;
    int m = 0;
    for (int j = 0; j < total; ++j)
    {
        const int src = ms.source[j], pII = ms.iiPartial[j], slot = ms.iiSlot[j];
        const int p = src >= 0 ? ms.partial[src] : pII;
        const int pp = std::max (p, 1);
        const float fSynth = (float) pp * f0 * std::sqrt (1.0f + B * (float) (pp * pp));
        const double fI = src >= 0 ? ms.freq[src] : (double) fSynth;
        const float sigI = src >= 0 ? ms.sigma[src] : (sigma1Synth + b3Synth * fSynth * fSynth) * (slot == 1 ? 0.22f : 1.0f);
        double fModeD = fI;
        float sigMode = sigI, ampII = 0.0f, phiII = 0.0f;
        if (pII > 0)
        {
            const float fT = (float) pII * fTine1;
            const float centsII = 0.35f * (0.75f + 0.5f * hash01 ((uint32_t) k, 300u + (uint32_t) pII));
            const float sigmaII = tineSigma (tineSigma1, pII, tineE);
            const float aII = tineShapeOf (pII) * normTine * impulse * pulseShape (fT, h.corner) * h.tineGain;
            float fTarget = fT * std::exp2 ((slot == 0 ? centsII : -centsII) / 2400.0f);
            float sTarget = slot == 0 ? sigmaII : sigmaII * tineAfterDecay;
            ampII = c * morphWeight (c) * (slot == 0 ? aII : aII * tineAfterLevel);
            if (pII == 7 && slot == 0 && bellHz < fMax)
            {
                // The tine's own overtone: a short, slightly inharmonic bell at the attack.
                fTarget = bellHz;
                sTarget = 6.91f / 0.35f;
                ampII = c * morphWeight (c) * bellLevel * tineNorm * normTine * impulse * pulseShape (bellHz, h.corner) * h.tineGain;
            }
            phiII = tinePhase (k, pII);   // the bell (partial 7's prompt) takes partial 7's phase
            fModeD = fI * std::pow ((double) fTarget / fI, (double) c);
            sigMode = sigI * std::pow (sTarget / std::max (sigI, 1.0e-6f), c);
        }
        const float fMode = (float) fModeD;
        if (! (fMode < fLimit && fMode > 0.0f))
            continue;

        // The pole in double precision, rounded once; the correction keeps the exact one.
        const float absorption = atmos::absorptionGain (fMode, absorbingDistance);
        const double wD = 2.0 * 3.14159265358979323846 * fModeD / (double) fs;
        const double rhoD = std::exp (-(double) sigMode / (double) fs);
        const cdouble zExact = std::polar (rhoD, wD);
        omega[m]   = (float) wD;
        zr0[m]     = (float) zExact.real();
        zi0[m]     = (float) zExact.imag();
        {
            const cdouble corr = std::log (zExact / cdouble ((double) zr0[m], (double) zi0[m]));
            corrRe[m] = (float) corr.real();
            corrIm[m] = (float) corr.imag();
        }
        modeHz[m]  = fMode;
        octaves[m] = std::log2 (fMode / fundamentalHz);
        weight[m]  = 1.0f;
        const float delivered = std::max (impulse * pulseShape (fMode, h.corner), 1.0e-6f);
        dIIr[m] = ampII * std::cos (phiII) * absorption / delivered;
        dIIi[m] = ampII * std::sin (phiII) * absorption / delivered;

        // Shares for the crack: I's analytic participation of partial p, split over its
        // components by amplitude; II's pickup shape.
        float shareI = 0.0f, shareII = 0.0f;
        if (src >= 0)
        {
            const int dom = ms.dominant[ms.partial[src]];
            auto rmsOf = [&ms] (int i) noexcept
            {
                return std::sqrt (0.5f * (ms.aLr[i] * ms.aLr[i] + ms.aLi[i] * ms.aLi[i] + ms.aRr[i] * ms.aRr[i] + ms.aRi[i] * ms.aRi[i]));
            };
            const float rmsD = rmsOf (dom);
            const float comb = 0.03f + 0.97f * std::abs (std::sin ((float) pp * kPi * strikePoint));
            const float r2 = (fMode / 90.0f) * (fMode / 90.0f);
            const float radiation = (r2 / (1.0f + r2)) / std::sqrt (1.0f + (fMode / 6000.0f) * (fMode / 6000.0f));
            const float soundboard = 0.8f + 0.4f * hash01 ((uint32_t) k, 100u + (uint32_t) pp);
            shareI = comb * radiation * soundboard * acousticNorm * std::min (1.0f, rmsD > 0.0f ? rmsOf (src) / rmsD : 0.0f);
        }
        if (pII > 0)
            shareII = tineShapeOf (pII) * (slot == 0 ? 1.0f : tineAfterLevel);
        const float share = ((1.0f - c) * shareI + c * shareII) * morphWeight (c);
        crackDrive[m] = share * absorption;
        const float crackReference = share * std::pow (1.0f + (fMode / h.cornerRef) * (fMode / h.cornerRef), -0.5f * h.orderRef);
        crackRef += crackReference * crackReference;

        ms.source[m] = src;          // compact the layout in place (m <= j)
        ms.iiPartial[m] = pII;
        ms.iiSlot[m] = slot;
        ms.decay[m] = sigMode;
        ms.hz[m] = fModeD;
        ms.gainI[m] = src >= 0 ? (1.0f - c) * morphWeight (c) * unitsI * absorption * ms.scale[src] : 0.0f;
        ++m;
    }

    numModes = ((m + kLanes - 1) / kLanes) * kLanes;
    for (int i = m; i < kMaxModes; ++i)
    {
        omega[i] = zr0[i] = zi0[i] = dIIr[i] = dIIi[i] = dIr[i] = dIi[i] = stepRe[i] = stepIm[i] = 0.0f;
        crackDrive[i] = modeHz[i] = octaves[i] = weight[i] = re[i] = im[i] = 0.0f;
        mIr[i] = mIi[i] = sIr[i] = sIi[i] = mIIr[i] = mIIi[i] = sIIr[i] = sIIi[i] = 0.0f;
        corrRe[i] = corrIm[i] = noteRe[i] = noteIm[i] = 0.0f;
    }
    poleCorrection = true;

    //--------------------------------------------------------------------------
    // 5. The transforms of the sampled pulses at each mode's (float) pole, F(z) = sum_k f[k] z^-k:
    //    the measured (default-hardness) pulse for I's drive, the current one for the morph's balance.
    //    This is the numeric transform, exact for the discrete system. (The closed form of the gamma
    //    pulse, F(s) = impulse (1 + s theta)^-kappa e^(s / 2 fs) for the midpoint-sampled pulse, misses
    //    the pulse's truncation at (kappa + 5) theta and its sampling, up to about a dB at the top
    //    partials, so it is not used.) At default settings the difference force is exactly zero.
    pulseTransform (measured.data(), measuredLength, numModes, ms.fmRe, ms.fmIm);
    if (c > 0.0f)
        pulseTransform (scratch.data(), currentPulseLength, numModes, ms.fcRe, ms.fcIm);

    //--------------------------------------------------------------------------
    // 6. I's step (its fitted amplitude at the onset sample, in state units), its drive on the
    //    difference force, and the output coefficients of every mode.
    float stateEnergyI = 0.0f, peakI = 0.0f;
    hammerEnergy = 0.0f;
    for (int i = 0; i < m; ++i)
    {
        const int src = ms.source[i];
        const cfloat fMeas (ms.fmRe[i], ms.fmIm[i]);
        const cfloat pII = (c > 0.0f && ms.iiPartial[i] > 0) ? cfloat (dIIr[i], dIIi[i]) * cfloat (ms.fcRe[i], ms.fcIm[i]) : cfloat (0.0f, 0.0f);
        cfloat S (0.0f, 0.0f), mI (0.0f, 0.0f), sI (0.0f, 0.0f), mII (0.0f, 0.0f), sII (0.0f, 0.0f), D (0.0f, 0.0f);
        if (src >= 0)
        {
            // e^(lambda t_on), lambda = -sigma + j 2 pi f: the model's value at the onset sample.
            const double angle = 2.0 * 3.14159265358979323846 * ms.hz[i] * tOn;
            const cfloat eOn = (cfloat) std::polar (std::exp (-(double) ms.decay[i] * tOn), angle);
            const cfloat L (ms.aLr[src], ms.aLi[src]), R (ms.aRr[src], ms.aRi[src]);
            const cfloat mid = 0.5f * (L + R), side = 0.5f * (L - R);
            const float rms = std::sqrt (0.5f * (std::norm (L) + std::norm (R)));
            const cfloat phase = std::abs (mid) > 1.0e-6f * rms ? unitPhase (mid) : unitPhase (L);
            const float g = ms.gainI[i];
            const cfloat tMid = g * mid * eOn, tSide = g * side * eOn / kRecordedWidth;
            const cfloat ref = g * rms * phase * eOn;   // the state at the onset sample: the channel-RMS amplitude
            if (std::abs (pII) <= 0.0f)
            {
                S = ref;
                if (rms > 0.0f)
                {
                    mI = mid * std::conj (phase) / rms;
                    sI = side * std::conj (phase) / (rms * kRecordedWidth);
                }
                D = S;
            }
            else
            {
                // Morph: I's state contribution, revoiced by F_cur / F_meas, in phase with II's, so the
                // two never cancel in the shared state; the coefficients split the output back.
                const cfloat ratio = std::abs (fMeas) > 0.0f ? cfloat (ms.fcRe[i], ms.fcIm[i]) / fMeas : cfloat (1.0f, 0.0f);
                S = std::abs (ref) * unitPhase (pII) / unitPhase (ratio);
                D = S * ratio + pII;
                if (std::abs (D) > 0.0f)
                {
                    mI = tMid * ratio / D;
                    sI = tSide * ratio / D;
                    mII = cfloat (0.0f, -1.0f) * pII / D;
                    sII = mII * (ms.iiSlot[i] == 0 ? stereoPair : -stereoPair);
                }
            }
            const float sNorm = std::norm (S);
            stateEnergyI += sNorm;
            peakI = std::max (peakI, sNorm);
        }
        else
        {
            // II alone: mono Im(s), panned with the key; prompt minus aftersound is the side.
            D = pII;
            mII = cfloat (0.0f, -1.0f);
            sII = cfloat (0.0f, ms.iiSlot[i] == 0 ? -stereoPair : stereoPair);
        }

        stepRe[i] = S.real();
        stepIm[i] = S.imag();
        // d = A / F_meas: the response to the difference force (f_cur - f_meas) re-voices the mode by
        // F_cur / F_meas, with phase. The sampled pulse is truncated at (kappa + 5) theta, so high up its
        // transform has ripple nulls where that ratio is meaningless (x750 seen at hardness 1); the
        // inverse is regularised against 0.2 x the smooth gamma spectrum, |F| = impulse (1 + (f/fc)^2)^(-kappa/2).
        // Where the transform is reliable this costs < 0.25 dB of revoicing (5th percentile); in a null the
        // mode keeps its recorded amplitude. The worst gain over a key/velocity/hardness sweep is x14.5.
        // At default settings the difference force is zero, so this changes nothing there.
        const float fRel = (float) ms.hz[i] / h.cornerMeasured;
        const float eps = 0.2f * h.impulseMeasured * std::pow (1.0f + fRel * fRel, -0.5f * h.order);
        const float fNorm = std::norm (fMeas) + eps * eps;
        const cfloat dI = fNorm > 0.0f ? S * std::conj (fMeas) / fNorm : cfloat (0.0f, 0.0f);
        dIr[i] = dI.real();
        dIi[i] = dI.imag();
        mIr[i] = mI.real(); mIi[i] = mI.imag();
        sIr[i] = sI.real(); sIi[i] = sI.imag();
        mIIr[i] = mII.real(); mIIi[i] = mII.imag();
        sIIr[i] = sII.real(); sIIi[i] = sII.imag();
        // The note this strike leaves (the fused storm's level reference): the target state, and for I alone its
        // revoicing by this strike's pulse (the smooth spectra's ratio; the morph's D already has it).
        cfloat noteState = D;
        if (src >= 0 && std::abs (pII) <= 0.0f)
        {
            const float rc = (float) ms.hz[i] / h.corner, rm = (float) ms.hz[i] / h.cornerMeasured;
            noteState = S * (h.impulse / std::max (h.impulseMeasured, 1.0e-6f))
                      * std::pow ((1.0f + rc * rc) / (1.0f + rm * rm), -0.5f * h.order);
        }
        noteRe[i] = noteState.real();
        noteIm[i] = noteState.imag();
        hammerEnergy += std::norm (D);

        // The mask (B20): minus the later part's share of I, in the output's mid and side as tMid / tSide, from
        // the strike's onset sample. It follows the first contact's revoicing, g_0 F_cur / F_meas (the closed
        // form of the gamma pulses; 1 at default settings); the re-contacts' copies are not masked.
        cfloat xm (0.0f, 0.0f), xs (0.0f, 0.0f);
        if (masked && src >= 0)
        {
            const double angle = 2.0 * 3.14159265358979323846 * ms.hz[i] * tOn;
            const cfloat eOn = (cfloat) std::polar (std::exp (-(double) ms.decay[i] * tOn), angle);
            const cfloat XL (ms.xLr[src], ms.xLi[src]), XR (ms.xRr[src], ms.xRi[src]);
            cfloat f = -ms.gainI[i] * eOn * (tapCount > 0 ? tapGain[0] : 1.0f);
            if (h.impulse != h.impulseMeasured || h.corner != h.cornerMeasured)
            {
                const double w = 2.0 * 3.14159265358979323846 * ms.hz[i];
                const double xMeas = w / (2.0 * 3.14159265358979323846 * (double) h.cornerMeasured);
                const double xCur = w / (2.0 * 3.14159265358979323846 * (double) h.corner);
                const double kappa = (double) h.order;
                const double mag = (double) h.impulse / std::max ((double) h.impulseMeasured, 1.0e-6)
                                 * std::exp (0.5 * kappa * (std::log1p (xMeas * xMeas) - std::log1p (xCur * xCur)));
                f *= (cfloat) std::polar (mag, kappa * (std::atan (xMeas) - std::atan (xCur)));
            }
            xm = f * 0.5f * (XL + XR);
            xs = f * 0.5f * (XL - XR) / kRecordedWidth;
        }
        maskMr[i] = xm.real(); maskMi[i] = xm.imag();
        maskSr[i] = xs.real(); maskSi[i] = xs.imag();
        maskUr[i] = 1.0f; maskUi[i] = 0.0f;
    }
    for (int i = m; i < kMaxModes; ++i)
        maskMr[i] = maskMi[i] = maskSr[i] = maskSi[i] = maskUr[i] = maskUi[i] = 0.0f;
    if (masked)
    {
        maskStart = stepAt;
        maskEnd = stepAt + (int) (lateSample - onsetSamples);
        maskPos = 0;
    }

    // The crack drives the modes by their shape, relative to the strike: per unit impulse it delivers the
    // energy the synthetic spectra are normalised to, and I's state energy per unit impulse is the model's.
    const float crackNorm = 1.0f / std::sqrt (std::max (crackRef, 1.0e-9f));
    const float crackUnits = std::sqrt (stateEnergyI) / std::max (impulse, 1.0e-3f) + c * morphWeight (c) * h.tineGain;  // II's at its level
    for (int i = 0; i < m; ++i)
        crackDrive[i] *= crackNorm * crackUnits;

    // Reference envelope decay: the slowest of I's modes within 30 dB of its strongest (geometric morph to II's).
    float slowest = 0.0f;
    for (int i = 0; i < m; ++i)
        if (ms.source[i] >= 0 && std::norm (cfloat (stepRe[i], stepIm[i])) >= 1.0e-3f * peakI)
            slowest = slowest > 0.0f ? std::min (slowest, ms.decay[i]) : ms.decay[i];
    const float tineSlowest = tineSigma1 * tineAfterDecay;
    const float slow = slowest > 0.0f ? slowest * std::pow (tineSlowest / slowest, c) : tineSlowest;
    referenceDecay = 2.0f * slow;
}

//==============================================================================
void PianoVoice::makePulse (float corner, float order, float impulse, float* out, int& length) const noexcept
{
    const float theta = 1.0f / (kTwoPi * corner);
    const int pulseLength = std::clamp ((int) std::lround ((order + 5.0f) * theta * fs), 2, maxExcitation);
    float pulseSum = 0.0f;
    for (int i = 0; i < pulseLength; ++i)
    {
        const float t = ((float) i + 0.5f) / (fs * theta);
        out[i] = std::pow (t, order - 1.0f) * std::exp (-t);
        pulseSum += out[i];
    }
    const float pulseScale = impulse / std::max (pulseSum, 1.0e-9f);
    for (int i = 0; i < pulseLength; ++i)
        out[i] *= pulseScale;
    length = pulseLength;
}

void PianoVoice::pulseTransform (const float* pulse, int length, int count, float* outRe, float* outIm) const noexcept
{
    // Horner over the pulse with w = 1/z, eight modes at a time.
    for (int base = 0; base < count; base += kLanes)
    {
        float wr[kLanes], wi[kLanes], ar[kLanes], ai[kLanes];
        for (int j = 0; j < kLanes; ++j)
        {
            const int i = base + j;
            const float m2 = zr0[i] * zr0[i] + zi0[i] * zi0[i];
            const float inv = m2 > 0.0f ? 1.0f / m2 : 0.0f;
            wr[j] = zr0[i] * inv;
            wi[j] = -zi0[i] * inv;
            ar[j] = length > 0 ? pulse[length - 1] : 0.0f;
            ai[j] = 0.0f;
        }
        for (int t = length - 2; t >= 0; --t)
        {
            const float p = pulse[t];
            for (int j = 0; j < kLanes; ++j)
            {
                const float nr = ar[j] * wr[j] - ai[j] * wi[j] + p;
                const float ni = ar[j] * wi[j] + ai[j] * wr[j];
                ar[j] = nr;
                ai[j] = ni;
            }
        }
        for (int j = 0; j < kLanes; ++j)
        {
            outRe[base + j] = ar[j];
            outIm[base + j] = ai[j];
        }
    }
}

//==============================================================================
float PianoVoice::thunderKeyWeight (int midiKey) noexcept
{
    // Nothing from middle C up; below it the weight grows toward A0, where the note's partials sit in
    // thunder's own register (rumble energy peaks around 50-150 Hz).
    const float below = clampf ((60.0f - (float) midiKey) / 39.0f, 0.0f, 1.0f);
    return std::pow (below, 1.5f);
}

float PianoVoice::rumbleDepth (int midiKey, float mix, float distanceFraction) noexcept
{
    // Nothing from middle C up (renders are bit-identical with the rumble on or off) or at mix 0; below,
    // it grows with thunder's register w, and distant thunder rumbles relatively more (0.6 + 0.4 d).
    const float w = thunderKeyWeight (midiKey);
    const float m = clampf (mix, 0.0f, 1.0f);
    if (! (w > 0.0f) || ! (m > 0.0f))
        return 0.0f;
    return m * (0.6f + 0.4f * clampf (distanceFraction, 0.0f, 1.0f)) * w;
}

//==============================================================================
// Thunder's rumble modulation below middle C: it adds no sound. During each swell m(t) of the swell
// train the string's pitch sags and its tone darkens toward thunder's rumble spectrum; controlTick()
// applies both, the darkening renormalised to the open-loop level (updateWeights()).
//
// Physics: the rumble's low-frequency pressure load on the soundboard moves the bridge, and the bridge's
// displacement changes the strings' speaking tension: Mersenne, f ~ sqrt(T), so df/f = dT / 2T, with
// dT = E A dl / l. A 1-cent sag is dT/T = 1.16e-3, i.e. for a steel string at ~1 GPa working stress
// (E = 200 GPa: strain 5e-3) a bridge-end displacement of 1.16e-3 x 5e-3 x l = 6 um per metre of speaking
// length. The board's low-frequency compliance (~1e-6..1e-5 m/N at the bridge) turns a few newtons of net
// pressure difference into that much: a few cents for the bass strings, the long ones on the most
// compliant part of the board, in thunder's own register (w). The board's motion also loads the string's
// termination most at the low partials (the rumble spectrum |HP1 LP2|), which the darkening imitates.
void PianoVoice::startThunder (const StrikeSettings& s, int midiKey) noexcept
{
    auto& T = thunder;
    T.on = false;
    T.time = T.current = 0.0f;
    T.fade = 1.0f;
    T.endSeconds = 0.0f;
    const float d = distanceFraction;
    const float depth = rumbleDepth (midiKey, s.rumbleLevel, d);
    if (! (depth > 0.0f) || numModes <= 0)
        return; // exactly off: nothing is drawn, nothing runs

    // Its own generator: the voice's seed x the strike count x the key, so no other sequence moves.
    T.rng.setSeed ((voiceSeed * 0x9E3779B1u) ^ (strikeCount * 0x85EBCA77u) ^ ((uint32_t) midiKey * 0xC2B2AE3Du));
    const float seconds = std::max (s.rumbleSeconds, 0.05f) * (0.5f + 0.5f * d); // distant thunder rolls longer
    T.swells.build (T.rng, seconds, d);
    T.endSeconds = T.swells.end();
    T.depth = depth;

    // The darkening's shape: ln(|H_r(f_i)| / |H_r(f1)|), thunder's rumble spectrum (atmos), relative to the
    // note's fundamental, so partial 1 is the pivot and the upper partials go down.
    const float reference = std::max (atmos::thunderRumbleMagnitude (fundamentalHz, d), 1.0e-12f);
    for (int i = 0; i < numModes; ++i)
        thunderShape[i] = modeHz[i] > 0.0f
                        ? clampf (std::log (std::max (atmos::thunderRumbleMagnitude (modeHz[i], d), 1.0e-12f) / reference), -20.0f, 2.0f)
                        : 0.0f;
    T.on = true;
}

// The fused storm's level reference: the complex state the strikes leave in each mode (noteRe/Im through
// the contact's re-contact taps M(z) = sum_k g_k z^(-d_k) a_k / (1 - (1 - a_k) z^-1), open loop; a re-strike
// adds its own, by superposition), turned by z0^32 every control period in controlTick() (and by the
// damper), plus the crack's own deposit crackDrive sum_p f_c[p] z0^-p (the crack force is built at the
// strike, so its deposit is known exactly and adds coherently), and the clusters: modes within 4 Hz of each other (a partial's unison components and the fitted components of
// one string, which can nearly cancel at the microphones) add coherently. It never reads the live states.
void PianoVoice::startReference (bool continuing) noexcept
{
    if (continuing)
        flushReference();
    else
        refPending = 0, refDamp = 1.0f;

    bool cracked = false;
    for (int k = 0; k < forceLength && ! cracked; ++k)
        cracked = crackForce[(size_t) k] != 0.0f;

    // The crack's deposit, Horner in 8 lanes: h = sum_p f_c[p] z^(L-1-p) (clusterRe[0..1] as scratch: the
    // clusters' sums are recomputed before their next use).
    float* crackRe = clusterRe[0];
    float* crackIm = clusterRe[1];
    if (cracked)
    {
#if defined (__GNUC__) || defined (__clang__)
#if PETRICHOR_CRACK_AVX
        if (useAvx)
            crackDepositAvx (zr0, zi0, crackForce.data(), forceLength, numModes, crackRe, crackIm);
        else
#endif
            crackDeposit (zr0, zi0, crackForce.data(), forceLength, numModes, crackRe, crackIm);
#else
        for (int base = 0; base < numModes; base += kLanes)
        {
            alignas (32) float ar[kLanes], ai[kLanes], hr[kLanes] {}, hq[kLanes] {};
            for (int j = 0; j < kLanes; ++j)
            {
                ar[j] = zr0[base + j];
                ai[j] = zi0[base + j];
            }
            for (int p = 0; p < forceLength; ++p)
            {
                const float f = crackForce[(size_t) p];
                for (int j = 0; j < kLanes; ++j)
                {
                    const float t = hr[j] * ar[j] - hq[j] * ai[j] + f;
                    hq[j] = hr[j] * ai[j] + hq[j] * ar[j];
                    hr[j] = t;
                }
            }
            for (int j = 0; j < kLanes; ++j)
            {
                crackRe[base + j] = hr[j];
                crackIm[base + j] = hq[j];
            }
        }
#endif
    }

    for (int i = 0; i < kMaxModes; ++i)
    {
        if (i >= numModes)
        {
            refRe[i] = refIm[i] = refStepRe[i] = refStepIm[i] = 0.0f;
            continue;
        }
        cfloat note (noteRe[i], noteIm[i]);
        if (tapCount > 0)
        {
            const cfloat z (zr0[i], zi0[i]);
            cfloat taps (0.0f, 0.0f);
            for (int k = 0; k < tapCount; ++k)
                taps += tapGain[k] * std::polar (std::pow (std::abs (z), (float) -tapDelay[k]), -omega[i] * (float) tapDelay[k])
                      * tapCoef[k] / (1.0f - (1.0f - tapCoef[k]) / z);
            note *= taps;
        }
        if (cracked && crackDrive[i] != 0.0f)
        {
            // Referred like the note's to the first contact at sample j (the jitter): h / z^(L-1-j).
            float br = zr0[i], bi = zi0[i], wr = 1.0f, wi = 0.0f;
            for (int e = std::max (forceLength - 1 - forceOrigin, 0); e > 0; e >>= 1)
            {
                if ((e & 1) != 0)
                {
                    const float u = wr * br - wi * bi;
                    wi = wr * bi + wi * br;
                    wr = u;
                }
                const float u = br * br - bi * bi;
                bi = 2.0f * br * bi;
                br = u;
            }
            if (wr * wr + wi * wi > 1.0e-30f)
                note += crackDrive[i] * cfloat (crackRe[i], crackIm[i]) / cfloat (wr, wi);
        }
        const float nr = std::isfinite (note.real()) ? note.real() : 0.0f, ni = std::isfinite (note.imag()) ? note.imag() : 0.0f;
        refRe[i] = (continuing ? refRe[i] : 0.0f) + nr;
        refIm[i] = (continuing ? refIm[i] : 0.0f) + ni;
        // z0^32: one control period (five complex squarings).
        float zr = zr0[i], zq = zi0[i];
        for (int k = 0; k < 5; ++k)
        {
            const float r = zr * zr - zq * zq;
            zq = 2.0f * zr * zq;
            zr = r;
        }
        refStepRe[i] = zr;
        refStepIm[i] = zq;
    }

    // Clusters, in frequency order (insertion sort into clusterLead as scratch: no allocation).
    int sorted = 0;
    for (int i = 0; i < numModes; ++i)
    {
        if (! (modeHz[i] > 0.0f))
        {
            clusterOf[i] = -1;
            continue;
        }
        int k = sorted++;
        while (k > 0 && modeHz[clusterLead[k - 1]] > modeHz[i])
        {
            clusterLead[k] = clusterLead[k - 1];
            --k;
        }
        clusterLead[k] = i;
    }
    int order[kMaxModes];
    std::copy (clusterLead, clusterLead + sorted, order);
    clusterCount = 0;
    float strongest = 0.0f;
    for (int o = 0; o < sorted; ++o)
    {
        const int i = order[o];
        const float e = refRe[i] * refRe[i] + refIm[i] * refIm[i];
        if (o == 0 || modeHz[i] - modeHz[order[o - 1]] > 4.0f)
        {
            clusterLead[clusterCount++] = i; // the cluster's strongest mode stands for its weight
            strongest = e;
        }
        else if (e > strongest)
        {
            clusterLead[clusterCount - 1] = i;
            strongest = e;
        }
        clusterOf[i] = clusterCount - 1;
    }
    for (int i = 0; i < kMaxModes; ++i)
        clusterOmega[i] = (i < numModes && clusterOf[i] >= 0) ? omega[clusterLead[clusterOf[i]]] : omega[i];
    clusterAge = 1 << 20; // recompute before the next use
}

// Each cluster's predicted output power at weight 1, of the mid (L + R) / 2 and of the side (L - R) / 2:
// |sum m_i s_ref|^2 and |sum d_i s_ref|^2, m = (cL0 + cR0) / 2 and d = (cL0 - cR0) / 2 from the unweighted output
// coefficients (L^2 + R^2 = 2 (mid^2 + side^2), so holding both holds the mono sum and the channels).
// The control periods the reference has not been turned by yet: refStep^k (binary powers) x the damper's
// decay over them, applied only when the reference is read.
void PianoVoice::flushReference() noexcept
{
    if (refPending <= 0)
        return;
    const int k = refPending;
    const float damp = refDamp;
    refPending = 0;
    refDamp = 1.0f;
    for (int i = 0; i < numModes; ++i)
    {
        float br = refStepRe[i], bi = refStepIm[i], pr = 1.0f, pi = 0.0f;
        for (int e = k; e > 0; e >>= 1)
        {
            if ((e & 1) != 0)
            {
                const float u = pr * br - pi * bi;
                pi = pr * bi + pi * br;
                pr = u;
            }
            const float u = br * br - bi * bi;
            bi = 2.0f * br * bi;
            br = u;
        }
        const float r = (refRe[i] * pr - refIm[i] * pi) * damp;
        refIm[i] = (refRe[i] * pi + refIm[i] * pr) * damp;
        refRe[i] = r;
    }
}

void PianoVoice::updateClusterPower() noexcept
{
    flushReference();
    const float W = stereoWidth, pl = panL, pr = panR;
    const float pm = 0.5f * (pl + pr), pd = 0.5f * (pl - pr);
    for (int c = 0; c < clusterCount; ++c)
        clusterRe[0][c] = clusterRe[1][c] = clusterRe[2][c] = clusterRe[3][c] = 0.0f;
    for (int i = 0; i < numModes; ++i)
    {
        const int c = clusterOf[i];
        if (c < 0)
            continue;
        const float mr = mIr[i] + pm * mIIr[i], mi = mIi[i] + pm * mIIi[i];
        const float dr = W * sIr[i] + pd * mIIr[i] + W * sIIr[i], di = W * sIi[i] + pd * mIIi[i] + W * sIIi[i];
        const float sr = refRe[i], si = refIm[i];
        clusterRe[0][c] += mr * sr - mi * si;
        clusterRe[1][c] += mr * si + mi * sr;
        clusterRe[2][c] += dr * sr - di * si;
        clusterRe[3][c] += dr * si + di * sr;
    }
    for (int c = 0; c < clusterCount; ++c)
    {
        const float m = clusterRe[0][c] * clusterRe[0][c] + clusterRe[1][c] * clusterRe[1][c];
        const float d = clusterRe[2][c] * clusterRe[2][c] + clusterRe[3][c] * clusterRe[3][c];
        clusterPower[c] = std::isfinite (m) ? m : 0.0f;
        clusterSide[c] = std::isfinite (d) ? d : 0.0f;
    }
    clusterAge = 0;
}

//==============================================================================
void PianoVoice::buildForce (const StrikeSettings& s, const HammerSetup& h, bool withMeasured)
{
    const float d = distanceFraction;
    const int jitter = (int) (rng.uniform() * 0.001f * fs); // hammers in a chord never land on one sample
    const float corner = h.corner, order = h.order, impulse = h.impulse;

    //--------------------------------------------------------------------------
    // e(t): the felt's gamma pulse (the lightning impulse) plus the crack S(t) = A e^(-t/tau) n(t).
    int pulseLength = 0;
    makePulse (corner, order, impulse, scratch.data(), pulseLength);
    currentPulseLength = pulseLength;
    const float tauCrack = lerpf (0.010f, 0.004f, h.kNorm);
    const int crackLength = std::clamp ((int) (4.0f * tauCrack * fs), 1, maxExcitation);
    const int excitationLength = std::max (pulseLength, crackLength);
    std::fill (scratch.begin() + pulseLength, scratch.begin() + excitationLength, 0.0f);
    std::fill (crackScratch.begin(), crackScratch.begin() + excitationLength, 0.0f);

    // Crack: broadband, ~10 dB under the pulse's low-frequency content, so it rules the upper partials.
    const float crack = std::max (s.crackLevel, 0.0f);
    if (crack > 0.0f)
    {
        // Harder strikes crack more: the felt stiffens and the contact turns noisy.
        // I: a touch gentler than a raw model; II: a neoprene tip barely cracks at all.
        const float amp = crack * 0.2f * (1.0f - 0.9f * character) * impulse * std::pow (impulse, 1.5f)
                        / std::sqrt (0.5f * tauCrack * fs);
        const float decay = std::exp (-1.0f / (tauCrack * fs));
        float e = amp;
        for (int i = 0; i < crackLength; ++i)
        {
            crackScratch[i] = e * rng.bipolar() * 1.7320508f;
            e *= decay;
        }
    }

    //--------------------------------------------------------------------------
    // h(t): multipath. The pulse returns from the near termination after one round trip
    // (strike point -> agraffe -> strike point = strikePoint / f1) and re-contacts the felt.
    // Close strikes stay a single localised contact; distant ones roll through several delayed,
    // progressively darker contacts with irregular spacing - the time-varying delay distribution.
    const float depth = clampf (s.multipath, 0.0f, 1.0f) * d;
    const int taps = 1 + (int) std::lround (4.0f * depth);
    const float roundTrip = h.strikePoint / std::max (fundamentalHz, 1.0f);
    const float spacing = roundTrip + depth * 0.002f;
    const float maxSpan = 0.02f * fs;

    float gains[8] {}, delays[8] {}, cutoffs[8] {};
    float gainSum = 0.0f, g = 1.0f, t = 0.0f;
    const float ratio = 0.4f + 0.25f * depth; // later contacts fade fast: a soft roll, not a flam
    for (int tap = 0; tap < taps; ++tap)
    {
        if (tap > 0)
            t += spacing * fs * (0.6f + 0.8f * rng.uniform());
        if (t > maxSpan)
            break;
        delays[tap] = t;
        gains[tap] = g;
        cutoffs[tap] = std::min (0.45f * fs, corner * 6.0f / (1.0f + 0.9f * (float) tap));
        gainSum += g;
        g *= ratio;
    }

    const int span = (int) t + 1;
    forceLength = std::min (maxForce, jitter + span + excitationLength + (int) (0.002f * fs));

    // I: the recorded strike's own pulse (default hardness, one contact), which the model's amplitudes
    // already contain. The string is driven by the difference between this strike's force and it.
    measuredLength = 0;
    if (withMeasured)
    {
        makePulse (h.cornerMeasured, order, h.impulseMeasured, measured.data(), measuredLength);
        forceLength = std::min (maxForce, std::max (forceLength, jitter + measuredLength + 1));
    }

    std::fill (force.begin(), force.begin() + forceLength, 0.0f);
    std::fill (crackForce.begin(), crackForce.begin() + forceLength, 0.0f);
    std::fill (forceDiff.begin(), forceDiff.begin() + forceLength, 0.0f);

    tapCount = 0;
    for (int tap = 0; tap < taps && gains[tap] > 0.0f; ++tap)
    {
        const int offset = jitter + (int) delays[tap];
        const float gain = gains[tap] / gainSum;
        OnePoleLP darken, darkenCrack;
        darken.setCutoff (tap == 0 ? 1.0e9f : cutoffs[tap], fs);
        darkenCrack.setCutoff (tap == 0 ? 1.0e9f : cutoffs[tap], fs);
        tapDelay[tapCount] = (int) delays[tap];
        tapGain[tapCount] = gain;
        tapCoef[tapCount] = darken.a;
        ++tapCount;
        for (int i = 0; offset + i < forceLength; ++i)
        {
            const bool inside = i < excitationLength;
            force[offset + i] += gain * darken.process (inside ? scratch[i] : 0.0f);
            crackForce[offset + i] += gain * darkenCrack.process (inside ? crackScratch[i] : 0.0f);
        }
    }

    if (withMeasured)
    {
        // The same (first-contact) path as the force, so at default settings the difference is exactly zero.
        OnePoleLP darken;
        darken.setCutoff (1.0e9f, fs);
        std::copy (force.begin(), force.begin() + jitter, forceDiff.begin());
        for (int i = 0; jitter + i < forceLength; ++i)
            forceDiff[jitter + i] = force[jitter + i] - darken.process (i < measuredLength ? measured[i] : 0.0f);
    }
    stepAt = withMeasured ? jitter : -1;
    forceOrigin = jitter;
    forcePos = 0;
    thump.delay = jitter;
}

//==============================================================================
void PianoVoice::startDamper() noexcept
{
    if (! active || released)
        return;
    released = true;
    if (key >= kFirstUndampedKey)
        return;

    // Felt dampers. The damper adds a decay rate to every string mode (its pole moves inward); nothing else
    // of the voice is faded. II (and the analytic fallback): one rate, quick in the treble, slower on the heavy
    // bass strings. I: the blob's rates (RELS), one for the string modes below and one above PianoModel's split
    // (1 kHz): the SFZ's release fade of the held note, 9 / T (T = 1.001 s below key 89, 4 s at 89), as the
    // sampler plays it; what the strings do after the damper lands is the release string resonance (HARM, played
    // by PianoBody). The I <-> II morph blends the two rates by c.
    const float t60 = 0.6f * std::pow (0.2f, (float) (std::clamp (key, kLowestKey, kFirstUndampedKey) - kLowestKey) / 68.0f);
    const float coefII = std::exp (-6.91f / (t60 * fs));
    const auto& pm = PianoModel::instance();
    const bool measured = modelStrike && pm.hasRelease();
    if (! measured)
    {
        dampCoef = coefII;
        for (int i = 0; i < numModes; ++i)
        {
            zr[i] *= dampCoef;
            zi[i] *= dampCoef;
            zr0[i] *= dampCoef;
            zi0[i] *= dampCoef;
        }
    }
    else
    {
        const float rateII = 6.91f / t60, c = clampf (character, 0.0f, 1.0f);
        float slowest = rateII;
        float lastRate = -1.0f, lastG = 1.0f;   // (the key has two rates: each exp once)
        for (int i = 0; i < numModes; ++i)
        {
            const float rateI = pm.damperRate (key, modeHz[i]);
            const float rate = rateI >= 0.0f ? (1.0f - c) * rateI + c * rateII : rateII;
            if (rate != lastRate)
            {
                lastRate = rate;
                lastG = std::exp (-rate / fs);
            }
            const float g = lastG;
            zr[i] *= g;
            zi[i] *= g;
            zr0[i] *= g;
            zi0[i] *= g;
            slowest = std::min (slowest, rate);
        }
        dampCoef = std::exp (-slowest / fs);   // the open-loop reference energy fades at the slowest added rate
    }
    damping = true;
}

BodyRelease PianoVoice::getBodyRelease() const noexcept
{
    BodyRelease r;
    const auto& pm = PianoModel::instance();
    if (! active || ! modelStrike || ! bodyStrike.valid || ! pm.hasRelease())
        return r;
    // The SFZ's rel<n> regions: volume, amp_veltrack against the notes' own (Piano I plays the notes at the
    // recorded level, i.e. without the notes' velocity tracking: the ratio keeps the SFZ's balance), and
    // rt_decay, dB per second of the note's age.
    const auto rule = pm.releaseRule();
    const float v = clampf (bodyStrike.velocity / 127.0f, 0.0f, 1.0f);
    const float soft = 1.0f - v * v;
    const float track = (1.0f - rule.releaseVeltrack * soft) / std::max (1.0f - rule.noteVeltrack * soft, 1.0e-3f);
    r.valid = true;
    r.key = key;
    r.gain = bodyStrike.gain * track * dbToGain (rule.volumeDb);
    r.ageDbPerSecond = rule.ageDbPerSecond;
    r.absorbingDistance = bodyStrike.absorbingDistance;
    // The release string resonance (B18): the SFZ's harm* regions for this key and velocity, each at its own rule.
    r.harmCount = pm.harmTablesFor (key, (int) std::lround (bodyStrike.velocity), r.harm, BodyRelease::kMaxHarm);
    for (int i = 0; i < r.harmCount; ++i)
    {
        const auto h = pm.harmRule (r.harm[i]);
        const float t = (1.0f - h.veltrack * soft) / std::max (1.0f - pm.harmNoteVeltrack() * soft, 1.0e-3f);
        r.harmGain[i] = bodyStrike.gain * t * dbToGain (h.volumeDb);
        r.harmAgeDbPerSecond[i] = h.ageDbPerSecond;
    }
    r.age ((double) timeSinceStrike);
    return r;
}

void PianoVoice::kill() noexcept
{
    std::fill (std::begin (re), std::end (re), 0.0f);
    std::fill (std::begin (im), std::end (im), 0.0f);
    numModes = 0;
    forceLength = forcePos = 0;
    stepAt = -1;
    active = damping = released = stealing = false;
    uncorrected = 0;
    thunder.on = false;
    thump = Thump{};
    currentRatio = currentBend = currentGlide = 1.0f;
    referenceEnergy = 0.0f;
    std::fill (std::begin (detune), std::end (detune), 0.0f);
    detuning = false;
    energy = level = 0.0f;
}

void PianoVoice::endFade() noexcept
{
    active = false;
    stealing = false;
    uncorrected = 0;
    thunder.on = false;
    std::fill (std::begin (re), std::end (re), 0.0f);
    std::fill (std::begin (im), std::end (im), 0.0f);
    thump = Thump{};
    forceLength = forcePos = 0;
    stepAt = -1;
    maskStart = maskEnd = maskPos = 0;
    referenceEnergy = energy = 0.0f;
}

void PianoVoice::standInFor (const PianoVoice& from) noexcept
{
    *this = from;   // (equal sizes: the buffers are copied, never reallocated)
    endFade();
}

void PianoVoice::beginSteal() noexcept
{
    if (! active)
        return;
    stealing = true;
    stealStep = 1.0f / std::max (1.0f, 0.004f * fs); // 4 ms
}

//==============================================================================
void PianoVoice::applyPitchRatio (float bend, float glide) noexcept
{
    // The total ratio bend x glide, clamped to +-3 %. glide (II's tension glide) scales every mode, as a
    // tension change does. The storm's bend (wind, thunder's sag) and fused rain's detune move each cluster
    // (a partial's unison and fitted components) as a whole, by its centre frequency x (bend (1 + detune)
    // - 1): the pitch moves, but the strings' beating (a Hz or so between unison components) keeps its
    // rate and pattern, so the bend never shows up as a level change. Without a bend or detune this is
    // exactly the plain ratio, as it always was.
    const float ratio = clampf (bend * glide, 0.97f, 1.03f);
    const float dr = ratio - 1.0f;
    const bool storm = bend != 1.0f || detuning;
    const float g = clampf (glide, 0.97f, 1.03f);
    const float b = ratio / g;
    const float dg = g - 1.0f;

    for (int i = 0; i < numModes; ++i)
    {
        // Rotate the base pole by theta; |theta| is small, so a short series is exact enough.
        const float th = storm ? omega[i] * dg + clusterOmega[i] * g * (b * (1.0f + detune[i]) - 1.0f) : omega[i] * dr;
        const float t2 = th * th;
        const float c = 1.0f - t2 * (0.5f - t2 * (1.0f / 24.0f));
        const float sn = th * (1.0f - t2 * ((1.0f / 6.0f) - t2 * (1.0f / 120.0f)));
        zr[i] = zr0[i] * c - zi0[i] * sn;
        zi[i] = zr0[i] * sn + zi0[i] * c;
    }
    currentRatio = ratio;
    currentBend = bend;
    currentGlide = glide;
}

void PianoVoice::updateWeights (float centreHz, float emphasis, float tilt, float darken) noexcept
{
    constexpr float q = 1.6f;
    const float makeup = 1.0f / (1.0f + 0.3f * emphasis);
    const float centre = std::max (centreHz, 1.0f);
    const bool thunderOn = darken > 0.0f && thunder.on;

    for (int i = 0; i < numModes; ++i)
    {
        if (modeHz[i] <= 0.0f)
        {
            weight[i] = 0.0f;
            continue;
        }
        const float brightness = tilt == 0.0f ? 1.0f : std::exp2 (tilt * octaves[i]);
        float w = (1.0f + emphasis * bandPassMagnitude (modeHz[i], centre, q)) * makeup * brightness;
        if (thunderOn)
            w *= std::exp (darken * thunderShape[i]); // toward thunder's rumble spectrum
        weight[i] = w;
    }

    // Character, not level: the recolouring keeps the open-loop predicted output power (startReference()),
    // each cluster at its strongest mode's weight, so the note's level holds while its spectrum moves.
    // Nothing to keep when nothing moves (the weights and both gains are then exactly 1, as they always were).
    // The mid and the side are held apart: clusters differ in how much of their sound is side (the recorded
    // stereo), so one gain on L and R would hold the channels' power but let the mono sum move (by up to 3 dB
    // under fast gusts, A2); the price is a stereo width that breathes slightly with the recolouring.
    gainMid = gainSide = 1.0f;
    if (emphasis != 0.0f || tilt != 0.0f || thunderOn)
    {
        if (clusterAge >= 8) // the reference moves slowly: every 8 control periods (~5 ms) is plenty
            updateClusterPower();
        float midBefore = 0.0f, midAfter = 0.0f, sideBefore = 0.0f, sideAfter = 0.0f;
        for (int c = 0; c < clusterCount; ++c)
        {
            const float w2 = weight[clusterLead[c]] * weight[clusterLead[c]];
            midBefore += clusterPower[c];
            midAfter += clusterPower[c] * w2;
            sideBefore += clusterSide[c];
            sideAfter += clusterSide[c] * w2;
        }
        const float gm = (midAfter > 1.0e-30f && midBefore > 1.0e-30f) ? std::sqrt (midBefore / midAfter) : 1.0f;
        const float gs = (sideAfter > 1.0e-30f && sideBefore > 1.0e-30f) ? std::sqrt (sideBefore / sideAfter) : gm;
        if (std::isfinite (gm) && std::isfinite (gs))
        {
            gainMid = gm;
            gainSide = clampf (gs, 0.5f * gm, 2.0f * gm); // the width moves by at most 6 dB
        }
    }
    lastCentre = centreHz;
    lastEmphasis = emphasis;
    lastTilt = tilt;
    lastDarken = thunderOn ? darken : 0.0f;
    updateCoefficients();
}

void PianoVoice::updateCoefficients() noexcept
{
    // cL = w (mI + W sI + pl mII + W sII), cR = w (mI - W sI + pr mII - W sII): I's measured mid and side
    // (side x W / 0.7), II's mono Im(s) with the key pan and its prompt-minus-aftersound side.
    const float W = stereoWidth, pl = panL, pr = panR;
    if (gainMid != 1.0f || gainSide != 1.0f)
    {
        // Recoloured: cL = w (gm mid + gs side), cR = w (gm mid - gs side), with mid = mI + (pl + pr)/2 mII and
        // side = W sI + (pl - pr)/2 mII + W sII (the same coefficients as below when gm = gs = 1).
        const float pm = 0.5f * (pl + pr), pd = 0.5f * (pl - pr), gm = gainMid, gs = gainSide;
        for (int i = 0; i < kMaxModes; ++i)
        {
            const float w = weight[i];
            const float mr = gm * (mIr[i] + pm * mIIr[i]), mi = gm * (mIi[i] + pm * mIIi[i]);
            const float dr = gs * (W * sIr[i] + pd * mIIr[i] + W * sIIr[i]), di = gs * (W * sIi[i] + pd * mIIi[i] + W * sIIi[i]);
            cLr[i] = w * (mr + dr);
            cLi[i] = w * (mi + di);
            cRr[i] = w * (mr - dr);
            cRi[i] = w * (mi - di);
        }
        return;
    }
    for (int i = 0; i < kMaxModes; ++i)
    {
        const float w = weight[i];
        cLr[i] = w * (mIr[i] + W * sIr[i] + pl * mIIr[i] + W * sIIr[i]);
        cLi[i] = w * (mIi[i] + W * sIi[i] + pl * mIIi[i] + W * sIIi[i]);
        cRr[i] = w * (mIr[i] - W * sIr[i] + pr * mIIr[i] - W * sIIr[i]);
        cRi[i] = w * (mIi[i] - W * sIi[i] + pr * mIIi[i] - W * sIIi[i]);
    }
}

void PianoVoice::setStereoWidth (float width) noexcept
{
    width = clampf (width, 0.0f, 1.0f);
    if (width == stereoWidth)
        return;
    stereoWidth = width;
    keyPanGains (key, stereoWidth, panL, panR);
    updateCoefficients();
}

void PianoVoice::trimSilentModes() noexcept
{
    const int keep = kLanes;
    while (numModes > keep)
    {
        float peak = 0.0f;
        for (int i = numModes - kLanes; i < numModes; ++i)
            peak = std::max (peak, re[i] * re[i] + im[i] * im[i]);

        if (peak > 1.0e-12f)
            break;

        for (int i = numModes - kLanes; i < numModes; ++i)
            re[i] = im[i] = 0.0f;
        numModes -= kLanes;
    }
}

void PianoVoice::rainDrop (float strength, float impactCentreHz) noexcept
{
    if (! active || stealing || ! (rainKick > 0.0f) || strength == 0.0f || ! std::isfinite (strength))
        return;

    // A drop is a soft impactor on a wound string: it disturbs the warm partials around a third of its
    // free-field impact centre (~1 kHz) most, Q 0.6. Instead of exciting them (which added energy and made
    // the note swell), it detunes them for a moment: a kick of strength x rainKick cents at the band's
    // centre, less away from it, decaying with kRainKickSeconds (controlTick()). The sign is the drop's
    // (+ sharp, - flat). Pole rotation only: the level is untouched.
    const float centre = std::max (0.3f * impactCentreHz, 100.0f);
    const float kick = clampf (strength * rainKick, -50.0f, 50.0f) / kCentsPerFraction;
    for (int i = 0; i < numModes; ++i)
    {
        const float g = modeHz[i] > 0.0f ? bandPassMagnitude (modeHz[i], centre, 0.6f) : 0.0f;
        detune[i] = clampf (detune[i] + kick * g, -0.02f, 0.02f);
    }
    detuning = true;
}

void PianoVoice::controlTick (const WindState& wind, const VoiceWindSettings& ws, float rainKickCents, float dt) noexcept
{
    if (! active)
        return;

#if defined (__wasm__)
    // WebAssembly has no flush-to-zero mode (native builds run under DenormalGuard): a decayed mode would pass
    // through the subnormal range, 10-100x slower per operation, and a sustained chord ends up at a fraction of real
    // time. Zero the modes whose state fell under -400 dB (1e-20, far below anything audible; native renders are
    // untouched), once per control tick so that the output does not depend on the host's block sizes.
    for (int i = 0; i < numModes; ++i)
    {
        const bool live = std::abs (re[i]) + std::abs (im[i]) > 1.0e-20f;
        re[i] = live ? re[i] : 0.0f;
        im[i] = live ? im[i] : 0.0f;
    }
#endif

    timeSinceStrike += dt;
    windAge += dt;
    rainKick = std::isfinite (rainKickCents) ? clampf (rainKickCents, 0.0f, 20.0f) : 0.0f;
    const float fuse = clampf (ws.fuse, 0.0f, 1.0f);

    //==========================================================================
    // Local wind at this key: the storm's gust times a per-key Kolmogorov LFO whose corner follows
    // the Strouhal law f_c = St U / L, with the note's wavelength as the obstacle length L.
    const float obstacle = atmos::noteObstacleLength (fundamentalHz);
    const float corner = clampf (atmos::strouhalFrequency (wind.speed, obstacle), 0.02f, 16.0f);
    lfoValue = lfo.advance (corner, dt);

    const float local = wind.meanSpeed > 0.05f ? std::max (0.05f, wind.gustFactor * (1.0f + wind.intensity * lfoValue)) : 1.0f;
    const float lnLocal = std::log (local);

    // Wind pitch: an Aeolian tone tracks f ~ U, so the note follows (U_key / U_mean)^depth.
    // Stronger wind bends further: the depth grows with the mean wind (full at 8 m/s, x2 at 16).
    const float pitchDepth = fuse * clampf (ws.pitch, 0.0f, 1.0f) * 0.06f * clampf (wind.meanSpeed / 8.0f, 0.0f, 2.0f);
    const float glide = 1.0f + glideDepth * std::exp (-timeSinceStrike / 0.07f);

    //==========================================================================
    // Thunder's rumble modulation: during each swell the pitch sags kRumbleSagCents x D m(t) cents and the
    // tone darkens with exponent kRumbleDarken x D m(t). The damper fades it out (~50 ms), the swell train's
    // end stops it.
    float sag = 1.0f, darken = 0.0f;
    if (thunder.on)
    {
        thunder.time += dt;
        if (damping)
            thunder.fade *= std::exp (-dt / 0.05f);
        if (thunder.time >= thunder.endSeconds || thunder.fade < 1.0e-3f)
        {
            thunder.on = false;
            thunder.current = 0.0f;
        }
        else
        {
            thunder.current = thunder.depth * std::min (thunder.swells.value (thunder.time), 1.2f) * thunder.fade;
            sag = std::exp2 (-kRumbleSagCents * thunder.current * (1.0f / 1200.0f));
            darken = kRumbleDarken * thunder.current;
        }
    }

    // The wind's bend grows in over the first strike (a smoothstep over kWindPitchOnset; a re-strike keeps
    // it): the measured strike modes of the shared body (class K) are not bent, and a string bent away from
    // them during the attack loses their phase relation, which moves the attack's level (-1.1 dB in the first
    // 300 ms at A6 by default; +1.5 dB in the first 100 ms at C6 in a full gale with an exponential onset).
    // The smoothstep keeps the phase the bend accumulates there small (it grows as t^3).
    const float u = std::min (windAge / kWindPitchOnset, 1.0f);
    const float onset = u * u * (3.0f - 2.0f * u);
    const float bend = std::exp (pitchDepth * lnLocal * onset) * sag;
    const float ratio = bend * glide;

    //==========================================================================
    // Fused rain: every mode's detune kick relaxes with kRainKickSeconds; the poles follow every tick
    // while any is left, and once all are gone they return exactly to the common ratio.
    bool repitch = false;
    if (detuning)
    {
        const float k = std::exp (-dt / kRainKickSeconds);
        float largest = 0.0f;
        for (int i = 0; i < numModes; ++i)
        {
            detune[i] *= k;
            largest = std::max (largest, std::abs (detune[i]));
        }
        repitch = true;
        if (largest < 1.0e-7f) // 0.0002 cents
        {
            std::fill (std::begin (detune), std::end (detune), 0.0f);
            detuning = false;
        }
    }

    if (repitch || std::abs (ratio - currentRatio) > 1.0e-7f)
        applyPitchRatio (bend, glide);

    //==========================================================================
    // Wind timbre: gusts brighten, lulls darken, and a gentle resonant band-pass sweeps the partials.
    const float timbre = clampf (ws.timbre, 0.0f, 1.0f);
    const float strength = fuse * clampf (wind.intensity * wind.speed / 4.0f, 0.0f, 1.5f);
    const float sweep = 0.55f * lfoValue + 0.45f * wind.gust;
    const float centre = clampf (fundamentalHz * 4.0f * std::exp2 (1.2f * strength * sweep), 60.0f, 0.4f * fs);
    const float emphasis = timbre * 1.4f * std::min (strength, 1.0f) * (0.6f + 0.4f * wind.gustFactor);
    const float tilt = clampf (fuse * timbre * 1.5f * lnLocal, -0.6f, 0.6f);

    // The open-loop level reference turns at each mode's base pole (and decays with the damper's): counted
    // here, applied when it is read (flushReference()). The engine's control period is 32 samples; another
    // dt (tests) re-derives the step and applies it at once.
    {
        const float steps = dt * fs * (1.0f / 32.0f);
        const float damp = damping ? std::pow (dampCoef, dt * fs) : 1.0f;
        if (std::abs (steps - 1.0f) < 1.0e-4f)
        {
            ++refPending;
            refDamp *= damp;
        }
        else
        {
            flushReference();
            for (int i = 0; i < numModes; ++i)
            {
                const float a0 = refStepRe[i], b0 = refStepIm[i];
                const float mag = std::pow (std::max (a0 * a0 + b0 * b0, 1.0e-30f), 0.5f * steps);
                const float ang = std::atan2 (b0, a0) * steps;
                const float a = mag * std::cos (ang), b = mag * std::sin (ang);
                const float r = (refRe[i] * a - refIm[i] * b) * damp;
                refIm[i] = (refRe[i] * b + refIm[i] * a) * damp;
                refRe[i] = r;
            }
        }
        ++clusterAge;
    }

    // Recolour when something moved, and every 16 ticks (~11 ms) while anything is recoloured, so the
    // level normalisation follows the decaying reference.
    const bool recoloured = emphasis != 0.0f || tilt != 0.0f || lastDarken > 0.0f || darken > 0.0f;
    weightAge = recoloured ? weightAge + 1 : 0;
    if (lastCentre < 0.0f || std::abs (centre - lastCentre) > 0.004f * lastCentre
        || std::abs (emphasis - lastEmphasis) > 0.01f || std::abs (tilt - lastTilt) > 0.005f
        || std::abs (darken - lastDarken) > 0.002f || (darken == 0.0f && lastDarken > 0.0f)
        || (recoloured && weightAge >= 16))
    {
        updateWeights (centre, emphasis, tilt, darken);
        weightAge = 0;
    }

    //==========================================================================
    // Bookkeeping: energy for stealing and rain, trimming of decayed partials, end of life.
    float e = 0.0f;
    for (int i = 0; i < numModes; ++i)
        e += re[i] * re[i] + im[i] * im[i];
    energy = e;
    if (forcePos < forceLength)
        energy = std::max (energy, strikeEnergy); // not yet delivered: don't look stealable

    // Open-loop reference envelope: decays at the string's slowest rate and with the damper.
    const bool contactOver = forcePos >= forceLength;
    referenceEnergy *= std::exp (-referenceDecay * dt);
    if (damping)
        referenceEnergy *= std::pow (dampCoef, 2.0f * dt * fs);

    const float a = std::exp (-dt / 0.05f);
    level = a * level + (1.0f - a) * std::sqrt (energy) * outputGain * 4.0f;

    if (contactOver)
        trimSilentModes();

    if (contactOver && ! thump.active && energy < 1.0e-10f)
    {
        active = false;
        uncorrected = 0;
    }
}

//==============================================================================
float PianoVoice::tickThump() noexcept
{
    auto& t = thump;
    if (t.delay > 0)
    {
        --t.delay;
        return 0.0f;
    }

    const float nr = t.re * t.zr - t.im * t.zi;
    const float ni = t.re * t.zi + t.im * t.zr;
    t.re = nr;
    t.im = ni;

    if (--t.samplesLeft <= 0)
    {
        t.active = false;
        t.re = t.im = 0.0f;
    }
    return ni;
}

void PianoVoice::render (float* out, int numSamples) noexcept
{
    int done = 0;
    while (done < numSamples)
    {
        const int n = std::min (kChunk, numSamples - done);
        render (monoL, monoR, n);
        for (int i = 0; i < n; ++i)
            out[done + i] = 0.5f * (monoL[i] + monoR[i]);
        done += n;
    }
}

void PianoVoice::correctPoles() noexcept
{
    // s += s n log(z_exact / z_float) for the n samples since the last pull (the correction is ~1e-8 per sample:
    // pulled every sample it would round away, so it is pulled per control period).
    if (poleCorrection && uncorrected > 0)
    {
        const float fn = (float) uncorrected;
        for (int i = 0; i < numModes; ++i)
        {
            const float er = fn * corrRe[i], ei = fn * corrIm[i];
            const float r = re[i], q = im[i];
            re[i] = r + (r * er - q * ei);
            im[i] = q + (r * ei + q * er);
        }
    }
    uncorrected = 0;
}

void PianoVoice::renderMask (int n) noexcept
{
    // The crossfade's mask (strikeModel()): samples [maskStart, maskEnd) since the strike, on the live poles, through
    // the output coefficients' weight, width and level hold, into the chunk's accumulators.
    const int from = std::max (0, maskStart - maskPos), to = std::min (n, maskEnd - maskPos);
    maskPos += n;
    if (from >= to)
        return;
    const float W = stereoWidth, gm = gainMid, gs = gainSide;
    for (int base = 0; base < numModes; base += kLanes)
    {
        alignas (32) float ur[kLanes], ui[kLanes], ar[kLanes], ai[kLanes];
        alignas (32) float lr[kLanes], li[kLanes], rr[kLanes], ri[kLanes];
        for (int j = 0; j < kLanes; ++j)
        {
            const int i = base + j;
            const float w = weight[i];
            const float mr = gm * maskMr[i], mi = gm * maskMi[i], dr = gs * W * maskSr[i], di = gs * W * maskSi[i];
            lr[j] = w * (mr + dr); li[j] = w * (mi + di);
            rr[j] = w * (mr - dr); ri[j] = w * (mi - di);
            ur[j] = maskUr[i];     ui[j] = maskUi[i];
            ar[j] = zr[i];         ai[j] = zi[i];
        }
        for (int t = from; t < to; ++t)
        {
            float* aL = accL[t];
            float* aR = accR[t];
            for (int j = 0; j < kLanes; ++j)
            {
                aL[j] += lr[j] * ur[j] - li[j] * ui[j];
                aR[j] += rr[j] * ur[j] - ri[j] * ui[j];
                const float nr = ur[j] * ar[j] - ui[j] * ai[j], nq = ur[j] * ai[j] + ui[j] * ar[j];
                ur[j] = nr;
                ui[j] = nq;
            }
        }
        for (int j = 0; j < kLanes; ++j)
        {
            maskUr[base + j] = ur[j];
            maskUi[base + j] = ui[j];
        }
    }
}

void PianoVoice::render (float* left, float* right, int numSamples) noexcept
{
    int done = 0;
    while (done < numSamples)
    {
        if (! active)
        {
            std::fill (left + done, left + numSamples, 0.0f);
            std::fill (right + done, right + numSamples, 0.0f);
            return;
        }
        const int n = std::min (kChunk, numSamples - done);
        renderChunk (left + done, right + done, n);
        done += n;
    }
}

void PianoVoice::renderChunk (float* left, float* right, int n) noexcept
{
    const int count = numModes;
    const bool driven = forcePos < forceLength;

    for (int t = 0; t < n; ++t)
        for (int j = 0; j < kLanes; ++j)
            accL[t][j] = accR[t][j] = 0.0f;

    if (driven)
    {
        for (int t = 0; t < n; ++t)
        {
            const int p = forcePos + t;
            const bool inside = p < forceLength;
            chunkForce[t] = inside ? force[(size_t) p] : 0.0f;
            chunkDiff[t]  = inside ? forceDiff[(size_t) p] : 0.0f;
            chunkCrack[t] = inside ? crackForce[(size_t) p] : 0.0f;
            chunkStep[t]  = p == stepAt ? 1.0f : 0.0f;
        }
        forcePos = std::min (forcePos + n, forceLength);

        // Lane group outer, samples inner: each group's state and coefficients stay in registers
        // (local copies, so the compiler can vectorise the eight lanes without aliasing doubts).
        for (int base = 0; base < count; base += kLanes)
        {
            alignas (32) float r[kLanes], q[kLanes], ar[kLanes], ai[kLanes], dr[kLanes], di[kLanes];
            alignas (32) float er[kLanes], ei[kLanes], sr[kLanes], si[kLanes], cd[kLanes];
            alignas (32) float lr[kLanes], li[kLanes], rr[kLanes], ri[kLanes];
            for (int j = 0; j < kLanes; ++j)
            {
                const int i = base + j;
                r[j] = re[i];     q[j] = im[i];
                ar[j] = zr[i];    ai[j] = zi[i];
                dr[j] = dIIr[i];  di[j] = dIIi[i];
                er[j] = dIr[i];   ei[j] = dIi[i];
                sr[j] = stepRe[i]; si[j] = stepIm[i];
                cd[j] = crackDrive[i];
                lr[j] = cLr[i];   li[j] = cLi[i];
                rr[j] = cRr[i];   ri[j] = cRi[i];
            }
            for (int t = 0; t < n; ++t)
            {
                const float f = chunkForce[t], df = chunkDiff[t], fc = chunkCrack[t], u = chunkStep[t];
                float* aL = accL[t];
                float* aR = accR[t];
                for (int j = 0; j < kLanes; ++j)
                {
                    const float nr = r[j] * ar[j] - q[j] * ai[j] + f * dr[j] + df * er[j] + u * sr[j] + fc * cd[j];
                    const float nq = r[j] * ai[j] + q[j] * ar[j] + f * di[j] + df * ei[j] + u * si[j];
                    r[j] = nr;
                    q[j] = nq;
                    aL[j] += lr[j] * nr - li[j] * nq;
                    aR[j] += rr[j] * nr - ri[j] * nq;
                }
            }
            for (int j = 0; j < kLanes; ++j)
            {
                re[base + j] = r[j];
                im[base + j] = q[j];
            }
        }
    }
    else
    {
        for (int base = 0; base < count; base += kLanes)
        {
            alignas (32) float r[kLanes], q[kLanes], ar[kLanes], ai[kLanes];
            alignas (32) float lr[kLanes], li[kLanes], rr[kLanes], ri[kLanes];
            for (int j = 0; j < kLanes; ++j)
            {
                const int i = base + j;
                r[j] = re[i];   q[j] = im[i];
                ar[j] = zr[i];  ai[j] = zi[i];
                lr[j] = cLr[i]; li[j] = cLi[i];
                rr[j] = cRr[i]; ri[j] = cRi[i];
            }
            for (int t = 0; t < n; ++t)
            {
                float* aL = accL[t];
                float* aR = accR[t];
                for (int j = 0; j < kLanes; ++j)
                {
                    const float nr = r[j] * ar[j] - q[j] * ai[j];
                    const float nq = r[j] * ai[j] + q[j] * ar[j];
                    r[j] = nr;
                    q[j] = nq;
                    aL[j] += lr[j] * nr - li[j] * nq;
                    aR[j] += rr[j] * nr - ri[j] * nq;
                }
            }
            for (int j = 0; j < kLanes; ++j)
            {
                re[base + j] = r[j];
                im[base + j] = q[j];
            }
        }
    }

    if (maskPos < maskEnd)
        renderMask (n);

    // I: pull each mode from its float pole back onto the model's exact one once per kChunk samples, or at the
    // engine's tick end for a part of one (correctPoles()).
    uncorrected += n;
    if (uncorrected >= kChunk)
        correctPoles();

    for (int t = 0; t < n; ++t)
    {
        const float* aL = accL[t];
        const float* aR = accR[t];
        float yL = ((aL[0] + aL[2]) + (aL[4] + aL[6])) + ((aL[1] + aL[3]) + (aL[5] + aL[7]));
        float yR = ((aR[0] + aR[2]) + (aR[4] + aR[6])) + ((aR[1] + aR[3]) + (aR[5] + aR[7]));

        attackGain += (1.0f - attackGain) * attackCoef;
        const float g = attackGain;
        yL *= g;
        yR *= g;

        if (thump.active)
        {
            const float th = tickThump();
            yL += panL * th;
            yR += panR * th;
        }

        yL *= outputGain;
        yR *= outputGain;

        if (stealing)
        {
            stealGain -= stealStep;
            if (stealGain <= 0.0f)
            {
                std::fill (left + t, left + n, 0.0f);
                std::fill (right + t, right + n, 0.0f);
                endFade();
                return; // (the rain's detune is cleared by the next fresh strike)
            }
            yL *= stealGain;
            yR *= stealGain;
        }

        left[t] = yL;
        right[t] = yR;
    }
}

} // namespace petrichor
