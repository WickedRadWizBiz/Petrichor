#include "PianoVoice.h"

#include <complex>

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

//==============================================================================
void PianoVoice::prepare (double sampleRate, uint32_t seed)
{
    fs = (float) sampleRate;
    PianoModel::instance(); // parse the model here, never on the audio thread
    rng.setSeed (seed);
    voiceSeed = seed;
    strikeCount = 0;
    rumble = Rumble{};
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
    rumbleScratch.assign (1, RumbleScratch{});

    std::fill (std::begin (re), std::end (re), 0.0f);
    std::fill (std::begin (im), std::end (im), 0.0f);
    numModes = 0;
    forceLength = forcePos = 0;
    stepAt = -1;
    active = damping = stealing = modelStrike = false;
    thump = Thump{};
    windSwell = 1.0f;
    currentRatio = 1.0f;
    hissAmp = 0.0f;
    energy = level = 0.0f;
}

void PianoVoice::strike (int midiKey, float velocity01, const StrikeSettings& s)
{
    const bool continuing = active && ! stealing;

    // A rumble still running from the previous strike: its energy joins the string's, and this strike
    // starts its own.
    if (rumble.on)
    {
        if (continuing)
            endRumble();
        rumble.on = false;
    }
    ++strikeCount;

    if (! continuing)
    {
        std::fill (std::begin (re), std::end (re), 0.0f);
        std::fill (std::begin (im), std::end (im), 0.0f);
        thump = Thump{};
        currentRatio = 1.0f;
        referenceEnergy = 0.0f;
        swellGain = swellTarget = 1.0f;
        swellStep = 0.0f;
        level = 0.0f;
        hissAmp = 0.0f;
        windSwell = 1.0f;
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

    const float previousCentre = lastCentre, previousEmphasis = lastEmphasis, previousTilt = lastTilt;

    // II's own balance: a tine's bass lives in its fundamental, and its treble is a near-sine at
    // 2-4 kHz where the ear is most sensitive - level-matched by meter it sounds piercing, so the
    // top is trimmed by ear (about the ISO 226 equal-loudness difference) rather than by RMS.
    const float tineTrimDb = 9.0f * std::max (0.0f, 0.45f - kNorm) / 0.45f
                           - 10.0f * clampf ((kNorm - 0.45f) / 0.55f, 0.0f, 1.0f);
    if (modelStrike)
    {
        // I's level is the model's absolute one (x the global gain, folded into its amplitudes); II keeps its trims.
        outputGain = 0.1f * dbToGain (c * (gainToDb (keyLoudnessTrim (kNorm)) + tineTrimDb));
    }
    else
    {
        const float trimI = gainToDb (keyLoudnessTrim (kNorm));
        outputGain = 0.1f * dbToGain ((1.0f - c) * trimI + c * (gainToDb (keyLoudnessTrim (kNorm)) + tineTrimDb));
    }

    //==========================================================================
    // The hammer-string contact first (crack and multipath included): the model's drives need the
    // transform of the measured pulse. Nothing before this draws from the voice's random generator.
    buildForce (s, h, modelStrike);

    float hammerEnergy = 0.0f;
    bodyStrike = BodyStrike{};
    if (modelStrike)
        strikeModel (midiKey, k, v, c, h, s, absorbingDistance, hammerEnergy);
    else
        strikeLegacy (midiKey, k, v, c, h, s, absorbingDistance, hammerEnergy);

    // Reference envelope for fused rain: strikes add energy; it never reads the live string.
    strikeEnergy = hammerEnergy;
    referenceEnergy = (continuing ? referenceEnergy : 0.0f) + strikeEnergy;

    std::copy (std::begin (zr0), std::end (zr0), std::begin (zr));
    std::copy (std::begin (zi0), std::end (zi0), std::begin (zi));
    if (std::abs (currentRatio - 1.0f) > 1.0e-7f)
    {
        const float ratio = currentRatio;
        currentRatio = 1.0f;
        applyPitchRatio (ratio);
    }
    // A re-struck string keeps its wind weighting (same key, same partials): no click.
    if (continuing && previousCentre >= 0.0f)
    {
        updateWeights (previousCentre, previousEmphasis, previousTilt);
    }
    else
    {
        lastCentre = lastEmphasis = -1.0f;
        lastTilt = 0.0f;
        updateCoefficients();
    }

    // Thunder's rumble aftertouch below middle C (needs the drives and the output coefficients).
    startRumble (s, midiKey);

    // Tension modulation: loud notes start slightly sharp and settle. II only: the measured grand (I)
    // has its real behaviour in the data.
    glideDepth = 0.0011f * v * v * c;
    timeSinceStrike = 0.0f;

    // II's soundboard knock.
    {
        const float knock = std::max (s.crackLevel, 0.0f) * h.impulse * 0.3f * (1.0f - 0.6f * c) * (modelStrike ? c : 1.0f);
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
        const float t = (n == 1 ? 1.0f : std::pow (bark, (float) (n - 1)) / std::sqrt ((float) n)) / std::sqrt (1.0f + (ft / 2000.0f) * (ft / 2000.0f));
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
        const float tineTone = 1.0f / std::sqrt (1.0f + (fTine / 2000.0f) * (fTine / 2000.0f));
        const float tine = (n == 1 ? 1.0f : std::pow (bark, (float) (n - 1)) / std::sqrt ((float) n)) * tineTone * tineNorm;
        const float ra = acoustic * std::pow (1.0f + (fn / cornerRef) * (fn / cornerRef), -0.5f * orderRef);
        const float rt = tine * std::pow (1.0f + (fTine / cornerRef) * (fTine / cornerRef), -0.5f * orderRef)
                       + (n == 7 ? bellLevel * tineNorm : 0.0f);
        refAcoustic += ra * ra;
        refTine += rt * rt;
    }
    const float normAcoustic = 1.0f / std::sqrt (std::max (refAcoustic, 1.0e-9f));
    const float normTine = 1.0f / std::sqrt (std::max (refTine, 1.0e-9f));

    float hissAcc = 0.0f, crackRef = 0.0f;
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
        const float tineTone = 1.0f / std::sqrt (1.0f + (fTine / 2000.0f) * (fTine / 2000.0f)); // the pickup's warm roll-off
        const float tineShape = (n == 1 ? 1.0f : std::pow (bark, (float) (n - 1)) / std::sqrt ((float) n)) * tineTone * tineNorm;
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

        // II: the tine.
        const float aII = tineShape * normTine * impulse * pulseShape (fTine, corner);
        const float sigmaII = tineSigma1 * (1.0f + 0.9f * (float) (n - 1));
        const float centsII = 0.35f * (0.75f + 0.5f * hash01 ((uint32_t) k, 300u + (uint32_t) n));

        // Morph: amplitudes linearly (the aftersound as a complex amplitude), frequencies and decay
        // rates geometrically.
        float modeFreq[2]  = { fIp * std::pow (fTine * std::exp2 (centsII / 2400.0f) / fIp, c),
                               fIa * std::pow (fTine * std::exp2 (-centsII / 2400.0f) / fIa, c) };
        float modeSigma[2] = { sigmaIp * std::pow (sigmaII / sigmaIp, c),
                               sigmaIa * std::pow (sigmaII * tineAfterDecay / sigmaIa, c) };
        float ampRe[2] = { (1.0f - c) * aI, (1.0f - c) * aI * afterI * std::cos (phaseI) + c * aII * tineAfterLevel };
        float ampIm[2] = { 0.0f, (1.0f - c) * aI * afterI * std::sin (phaseI) };
        ampRe[0] += c * aII;

        if (n == 7 && c > 0.0f)
        {
            // The tine's own overtone: a short, slightly inharmonic bell at the attack.
            const float bellHz = bellRatio * fundamentalHz;
            if (bellHz < fMax)
            {
                modeFreq[0]  = modeFreq[0] * std::pow (bellHz / modeFreq[0], c);
                modeSigma[0] = modeSigma[0] * std::pow ((6.91f / 0.35f) / modeSigma[0], c);
                ampRe[0] = (1.0f - c) * aI + c * bellLevel * tineNorm * normTine * impulse * pulseShape (bellHz, corner);
            }
        }

        // Rain hiss excites the middle partials (300 Hz .. 2 kHz) most: rain is not a bass sound,
        // and exciting the top partials made it ring like gravel on glass.
        const float rainShape = (fn / 300.0f) / std::sqrt (1.0f + (fn / 300.0f) * (fn / 300.0f))
                              / (1.0f + (fn / 2000.0f) * (fn / 2000.0f));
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

            // A drop (or the rain hiss, or the crack) reaches each mode by its shape on the string.
            const float share = participation * (j == 0 ? 1.0f : afterParticipation);
            partShape[m] = share * absorption;
            crackDrive[m] = share * absorption;
            // Unit-variance noise then settles each mode at |share x rainShape|, whatever its Q.
            hissDrive[m] = share * rainShape * std::sqrt (std::max (1.0f - rho * rho, 0.0f));
            hissAcc += (share * rainShape) * (share * rainShape);
        }
    }

    numModes = ((m + kLanes - 1) / kLanes) * kLanes;
    for (int i = m; i < kMaxModes; ++i)
    {
        omega[i] = zr0[i] = zi0[i] = dIIr[i] = dIIi[i] = dIr[i] = dIi[i] = stepRe[i] = stepIm[i] = 0.0f;
        partShape[i] = crackDrive[i] = hissDrive[i] = modeHz[i] = octaves[i] = weight[i] = re[i] = im[i] = 0.0f;
        mIr[i] = mIi[i] = sIr[i] = sIi[i] = mIIr[i] = mIIi[i] = sIIr[i] = sIIi[i] = 0.0f;
        noteRe[i] = noteIm[i] = 0.0f;
    }

    // The crack excites the modes by their shape, at the level it always had against a mezzo-forte
    // felt pulse (normalised like the synthetic spectra).
    const float crackNorm = 1.0f / std::sqrt (std::max (crackRef, 1.0e-9f));
    for (int i = 0; i < m; ++i)
        crackDrive[i] *= crackNorm;

    referenceDecay = 2.0f * fundamentalAfterSigma; // energy decay rate of the slowest mode
    const float hissNorm = 1.0f / std::sqrt (std::max (hissAcc, 1.0e-9f)); // total steady hiss energy = hissAmp^2
    for (int i = 0; i < m; ++i)
        hissDrive[i] *= hissNorm;

    std::fill (std::begin (corrRe), std::end (corrRe), 0.0f);
    std::fill (std::begin (corrIm), std::end (corrIm), 0.0f);
    poleCorrection = false;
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
    const float fLimit = 0.49f * fs;

    // Velocity: the model's layer blend at the MIDI velocity (exact at the layer centres).
    const float midiVelocity = std::round (v * 127.0f * 1000.0f) / 1000.0f;
    const auto blend = pm.layerBlend (midiVelocity);
    // The fitted amplitudes are referenced to the anchor's common onset frame; the sound starts at
    // the layer's onset, rounded up to the sample grid (as the reference renderer does). The voice
    // places that onset on the contact's first sample (after the hammer jitter).
    const double onsetSamples = std::ceil ((double) pm.onsetAt (a, blend) * (double) fs - 1.0e-9);
    const double tOn = onsetSamples / (double) fs;

    // The body's hand-over (PianoBody, classes G and K): the anchor and velocity (not transposed: the body and
    // the strike belong to the anchor), the strings' onset sample in the anchor's frame and where it lands
    // (the contact's first sample), and the contact itself - hammer revoicing and the re-contact taps (never
    // the crack). Absorption and (1 - c) as the strings get them.
    bodyStrike.valid = true;
    bodyStrike.anchor = a;
    bodyStrike.velocity = midiVelocity;
    bodyStrike.onsetSeconds = (double) pm.onsetAt (a, blend);
    bodyStrike.onsetSample = onsetSamples;
    bodyStrike.delaySamples = std::max (stepAt, 0);
    bodyStrike.gain = (1.0f - c) * dbToGain (kModelGainDb);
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
        const auto L = pm.amplitudeAt (a, i, blend, 0);
        const auto R = pm.amplitudeAt (a, i, blend, 1);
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
        const float t = (p == 1 ? 1.0f : std::pow (bark, (float) (p - 1)) / std::sqrt ((float) p)) / std::sqrt (1.0f + (ft / 2000.0f) * (ft / 2000.0f));
        acousticEnergy += an * an;
        tineEnergy += t * t;
    }
    const float acousticNorm = 1.0f / std::sqrt (std::max (acousticEnergy, 1.0e-12f));
    const float tineNorm = 1.0f / std::sqrt (std::max (tineEnergy + bellLevel * bellLevel, 1.0e-12f));
    auto tineShapeOf = [&] (int p) noexcept
    {
        const float fT = (float) p * fTine1;
        const float tineTone = 1.0f / std::sqrt (1.0f + (fT / 2000.0f) * (fT / 2000.0f));
        return (p == 1 ? 1.0f : std::pow (bark, (float) (p - 1)) / std::sqrt ((float) p)) * tineTone * tineNorm;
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
    float hissAcc = 0.0f, crackRef = 0.0f;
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
        float sigMode = sigI, ampII = 0.0f;
        if (pII > 0)
        {
            const float fT = (float) pII * fTine1;
            const float centsII = 0.35f * (0.75f + 0.5f * hash01 ((uint32_t) k, 300u + (uint32_t) pII));
            const float sigmaII = tineSigma1 * (1.0f + 0.9f * (float) (pII - 1));
            const float aII = tineShapeOf (pII) * normTine * impulse * pulseShape (fT, h.corner);
            float fTarget = fT * std::exp2 ((slot == 0 ? centsII : -centsII) / 2400.0f);
            float sTarget = slot == 0 ? sigmaII : sigmaII * tineAfterDecay;
            ampII = c * (slot == 0 ? aII : aII * tineAfterLevel);
            if (pII == 7 && slot == 0 && bellHz < fMax)
            {
                // The tine's own overtone: a short, slightly inharmonic bell at the attack.
                fTarget = bellHz;
                sTarget = 6.91f / 0.35f;
                ampII = c * bellLevel * tineNorm * normTine * impulse * pulseShape (bellHz, h.corner);
            }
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
        const float rho = (float) rhoD;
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
        dIIr[m] = ampII * absorption / delivered;
        dIIi[m] = 0.0f;

        // Shares for rain and crack: I's analytic participation of partial p, split over its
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
        const float share = (1.0f - c) * shareI + c * shareII;
        const float rainShape = (fMode / 300.0f) / std::sqrt (1.0f + (fMode / 300.0f) * (fMode / 300.0f))
                              / (1.0f + (fMode / 2000.0f) * (fMode / 2000.0f));
        partShape[m] = share * absorption;
        crackDrive[m] = share * absorption;
        hissDrive[m] = share * rainShape * std::sqrt (std::max (1.0f - rho * rho, 0.0f));
        hissAcc += (share * rainShape) * (share * rainShape);
        const float crackReference = share * std::pow (1.0f + (fMode / h.cornerRef) * (fMode / h.cornerRef), -0.5f * h.orderRef);
        crackRef += crackReference * crackReference;

        ms.source[m] = src;          // compact the layout in place (m <= j)
        ms.iiPartial[m] = pII;
        ms.iiSlot[m] = slot;
        ms.decay[m] = sigMode;
        ms.hz[m] = fModeD;
        ms.gainI[m] = src >= 0 ? (1.0f - c) * unitsI * absorption * ms.scale[src] : 0.0f;
        ++m;
    }

    numModes = ((m + kLanes - 1) / kLanes) * kLanes;
    for (int i = m; i < kMaxModes; ++i)
    {
        omega[i] = zr0[i] = zi0[i] = dIIr[i] = dIIi[i] = dIr[i] = dIi[i] = stepRe[i] = stepIm[i] = 0.0f;
        partShape[i] = crackDrive[i] = hissDrive[i] = modeHz[i] = octaves[i] = weight[i] = re[i] = im[i] = 0.0f;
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
        const cfloat pII = (c > 0.0f && ms.iiPartial[i] > 0) ? cfloat (dIIr[i], 0.0f) * cfloat (ms.fcRe[i], ms.fcIm[i]) : cfloat (0.0f, 0.0f);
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
        // The note this strike leaves (for the rumble's level): the target state, and for I alone its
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
    }

    // The crack drives the modes by their shape, relative to the strike: per unit impulse it delivers the
    // energy the synthetic spectra are normalised to, and I's state energy per unit impulse is the model's.
    const float crackNorm = 1.0f / std::sqrt (std::max (crackRef, 1.0e-9f));
    const float crackUnits = std::sqrt (stateEnergyI) / std::max (impulse, 1.0e-3f) + c;
    const float hissNorm = 1.0f / std::sqrt (std::max (hissAcc, 1.0e-9f));
    for (int i = 0; i < m; ++i)
    {
        crackDrive[i] *= crackNorm * crackUnits;
        hissDrive[i] *= hissNorm;
    }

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

float PianoVoice::rumbleKeyGain (int midiKey) noexcept
{
    // Nothing from middle C up (renders are bit-identical with the rumble on or off); below, it grows with
    // thunder's register, w = thunderKeyWeight: strongest at A0, -33 dB at A3, where it is all but gone.
    return thunderKeyWeight (midiKey);
}

//==============================================================================
// Thunder's rumble aftertouch: a low-frequency force pressed into the string through the same drives as
// the hammer, so it is heard only through the string's own modes.
void PianoVoice::startRumble (const StrikeSettings& s, int midiKey) noexcept
{
    auto& R = rumble;
    R.on = false;
    R.count = R.tones = R.toneTop = 0;
    R.endSeconds = 0.0f;
    const float mix = clampf (s.rumbleLevel, 0.0f, 1.0f);
    const float keyGain = rumbleKeyGain (midiKey);
    if (! (mix > 0.0f) || ! (keyGain > 0.0f) || numModes <= 0)
        return; // exactly off: nothing is drawn, nothing runs

    const float d = distanceFraction;

    // Its own generator: the voice's seed x the strike count x the key, so no other sequence moves.
    R.rng.setSeed ((voiceSeed * 0x9E3779B1u) ^ (strikeCount * 0x85EBCA77u) ^ ((uint32_t) midiKey * 0xC2B2AE3Du));
    const float T = std::max (s.rumbleSeconds, 0.05f) * (0.5f + 0.5f * d); // distant thunder rolls longer
    R.swells.build (R.rng, T, d);
    R.endSeconds = R.swells.end();
    R.endSample = (int) std::ceil (R.endSeconds * fs);
    R.sample = 0;
    R.envelope = 0.0f;

    // Thunder's rumble spectrum: HP1, a 20 Hz one-pole high-pass, times LP2, a two-pole low-pass (Q 0.7) at
    // 90 Hz overhead down to 45 Hz far away; its power at a frequency (rad/sample), for a unit-variance input.
    const float hpA = 1.0f - std::exp (-kTwoPi * 20.0f / fs);
    float b0, b1, a1, a2;
    {
        const float w0 = kTwoPi * 90.0f * std::exp2 (-d) / fs;
        const float alpha = std::sin (w0) / (2.0f * 0.7f), cw = std::cos (w0);
        const float a0 = 1.0f + alpha;
        b0 = 0.5f * (1.0f - cw) / a0;
        b1 = (1.0f - cw) / a0;
        a1 = -2.0f * cw / a0;
        a2 = (1.0f - alpha) / a0;
    }
    auto forcePower = [=] (float w) noexcept
    {
        const cfloat e1 = std::polar (1.0f, -w), e2 = e1 * e1;
        const cfloat hp = (1.0f - hpA) * (1.0f - e1) / (1.0f - (1.0f - hpA) * e1);
        const cfloat lp = (b0 + b1 * e1 + b0 * e2) / (1.0f + a1 * e1 + a2 * e2);
        return std::norm (hp) * std::norm (lp);
    };

    //--------------------------------------------------------------------------
    // Clusters: the modes in frequency order, a new cluster wherever the gap exceeds 4 Hz.
    auto& sc = rumbleScratch[0];
    int sorted = 0;
    for (int i = 0; i < numModes; ++i)
        if (modeHz[i] > 0.0f)
            sc.order[sorted++] = i;
    std::sort (sc.order, sc.order + sorted, [this] (int a, int b) { return modeHz[a] < modeHz[b]; });
    int clusters = 0;
    for (int o = 0; o < sorted; ++o)
    {
        if (o > 0 && modeHz[sc.order[o]] - modeHz[sc.order[o - 1]] > 4.0f)
            ++clusters;
        sc.cluster[sc.order[o]] = clusters;
    }

    //--------------------------------------------------------------------------
    // Driven modes: below 400 Hz (above, the rumble spectrum is more than 26 dB down), drive D = dII + dI
    // (a force on the string reaches II's modes through dII and I's through the difference drive dI).
    auto drive = [this] (int i) noexcept { return cfloat (dIIr[i] + dIr[i], dIIi[i] + dIi[i]); };
    auto monoCoefficient = [this] (int i) noexcept { return cfloat (0.5f * (cLr[i] + cRr[i]), 0.5f * (cLi[i] + cRi[i])); };
    int n = 0;
    for (int o = 0; o < sorted; ++o)
    {
        const int i = sc.order[o];
        const float d2 = std::norm (drive (i));
        if (! (modeHz[i] < 400.0f && d2 > 0.0f && std::isfinite (d2)))
            continue;
        sc.score[i] = std::norm (monoCoefficient (i)) * d2 * forcePower (omega[i]);
        sc.candidates[n++] = i;
    }
    if (n == 0)
        return;
    {
        // Modes the rumble would reach 40 dB under its strongest (at resonance, as long as the force could
        // build them up) are not worth their lanes.
        auto heard = [&] (int i) noexcept
        {
            const float build = std::min (1.0f / std::max (1.0f - std::abs (cfloat (zr0[i], zi0[i])), 1.0e-9f), 0.5f * fs);
            return sc.score[i] * build * build;
        };
        float strongest = 0.0f;
        for (int j = 0; j < n; ++j)
            strongest = std::max (strongest, heard (sc.candidates[j]));
        int kept = 0;
        for (int j = 0; j < n; ++j)
            if (heard (sc.candidates[j]) >= 1.0e-4f * strongest)
                sc.candidates[kept++] = sc.candidates[j];
        n = kept;
    }
    if (n > kMaxRumbleModes)
    {
        // Keep the modes the rumble is heard through most.
        std::nth_element (sc.candidates, sc.candidates + kMaxRumbleModes, sc.candidates + n,
                          [&sc] (int a, int b) { return sc.score[a] > sc.score[b]; });
        n = kMaxRumbleModes;
    }
    std::sort (sc.candidates, sc.candidates + n, [this] (int a, int b) { return modeHz[a] < modeHz[b]; });

    // One tone per driven cluster: at its modes' centre (weighted by how the rumble is heard through each),
    // with the rumble spectrum's amplitude there and a random phase.
    for (int j = 0; j < n;)
    {
        const int g = sc.cluster[sc.candidates[j]];
        float wSum = 0.0f, wFreq = 0.0f;
        int k = j;
        for (; k < n && sc.cluster[sc.candidates[k]] == g; ++k)
        {
            const float wk = sc.score[sc.candidates[k]] / std::max (forcePower (omega[sc.candidates[k]]), 1.0e-30f);
            wSum += wk;
            wFreq += wk * omega[sc.candidates[k]];
        }
        if (R.tones < kMaxRumbleTones)
        {
            const int t = R.tones++;
            const float W = wSum > 0.0f ? wFreq / wSum : omega[sc.candidates[j]];
            const float phi = kTwoPi * R.rng.uniform();
            R.toneRe[t] = std::cos (phi);
            R.toneIm[t] = std::sin (phi);
            R.toneStepRe[t] = std::cos (W);
            R.toneStepIm[t] = std::sin (W);
            R.toneAmp[t] = std::sqrt (forcePower (W));
        }
        for (int q = j; q < k; ++q)
            sc.tone[q] = R.tones - 1; // past the tone budget, the modes share the last tone (never reached below 400 Hz)
        j = k;
    }
    R.toneTop = ((R.tones + kLanes - 1) / kLanes) * kLanes;
    for (int t = R.tones; t < R.toneTop; ++t)
    {
        R.toneRe[t] = R.toneStepRe[t] = 1.0f;
        R.toneIm[t] = R.toneStepIm[t] = R.toneAmp[t] = 0.0f;
    }

    //--------------------------------------------------------------------------
    // Open-loop level. On a 25 ms grid, predict the rumble's output power per unit A and the note's, both
    // coherent within a cluster, and take their ratio over every 100 ms window. The rumble: each driven mode's
    // state steps by z^N and gains D (b/2) m e^(j theta) sum_n z^(N-1-n) e^(j W n) from its cluster's tone (the
    // resonant half of the cosine). The note: the strike's states (through the contact's taps) turning at
    // their own poles. A puts the largest window ratio at the target g = -38 + 24 x rumble_mix dB,
    // + 20 log10(0.6 + 0.4 d) (distant thunder rumbles relatively more), x the key's share. So the rumble stays
    // that far under the note all the way, without ever reading the string.
    const int stepSamples = std::max (1, (int) std::lround (0.025f * fs));
    const float dt = (float) stepSamples / fs;
    const float N = (float) stepSamples;
    for (int j = 0; j < n; ++j)
    {
        const int i = sc.candidates[j], t = sc.tone[j];
        const cfloat z (zr0[i], zi0[i]);
        const float rho = std::abs (z);
        const cfloat zN = std::polar (std::pow (rho, N), omega[i] * N);
        const float W = std::atan2 (R.toneStepIm[t], R.toneStepRe[t]);
        // sum_n z^(N-1-n) e^(j W n) = z^(N-1) (1 - u^N) / (1 - u), u = e^(j W) / z
        const cfloat u = std::polar (1.0f / rho, W - omega[i]);
        const cfloat uN = std::polar (std::pow (1.0f / rho, N), (W - omega[i]) * N);
        const cfloat series = std::abs (1.0f - u) > 1.0e-6f ? (1.0f - uN) / (1.0f - u) : cfloat (N, 0.0f);
        const cfloat zN1 = std::polar (std::pow (rho, N - 1.0f), omega[i] * (N - 1.0f));
        const cfloat gain = drive (i) * (0.5f * R.toneAmp[t]) * zN1 * series;
        sc.sRe[j] = sc.sIm[j] = 0.0f;
        sc.qRe[j] = zN.real(); sc.qIm[j] = zN.imag();
        sc.kRe[j] = gain.real(); sc.kIm[j] = gain.imag();
        const cfloat c = monoCoefficient (i);
        sc.cRe[j] = c.real(); sc.cIm[j] = c.imag();
    }

    // The crack's noise adds to every mode by its shape: expected |deposit|^2 = crackDrive^2 sum f_c^2.
    float crackEnergy = 0.0f;
    for (int k = 0; k < forceLength; ++k)
        crackEnergy += crackForce[(size_t) k] * crackForce[(size_t) k];

    float startPower = 0.0f;
    for (int o = 0; o < sorted; ++o)
    {
        const int i = sc.order[o];
        // The contact's taps M(z) = sum_k g_k z^(-d_k) a_k / (1 - (1 - a_k) z^-1) (the re-contacts' comb).
        const cfloat z (zr0[i], zi0[i]);
        cfloat taps (0.0f, 0.0f);
        for (int k = 0; k < tapCount; ++k)
            taps += tapGain[k] * std::polar (std::pow (std::abs (z), (float) -tapDelay[k]), -omega[i] * (float) tapDelay[k])
                  * tapCoef[k] / (1.0f - (1.0f - tapCoef[k]) / z);
        const cfloat a = monoCoefficient (i) * cfloat (noteRe[i], noteIm[i]) * (tapCount > 0 ? taps : cfloat (1.0f, 0.0f));
        const cfloat e = std::polar (std::pow (std::abs (z), N), omega[i] * N);
        sc.aRe[o] = a.real(); sc.aIm[o] = a.imag();
        sc.eRe[o] = e.real(); sc.eIm[o] = e.imag();
        sc.crackP[o] = 0.5f * std::norm (monoCoefficient (i)) * crackDrive[i] * crackDrive[i] * crackEnergy;
        sc.crackQ[o] = std::norm (e);
        startPower += 0.5f * std::norm (a) + sc.crackP[o];
    }

    auto envelope = [&R] (float t) noexcept { return t < R.endSeconds ? std::min (R.swells.value (t), 1.2f) : 0.0f; };
    float phaseRe[kMaxRumbleTones], phaseIm[kMaxRumbleTones], advanceRe[kMaxRumbleTones], advanceIm[kMaxRumbleTones];
    for (int t = 0; t < R.tones; ++t)
    {
        phaseRe[t] = R.toneRe[t];
        phaseIm[t] = R.toneIm[t];
        const cfloat adv = std::polar (1.0f, std::atan2 (R.toneStepIm[t], R.toneStepRe[t]) * N);
        advanceRe[t] = adv.real();
        advanceIm[t] = adv.imag();
    }
    // While the force runs (and 0.5 s on): 25 ms steps and ratios of 100 ms window means. Then, with no
    // more deposits and only slow beats left, 100 ms steps until the note is 60 dB down (its low partials
    // outlive the rest, so the ratio can still grow after the force ends). Note modes 80 dB down are dropped
    // as they go (they only decay, and can no longer matter).
    constexpr int kWindow = 4;
    float windowNote[kWindow] {}, windowRumble[kWindow] {};
    float worst = 0.0f, mEnd = envelope (0.0f), time = 0.0f;
    bool coarse = false; // past the force: no deposits, 100 ms steps
    int live = sorted;
    for (int step = 0; step < 1000 && time < 40.0f; ++step)
    {
        if (! coarse && time >= R.endSeconds + 0.5f)
        {
            coarse = true;
            auto fourth = [] (float& re, float& im) noexcept
            {
                for (int k = 0; k < 2; ++k)
                {
                    const float r = re * re - im * im;
                    im = 2.0f * re * im;
                    re = r;
                }
            };
            for (int j = 0; j < n; ++j)
                fourth (sc.qRe[j], sc.qIm[j]);
            for (int o = 0; o < live; ++o)
            {
                fourth (sc.eRe[o], sc.eIm[o]);
                sc.crackQ[o] *= sc.crackQ[o];
                sc.crackQ[o] *= sc.crackQ[o];
            }
        }
        float m = 0.0f;
        if (! coarse)
        {
            const float mStart = mEnd;
            mEnd = envelope (time + dt);
            m = (mStart + 4.0f * envelope (time + 0.5f * dt) + mEnd) * (1.0f / 6.0f);
        }
        // Both lists are in frequency order, so each cluster's coherent sum closes where the next begins.
        float rumblePower = 0.0f, gr = 0.0f, gi = 0.0f;
        int current = -1;
        for (int j = 0; j < n; ++j)
        {
            const int t = sc.tone[j];
            const float pr = m * phaseRe[t], pi = m * phaseIm[t];
            const float kr = sc.kRe[j] * pr - sc.kIm[j] * pi, ki = sc.kRe[j] * pi + sc.kIm[j] * pr;
            const float sr = sc.sRe[j] * sc.qRe[j] - sc.sIm[j] * sc.qIm[j] + kr;
            const float si = sc.sRe[j] * sc.qIm[j] + sc.sIm[j] * sc.qRe[j] + ki;
            sc.sRe[j] = sr;
            sc.sIm[j] = si;
            const int g = sc.cluster[sc.candidates[j]];
            if (g != current)
            {
                rumblePower += 0.5f * (gr * gr + gi * gi);
                gr = gi = 0.0f;
                current = g;
            }
            gr += sc.cRe[j] * sr - sc.cIm[j] * si;
            gi += sc.cRe[j] * si + sc.cIm[j] * sr;
        }
        rumblePower += 0.5f * (gr * gr + gi * gi);
        if (! coarse)
            for (int t = 0; t < R.tones; ++t)
            {
                const float pr = phaseRe[t] * advanceRe[t] - phaseIm[t] * advanceIm[t];
                phaseIm[t] = phaseRe[t] * advanceIm[t] + phaseIm[t] * advanceRe[t];
                phaseRe[t] = pr;
            }

        float notePower = 0.0f;
        gr = gi = 0.0f;
        current = -1;
        int kept = 0;
        for (int o = 0; o < live; ++o)
        {
            const float ar = sc.aRe[o] * sc.eRe[o] - sc.aIm[o] * sc.eIm[o];
            const float ai = sc.aRe[o] * sc.eIm[o] + sc.aIm[o] * sc.eRe[o];
            const float cp = sc.crackP[o] * sc.crackQ[o];
            if (0.5f * (ar * ar + ai * ai) + cp < 1.0e-8f * startPower)
                continue; // drop it (kept in order, so the clusters stay contiguous)
            if (kept != o)
            {
                sc.eRe[kept] = sc.eRe[o]; sc.eIm[kept] = sc.eIm[o];
                sc.crackQ[kept] = sc.crackQ[o];
                sc.order[kept] = sc.order[o];
            }
            sc.aRe[kept] = ar;
            sc.aIm[kept] = ai;
            sc.crackP[kept] = cp;
            ++kept;
            notePower += cp; // the crack's share adds as power
            const int g = sc.cluster[sc.order[o]];
            if (g != current)
            {
                notePower += 0.5f * (gr * gr + gi * gi);
                gr = gi = 0.0f;
                current = g;
            }
            gr += ar;
            gi += ai;
        }
        notePower += 0.5f * (gr * gr + gi * gi);
        live = kept;

        float sumNote = notePower, sumRumble = rumblePower;
        if (! coarse)
        {
            windowNote[step % kWindow] = notePower;
            windowRumble[step % kWindow] = rumblePower;
            sumNote = sumRumble = 0.0f;
            for (int w = 0; w < kWindow; ++w)
            {
                sumNote += windowNote[w] * (1.0f / kWindow);
                sumRumble += windowRumble[w] * (1.0f / kWindow);
            }
        }
        time += coarse ? 4.0f * dt : dt;
        if (sumNote > 1.0e-6f * startPower)
            worst = std::max (worst, sumRumble / sumNote);
        else if (coarse)
            break; // the note has gone 60 dB down: what remains is inaudible either way
    }
    if (! (worst > 0.0f) || ! std::isfinite (worst))
        return;

    const float target = dbToGain (-38.0f + 24.0f * mix) * (0.6f + 0.4f * d) * keyGain;
    R.amp = target / std::sqrt (worst);

    //--------------------------------------------------------------------------
    // The bank: driven modes in lane groups (idle lanes have no drive), states from zero.
    const int padded = ((n + kLanes - 1) / kLanes) * kLanes;
    int top = 0;
    for (int j = 0; j < padded; ++j)
    {
        const int i = sc.candidates[j < n ? j : 0];
        const cfloat D = j < n ? drive (i) : cfloat (0.0f, 0.0f);
        R.index[j] = i;
        R.dr[j] = D.real();
        R.di[j] = D.imag();
        R.re[j] = R.im[j] = 0.0f;
        top = std::max (top, i + 1);
    }
    R.count = n;
    R.lastCount = n;
    R.top = ((top + kLanes - 1) / kLanes) * kLanes;
    R.on = R.endSample > 0;
}

void PianoVoice::renderRumble (int n) noexcept
{
    auto& R = rumble;

    // The force for this chunk: A m(t) sum_g b_g cos(W_g t + phi_g), m linear across the chunk. The tones
    // turn in lane groups like the modes (idle lanes have b = 0).
    alignas (32) float tonesOut[kChunk][kLanes];
    for (int t = 0; t < n; ++t)
        for (int j = 0; j < kLanes; ++j)
            tonesOut[t][j] = 0.0f;
    for (int base = 0; base < R.toneTop; base += kLanes)
    {
        alignas (32) float pr[kLanes], pi[kLanes], sr[kLanes], si[kLanes], b[kLanes];
        for (int j = 0; j < kLanes; ++j)
        {
            pr[j] = R.toneRe[base + j];     pi[j] = R.toneIm[base + j];
            sr[j] = R.toneStepRe[base + j]; si[j] = R.toneStepIm[base + j];
            b[j] = R.toneAmp[base + j];
        }
        for (int t = 0; t < n; ++t)
        {
            float* out = tonesOut[t];
            for (int j = 0; j < kLanes; ++j)
            {
                out[j] += b[j] * pr[j];
                const float nr = pr[j] * sr[j] - pi[j] * si[j];
                pi[j] = pr[j] * si[j] + pi[j] * sr[j];
                pr[j] = nr;
            }
        }
        for (int j = 0; j < kLanes; ++j)
        {
            // keep the oscillators on the unit circle
            const float k = 1.5f - 0.5f * (pr[j] * pr[j] + pi[j] * pi[j]);
            R.toneRe[base + j] = pr[j] * k;
            R.toneIm[base + j] = pi[j] * k;
        }
    }
    const float m0 = R.envelope;
    const float m1 = R.sample + n < R.endSample ? std::min (R.swells.value ((float) (R.sample + n) / fs), 1.2f) : 0.0f;
    const float mStep = (m1 - m0) / (float) n;
    float m = m0;
    for (int t = 0; t < n; ++t)
    {
        float sum = 0.0f;
        for (int j = 0; j < kLanes; ++j)
            sum += tonesOut[t][j];
        m += mStep;
        chunkRumble[t] = R.amp * m * sum;
    }
    R.envelope = m1;

    // The driven modes' rumble states, on the main bank's current poles and output coefficients. Each lane
    // carries its state per unit drive, s' <- z s' + f (the mode's rumble state is D s'), so the drive moves
    // into the output coefficients c D and the recursion is the main bank's plus one add.
    const float fn = (float) n;
    for (int base = 0; base < R.count; base += kLanes)
    {
        alignas (32) float r[kLanes], q[kLanes], ar[kLanes], ai[kLanes];
        alignas (32) float lr[kLanes], li[kLanes], rr[kLanes], ri[kLanes];
        for (int j = 0; j < kLanes; ++j)
        {
            const int i = R.index[base + j];
            const float dr = R.dr[base + j], di = R.di[base + j];
            r[j] = R.re[base + j]; q[j] = R.im[base + j];
            ar[j] = zr[i];  ai[j] = zi[i];
            lr[j] = cLr[i] * dr - cLi[i] * di; li[j] = cLr[i] * di + cLi[i] * dr;
            rr[j] = cRr[i] * dr - cRi[i] * di; ri[j] = cRr[i] * di + cRi[i] * dr;
        }
        for (int t = 0; t < n; ++t)
        {
            const float f = chunkRumble[t];
            float* aL = accL[t];
            float* aR = accR[t];
            for (int j = 0; j < kLanes; ++j)
            {
                const float nr = r[j] * ar[j] - q[j] * ai[j] + f;
                const float nq = r[j] * ai[j] + q[j] * ar[j];
                r[j] = nr;
                q[j] = nq;
                aL[j] += lr[j] * nr - li[j] * nq;
                aR[j] += rr[j] * nr - ri[j] * nq;
            }
        }
        for (int j = 0; j < kLanes; ++j)
        {
            float x = r[j], y = q[j];
            if (poleCorrection)
            {
                // The same pull onto the exact pole as the main bank (see renderChunk).
                const int i = R.index[base + j];
                const float er = fn * corrRe[i], ei = fn * corrIm[i];
                x = r[j] + (r[j] * er - q[j] * ei);
                y = q[j] + (r[j] * ei + q[j] * er);
            }
            R.re[base + j] = x;
            R.im[base + j] = y;
        }
    }

    R.sample += n;
    if (R.sample >= R.endSample)
        endRumble();
}

void PianoVoice::endRumble() noexcept
{
    // The force has stopped: what it put into the driven modes joins their main states (superposition).
    auto& R = rumble;
    if (R.on)
        for (int j = 0; j < R.count; ++j)
        {
            const int i = R.index[j];
            re[i] += R.dr[j] * R.re[j] - R.di[j] * R.im[j];
            im[i] += R.dr[j] * R.im[j] + R.di[j] * R.re[j];
        }
    R.on = false;
}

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

    // The key is up: the rumble's aftertouch on the hammer stops, and what it put into the string
    // modes is damped with them (it can never outlast the note).
    if (rumble.on)
        endRumble();

    // Felt dampers. The damper adds a decay rate to every string mode (its pole moves inward); nothing else
    // of the voice is faded. II (and the analytic fallback): one rate, quick in the treble, slower on the heavy
    // bass strings. I: the rates measured from the Salamander's damped releases (harm*), one for the string
    // modes below and one above PianoModel's split (1 kHz); the I <-> II morph blends the two rates by c.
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
        for (int i = 0; i < numModes; ++i)
        {
            const float rateI = pm.damperRate (key, modeHz[i]);
            const float rate = rateI >= 0.0f ? (1.0f - c) * rateI + c * rateII : rateII;
            const float g = std::exp (-rate / fs);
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
    r.gain = bodyStrike.gain * track * dbToGain (rule.volumeDb - rule.ageDbPerSecond * timeSinceStrike);
    r.absorbingDistance = bodyStrike.absorbingDistance;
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
    rumble.on = false;
    thump = Thump{};
    currentRatio = 1.0f;
    hissAmp = referenceEnergy = 0.0f;
    energy = level = 0.0f;
}

void PianoVoice::beginSteal() noexcept
{
    if (! active)
        return;
    stealing = true;
    stealStep = 1.0f / std::max (1.0f, 0.004f * fs); // 4 ms
}

//==============================================================================
void PianoVoice::applyPitchRatio (float ratio) noexcept
{
    ratio = clampf (ratio, 0.97f, 1.03f);
    const float dr = ratio - 1.0f;

    for (int i = 0; i < numModes; ++i)
    {
        // Rotate the base pole by theta = omega * (ratio - 1); |theta| is small, so a short series is exact enough.
        const float th = omega[i] * dr;
        const float t2 = th * th;
        const float c = 1.0f - t2 * (0.5f - t2 * (1.0f / 24.0f));
        const float sn = th * (1.0f - t2 * ((1.0f / 6.0f) - t2 * (1.0f / 120.0f)));
        zr[i] = zr0[i] * c - zi0[i] * sn;
        zi[i] = zr0[i] * sn + zi0[i] * c;
    }
    currentRatio = ratio;
}

void PianoVoice::updateWeights (float centreHz, float emphasis, float tilt) noexcept
{
    constexpr float q = 1.6f;
    const float makeup = 1.0f / (1.0f + 0.3f * emphasis);
    const float centre = std::max (centreHz, 1.0f);

    for (int i = 0; i < numModes; ++i)
    {
        if (modeHz[i] <= 0.0f)
        {
            weight[i] = 0.0f;
            continue;
        }
        const float brightness = tilt == 0.0f ? 1.0f : std::exp2 (tilt * octaves[i]);
        const float w = (1.0f + emphasis * bandPassMagnitude (modeHz[i], centre, q)) * makeup * brightness;
        weight[i] = w;
    }
    lastCentre = centreHz;
    lastEmphasis = emphasis;
    lastTilt = tilt;
    updateCoefficients();
}

void PianoVoice::updateCoefficients() noexcept
{
    // cL = w (mI + W sI + pl mII + W sII), cR = w (mI - W sI + pr mII - W sII): I's measured mid and side
    // (side x W / 0.7), II's mono Im(s) with the key pan and its prompt-minus-aftersound side.
    const float W = stereoWidth, pl = panL, pr = panR;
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
    // While the rumble runs, the modes it drives stay (their rumble states are added back at its end).
    const int keep = std::max (kLanes, rumble.on ? rumble.top : 0);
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

void PianoVoice::rainDrop (float amount, float impactCentreHz) noexcept
{
    if (! active || stealing || amount <= 0.0f)
        return;

    // The drop's impact spectrum, imprinted on the string. A drop is a soft impactor on a wound
    // string, so it taps the warm partials around a third of its free-field centre (~1 kHz) rather
    // than pinging the top ones. Each drop adds amount^2 of the strike's reference energy, so the
    // texture follows the note without feeding on itself.
    const float centre = std::max (0.3f * impactCentreHz, 100.0f);
    float shapeEnergy = 0.0f;
    for (int i = 0; i < numModes; ++i)
    {
        const float hz = std::max (modeHz[i], 1.0f);
        const float g = partShape[i] * bandPassMagnitude (hz, centre, 0.6f) / (1.0f + (hz / 2500.0f) * (hz / 2500.0f));
        hitShape[i] = g;
        shapeEnergy += g * g;
    }
    if (shapeEnergy <= 1.0e-20f)
        return;

    const float a = amount * std::sqrt (referenceEnergy / shapeEnergy);
    for (int i = 0; i < numModes; ++i)
        re[i] += a * hitShape[i];
}

void PianoVoice::controlTick (const WindState& wind, const VoiceWindSettings& ws, float rainHiss, float dt) noexcept
{
    if (! active)
        return;

    timeSinceStrike += dt;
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

    const float ratio = std::exp (pitchDepth * lnLocal) * glide;

    if (std::abs (ratio - currentRatio) > 1.0e-7f)
        applyPitchRatio (ratio);

    //==========================================================================
    // Wind timbre: gusts brighten, lulls darken, and a gentle resonant band-pass sweeps the partials.
    const float timbre = clampf (ws.timbre, 0.0f, 1.0f);
    const float strength = fuse * clampf (wind.intensity * wind.speed / 4.0f, 0.0f, 1.5f);
    const float sweep = 0.55f * lfoValue + 0.45f * wind.gust;
    const float centre = clampf (fundamentalHz * 4.0f * std::exp2 (1.2f * strength * sweep), 60.0f, 0.4f * fs);
    const float emphasis = timbre * 1.4f * std::min (strength, 1.0f) * (0.6f + 0.4f * wind.gustFactor);
    const float tilt = clampf (fuse * timbre * 1.5f * lnLocal, -0.6f, 0.6f);

    if (lastCentre < 0.0f || std::abs (centre - lastCentre) > 0.004f * lastCentre
        || std::abs (emphasis - lastEmphasis) > 0.01f || std::abs (tilt - lastTilt) > 0.005f)
        updateWeights (centre, emphasis, tilt);

    windSwell = 1.0f + 0.15f * timbre * std::min (strength, 1.0f) * clampf (sweep, -1.5f, 1.5f);
    swellTarget = windSwell;
    swellStep = (swellTarget - swellGain) / std::max (1.0f, dt * fs);

    //==========================================================================
    // Bookkeeping: energy for stealing and rain, trimming of decayed partials, end of life.
    float e = 0.0f;
    for (int i = 0; i < numModes; ++i)
        e += re[i] * re[i] + im[i] * im[i];
    if (rumble.on)
    {
        // The driven modes' total state is main + rumble (superposition).
        for (int j = 0; j < rumble.count; ++j)
        {
            const int i = rumble.index[j];
            const float r = re[i] + rumble.dr[j] * rumble.re[j] - rumble.di[j] * rumble.im[j];
            const float q = im[i] + rumble.dr[j] * rumble.im[j] + rumble.di[j] * rumble.re[j];
            e += (r * r + q * q) - (re[i] * re[i] + im[i] * im[i]);
        }
        e = std::max (e, 0.0f);
    }
    energy = e;
    if (forcePos < forceLength)
        energy = std::max (energy, strikeEnergy); // not yet delivered: don't look stealable

    // Reference envelope for the fused rain: decays at the string's slowest rate and with the damper.
    const bool contactOver = forcePos >= forceLength;
    referenceEnergy *= std::exp (-referenceDecay * dt);
    if (damping)
        referenceEnergy *= std::pow (dampCoef, 2.0f * dt * fs);

    // Fused rain hiss: random-amplitude impulses once per control period are white noise to the
    // modes (scaled so the per-sample variance matches), settling each mode at hissAmp x hissDrive.
    hissAmp = clampf (rainHiss, 0.0f, 0.6f) * std::sqrt (referenceEnergy);
    if (hissAmp > 1.0e-7f)
    {
        const float scale = hissAmp * std::sqrt (std::max (1.0f, dt * fs));
        float lanes[kLanes];
        for (auto& l : lanes)
            l = rng.bipolar() * 1.7320508f * scale;
        for (int i = 0; i < numModes; ++i)
            re[i] += lanes[i & (kLanes - 1)] * hissDrive[i];
    }

    const float a = std::exp (-dt / 0.05f);
    level = a * level + (1.0f - a) * std::sqrt (energy) * outputGain * 4.0f;

    if (contactOver)
        trimSilentModes();

    if (contactOver && ! thump.active && ! rumble.on && energy < 1.0e-10f)
        active = false;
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

    // I: pull each mode from its float pole back onto the model's exact one, once per chunk
    // (s += s n log(z_exact / z_float); the correction is ~1e-8 per sample).
    if (poleCorrection)
    {
        const float fn = (float) n;
        for (int i = 0; i < count; ++i)
        {
            const float er = fn * corrRe[i], ei = fn * corrIm[i];
            const float r = re[i], q = im[i];
            re[i] = r + (r * er - q * ei);
            im[i] = q + (r * ei + q * er);
        }
    }

    // Thunder's rumble aftertouch, through the driven modes only (adds into the same accumulators).
    if (rumble.on)
        renderRumble (n);

    for (int t = 0; t < n; ++t)
    {
        const float* aL = accL[t];
        const float* aR = accR[t];
        float yL = ((aL[0] + aL[2]) + (aL[4] + aL[6])) + ((aL[1] + aL[3]) + (aL[5] + aL[7]));
        float yR = ((aR[0] + aR[2]) + (aR[4] + aR[6])) + ((aR[1] + aR[3]) + (aR[5] + aR[7]));

        if ((swellStep > 0.0f && swellGain < swellTarget) || (swellStep < 0.0f && swellGain > swellTarget))
            swellGain += swellStep;

        attackGain += (1.0f - attackGain) * attackCoef;
        const float g = swellGain * attackGain;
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
                active = false;
                stealing = false;
                rumble.on = false;
                std::fill (std::begin (re), std::end (re), 0.0f);
                std::fill (std::begin (im), std::end (im), 0.0f);
                thump = Thump{};
                forceLength = forcePos = 0;
                stepAt = -1;
                hissAmp = referenceEnergy = energy = 0.0f;
                return;
            }
            yL *= stealGain;
            yR *= stealGain;
        }

        left[t] = yL;
        right[t] = yR;
    }
}

} // namespace petrichor
