#include "PianoBody.h"

#include <algorithm>
#include <cassert>
#include <cstdint>
#include <cmath>
#include <complex>
#include <limits>
#include <numeric>
#include "Atmosphere.h"
#include "PianoModel.h"

/* GCC unrolls an eight-lane loop completely before its vectoriser runs and then keeps the lanes in scalar
   registers (about five times slower here); keeping the loop lets it vectorise. Other compilers vectorise
   the plain loop. */
#if defined (__GNUC__) && ! defined (__clang__)
 #define PETRICHOR_LANE_LOOP _Pragma ("GCC unroll 1")
#else
 #define PETRICHOR_LANE_LOOP
#endif

namespace petrichor
{

static_assert (BodyStrike::kBands == PianoModel::kCrossfadeBands, "a strike carries one weight per crossfade band");

namespace
{
    constexpr double kPiD = 3.14159265358979323846;
    constexpr double kTwoPiD = 2.0 * kPiD;

    /** A slot is silent below this |s_L|^2 + |s_R|^2 (output units, before piano_level and master: -140 dB). */
    constexpr float kSilence = 1.0e-14f;

    /** Piano I's stereo image as recorded (the voice's kRecordedWidth): stereo_width 0.7 leaves it as measured. */
    constexpr float kRecordedWidth = 0.7f;

    /** (l, r) *= z, element by element (complex, structure of arrays). */
    void rotate (float* __restrict lr, float* __restrict li, float* __restrict rr, float* __restrict ri,
                 const float* __restrict zr, const float* __restrict zi, int n) noexcept
    {
        for (int i = 0; i < n; ++i)
        {
            const float a = lr[i] * zr[i] - li[i] * zi[i], c = lr[i] * zi[i] + li[i] * zr[i];
            const float e = rr[i] * zr[i] - ri[i] * zi[i], f = rr[i] * zi[i] + ri[i] * zr[i];
            lr[i] = a; li[i] = c; rr[i] = e; ri[i] = f;
        }
    }

    /** The float pole nearest to exp((-sigma + j omega) / fs) and the per-sample correction log(z_exact / z_float). */
    void makePole (double sigma, double omega, double fs, float& zr, float& zi, float& cr, float& ci) noexcept
    {
        const std::complex<double> z = std::polar (std::exp (-sigma / fs), omega / fs);
        zr = (float) z.real();
        zi = (float) z.imag();
        const std::complex<double> c = std::log (z / std::complex<double> ((double) zr, (double) zi));
        cr = (float) c.real();
        ci = (float) c.imag();
    }
}

//==============================================================================
void PianoBody::prepare (double sampleRate)
{
    fs = sampleRate;
    const auto& pm = PianoModel::instance();

    // Class G: every body and undamped-string pole below 0.49 fs, slowest first (the active count trims the end).
    std::vector<int> order;
    order.reserve ((size_t) pm.bodyPoles());
    for (int p = 0; p < pm.bodyPoles(); ++p)
        if (pm.bodyKind (p) != PianoModel::kBodyNoiseFloor && (double) pm.bodyFreq (p) < 0.49 * fs)
            order.push_back (p);
    std::stable_sort (order.begin(), order.end(), [&pm] (int a, int b) { return pm.bodyDecay (a) < pm.bodyDecay (b); });
    numPoles = (int) order.size();
    numGroups = (numPoles + kLanes - 1) / kLanes;
    const size_t padded = (size_t) numGroups * kLanes;
    poleIndex.assign (padded, -1);
    for (auto* v : { &gZr, &gZi, &gCr, &gCi, &gLr, &gLi, &gRr, &gRi, &gAlpha })
        v->assign (padded, 0.0f);
    gSigma.assign (padded, 0.0);
    gOmega.assign (padded, 0.0);
    gZinvRe.assign (padded, 0.0);
    gZinvIm.assign (padded, 0.0);
    gBand.assign (padded, 0);
    for (int i = 0; i < numPoles; ++i)
    {
        const int p = order[(size_t) i];
        poleIndex[(size_t) i] = p;
        gSigma[(size_t) i] = (double) pm.bodyDecay (p);
        gOmega[(size_t) i] = kTwoPiD * (double) pm.bodyFreq (p);
        const std::complex<double> zInv = std::polar (std::exp (gSigma[(size_t) i] / fs), -gOmega[(size_t) i] / fs);
        gZinvRe[(size_t) i] = zInv.real();
        gZinvIm[(size_t) i] = zInv.imag();
        gAlpha[(size_t) i] = atmos::absorptionCoefficient (pm.bodyFreq (p));
        gBand[(size_t) i] = (std::uint8_t) pm.bodyCrossfadeBand (p);
        makePole (gSigma[(size_t) i], gOmega[(size_t) i], fs, gZr[(size_t) i], gZi[(size_t) i], gCr[(size_t) i], gCi[(size_t) i]);
    }
    shareStepC.assign ((size_t) kShareSteps * padded, 0.0);
    shareStepS.assign ((size_t) kShareSteps * padded, 0.0);
    shareStepZero.assign ((size_t) kShareSteps * padded, 1);
    for (int d = 1; d <= kShareSteps; ++d)
    {
        const double dt = (double) d / fs;
        const size_t row = (size_t) (d - 1) * padded;
        for (int i = 0; i < numPoles; ++i)
        {
            const double g = std::exp (-gSigma[(size_t) i] * dt);
            if (! (g > 1.0e-12))
                continue;
            const double ph = std::fmod (gOmega[(size_t) i] * dt, kTwoPiD);
            shareStepC[row + (size_t) i] = g * std::cos (ph);
            shareStepS[row + (size_t) i] = g * std::sin (ph);
            shareStepZero[row + (size_t) i] = 0;
        }
    }
    bandGains.assign ((size_t) std::max (1, pm.bodyBands()), 0.0f);
    logScratch.assign ((size_t) kAmpCache * 2 * poleIndex.size(), 0.0f);
    phaseScratch.assign ((size_t) kAmpCache * 2 * poleIndex.size(), 0.0f);
    okScratch.assign ((size_t) kAmpCache * poleIndex.size(), 0);
    std::fill (std::begin (ampAnchor), std::end (ampAnchor), -1);
    ampNext = 0;
    for (auto* v : { &cacheLr, &cacheLi, &cacheRr, &cacheRi })
        v->assign ((size_t) kContactCache * poleIndex.size(), 0.0f);
    cacheOk.assign ((size_t) kContactCache * poleIndex.size(), 0);
    for (auto& k : contactKey)
        k = ContactKey{};
    contactNext = 0;
    pulseRe.assign (poleIndex.size(), 0.0);
    pulseIm.assign (poleIndex.size(), 0.0);
    pulseStamp.assign (poleIndex.size(), 0u);
    pulseGeneration = 0;
    std::fill (std::begin (pulseKey), std::end (pulseKey), 0.0f);
    pending.assign ((size_t) kMaxPending, Pending{});

    // Class K pool and the strike staging (one anchor's modes x the crossfade's two parts x the hammer's taps).
    for (auto* v : { &kZr, &kZi, &kCr, &kCi, &kLr, &kLi, &kRr, &kRi, &kInjLr, &kInjLi, &kInjRr, &kInjRi })
        v->assign ((size_t) kPoolSlots, 0.0f);
    kStart.assign ((size_t) kPoolSlots, -1);
    kTag.assign ((size_t) kPoolSlots, 0);
    // (At least kMaxLateFade and kMaxFade: stage() drops what does not fit while the bank subtraction still runs, so a
    // damper's or an end's move must always fit.)
    staged.assign ((size_t) std::max ({ 1, 2 * pm.maxStrikeModes() * BodyStrike::kMaxTaps,
                                        pm.maxReleaseLocals() + pm.maxReleaseAtoms(), pm.maxPedalModes(),
                                        pm.maxHarmLocals() + pm.maxHarmAtoms(), kMaxFade, kMaxLateFade }),
                   Staged{});
    assert (staged.size() >= (size_t) kMaxLateFade && staged.size() >= (size_t) kMaxFade);
    rankEnergy.assign ((size_t) kPoolSlots + staged.size(), 0.0f);
    rankIndex.assign (rankEnergy.size(), 0);
    dropped.assign (rankEnergy.size(), 0);

    // Class R: the bank slot of each GLOB pole and the release noise's start grid.
    slotOfPole.assign ((size_t) std::max (0, pm.bodyPoles()), -1);
    for (int i = 0; i < numPoles; ++i)
        slotOfPole[(size_t) poleIndex[(size_t) i]] = i;
    releaseStepSamples = std::max (1, (int) std::lround (pm.releaseStep() * fs));
    harmStepSamples = std::max (1, (int) std::lround (pm.harmStep() * fs));
    endL.assign (padded, {});
    endR.assign (padded, {});
    endMark.assign (padded, 0);
    endSlots.assign (padded, 0);

    // The damper on the bank: every owner's share of the bank's states, and the ranking scratch.
    for (auto* v : { &sLr, &sLi, &sRr, &sRi })
        v->assign ((size_t) kMaxOwners * padded, 0.0f);
    fadeRank.assign (padded, FadeRank{});

    // H1c: the prepared strikes' contacts (and the live one, last) and strike modes.
    for (auto* v : { &contactLr, &contactLi, &contactRr, &contactRi })
        v->assign ((size_t) (kMaxPreparedContacts + 1) * padded, 0.0f);
    contactOk.assign ((size_t) (kMaxPreparedContacts + 1) * padded, 0);
    preparedStaging.assign ((size_t) kPreparedStaging, Staged{});

    // H1c: the streamed releases' staging and the late dampers' sums (per rate and slot).
    later.assign (staged.size(), Staged{});
    for (auto* v : { &lateAr, &lateAi, &lateAq, &lateAs, &lateBr, &lateBi, &lateBq, &lateBs })
        v->assign ((size_t) kMaxRates * padded, 0.0f);
    lateMark.assign ((size_t) kMaxRates * padded, 0);
    lateList.assign ((size_t) kMaxRates * padded, 0);
    lateRank.assign ((size_t) kMaxRates * padded, FadeRank{});
    lateDelaySamples = std::max (kChunk, (int) std::floor (kDamperDelaySeconds * fs + 1.0e-9));

    if (cacheFs != fs || extraPoles.size() != padded * (size_t) kMaxRates)
        buildPoleCache();
    clear();
}

void PianoBody::buildPoleCache()
{
    const auto& pm = PianoModel::instance();
    const size_t padded = (size_t) numGroups * kLanes;
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const Pole none { 0.0f, 0.0f, nan, 0.0f };
    auto make = [this] (double sigma, double omega)
    {
        Pole p;
        makePole (sigma, omega, fs, p.zr, p.zi, p.cr, p.ci);
        return p;
    };

    // The anchors' strike modes (untransposed).
    strikeFirst.assign ((size_t) pm.numAnchors() + 1, 0);
    strikePoles.clear();
    for (int a = 0; a < pm.numAnchors(); ++a)
    {
        strikeFirst[(size_t) a] = (int) strikePoles.size();
        for (int i = 0, n = pm.strikeModeCount (a); i < n; ++i)
            strikePoles.push_back (make ((double) pm.strikeDecay (a, i), kTwoPiD * (double) pm.strikeFreq (a, i)));
    }
    strikeFirst[(size_t) pm.numAnchors()] = (int) strikePoles.size();
    // ... and transposed, for every anchor and shift the keys use (as stageStrike() computes them).
    maxShift = 0;
    for (int key = 0; key < 128; ++key)
    {
        int d = 0;
        if (pm.nearestAnchor (key, d) >= 0)
            maxShift = std::max (maxShift, std::abs (d));
    }
    numShiftAnchors = pm.numAnchors();
    shiftFirst.assign ((size_t) numShiftAnchors * (size_t) (2 * maxShift + 1), -1);
    strikeShiftedPoles.clear();
    for (int key = 0; key < 128; ++key)
    {
        int d = 0;
        const int a = pm.nearestAnchor (key, d);
        if (a < 0 || a >= numShiftAnchors || d == 0)
            continue;
        int& first = shiftFirst[(size_t) (a * (2 * maxShift + 1) + d + maxShift)];
        if (first >= 0)
            continue;
        first = (int) strikeShiftedPoles.size();
        const double r = std::pow (2.0, (double) d / 12.0);
        for (int i = 0, n = pm.strikeModeCount (a); i < n; ++i)
        {
            const double f = (double) pm.strikeFreq (a, i) * r;
            strikeShiftedPoles.push_back (make ((double) pm.strikeDecay (a, i) * r, kTwoPiD * f));
        }
    }

    // Local modes (RELS per key, HARM per table) and the pedal's modes.
    relLocalFirst.assign (129, 0);
    relLocalPoles.clear();
    for (int key = 0; key < 128; ++key)
    {
        relLocalFirst[(size_t) key] = (int) relLocalPoles.size();
        for (int i = 0, n = pm.releaseLocalCount (key); i < n; ++i)
        {
            const auto m = pm.releaseLocal (key, i);
            relLocalPoles.push_back (make ((double) m.decay, kTwoPiD * (double) m.freq));
        }
    }
    relLocalFirst[128] = (int) relLocalPoles.size();
    harmLocalFirst.assign ((size_t) pm.harmTables() + 1, 0);
    harmLocalPoles.clear();
    for (int t = 0; t < pm.harmTables(); ++t)
    {
        harmLocalFirst[(size_t) t] = (int) harmLocalPoles.size();
        for (int i = 0, n = pm.harmLocalCount (t); i < n; ++i)
        {
            const auto m = pm.harmLocal (t, i);
            harmLocalPoles.push_back (make ((double) m.decay, kTwoPiD * (double) m.freq));
        }
    }
    harmLocalFirst[(size_t) pm.harmTables()] = (int) harmLocalPoles.size();
    pedalFirst.assign ((size_t) pm.pedalTables() + 1, 0);
    pedalPoles.clear();
    for (int t = 0; t < pm.pedalTables(); ++t)
    {
        pedalFirst[(size_t) t] = (int) pedalPoles.size();
        for (int i = 0, n = pm.pedalModeCount (t); i < n; ++i)
        {
            const auto m = pm.pedalMode (t, i);
            pedalPoles.push_back (make ((double) m.decay, kTwoPiD * (double) m.freq));
        }
    }
    pedalFirst[(size_t) pm.pedalTables()] = (int) pedalPoles.size();

    // The atoms' poles: an extra-decay atom's on its slot at decay + extra, and the end fade's on the plain atoms' slots.
    extraRateCount = 0;
    extraPoles.assign (padded * (size_t) kMaxRates, none);
    endPoles.assign (padded, none);
    auto atom = [&] (const PianoModel::ReleaseAtom& a)
    {
        const int g = a.pole >= 0 && a.pole < (int) slotOfPole.size() ? slotOfPole[(size_t) a.pole] : -1;
        if (g < 0)
            return;
        if (! (a.extra > 0.0f))
        {
            if (std::isnan (endPoles[(size_t) g].cr))
                endPoles[(size_t) g] = make (gSigma[(size_t) g] + kEndRate, gOmega[(size_t) g]);
            return;
        }
        int e = 0;
        while (e < extraRateCount && extraRates[e] != a.extra)
            ++e;
        if (e == extraRateCount)
        {
            if (extraRateCount == kMaxRates)
                return;                        // (more rates than the cache holds: computed when needed)
            extraRates[extraRateCount++] = a.extra;
        }
        Pole& p = extraPoles[(size_t) e * padded + (size_t) g];
        if (std::isnan (p.cr))
            p = make (gSigma[(size_t) g] + (double) a.extra, gOmega[(size_t) g]);
    };
    for (int key = 0; key < 128; ++key)
        for (int i = 0, n = pm.releaseAtomCount (key); i < n; ++i)
            atom (pm.releaseAtom (key, i));
    for (int t = 0; t < pm.harmTables(); ++t)
        for (int i = 0, n = pm.harmAtomCount (t); i < n; ++i)
            atom (pm.harmAtom (t, i));

    // The dampers' poles: every slot at decay + each of the data's damper rates.
    damperRateCount = 0;
    for (int key = 0; key < 128; ++key)
        for (const float hz : { 0.0f, 1.0e9f })
        {
            const float rate = pm.damperRate (key, hz);
            if (! (rate > 0.0f))
                continue;
            int r = 0;
            while (r < damperRateCount && damperRates[r] != rate)
                ++r;
            if (r == damperRateCount && damperRateCount < kMaxRates)
                damperRates[damperRateCount++] = rate;
        }
    damperPoles.assign (padded * (size_t) kMaxRates, none);
    for (int r = 0; r < damperRateCount; ++r)
        for (int g = 0; g < numPoles; ++g)
            damperPoles[(size_t) r * padded + (size_t) g] = make (gSigma[(size_t) g] + (double) damperRates[r], gOmega[(size_t) g]);

    // A streamed table's pool modes in start order: exactly those playTable() stages (the same filters and poles).
    streamEntries.clear();
    relStreamFirst.assign (129, 0);
    harmStreamFirst.assign ((size_t) pm.harmTables() + 1, 0);
    auto streams = [&] (int key, int table)
    {
        const size_t first = streamEntries.size();
        const int stepSamples = table < 0 ? releaseStepSamples : harmStepSamples;
        const double seconds = table < 0 ? pm.releaseSeconds (key) : pm.harmSeconds (table);
        const int64_t length = seconds > 0.0 ? (int64_t) std::llround (seconds * fs) : INT64_MAX;
        const int locals = table < 0 ? pm.releaseLocalCount (key) : pm.harmLocalCount (table);
        const int atoms = table < 0 ? pm.releaseAtomCount (key) : pm.harmAtomCount (table);
        for (int i = 0; i < locals; ++i)
        {
            const auto m = table < 0 ? pm.releaseLocal (key, i) : pm.harmLocal (table, i);
            if (! ((double) m.freq < 0.49 * fs) || (int64_t) m.startSteps * stepSamples >= length)
                continue;
            StreamEntry e;
            e.start = m.startSteps * stepSamples;
            e.pole = localPole (key, table, i, (double) m.decay, kTwoPiD * (double) m.freq);
            e.l = m.amp[0];
            e.r = m.amp[1];
            e.alpha = atmos::absorptionCoefficient (m.freq);
            streamEntries.push_back (e);
        }
        for (int i = 0; i < atoms; ++i)
        {
            const auto a = table < 0 ? pm.releaseAtom (key, i) : pm.harmAtom (table, i);
            const int g = a.pole >= 0 && a.pole < (int) slotOfPole.size() ? slotOfPole[(size_t) a.pole] : -1;
            if (g < 0 || ! (a.extra > 0.0f) || (int64_t) a.startSteps * stepSamples >= length)
                continue;
            StreamEntry e;
            e.start = a.startSteps * stepSamples;
            e.pole = extraPole (g, a.extra);
            e.l = a.amp[0];
            e.r = a.amp[1];
            e.alpha = gAlpha[(size_t) g];
            streamEntries.push_back (e);
        }
        std::stable_sort (streamEntries.begin() + (std::ptrdiff_t) first, streamEntries.end(),
                          [] (const StreamEntry& x, const StreamEntry& y) { return x.start < y.start; });
    };
    for (int key = 0; key < 128; ++key)
    {
        relStreamFirst[(size_t) key] = (int) streamEntries.size();
        streams (key, -1);
    }
    relStreamFirst[128] = (int) streamEntries.size();
    for (int t = 0; t < pm.harmTables(); ++t)
    {
        harmStreamFirst[(size_t) t] = (int) streamEntries.size();
        streams (-1, t);
    }
    harmStreamFirst[(size_t) pm.harmTables()] = (int) streamEntries.size();

    // Each table's bank atoms at its recording's end (endStreamed()), summed per slot as endTable() sums them.
    endEntries.clear();
    relEndFirst.assign (129, 0);
    harmEndFirst.assign ((size_t) pm.harmTables() + 1, 0);
    std::vector<std::complex<double>> sumL (padded), sumR (padded);
    std::vector<unsigned char> mark (padded, 0);
    auto ends = [&] (int key, int table)
    {
        const int stepSamples = table < 0 ? releaseStepSamples : harmStepSamples;
        const double seconds = table < 0 ? pm.releaseSeconds (key) : pm.harmSeconds (table);
        if (! (seconds > 0.0))
            return;
        const int64_t length = (int64_t) std::llround (seconds * fs);
        const int atoms = table < 0 ? pm.releaseAtomCount (key) : pm.harmAtomCount (table);
        for (int i = 0; i < atoms; ++i)
        {
            const auto a = table < 0 ? pm.releaseAtom (key, i) : pm.harmAtom (table, i);
            const int g = a.pole >= 0 && a.pole < (int) slotOfPole.size() ? slotOfPole[(size_t) a.pole] : -1;
            const int64_t t0 = (int64_t) a.startSteps * stepSamples;
            if (g < 0 || a.extra > 0.0f || t0 >= length)
                continue;
            const size_t sl = (size_t) g;
            const double dt = (double) (length - t0) / fs;
            const double m = std::exp (-gSigma[sl] * dt), ph = std::fmod (gOmega[sl] * dt, kTwoPiD);
            const std::complex<double> z (m * std::cos (ph), m * std::sin (ph));
            mark[sl] = 1;
            sumL[sl] += std::complex<double> (a.amp[0]) * z;
            sumR[sl] += std::complex<double> (a.amp[1]) * z;
        }
        for (int g = 0; g < numPoles; ++g)
            if (mark[(size_t) g] != 0)
            {
                endEntries.push_back ({ g, sumL[(size_t) g], sumR[(size_t) g] });
                sumL[(size_t) g] = sumR[(size_t) g] = {};
                mark[(size_t) g] = 0;
            }
    };
    for (int key = 0; key < 128; ++key)
    {
        relEndFirst[(size_t) key] = (int) endEntries.size();
        ends (key, -1);
    }
    relEndFirst[128] = (int) endEntries.size();
    for (int t = 0; t < pm.harmTables(); ++t)
    {
        harmEndFirst[(size_t) t] = (int) endEntries.size();
        ends (-1, t);
    }
    harmEndFirst[(size_t) pm.harmTables()] = (int) endEntries.size();

    // The late dampers: z^(2^b) of every slot's exact pole, and which of a key's two damper rates each slot takes.
    powZr.assign ((size_t) kPowBits * padded, 0.0f);
    powZi.assign ((size_t) kPowBits * padded, 0.0f);
    slotAboveSplit.assign (padded, 0);
    const float split = pm.damperSplitHz();
    for (int g = 0; g < numPoles; ++g)
    {
        for (int b = 0; b < kPowBits; ++b)
        {
            const double n = std::ldexp (1.0, b);
            const std::complex<double> z = std::polar (std::exp (-gSigma[(size_t) g] * n / fs), std::fmod (gOmega[(size_t) g] * n / fs, kTwoPiD));
            powZr[(size_t) b * padded + (size_t) g] = (float) z.real();
            powZi[(size_t) b * padded + (size_t) g] = (float) z.imag();
        }
        slotAboveSplit[(size_t) g] = ((float) (gOmega[(size_t) g] / kTwoPiD) < split) ? 0 : 1;
    }
    cacheFs = fs;
}

PianoBody::Pole PianoBody::localPole (int key, int table, int i, double sigma, double omega) const noexcept
{
    const std::vector<int>& first = table < 0 ? relLocalFirst : harmLocalFirst;
    const std::vector<Pole>& poles = table < 0 ? relLocalPoles : harmLocalPoles;
    const int index = table < 0 ? key : table;
    if (index >= 0 && index + 1 < (int) first.size())
    {
        const int at = first[(size_t) index] + i;
        if (i >= 0 && at < first[(size_t) index + 1])
            return poles[(size_t) at];
    }
    Pole p;
    makePole (sigma, omega, fs, p.zr, p.zi, p.cr, p.ci);
    return p;
}

PianoBody::Pole PianoBody::pedalPole (int table, int i, double sigma, double omega) const noexcept
{
    if (table >= 0 && table + 1 < (int) pedalFirst.size())
    {
        const int at = pedalFirst[(size_t) table] + i;
        if (i >= 0 && at < pedalFirst[(size_t) table + 1])
            return pedalPoles[(size_t) at];
    }
    Pole p;
    makePole (sigma, omega, fs, p.zr, p.zi, p.cr, p.ci);
    return p;
}

PianoBody::Pole PianoBody::extraPole (int g, float extra) const noexcept
{
    const size_t padded = (size_t) numGroups * kLanes;
    for (int e = 0; e < extraRateCount; ++e)
        if (extraRates[e] == extra)
        {
            const Pole& p = extraPoles[(size_t) e * padded + (size_t) g];
            if (! std::isnan (p.cr))
                return p;
            break;
        }
    Pole p;
    makePole (gSigma[(size_t) g] + (double) extra, gOmega[(size_t) g], fs, p.zr, p.zi, p.cr, p.ci);
    return p;
}

PianoBody::Pole PianoBody::damperPole (int g, float rate) const noexcept
{
    const size_t padded = (size_t) numGroups * kLanes;
    for (int r = 0; r < damperRateCount; ++r)
        if (damperRates[r] == rate)
            return damperPoles[(size_t) r * padded + (size_t) g];
    Pole p;
    makePole (gSigma[(size_t) g] + (double) rate, gOmega[(size_t) g], fs, p.zr, p.zi, p.cr, p.ci);
    return p;
}

PianoBody::Pole PianoBody::endPole (int g) const noexcept
{
    const Pole& c = endPoles[(size_t) g];
    if (! std::isnan (c.cr))
        return c;
    Pole p;
    makePole (gSigma[(size_t) g] + kEndRate, gOmega[(size_t) g], fs, p.zr, p.zi, p.cr, p.ci);
    return p;
}

void PianoBody::clear() noexcept
{
    std::fill (gLr.begin(), gLr.end(), 0.0f);
    std::fill (gLi.begin(), gLi.end(), 0.0f);
    std::fill (gRr.begin(), gRr.end(), 0.0f);
    std::fill (gRi.begin(), gRi.end(), 0.0f);
    activeGroups = 0;
    pendingCount = 0;
    uncorrected = 0;
    for (auto* v : { &kZr, &kZi, &kCr, &kCi, &kLr, &kLi, &kRr, &kRi, &kInjLr, &kInjLi, &kInjRr, &kInjRi })
        std::fill (v->begin(), v->end(), 0.0f);
    std::fill (kStart.begin(), kStart.end(), -1);
    std::fill (kTag.begin(), kTag.end(), (unsigned char) 0);
    poolCount = 0;
    poolAt = 0;
    for (auto& r : releases)
        r = Release{};
    releaseCount = 0;
    for (auto* v : { &sLr, &sLi, &sRr, &sRi })
        std::fill (v->begin(), v->end(), 0.0f);
    for (int o = 0; o < kMaxOwners; ++o)
    {
        shareAt[o] = 0;
        dampedKey[o] = -1;
    }
    laterCount = 0;
    streamingCount = 0;
    releaseHigh = 0;
    tickEnd = 0;
    tickCount = 0;
    lateCount = 0;
    for (auto* v : { &lateAr, &lateAi, &lateAq, &lateAs, &lateBr, &lateBi, &lateBq, &lateBs })
        std::fill (v->begin(), v->end(), 0.0f);
    std::fill (lateMark.begin(), lateMark.end(), (unsigned char) 0);
    lateListCount = 0;
    work = 0;
    for (auto& p : prepared)
        p = PreparedStrike{};
    preparedCount = stagingUsed = 0;
    std::fill (std::begin (contactUsed), std::end (contactUsed), (unsigned char) 0);
}

void PianoBody::setStereoWidth (float w) noexcept
{
    width = clampf (w, 0.0f, 1.0f) / kRecordedWidth;
}

//==============================================================================
PianoBody::TapConstants PianoBody::tapConstants (const BodyStrike& s, int k) noexcept
{
    TapConstants c;
    c.gainLog = std::log (std::max ((double) s.tapGain[k], 1.0e-30));
    c.ratioLog = std::log (std::max ((double) s.impulseRatio, 1.0e-30));
    return c;
}

bool PianoBody::hasTapPulse (const BodyStrike& s) noexcept
{
    // (defined here, not in the header: the plug-in compiles its sources with -Wfloat-equal; an exact compare is meant)
    return s.impulseRatio != 1.0f || s.thetaCur != s.thetaMeas;
}

void PianoBody::tapPulse (const BodyStrike& s, const TapConstants& tc, double omega, double& re, double& im) noexcept
{
    const double xm = omega * (double) s.thetaMeas, xc = omega * (double) s.thetaCur, kappa = (double) s.order;
    re = tc.ratioLog + 0.5 * kappa * (std::log1p (xm * xm) - std::log1p (xc * xc));
    im = kappa * (std::atan (xm) - std::atan (xc));
}

void PianoBody::tapFactor (const BodyStrike& s, int k, const TapConstants& tc, double sigma, double omega, double& logRe,
                           double& logIm, const std::complex<double>* zInvGiven, const double* pulse) const noexcept
{
    // g_k: the tap's share of the contact force (1 for a single contact).
    logRe = tc.gainLog;
    logIm = 0.0;
    // H_k(z) = a / (1 - (1 - a) z^-1): the one-pole low-pass that darkens a re-contact, at the pole z = e^(lambda / fs).
    const double a = (double) s.tapCoef[k];
    if (a < 1.0)
    {
        const std::complex<double> zInv = zInvGiven != nullptr ? *zInvGiven : std::polar (std::exp (sigma / fs), -omega / fs);
        const std::complex<double> h = std::max (a, 1.0e-12) / (1.0 - (1.0 - a) * zInv);
        logRe += std::log (std::abs (h));
        logIm += std::arg (h);
    }
    // F_cur / F_meas of the two gamma pulses at the mode's frequency: (imp_c / imp_m) ((1 + j w th_m) / (1 + j w th_c))^kappa.
    if (hasTapPulse (s))
    {
        double re, im;
        if (pulse != nullptr)
            re = pulse[0], im = pulse[1];
        else
            tapPulse (s, tc, omega, re, im);
        logRe += re;
        logIm += im;
    }
}

bool PianoBody::normalise (const BodyStrike& in, BodyStrike& s) const noexcept
{
    const auto& pm = PianoModel::instance();
    if (! in.valid || ! (in.gain > 0.0f) || in.anchor < 0 || in.anchor >= pm.numAnchors())
        return false;
    s = in;
    s.taps = std::clamp (s.taps, 0, BodyStrike::kMaxTaps);
    if (s.taps == 0)
    {
        s.taps = 1;                                  // no contact recorded: one contact, as measured
        s.tapDelay[0] = 0;
        s.tapGain[0] = 1.0f;
        s.tapCoef[0] = 1.0f;
    }
    if (! (s.owner >= 0 && s.owner < kMaxOwners))
        s.owner = -1;
    s.parts = std::clamp (s.parts, 1, 2);
    return true;
}

void PianoBody::strike (const BodyStrike& in) noexcept
{
    BodyStrike s;
    if (! normalise (in, s))
        return;
    work += kWorkStrike;
    startShare (s);

    // Class G: one injection per part and contact, each at its own sample.
    if (playGlobal && numPoles > 0)
        for (int q = 0; q < s.parts; ++q)
            for (int k = 0; k < s.taps; ++k)
            {
                Pending e;
                e.when = now + (int64_t) contactOffset (s, q, k);
                e.tap = k;
                e.part = q;
                e.s = s;
                if (pendingCount < kMaxPending)
                    pending[(size_t) pendingCount++] = e;
                else
                    inject (e, now);    // more than kMaxPending contacts in flight: this one lands at once
            }

    // Class K: every strike mode of every part (x contact) staged with its exact first sample and its value there.
    if (playStrike)
        admitStaged (stageStrike (s, staged.data(), (int) staged.size()));
}

void PianoBody::startShare (const BodyStrike& s) noexcept
{
    // The owner's share of the bank: a new note starts it from zero; any strike lifts the damper off it.
    if (s.owner < 0)
        return;
    // (A late damper still queued for it takes its share first, exactly, now.)
    for (int q = 0; q < lateCount; ++q)
        if (lateQueue[q].owner == s.owner)
        {
            dampAt (s.owner, lateQueue[q].key, now);
            break;
        }
    if (s.fresh)
    {
        const size_t base = (size_t) s.owner * (size_t) numGroups * kLanes;
        for (auto* v : { &sLr, &sLi, &sRr, &sRi })
            std::fill (v->begin() + (std::ptrdiff_t) base, v->begin() + (std::ptrdiff_t) (base + (size_t) numPoles), 0.0f);
        shareAt[s.owner] = now;
    }
    dampedKey[s.owner] = -1;
}

int PianoBody::contactOffset (const BodyStrike& s, int q, int k) const noexcept
{
    // B20: the crossfade's parts (one layer, or two layers each at its own onset). A part's onset sample is its
    // offset from the strike's first (the sound's start, between the parts' onsets: a part that started before it
    // is advanced to it), which lands at delaySamples.
    const double partSample = std::ceil (s.partOnset[q] * fs - 1.0e-9);
    const int lead = std::max (0, (int) (partSample - s.onsetSample));
    return std::max (0, s.delaySamples + lead + s.tapDelay[k]);
}

int PianoBody::stageStrike (const BodyStrike& s, Staged* out, int capacity) noexcept
{
    const auto& pm = PianoModel::instance();
    const int a = s.anchor;
    const int modes = pm.strikeModeCount (a);
    const int taps = s.taps;
    if (modes <= 0)
        return 0;
    const double pre = pm.strikePre(), step = pm.strikeStep();
    const double dist = (double) std::max (s.absorbingDistance, 0.0f);
    const double tr = s.transpose > 0.0 ? s.transpose : 1.0;
    TapConstants tc[BodyStrike::kMaxTaps];
    bool onePoles = false;   // any tap with a re-contact's one-pole (tapFactor())
    for (int k = 0; k < taps; ++k)
    {
        tc[k] = tapConstants (s, k);
        onePoles = onePoles || (double) s.tapCoef[k] < 1.0;
    }
    const int shifted = shiftedFirst (a, tr);   // the transposed poles' cache entry (-1: none)
    int count = 0;
    for (int q = 0; q < s.parts; ++q)
    {
        const auto blend = pm.strikeBlend (s.partVelocity[q]);
        for (int i = 0; i < modes; ++i)
        {
            // A transposed key: every mode but the class G companions follows the strings, as resampling about the
            // strike's pivot (the sound's first instant, onsetSeconds).
            const double r = tr != 1.0 && ! pm.strikeFollowsBody (a, i) ? tr : 1.0;
            const double f = (double) pm.strikeFreq (a, i) * r;
            if (! (f < 0.45 * fs))
                continue;
            const std::complex<float> ampL = pm.strikeAmplitudeAt (a, i, blend, 0);
            const std::complex<float> ampR = pm.strikeAmplitudeAt (a, i, blend, 1);
            // the part's weight in the mode's crossfade band (its frequency in the anchor's frame)
            const float weight = s.partWeight[q][PianoModel::crossfadeBand ((double) pm.strikeFreq (a, i))];
            if (std::norm (ampL) + std::norm (ampR) <= 0.0f || ! (weight > 0.0f))
                continue;
            const double partLog = std::log ((double) s.gain * (double) weight);
            const double sigma = (double) pm.strikeDecay (a, i) * r, omega = kTwoPiD * f;
            // Its start t_i in the anchor's frame (transposed: p + (t_i - p) / r about the pivot p, one for both
            // parts so that they stay coherent) and its first sample, relative to the strike's (model.synth's rule).
            const double ti = s.onsetSeconds + (s.partOnset[q] + (double) pm.strikeDelaySteps (a, i) * step - pre - s.onsetSeconds) / r;
            const double ki = std::ceil (ti * fs - 1.0e-9);
            double offset = (double) s.delaySamples + (ki - s.onsetSample);
            double dt = ki / fs - ti;                // first sample - t_i, in [0, 1 / fs)
            if (ki < s.onsetSample)
            {
                // earlier than the strike's first sample (B20 round 3: a part that started before the sound's start,
                // advanced to it): starts there, on its own curve
                dt += (s.onsetSample - ki) / fs;
                offset = (double) s.delaySamples;
            }
            const Pole pole = r == 1.0 ? strikePole (a, i, r, sigma, omega)
                            : shifted >= 0 ? strikeShiftedPoles[(size_t) (shifted + i)] : strikePole (a, i, r, sigma, omega);
            const double baseLog = partLog - sigma * dt - (double) atmos::absorptionCoefficient ((float) f) * dist;
            double pulse[2] { 0.0, 0.0 };   // the taps' common F_cur / F_meas term (tc[k].ratioLog is the strike's)
            if (hasTapPulse (s))
                tapPulse (s, tc[0], omega, pulse[0], pulse[1]);
            std::complex<double> zInv;      // the mode's z^-1 for the taps' one-pole, as tapFactor() computes it
            if (onePoles)
                zInv = std::polar (std::exp (sigma / fs), -omega / fs);
            for (int k = 0; k < taps && count < capacity; ++k)
            {
                double lr, li;
                tapFactor (s, k, tc[k], sigma, omega, lr, li, onePoles ? &zInv : nullptr, pulse);
                const std::complex<float> c = (std::complex<float>) std::polar (std::exp (baseLog + lr), std::fmod (omega * dt + li, kTwoPiD));
                const std::complex<float> l = ampL * c, rr = ampR * c;
                auto& st = out[count++];
                st.zr = pole.zr; st.zi = pole.zi; st.cr = pole.cr; st.ci = pole.ci;
                st.lr = l.real(); st.li = l.imag(); st.rr = rr.real(); st.ri = rr.imag();
                st.start = (int) offset + s.tapDelay[k];
                st.tag = 0;
                st.energy = std::norm (l) + std::norm (rr);
            }
        }
    }
    return count;
}

PianoBody::Pole PianoBody::strikePole (int a, int i, double r, double sigma, double omega) const noexcept
{
    // H1c: the anchors' strike poles, untransposed, are precomputed (prepare()); a transposed one is computed.
    if (r == 1.0 && a >= 0 && a + 1 < (int) strikeFirst.size())
    {
        const int at = strikeFirst[(size_t) a] + i;
        if (i >= 0 && at < strikeFirst[(size_t) a + 1])
            return strikePoles[(size_t) at];
    }
    Pole p;
    makePole (sigma, omega, fs, p.zr, p.zi, p.cr, p.ci);
    return p;
}

int PianoBody::shiftedFirst (int a, double r) const noexcept
{
    // r = 2^(d / 12) of a key d semitones from its anchor (PianoVoice::strikeModel()'s pow): its cache entry.
    if (r == 1.0 || ! (r > 0.0) || a < 0 || a >= numShiftAnchors)
        return -1;
    const int d = (int) std::lround (12.0 * std::log2 (r));
    if (d < -maxShift || d > maxShift || std::pow (2.0, (double) d / 12.0) != r)
        return -1;
    return shiftFirst[(size_t) (a * (2 * maxShift + 1) + d + maxShift)];
}

//==============================================================================
// H1c: a strike set up ahead of its sample (the engine's stolen voices: the new note's strike during the old one's fade).
int PianoBody::prepareStrike (const BodyStrike& in) noexcept
{
    BodyStrike s;
    if (! normalise (in, s))
        return kNothingPrepared;
    int h = -1;
    for (int i = 0; i < kMaxPrepared && h < 0; ++i)
        if (! prepared[i].used)
            h = i;
    if (h < 0)
        return -1;
    PreparedStrike& p = prepared[h];
    p = PreparedStrike{};
    p.s = s;
    p.global = playGlobal && numPoles > 0;
    p.strikeModes = playStrike;

    // Its contacts' slots (their values on the bank: prepareContact(), one at a time).
    if (p.global)
    {
        for (int q = 0; q < s.parts; ++q)
            for (int k = 0; k < s.taps; ++k)
            {
                int c = -1;
                for (int j = 0; j < kMaxPreparedContacts && c < 0; ++j)
                    if (! contactUsed[j])
                        c = j;
                if (c < 0 || p.contacts == PreparedStrike::kMaxContacts)
                {
                    freePrepared (h);
                    return -1;
                }
                contactUsed[c] = 1;
                p.contact[p.contacts++] = c;   // (its values: prepareContact())
            }
    }

    // Its strike modes (into the staging arena).
    if (p.strikeModes)
    {
        const int room = kPreparedStaging - stagingUsed;
        const int capacity = std::min (room, (int) staged.size());
        p.stagedFirst = stagingUsed;
        p.stagedCount = stageStrike (s, preparedStaging.data() + stagingUsed, capacity);
        if (p.stagedCount >= capacity && capacity < (int) staged.size())
        {
            freePrepared (h);                  // (no room for all of them)
            return -1;
        }
        stagingUsed += p.stagedCount;
    }
    work += kWorkStrike;
    p.used = true;
    ++preparedCount;
    return h;
}

bool PianoBody::canPrepare (int anchor, int parts, int taps) const noexcept
{
    if (preparedCount >= kMaxPrepared)
        return false;
    const int contacts = std::max (1, parts) * std::max (1, taps);
    if (playGlobal && numPoles > 0)
    {
        if (contacts > PreparedStrike::kMaxContacts)
            return false;
        int free = 0;
        for (int j = 0; j < kMaxPreparedContacts; ++j)
            free += contactUsed[j] ? 0 : 1;
        if (free < contacts)
            return false;
    }
    if (playStrike)
    {
        // stageStrike() gives at most modes x parts x taps; prepareStrike() fails only when the arena's room is less
        // than the staging and the strike fills it.
        const int room = kPreparedStaging - stagingUsed;
        const int most = PianoModel::instance().strikeModeCount (anchor) * contacts;
        if (room < (int) staged.size() && most >= room)
            return false;
    }
    return true;
}

bool PianoBody::prepareContact (int h) noexcept
{
    if (h < 0 || h >= kMaxPrepared || ! prepared[h].used)
        return false;
    PreparedStrike& p = prepared[h];
    if (p.contactsDone >= p.contacts)
        return false;
    const int n = p.contactsDone++;
    work += kWorkContact;
    contactValues (p.s, n / p.s.taps, n % p.s.taps, p.contact[n]);
    return true;
}

void PianoBody::commitStrike (int h) noexcept
{
    if (h < 0 || h >= kMaxPrepared || ! prepared[h].used)
        return;
    PreparedStrike& p = prepared[h];
    if (p.global != (playGlobal && numPoles > 0) || p.strikeModes != playStrike)
    {
        const BodyStrike s = p.s;              // (the classes changed since: as strike() now)
        freePrepared (h);
        strike (s);
        return;
    }
    // As strike() would have done now, in its order.
    work += kWorkCommit;
    const BodyStrike& s = p.s;
    startShare (s);
    int n = 0;
    if (p.global)
        for (int q = 0; q < s.parts; ++q)
            for (int k = 0; k < s.taps; ++k)
            {
                Pending e;
                e.when = now + (int64_t) contactOffset (s, q, k);
                e.tap = k;
                e.part = q;
                e.s = s;
                // (the contact's values are the pending injection's now; one not computed yet is computed when it lands)
                if (n < p.contactsDone)
                    e.prepared = p.contact[n];
                else
                    contactUsed[p.contact[n]] = 0;
                p.contact[n++] = -1;
                if (pendingCount < kMaxPending)
                    pending[(size_t) pendingCount++] = e;
                else
                    inject (e, now);
            }
    if (p.strikeModes)
        admitStaged (preparedStaging.data() + p.stagedFirst, p.stagedCount);
    freePrepared (h);
}

void PianoBody::cancelStrike (int h) noexcept
{
    if (h >= 0 && h < kMaxPrepared && prepared[h].used)
        freePrepared (h);
}

void PianoBody::freePrepared (int h) noexcept
{
    PreparedStrike& p = prepared[h];
    for (int n = 0; n < p.contacts; ++n)
        if (p.contact[n] >= 0)
            contactUsed[p.contact[n]] = 0;
    if (p.used)
        --preparedCount;
    p = PreparedStrike{};
    if (preparedCount <= 0)
    {
        preparedCount = 0;
        stagingUsed = 0;                       // (the arena is free again once nothing is prepared)
    }
}

bool PianoBody::ContactKey::operator== (const ContactKey& o) const noexcept
{
    if (anchor != o.anchor || tOn != o.tOn || partVelocity != o.partVelocity || distance != o.distance || gain != o.gain
        || tapGain != o.tapGain || tapCoef != o.tapCoef || impulseRatio != o.impulseRatio || thetaCur != o.thetaCur
        || thetaMeas != o.thetaMeas || order != o.order)
        return false;
    for (int b = 0; b < BodyStrike::kBands; ++b)
        if (weight[b] != o.weight[b])
            return false;
    return true;
}

void PianoBody::contactValues (const BodyStrike& s, int part, int tap, int c) noexcept
{
    // H1e: everything computeContactValues() reads (the poles are fixed from prepare() on). The pulses' ratio is
    // read only when it differs from 1, the one-pole only below 1.
    part = std::clamp (part, 0, 1);
    tap = std::clamp (tap, 0, BodyStrike::kMaxTaps - 1);
    ContactKey key;
    key.anchor = s.anchor;
    key.tOn = std::max (std::ceil (s.partOnset[part] * fs - 1.0e-9), s.onsetSample) / fs;
    key.partVelocity = s.partVelocity[part];
    for (int b = 0; b < BodyStrike::kBands; ++b)
        key.weight[b] = s.partWeight[part][b];
    key.distance = s.absorbingDistance;
    key.gain = s.gain;
    key.tapGain = s.tapGain[tap];
    key.tapCoef = s.tapCoef[tap] < 1.0f ? s.tapCoef[tap] : 1.0f;
    key.impulseRatio = s.impulseRatio;
    if (s.impulseRatio != 1.0f || s.thetaCur != s.thetaMeas)
    {
        key.thetaCur = s.thetaCur;
        key.thetaMeas = s.thetaMeas;
        key.order = s.order;
    }
    const size_t padded = (size_t) numGroups * kLanes, stride = poleIndex.size();
    float* const vLr = contactLr.data() + (size_t) c * padded;
    float* const vLi = contactLi.data() + (size_t) c * padded;
    float* const vRr = contactRr.data() + (size_t) c * padded;
    float* const vRi = contactRi.data() + (size_t) c * padded;
    unsigned char* const ok = contactOk.data() + (size_t) c * padded;
    const size_t n = (size_t) numPoles;
    for (int e = 0; e < kContactCache; ++e)
        if (contactKey[e] == key)
        {
            const size_t base = (size_t) e * stride;
            std::copy_n (cacheOk.data() + base, n, ok);
            for (size_t i = 0; i < n; ++i)
            {
                // (as computed: only the poles a channel is set for are read, inject())
                if ((ok[i] & 1) != 0)
                {
                    vLr[i] = cacheLr[base + i];
                    vLi[i] = cacheLi[base + i];
                }
                if ((ok[i] & 2) != 0)
                {
                    vRr[i] = cacheRr[base + i];
                    vRi[i] = cacheRi[base + i];
                }
            }
            return;
        }
    computeContactValues (s, part, tap, c);
    const int e = contactNext;
    contactNext = (contactNext + 1) % kContactCache;
    const size_t base = (size_t) e * stride;
    contactKey[e] = key;
    std::copy_n (ok, n, cacheOk.data() + base);
    std::copy_n (vLr, n, cacheLr.data() + base);
    std::copy_n (vLi, n, cacheLi.data() + base);
    std::copy_n (vRr, n, cacheRr.data() + base);
    std::copy_n (vRi, n, cacheRi.data() + base);
}

void PianoBody::computeContactValues (const BodyStrike& s, int part, int tap, int c) noexcept
{
    // Each pole's value at the part's first sample, t_on = its onset sample / fs in the anchor's frame, or the
    // strike's first sample when the part started before it (B20 round 3: advanced to the sound's start):
    // A e^(lambda t_on) x e^(-alpha(f) x) x tap factor x gain x the part's weight, added to the state that is
    // output next. Contact slot c (kMaxPreparedContacts: the live scratch) gets them, and which channels there are.
    const auto& pm = PianoModel::instance();
    const size_t padded = (size_t) numGroups * kLanes;
    float* const vLr = contactLr.data() + (size_t) c * padded;
    float* const vLi = contactLi.data() + (size_t) c * padded;
    float* const vRr = contactRr.data() + (size_t) c * padded;
    float* const vRi = contactRi.data() + (size_t) c * padded;
    unsigned char* const ok = contactOk.data() + (size_t) c * padded;
    const int a = s.anchor;
    part = std::clamp (part, 0, 1);
    // Every pole's log amplitudes at once (the same values as a call per pole), or the same values kept from an
    // earlier call for this anchor and part velocity.
    const float partVelocity = s.partVelocity[part];
    int entry = 0;
    while (entry < kAmpCache && ! (ampAnchor[entry] == a && ampVelocity[entry] == partVelocity))
        ++entry;
    if (entry == kAmpCache)
    {
        entry = ampNext;
        ampNext = (ampNext + 1) % kAmpCache;
        const auto blend = pm.bodyBlend (partVelocity);
        const float* gains = nullptr;
        if (pm.bodyForm() == PianoModel::kBodyRank1)
        {
            pm.bodyGainsDb (a, blend, bandGains.data());
            gains = bandGains.data();
        }
        pm.bodyLogAmplitudes (a, poleIndex.data(), numPoles, blend, gains, logScratch.data() + (size_t) entry * 2 * poleIndex.size(),
                              phaseScratch.data() + (size_t) entry * 2 * poleIndex.size(),
                              okScratch.data() + (size_t) entry * poleIndex.size());
        ampAnchor[entry] = a;
        ampVelocity[entry] = partVelocity;
    }
    const float* const logs = logScratch.data() + (size_t) entry * 2 * poleIndex.size();
    const float* const phases = phaseScratch.data() + (size_t) entry * 2 * poleIndex.size();
    const std::uint8_t* const oks = okScratch.data() + (size_t) entry * poleIndex.size();
    const double tOn = std::max (std::ceil (s.partOnset[part] * fs - 1.0e-9), s.onsetSample) / fs;
    const double dist = (double) std::max (s.absorbingDistance, 0.0f);
    const double gainLog = std::log ((double) std::max (s.gain, 1.0e-30f));
    const TapConstants tc = tapConstants (s, tap);
    // The hammer pulses' term per pole, kept while the pulses stay the same (every contact of a strike shares it).
    const bool pulsed = hasTapPulse (s);
    if (pulsed && ! (pulseKey[0] == s.impulseRatio && pulseKey[1] == s.thetaCur && pulseKey[2] == s.thetaMeas
                     && pulseKey[3] == s.order && pulseGeneration != 0))
    {
        if (++pulseGeneration == 0)
        {
            std::fill (pulseStamp.begin(), pulseStamp.end(), 0u);
            pulseGeneration = 1;
        }
        pulseKey[0] = s.impulseRatio; pulseKey[1] = s.thetaCur; pulseKey[2] = s.thetaMeas; pulseKey[3] = s.order;
    }
    double weightLog[BodyStrike::kBands];
    for (int b = 0; b < BodyStrike::kBands; ++b)
        weightLog[b] = s.partWeight[part][b] > 0.0f ? std::log ((double) s.partWeight[part][b]) : 0.0;
    for (int i = 0; i < numPoles; ++i)
    {
        ok[i] = 0;
        const int band = gBand[(size_t) i];
        const float weight = s.partWeight[part][band];   // the part's weight in the pole's band
        if (! (weight > 0.0f))
            continue;
        const bool okL = (oks[i] & 1) != 0, okR = (oks[i] & 2) != 0;
        const float lmL = logs[2 * (size_t) i], phL = phases[2 * (size_t) i];
        const float lmR = logs[2 * (size_t) i + 1], phR = phases[2 * (size_t) i + 1];
        if (! okL && ! okR)
            continue;
        const double sigma = gSigma[(size_t) i], omega = gOmega[(size_t) i];
        double lr, li;
        const std::complex<double> zInv (gZinvRe[(size_t) i], gZinvIm[(size_t) i]);
        double pulse[2] { 0.0, 0.0 };
        if (pulsed)
        {
            if (pulseStamp[(size_t) i] != pulseGeneration)
            {
                tapPulse (s, tc, omega, pulseRe[(size_t) i], pulseIm[(size_t) i]);
                pulseStamp[(size_t) i] = pulseGeneration;
            }
            pulse[0] = pulseRe[(size_t) i];
            pulse[1] = pulseIm[(size_t) i];
        }
        tapFactor (s, tap, tc, sigma, omega, lr, li, &zInv, pulse);
        const double common = gainLog + weightLog[band] - sigma * tOn - (double) gAlpha[(size_t) i] * dist + lr;
        const double turn = std::fmod (omega * tOn + li, kTwoPiD);
        if (okL)
        {
            const double m = std::exp ((double) lmL + common), ph = (double) phL + turn;
            vLr[i] = (float) (m * std::cos (ph));
            vLi[i] = (float) (m * std::sin (ph));
            ok[i] |= 1;
        }
        if (okR)
        {
            const double m = std::exp ((double) lmR + common), ph = (double) phR + turn;
            vRr[i] = (float) (m * std::cos (ph));
            vRi[i] = (float) (m * std::sin (ph));
            ok[i] |= 2;
        }
    }
}

void PianoBody::stage (int& count, double sigma, double omega, std::complex<float> l, std::complex<float> r, int start,
                       unsigned char tag) noexcept
{
    if (count >= (int) staged.size())
        return;
    auto& st = staged[(size_t) count++];
    makePole (sigma, omega, fs, st.zr, st.zi, st.cr, st.ci);
    st.lr = l.real(); st.li = l.imag(); st.rr = r.real(); st.ri = r.imag();
    st.start = std::max (0, start);
    st.energy = std::norm (l) + std::norm (r);
    st.tag = tag;
}

void PianoBody::stage (int& count, const Pole& pole, std::complex<float> l, std::complex<float> r, int start,
                       unsigned char tag) noexcept
{
    if (count >= (int) staged.size())
        return;
    auto& st = staged[(size_t) count++];
    st.zr = pole.zr; st.zi = pole.zi; st.cr = pole.cr; st.ci = pole.ci;
    st.lr = l.real(); st.li = l.imag(); st.rr = r.real(); st.ri = r.imag();
    st.start = std::max (0, start);
    st.energy = std::norm (l) + std::norm (r);
    st.tag = tag;
}

void PianoBody::admitStaged (const Staged* const sg, int count) noexcept
{
    if (count <= 0)
        return;
    // (Local pointers: the tag stores would otherwise make the compiler reload every array's address.)
    float* const zr = kZr.data();
    float* const zi = kZi.data();
    float* const cr = kCr.data();
    float* const ci = kCi.data();
    float* const lr = kLr.data();
    float* const li = kLi.data();
    float* const rr = kRr.data();
    float* const ri = kRi.data();
    float* const ilr = kInjLr.data();
    float* const ili = kInjLi.data();
    float* const irr = kInjRr.data();
    float* const iri = kInjRi.data();
    int* const ks = kStart.data();
    unsigned char* const kt = kTag.data();
    unsigned char* const drop = dropped.data();

    // A full pool recycles its quietest slots: the current energy of a sounding slot, the start energy of a
    // waiting one, ranked together with the new modes. (Inside a chunk the pool has been rendered up to this sample,
    // poolAt: a slot that started before it is sounding.)
    const int excess = poolCount + count - kPoolSlots;
    const int ranked = poolCount;            // staged mode j is ranked at ranked + j (the pool before compaction)
    if (excess > 0)
    {
        work += kWorkAdmitFull;
        const int total = poolCount + count;
        float* const en = rankEnergy.data();
        int* const idx = rankIndex.data();
        for (int j = 0; j < poolCount; ++j)
            en[j] = ks[j] < poolAt ? lr[j] * lr[j] + li[j] * li[j] + rr[j] * rr[j] + ri[j] * ri[j]
                              : ilr[j] * ilr[j] + ili[j] * ili[j] + irr[j] * irr[j] + iri[j] * iri[j];
        for (int j = 0; j < count; ++j)
            en[poolCount + j] = sg[j].energy;
        std::iota (idx, idx + total, 0);
        std::nth_element (idx, idx + (excess - 1), idx + total, [en] (int x, int y) { return en[x] < en[y]; });
        std::fill (drop, drop + total, (unsigned char) 0);
        for (int j = 0; j < excess; ++j)
            drop[idx[j]] = 1;

        // The kept slots in order, moved down array by array (each source index is at or above its destination).
        int write = 0;
        for (int j = 0; j < poolCount; ++j)
            if (drop[j] == 0)
                idx[write++] = j;
        for (float* a : { zr, zi, cr, ci, lr, li, rr, ri, ilr, ili, irr, iri })
            for (int w = 0; w < write; ++w)
                a[w] = a[idx[w]];
        for (int w = 0; w < write; ++w)
            ks[w] = ks[idx[w]];
        for (int w = 0; w < write; ++w)
            kt[w] = kt[idx[w]];
        for (int j = write; j < poolCount; ++j)
        {
            zr[j] = zi[j] = cr[j] = ci[j] = lr[j] = li[j] = rr[j] = ri[j] = 0.0f;
            ilr[j] = ili[j] = irr[j] = iri[j] = 0.0f;
            ks[j] = -1;
            kt[j] = 0;
        }
        poolCount = write;
    }
    for (int j = 0; j < count; ++j)
    {
        if (excess > 0 && drop[ranked + j] != 0)
            continue;
        if (poolCount >= kPoolSlots)
            break;
        const Staged& st = sg[j];
        const int w = poolCount++;
        zr[w] = st.zr; zi[w] = st.zi; cr[w] = st.cr; ci[w] = st.ci;
        lr[w] = li[w] = rr[w] = ri[w] = 0.0f;
        ilr[w] = st.lr; ili[w] = st.li; irr[w] = st.rr; iri[w] = st.ri;
        ks[w] = std::max (0, st.start);
        kt[w] = st.tag;
    }
}

//==============================================================================
void PianoBody::release (const BodyRelease& r, bool streamed) noexcept
{
    const auto& pm = PianoModel::instance();
    if (! r.valid)
        return;
    const double dist = (double) std::max (r.absorbingDistance, 0.0f);
    if (playRelease && r.gain > 0.0f && pm.hasRelease())
        playTable (r.key, -1, r.gain, dist, streamed);
    if (playHarm)
        for (int i = 0; i < std::min (r.harmCount, BodyRelease::kMaxHarm); ++i)
            if (r.harmGain[i] > 0.0f && r.harm[i] >= 0 && r.harm[i] < pm.harmTables())
                playTable (r.key, r.harm[i], r.harmGain[i], dist, streamed);
}

namespace
{
    /** Atom i of a release table: the key's RELS table (table < 0) or HARM table `table`. */
    PianoModel::ReleaseAtom tableAtom (const PianoModel& pm, int key, int table, int i) noexcept
    {
        return table < 0 ? pm.releaseAtom (key, i) : pm.harmAtom (table, i);
    }
}

void PianoBody::playTable (int key, int table, float gain, double dist, bool streamed) noexcept
{
    const auto& pm = PianoModel::instance();
    const int stepSamples = table < 0 ? releaseStepSamples : harmStepSamples;
    const int locals = table < 0 ? pm.releaseLocalCount (key) : pm.harmLocalCount (table);
    const int atoms = table < 0 ? pm.releaseAtomCount (key) : pm.harmAtomCount (table);
    if (locals + atoms <= 0)
        return;
    // H1c: a streamed table (a recording with an end: every table of the data) stages its pool modes at their starts.
    const double tableSeconds = table < 0 ? pm.releaseSeconds (key) : pm.harmSeconds (table);
    if (streamed && tableSeconds > 0.0 && (table < 0 ? key >= 0 && key < 128 : table + 1 < (int) harmStreamFirst.size()))
    {
        playStreamed (key, table, gain, dist);
        return;
    }
    work += kWorkTable;

    // A release slot: it walks the atoms that join the bank and ends the table where its recording ends, as the
    // sampler's region does (the oldest slot gives way, ending at once, when every slot is busy).
    const int slot = takeReleaseSlot();
    const double seconds = tableSeconds;
    const int64_t length = seconds > 0.0 ? (int64_t) std::llround (seconds * fs) : INT64_MAX;
    const unsigned char tag = length < INT64_MAX ? (unsigned char) (kTagRelease + slot) : (unsigned char) 0;

    // Local modes and the atoms with an extra decay: into the pool at once, each with its own start (an atom with
    // an extra decay rings on its pole's frequency at the pole's decay + its extra, as its own mode), tagged with the
    // slot for the end. A mode that would start after the recording's end never plays.
    int count = 0, plain = 0;
    for (int i = 0; i < locals; ++i)
    {
        const auto m = table < 0 ? pm.releaseLocal (key, i) : pm.harmLocal (table, i);
        if (! ((double) m.freq < 0.49 * fs) || (int64_t) m.startSteps * stepSamples >= length)
            continue;
        const float att = (float) ((double) gain * std::exp (-(double) atmos::absorptionCoefficient (m.freq) * dist));
        stage (count, localPole (key, table, i, (double) m.decay, kTwoPiD * (double) m.freq), m.amp[0] * att, m.amp[1] * att,
               m.startSteps * stepSamples, tag);
    }
    for (int i = 0; i < atoms; ++i)
    {
        const auto a = tableAtom (pm, key, table, i);
        const int g = a.pole >= 0 && a.pole < (int) slotOfPole.size() ? slotOfPole[(size_t) a.pole] : -1;
        if (g < 0)
            continue;
        if (! (a.extra > 0.0f))
        {
            ++plain;
            continue;
        }
        if ((int64_t) a.startSteps * stepSamples >= length)
            continue;
        const float att = (float) ((double) gain * std::exp (-(double) gAlpha[(size_t) g] * dist));
        stage (count, extraPole (g, a.extra), a.amp[0] * att, a.amp[1] * att, a.startSteps * stepSamples, tag);
    }
    admitStaged (count);
    if (tag == 0 && (plain <= 0 || numPoles == 0))
        return;                                // nothing for a slot to do

    // The other atoms join their poles' states at their starts.
    Release& e = releases[slot];
    e = Release{};
    e.on = true;
    e.key = key;
    e.table = table;
    e.step = stepSamples;
    e.start = e.next = now;
    e.end = length < INT64_MAX ? now + length : INT64_MAX;
    e.atoms = numPoles > 0 ? atoms : 0;
    e.gain = gain;
    e.distance = (float) dist;
    ++releaseCount;
    releaseHigh = std::max (releaseHigh, slot + 1);
    seekRelease (e);
}

int PianoBody::takeReleaseSlot() noexcept
{
    int slot = -1;
    for (int i = 0; i < kMaxReleases && slot < 0; ++i)
        if (! releases[i].on)
            slot = i;
    if (slot < 0)
    {
        slot = 0;
        for (int i = 1; i < kMaxReleases; ++i)
            if (releases[i].start < releases[slot].start)
                slot = i;
        endTable (slot, now);
    }
    return slot;
}

void PianoBody::playStreamed (int key, int table, float gain, double dist) noexcept
{
    // As playTable(), but the pool modes are staged as their starts come (streamTable()): the ones before the next
    // control tick now, the others by controlTick().
    const auto& pm = PianoModel::instance();
    work += kWorkStreamTable;
    const int slot = takeReleaseSlot();
    const double seconds = table < 0 ? pm.releaseSeconds (key) : pm.harmSeconds (table);
    Release& e = releases[slot];
    e = Release{};
    e.on = true;
    e.key = key;
    e.table = table;
    e.step = table < 0 ? releaseStepSamples : harmStepSamples;
    e.start = e.next = now;
    e.end = now + (int64_t) std::llround (seconds * fs);
    e.atoms = numPoles > 0 ? (table < 0 ? pm.releaseAtomCount (key) : pm.harmAtomCount (table)) : 0;
    e.gain = gain;
    e.distance = (float) dist;
    e.streamed = true;
    e.streamNext = table < 0 ? relStreamFirst[(size_t) key] : harmStreamFirst[(size_t) table];
    e.streamEnd = table < 0 ? relStreamFirst[(size_t) key + 1] : harmStreamFirst[(size_t) table + 1];
    ++releaseCount;
    releaseHigh = std::max (releaseHigh, slot + 1);
    if (e.streamNext < e.streamEnd)
    {
        ++streamingCount;
        streamTable (slot, std::max (tickEnd, now));
    }
    seekRelease (e);
}

void PianoBody::streamTable (int slot, int64_t until) noexcept
{
    Release& e = releases[slot];
    if (! e.streamed || e.streamNext >= e.streamEnd)
        return;
    const unsigned char tag = (unsigned char) (kTagRelease + slot);
    while (e.streamNext < e.streamEnd)
    {
        const StreamEntry& se = streamEntries[(size_t) e.streamNext];
        const int64_t at = e.start + (int64_t) se.start;
        if (at >= until)
            return;
        const float att = (float) ((double) e.gain * std::exp (-(double) se.alpha * (double) e.distance));   // as playTable
        stageLater (se.pole, se.l * att, se.r * att, (int) std::max<int64_t> (0, at - now), tag);
        ++e.streamNext;
    }
    --streamingCount;
}

void PianoBody::stageLater (const Pole& pole, std::complex<float> l, std::complex<float> r, int start, unsigned char tag) noexcept
{
    if (laterCount >= (int) later.size())
        flushStaged();
    auto& st = later[(size_t) laterCount++];
    st.zr = pole.zr; st.zi = pole.zi; st.cr = pole.cr; st.ci = pole.ci;
    st.lr = l.real(); st.li = l.imag(); st.rr = r.real(); st.ri = r.imag();
    st.start = std::max (0, start);
    st.energy = std::norm (l) + std::norm (r);
    st.tag = tag;
}

void PianoBody::flushStaged() noexcept
{
    if (laterCount <= 0)
        return;
    const int count = laterCount;
    laterCount = 0;
    admitStaged (later.data(), count);
}

void PianoBody::releaseOff (Release& e) noexcept
{
    if (! e.on)
        return;
    if (e.streamed && e.streamNext < e.streamEnd)
        --streamingCount;
    e.on = false;
    if (--releaseCount <= 0)
    {
        releaseCount = 0;
        releaseHigh = 0;
    }
}

void PianoBody::seekRelease (Release& e) noexcept
{
    const auto& pm = PianoModel::instance();
    for (; e.atom < e.atoms; ++e.atom)
    {
        const auto a = tableAtom (pm, e.key, e.table, e.atom);
        const int g = a.pole >= 0 && a.pole < (int) slotOfPole.size() ? slotOfPole[(size_t) a.pole] : -1;
        if (g >= 0 && ! (a.extra > 0.0f))
        {
            const int64_t at = e.start + (int64_t) a.startSteps * e.step;
            if (at >= e.end)
                break;                         // the recording has ended before this one starts
            e.next = at;
            return;
        }
    }
    if (e.end < INT64_MAX)
    {
        e.ending = true;
        e.next = e.streamed ? INT64_MAX : e.end;   // (a streamed table ends in controlTick(): endStreamed())
        return;
    }
    releaseOff (e);
}

void PianoBody::endTable (int slot, int64_t at) noexcept
{
    Release& e = releases[slot];
    if (! e.on)
        return;
    const auto& pm = PianoModel::instance();
    work += kWorkEnd;

    // (A streamed table's modes still staged for the pool would start after this: they never play.)
    const unsigned char ownTag = (unsigned char) (kTagRelease + slot);
    if (laterCount > 0)
    {
        int w = 0;
        for (int j = 0; j < laterCount; ++j)
            if (later[(size_t) j].tag != ownTag)
                later[(size_t) w++] = later[(size_t) j];
        laterCount = w;
    }

    // Its modes in the pool fade from here (their poles moved, as liftPedal() does; inside a chunk the pool has been
    // rendered up to here, poolAt); one that has not started yet never will.
    const unsigned char tag = (unsigned char) (kTagRelease + slot);
    const float fade = (float) std::exp (-kEndRate / fs);
    for (int j = 0; j < poolCount; ++j)
    {
        const size_t i = (size_t) j;
        if (kTag[i] != tag)
            continue;
        kTag[i] = 0;
        kZr[i] *= fade;
        kZi[i] *= fade;
        if (kStart[i] >= poolAt)
            kInjLr[i] = kInjLi[i] = kInjRr[i] = kInjRi[i] = 0.0f;
    }

    // Its atoms on the bank, each carried exactly from its start to `at` and summed per slot, leave the bank: into
    // the pool at the pole's decay + kEndRate, the largest first (up to kMaxFade of them, until all but kFadeResidual
    // of the energy is taken); the rest are taken out at once.
    const int active = std::min (numPoles, activeGroups * kLanes);
    int touched = 0;
    for (int i = 0; i < e.atom; ++i)
    {
        const auto a = tableAtom (pm, e.key, e.table, i);
        const int g = a.pole >= 0 && a.pole < (int) slotOfPole.size() ? slotOfPole[(size_t) a.pole] : -1;
        if (g < 0 || g >= active || a.extra > 0.0f)
            continue;
        const int64_t t0 = e.start + (int64_t) a.startSteps * e.step;
        if (t0 > at)
            continue;
        const size_t s = (size_t) g;
        const double dt = (double) (at - t0) / fs;
        const double m = std::exp (-gSigma[s] * dt), ph = std::fmod (gOmega[s] * dt, kTwoPiD);
        const std::complex<double> z (m * std::cos (ph), m * std::sin (ph));
        const float att = (float) ((double) e.gain * std::exp (-(double) gAlpha[s] * (double) e.distance));   // as stepRelease
        const std::complex<float> l = a.amp[0] * att, r = a.amp[1] * att;
        if (! endMark[s])
        {
            endMark[s] = 1;
            endSlots[(size_t) touched++] = g;
        }
        endL[s] += std::complex<double> (l) * z;
        endR[s] += std::complex<double> (r) * z;
    }
    moveEnded (touched, (int) std::max<int64_t> (0, at - now), kMaxFade);
    releaseOff (e);
}

void PianoBody::moveEnded (int touched, int start, int maxKeep) noexcept
{
    double total = 0.0;
    for (int k = 0; k < touched; ++k)
    {
        const size_t s = (size_t) endSlots[(size_t) k];
        const double en = std::norm (endL[s]) + std::norm (endR[s]);
        fadeRank[(size_t) k] = { (float) en, (float) kEndRate, (int) s };
        total += en;
    }
    const int keep = std::min (touched, maxKeep);
    std::partial_sort (fadeRank.begin(), fadeRank.begin() + keep, fadeRank.begin() + touched,
                       [] (const FadeRank& x, const FadeRank& y) { return x.benefit > y.benefit; });
    int count = 0;
    double taken = 0.0;
    for (int k = 0; k < keep && taken < (1.0 - kFadeResidual) * total; ++k)
    {
        const size_t s = (size_t) fadeRank[(size_t) k].slot;
        const std::complex<float> l (endL[s]), r (endR[s]);
        stage (count, endPole ((int) s), l, r, start);
        taken += (double) fadeRank[(size_t) k].benefit;
    }
    for (int k = 0; k < touched; ++k)
    {
        const size_t s = (size_t) endSlots[(size_t) k];
        gLr[s] -= (float) endL[s].real();
        gLi[s] -= (float) endL[s].imag();
        gRr[s] -= (float) endR[s].real();
        gRi[s] -= (float) endR[s].imag();
        endL[s] = endR[s] = {};
        endMark[s] = 0;
    }
    admitStaged (count);
}

void PianoBody::endStreamed() noexcept
{
    int ending = 0;
    for (int i = 0; i < releaseHigh; ++i)
    {
        const Release& e = releases[i];
        if (e.on && e.streamed && e.ending && e.end <= now)
        {
            endingTag[kTagRelease + i] = 1;
            ++ending;
        }
    }
    if (ending == 0)
        return;
    work += kWorkEnd + 2 * ending;

    // Their modes in the pool fade from here (as endTable()).
    const float fade = (float) std::exp (-kEndRate / fs);
    for (int j = 0; j < poolCount; ++j)
    {
        const size_t i = (size_t) j;
        if (endingTag[kTag[i]] == 0)
            continue;
        kTag[i] = 0;
        kZr[i] *= fade;
        kZi[i] *= fade;
        if (kStart[i] >= 0)
            kInjLr[i] = kInjLi[i] = kInjRr[i] = kInjRi[i] = 0.0f;
    }

    // Their atoms on the bank: the precomputed values at each end, carried on to now (at most a tick: the power
    // table), x the table's gain and absorption, summed per slot.
    const size_t padded = (size_t) numGroups * kLanes;
    const int active = std::min (numPoles, activeGroups * kLanes);
    int touched = 0;
    for (int i = 0; i < releaseHigh; ++i)
    {
        Release& e = releases[i];
        if (endingTag[kTagRelease + i] == 0)
            continue;
        endingTag[kTagRelease + i] = 0;
        const int first = e.table < 0 ? relEndFirst[(size_t) e.key] : harmEndFirst[(size_t) e.table];
        const int last = e.table < 0 ? relEndFirst[(size_t) e.key + 1] : harmEndFirst[(size_t) e.table + 1];
        const int64_t late = now - e.end;
        for (int k = first; k < last; ++k)
        {
            const EndEntry& x = endEntries[(size_t) k];
            if (x.slot >= active)
                continue;
            const size_t s = (size_t) x.slot;
            std::complex<double> z (1.0, 0.0);
            for (int b = 0; b < kPowBits && (late >> b) != 0; ++b)
                if (((late >> b) & 1) != 0)
                    z *= std::complex<double> ((double) powZr[(size_t) b * padded + s], (double) powZi[(size_t) b * padded + s]);
            const double att = (double) (float) ((double) e.gain * std::exp (-(double) gAlpha[s] * (double) e.distance));
            if (! endMark[s])
            {
                endMark[s] = 1;
                endSlots[(size_t) touched++] = (int) s;
            }
            endL[s] += x.l * (att * z);
            endR[s] += x.r * (att * z);
        }
        releaseOff (e);
    }
    moveEnded (touched, 0, kMaxLateFade);
}

void PianoBody::pedal (int table, float gain) noexcept
{
    const auto& pm = PianoModel::instance();
    if (! playPedal || ! (gain > 0.0f) || table < 0 || table >= pm.pedalTables())
        return;
    const int stepSamples = std::max (1, (int) std::lround (pm.pedalStep() * fs));
    work += kWorkTable;
    int count = 0;
    for (int i = 0, n = pm.pedalModeCount (table); i < n; ++i)
    {
        const auto m = pm.pedalMode (table, i);
        if (! ((double) m.freq < 0.49 * fs))
            continue;
        stage (count, pedalPole (table, i, (double) m.decay, kTwoPiD * (double) m.freq), m.amp[0] * gain, m.amp[1] * gain,
               m.startSteps * stepSamples, pm.pedalKind (table) == PianoModel::kPedalDown ? kTagPedalDown : 0);
    }
    admitStaged (count);
}

void PianoBody::liftPedal() noexcept
{
    // The pedal's dampers fall: the strings its pedal-down sound freed are damped like a key's (the rate of the
    // key nearest each mode's frequency; none on the undamped keys); its noise modes have long gone.
    const auto& pm = PianoModel::instance();
    for (int j = 0; j < poolCount; ++j)
    {
        const size_t i = (size_t) j;
        if (kTag[i] != kTagPedalDown)
            continue;
        kTag[i] = 0;
        const double hz = std::atan2 ((double) kZi[i], (double) kZr[i]) * fs / kTwoPiD;
        if (! (hz > 0.0))
            continue;
        const int key = (int) std::lround (69.0 + 12.0 * std::log2 (hz / 440.0));
        const float rate = pm.damperRate (std::clamp (key, 21, 108), (float) hz);
        if (! (rate > 0.0f))
            continue;
        const float g = std::exp (-rate / (float) fs);
        kZr[i] *= g;
        kZi[i] *= g;
    }
}

int64_t PianoBody::nextEvent() const noexcept
{
    int64_t next = INT64_MAX;
    for (int i = 0; i < pendingCount; ++i)
        next = std::min (next, pending[(size_t) i].when);
    if (releaseCount > 0)
        for (int i = 0; i < releaseHigh; ++i)
            if (releases[i].on)
                next = std::min (next, releases[i].next);
    return next;
}

void PianoBody::runReleases (int64_t at) noexcept
{
    if (releaseCount <= 0)
        return;
    for (int i = 0; i < releaseHigh; ++i)
        if (releases[i].on && releases[i].next <= at)
            stepRelease (i, at);
}

void PianoBody::stepRelease (int slot, int64_t bankAt) noexcept
{
    // The release's atoms that start now (those without an extra decay) join their poles' states; or its end.
    // seekRelease() leaves the cursor on an atom for the bank that starts at e.next.
    const auto& pm = PianoModel::instance();
    Release& e = releases[slot];
    if (e.ending)
    {
        endTable (slot, bankAt);
        return;
    }
    const int64_t at = e.next;
    while (e.on && ! e.ending && e.next == at)
    {
        const auto a = tableAtom (pm, e.key, e.table, e.atom);
        const int g = slotOfPole[(size_t) a.pole];
        const float att = (float) ((double) e.gain * std::exp (-(double) gAlpha[(size_t) g] * (double) e.distance));
        const std::complex<float> l = a.amp[0] * att, r = a.amp[1] * att;
        gLr[(size_t) g] += l.real(); gLi[(size_t) g] += l.imag();
        gRr[(size_t) g] += r.real(); gRi[(size_t) g] += r.imag();
        activeGroups = std::max (activeGroups, g / kLanes + 1);
        ++e.atom;
        seekRelease (e);
    }
    if (e.on && e.ending && e.next <= bankAt)
        endTable (slot, bankAt);
}

//==============================================================================
void PianoBody::inject (const Pending& e, int64_t at) noexcept
{
    const BodyStrike& s = e.s;
    // Its values: prepared with its strike (prepareStrike()), or computed now into the live scratch.
    int c = e.prepared;
    if (c < 0 || c >= kMaxPreparedContacts)
    {
        work += kWorkContact;
        c = kMaxPreparedContacts;
        contactValues (s, e.part, e.tap, c);
    }
    // The owner's share, carried to this sample: it gets the same values as the bank.
    const int o = s.owner >= 0 && s.owner < kMaxOwners ? s.owner : -1;
    float* shL = nullptr;
    float* shLi = nullptr;
    float* shR = nullptr;
    float* shRi = nullptr;
    if (o >= 0)
    {
        advanceShare (o, at);
        const size_t base = (size_t) o * (size_t) numGroups * kLanes;
        shL = sLr.data() + base;
        shLi = sLi.data() + base;
        shR = sRr.data() + base;
        shRi = sRi.data() + base;
    }
    const size_t padded = (size_t) numGroups * kLanes;
    const float* const vLr = contactLr.data() + (size_t) c * padded;
    const float* const vLi = contactLi.data() + (size_t) c * padded;
    const float* const vRr = contactRr.data() + (size_t) c * padded;
    const float* const vRi = contactRi.data() + (size_t) c * padded;
    const unsigned char* const ok = contactOk.data() + (size_t) c * padded;
    for (int i = 0; i < numPoles; ++i)
    {
        if ((ok[i] & 1) != 0)
        {
            gLr[(size_t) i] += vLr[i];
            gLi[(size_t) i] += vLi[i];
            if (o >= 0)
            {
                shL[i] += vLr[i];
                shLi[i] += vLi[i];
            }
        }
        if ((ok[i] & 2) != 0)
        {
            gRr[(size_t) i] += vRr[i];
            gRi[(size_t) i] += vRi[i];
            if (o >= 0)
            {
                shR[i] += vRr[i];
                shRi[i] += vRi[i];
            }
        }
    }
    if (c < kMaxPreparedContacts)
        contactUsed[c] = 0;
    activeGroups = numGroups;
    // A contact that lands after its key's damper: moved out at once.
    if (o >= 0 && dampedKey[o] >= 0)
        dampAt (o, dampedKey[o], at);
}

//==============================================================================
// The damper on the bank (B18).
void PianoBody::advanceShare (int o, int64_t at) noexcept
{
    const int64_t d = at - shareAt[o];
    if (d <= 0)
        return;
    shareAt[o] = at;
    const double dt = (double) d / fs;
    const size_t base = (size_t) o * (size_t) numGroups * kLanes;
    float* lr = sLr.data() + base;
    float* li = sLi.data() + base;
    float* rr = sRr.data() + base;
    float* ri = sRi.data() + base;
    if (d <= kShareSteps)
    {
        // (the same values, from the table prepare() made)
        const size_t row = (size_t) (d - 1) * (size_t) numGroups * kLanes;
        const double* const sc = shareStepC.data() + row;
        const double* const ss = shareStepS.data() + row;
        const std::uint8_t* const sz = shareStepZero.data() + row;
        for (int i = 0; i < numPoles; ++i)
        {
            if (lr[i] == 0.0f && li[i] == 0.0f && rr[i] == 0.0f && ri[i] == 0.0f)
                continue;
            if (sz[i] != 0)
            {
                lr[i] = li[i] = rr[i] = ri[i] = 0.0f;
                continue;
            }
            const double c = sc[i], sn = ss[i];
            const double l0 = lr[i], l1 = li[i], r0 = rr[i], r1 = ri[i];
            lr[i] = (float) (l0 * c - l1 * sn);
            li[i] = (float) (l0 * sn + l1 * c);
            rr[i] = (float) (r0 * c - r1 * sn);
            ri[i] = (float) (r0 * sn + r1 * c);
        }
        return;
    }
    for (int i = 0; i < numPoles; ++i)
    {
        if (lr[i] == 0.0f && li[i] == 0.0f && rr[i] == 0.0f && ri[i] == 0.0f)
            continue;
        const double g = std::exp (-gSigma[(size_t) i] * dt);
        if (! (g > 1.0e-12))
        {
            lr[i] = li[i] = rr[i] = ri[i] = 0.0f;
            continue;
        }
        const double ph = std::fmod (gOmega[(size_t) i] * dt, kTwoPiD);
        const double c = g * std::cos (ph), sn = g * std::sin (ph);
        const double l0 = lr[i], l1 = li[i], r0 = rr[i], r1 = ri[i];
        lr[i] = (float) (l0 * c - l1 * sn);
        li[i] = (float) (l0 * sn + l1 * c);
        rr[i] = (float) (r0 * c - r1 * sn);
        ri[i] = (float) (r0 * sn + r1 * c);
    }
}

void PianoBody::damp (int owner, int key) noexcept
{
    dampAt (owner, key, now);
}

void PianoBody::dampAt (int owner, int key, int64_t at) noexcept
{
    if (owner < 0 || owner >= kMaxOwners || ! dampBank || numPoles == 0)
        return;
    const auto& pm = PianoModel::instance();
    if (lateCount > 0)
        unqueueLate (owner);                   // this damper takes the whole share
    work += kWorkDamp;
    dampedKey[owner] = key;
    advanceShare (owner, at);
    const size_t base = (size_t) owner * (size_t) numGroups * kLanes;
    float* lr = sLr.data() + base;
    float* li = sLi.data() + base;
    float* rr = sRr.data() + base;
    float* ri = sRi.data() + base;

    // Rank the share's poles by what the damper takes off them: the energy that would ring on, integrated,
    // e / (2 sigma) - e / (2 (sigma + rate)).
    // (Slots past the bank's active end were silent and are cleared there: the share has nothing to take back.)
    int count = 0;
    double total = 0.0;
    const int active = std::min (numPoles, activeGroups * kLanes);
    for (int i = active; i < numPoles; ++i)
        lr[i] = li[i] = rr[i] = ri[i] = 0.0f;
    for (int i = 0; i < active; ++i)
    {
        const float e = lr[i] * lr[i] + li[i] * li[i] + rr[i] * rr[i] + ri[i] * ri[i];
        if (! (e > 0.0f))
            continue;
        const float rate = pm.damperRate (key, (float) (gOmega[(size_t) i] / kTwoPiD));
        if (! (rate > 0.0f))
            continue;
        const double sigma = std::max (gSigma[(size_t) i], 1.0e-3);
        const double b = (double) e * (double) rate / (sigma * (sigma + (double) rate));
        fadeRank[(size_t) count++] = { (float) b, rate, i };
        total += b;
    }
    if (count == 0)
        return;
    const int keep = std::min (count, kMaxFade);
    std::partial_sort (fadeRank.begin(), fadeRank.begin() + keep, fadeRank.begin() + count,
                       [] (const FadeRank& x, const FadeRank& y) { return x.benefit > y.benefit; });

    // Move the largest into the pool at decay + rate until all but kFadeResidual of the benefit is taken.
    const int start = (int) std::max<int64_t> (0, at - now);
    int count2 = 0;
    double taken = 0.0;
    for (int j = 0; j < keep && taken < (1.0 - kFadeResidual) * total; ++j)
    {
        const auto& f = fadeRank[(size_t) j];
        const size_t i = (size_t) f.slot;
        stage (count2, damperPole ((int) i, f.rate), { lr[i], li[i] }, { rr[i], ri[i] }, start);
        gLr[i] -= lr[i];
        gLi[i] -= li[i];
        gRr[i] -= rr[i];
        gRi[i] -= ri[i];
        lr[i] = li[i] = rr[i] = ri[i] = 0.0f;
        taken += (double) f.benefit;
    }
    admitStaged (count2);
}

//==============================================================================
// H1c: the late dampers (past the engine's per-tick budget).
void PianoBody::dampLater (int owner, int key) noexcept
{
    if (owner < 0 || owner >= kMaxOwners || ! dampBank || numPoles == 0)
        return;
    unqueueLate (owner);
    dampedKey[owner] = key;
    if (lateCount >= kMaxOwners)
        return;                                // (cannot happen: one entry per owner)
    LateDamp& q = lateQueue[lateCount++];
    q.owner = owner;
    q.key = key;
    q.at = now;
    // The last control tick that starts within kDamperDelaySeconds of now (the ticks start at tickEnd + k kChunk).
    q.dueTick = tickCount + 1 + std::max<int64_t> (0, (now + lateDelaySamples - tickEnd) / kChunk);
    q.queuedTick = tickCount;
    work += 1;
}

void PianoBody::unqueueLate (int owner) noexcept
{
    for (int q = 0; q < lateCount; ++q)
        if (lateQueue[q].owner == owner)
        {
            for (int k = q + 1; k < lateCount; ++k)
                lateQueue[k - 1] = lateQueue[k];
            --lateCount;
            return;
        }
}

void PianoBody::advanceShareFast (int o, int64_t at, int count) noexcept
{
    const int64_t d = at - shareAt[o];
    if (d <= 0)
        return;
    if (d >= ((int64_t) 1 << kPowBits))
    {
        advanceShare (o, at);
        return;
    }
    shareAt[o] = at;
    const size_t padded = (size_t) numGroups * kLanes;
    const size_t base = (size_t) o * padded;
    float* __restrict const lr = sLr.data() + base;
    float* __restrict const li = sLi.data() + base;
    float* __restrict const rr = sRr.data() + base;
    float* __restrict const ri = sRi.data() + base;
    const int n = std::clamp (count, 0, numPoles);
    for (int b = 0; b < kPowBits; ++b)
    {
        if ((d & ((int64_t) 1 << b)) == 0)
            continue;
        rotate (lr, li, rr, ri, powZr.data() + (size_t) b * padded, powZi.data() + (size_t) b * padded, n);
    }
}

void PianoBody::lateDamp (const LateDamp& d) noexcept
{
    const int o = d.owner;
    if (o < 0 || o >= kMaxOwners || numPoles == 0)
        return;
    const auto& pm = PianoModel::instance();
    const float rate[2] { pm.damperRate (d.key, 0.0f), pm.damperRate (d.key, pm.damperSplitHz()) };
    int index[2] { -1, -1 };
    for (int h = 0; h < 2; ++h)
        for (int r = 0; r < damperRateCount && rate[h] > 0.0f; ++r)
            if (damperRates[r] == rate[h])
                index[h] = r;
    if ((rate[0] > 0.0f && index[0] < 0) || (rate[1] > 0.0f && index[1] < 0))
    {
        dampAt (o, d.key, now);                // (a rate the cache does not hold: the exact damper, now)
        return;
    }
    work += kWorkLateDamp;
    const int active = std::min (numPoles, activeGroups * kLanes);
    advanceShareFast (o, now, active);   // (the slots past the bank's active end are cleared below)
    // The share as the bank holds it now (B), and as the damper would have left it since its sample (A).
    const double late = (double) (now - d.at) / fs;
    const float fade[2] { rate[0] > 0.0f ? (float) std::exp (-(double) rate[0] * late) : 0.0f,
                          rate[1] > 0.0f ? (float) std::exp (-(double) rate[1] * late) : 0.0f };
    const size_t padded = (size_t) numGroups * kLanes;
    const size_t base = (size_t) o * padded;
    float* const lr = sLr.data() + base;
    float* const li = sLi.data() + base;
    float* const rr = sRr.data() + base;
    float* const ri = sRi.data() + base;
    for (int i = active; i < numPoles; ++i)
        lr[i] = li[i] = rr[i] = ri[i] = 0.0f;
    for (int i = 0; i < active; ++i)
    {
        if (lr[i] == 0.0f && li[i] == 0.0f && rr[i] == 0.0f && ri[i] == 0.0f)
            continue;
        const int h = slotAboveSplit[(size_t) i];
        if (! (rate[h] > 0.0f))
            continue;
        const size_t k = (size_t) index[h] * padded + (size_t) i;
        if (lateMark[k] == 0)
        {
            lateMark[k] = 1;
            lateList[(size_t) lateListCount++] = (int) k;
        }
        const float f = fade[h];
        lateAr[k] += lr[i] * f; lateAi[k] += li[i] * f; lateAq[k] += rr[i] * f; lateAs[k] += ri[i] * f;
        lateBr[k] += lr[i]; lateBi[k] += li[i]; lateBq[k] += rr[i]; lateBs[k] += ri[i];
        lr[i] = li[i] = rr[i] = ri[i] = 0.0f;
    }
}

void PianoBody::runLateDampers() noexcept
{
    if (lateCount > 0)
    {
        // The ones due by this tick, or the queue spread over the ticks left to its oldest's (FIFO: its due tick is the
        // earliest). Dampers queued just before this tick start on the next one when they can: this tick carries
        // their events' own set-up (the exact releases, the strings' dampers).
        int due = 0;
        while (due < lateCount && lateQueue[due].dueTick <= tickCount)
            ++due;
        const bool fresh = lateQueue[0].queuedTick == tickCount - 1 && lateQueue[0].dueTick > tickCount;
        const int64_t left = std::max<int64_t> (1, lateQueue[0].dueTick - tickCount + 1);
        const int n = fresh && due == 0 ? 0 : std::min (lateCount, std::max (due, (int) ((lateCount + left - 1) / left)));
        LateDamp batch[kMaxOwners];
        std::copy (lateQueue, lateQueue + n, batch);
        std::copy (lateQueue + n, lateQueue + lateCount, lateQueue);
        lateCount -= n;
        for (int k = 0; k < n; ++k)
            lateDamp (batch[k]);
    }
    if (lateListCount <= 0)
        return;

    // The sums: the largest into the pool at decay + rate (as dampAt(), up to kMaxLateFade of them, until all but
    // kFadeResidual of the benefit is taken), out of the bank; the rest ring on in the bank.
    work += kWorkFlushDamp;
    const size_t padded = (size_t) numGroups * kLanes;
    double total = 0.0;
    int count = 0;
    for (int j = 0; j < lateListCount; ++j)
    {
        const size_t k = (size_t) lateList[(size_t) j];
        const int r = (int) (k / padded);
        const size_t g = k % padded;
        const float e = lateAr[k] * lateAr[k] + lateAi[k] * lateAi[k] + lateAq[k] * lateAq[k] + lateAs[k] * lateAs[k];
        if (! (e > 0.0f))
            continue;
        const double rate = (double) damperRates[r];
        const double sigma = std::max (gSigma[g], 1.0e-3);
        const double b = (double) e * rate / (sigma * (sigma + rate));
        lateRank[(size_t) count++] = { (float) b, (float) r, (int) k };
        total += b;
    }
    const int keep = std::min (count, kMaxLateFade);
    std::partial_sort (lateRank.begin(), lateRank.begin() + keep, lateRank.begin() + count,
                       [] (const FadeRank& x, const FadeRank& y) { return x.benefit > y.benefit; });
    int staging = 0;
    double taken = 0.0;
    for (int j = 0; j < keep && taken < (1.0 - kFadeResidual) * total; ++j)
    {
        const size_t k = (size_t) lateRank[(size_t) j].slot;
        const int r = (int) (k / padded);
        const size_t g = k % padded;
        stage (staging, damperPole ((int) g, damperRates[r]), { lateAr[k], lateAi[k] }, { lateAq[k], lateAs[k] }, 0);
        gLr[g] -= lateBr[k];
        gLi[g] -= lateBi[k];
        gRr[g] -= lateBq[k];
        gRi[g] -= lateBs[k];
        taken += (double) lateRank[(size_t) j].benefit;
    }
    for (int j = 0; j < lateListCount; ++j)
    {
        const size_t k = (size_t) lateList[(size_t) j];
        lateAr[k] = lateAi[k] = lateAq[k] = lateAs[k] = 0.0f;
        lateBr[k] = lateBi[k] = lateBq[k] = lateBs[k] = 0.0f;
        lateMark[k] = 0;
    }
    lateListCount = 0;
    admitStaged (staging);
}

//==============================================================================
void PianoBody::render (float* left, float* right, int numSamples) noexcept
{
    int done = 0;
    while (done < numSamples)
    {
        const int n = std::min (kChunk, numSamples - done);
        renderChunk (left + done, right + done, n);
        done += n;
    }
}

void PianoBody::renderChunk (float* left, float* right, int n) noexcept
{
    if (isIdle())
    {
        std::fill (left, left + n, 0.0f);
        std::fill (right, right + n, 0.0f);
        now += n;
        return;
    }

    for (int t = 0; t < n; ++t)
        for (int j = 0; j < kLanes; ++j)
            accL[t][j] = accR[t][j] = 0.0f;

    // Class G, split at the samples where pending contacts land and release steps fall.
    int from = 0;
    while (pendingCount > 0 || releaseCount > 0)
    {
        const int64_t next = nextEvent();
        if (next >= now + n)
            break;
        const int at = std::max (from, (int) (next - now));
        renderGlobal (from, at);
        from = at;
        // H1e: a contact after its key's damper or a table's end acts on the pool: on its state at this sample.
        if (poolCount > 0 && at > poolAt && eventsTouchPool (now + at))
        {
            renderPool (poolAt, at, n);
            poolAt = at;
        }
        for (int i = 0; i < pendingCount;)
        {
            if (pending[(size_t) i].when <= now + at)
            {
                inject (pending[(size_t) i], now + at);
                pending[(size_t) i] = pending[(size_t) --pendingCount];
            }
            else
                ++i;
        }
        runReleases (now + at);
    }
    renderGlobal (from, n);

    // Class K (the rest of the chunk).
    if (poolCount > 0)
        renderPool (poolAt, n, n);
    poolAt = 0;

    // I: pull each pole from its float value back onto the model's exact one once per kChunk samples, or at the
    // engine's tick end for a part of one (correctPoles()).
    uncorrected += n;
    if (uncorrected >= kChunk)
        correctPoles();

    for (int t = 0; t < n; ++t)
    {
        const float* aL = accL[t];
        const float* aR = accR[t];
        const float yL = ((aL[0] + aL[2]) + (aL[4] + aL[6])) + ((aL[1] + aL[3]) + (aL[5] + aL[7]));
        const float yR = ((aR[0] + aR[2]) + (aR[4] + aR[6])) + ((aR[1] + aR[3]) + (aR[5] + aR[7]));
        if (width == 1.0f)
        {
            left[t] = yL;
            right[t] = yR;
        }
        else
        {
            const float mid = 0.5f * (yL + yR), side = 0.5f * width * (yL - yR);
            left[t] = mid + side;
            right[t] = mid - side;
        }
    }
    now += n;
}

void PianoBody::renderGlobal (int from, int to) noexcept
{
    if (from >= to)
        return;
    // Lane group outer, samples inner; each state is output, then advanced (an injection lands on the state
    // that is output next).
    for (int base = 0, end = activeGroups * kLanes; base < end; base += kLanes)
    {
        alignas (32) float lr[kLanes], li[kLanes], rr[kLanes], ri[kLanes], ar[kLanes], ai[kLanes];
        for (int j = 0; j < kLanes; ++j)
        {
            const size_t i = (size_t) (base + j);
            lr[j] = gLr[i]; li[j] = gLi[i]; rr[j] = gRr[i]; ri[j] = gRi[i];
            ar[j] = gZr[i]; ai[j] = gZi[i];
        }
        for (int t = from; t < to; ++t)
        {
            float* aL = accL[t];
            float* aR = accR[t];
            PETRICHOR_LANE_LOOP
            for (int j = 0; j < kLanes; ++j)
            {
                aL[j] += lr[j];
                aR[j] += rr[j];
                const float nlr = lr[j] * ar[j] - li[j] * ai[j], nli = lr[j] * ai[j] + li[j] * ar[j];
                const float nrr = rr[j] * ar[j] - ri[j] * ai[j], nri = rr[j] * ai[j] + ri[j] * ar[j];
                lr[j] = nlr; li[j] = nli; rr[j] = nrr; ri[j] = nri;
            }
        }
        for (int j = 0; j < kLanes; ++j)
        {
            const size_t i = (size_t) (base + j);
            gLr[i] = lr[j]; gLi[i] = li[j]; gRr[i] = rr[j]; gRi[i] = ri[j];
        }
    }
}

bool PianoBody::eventsTouchPool (int64_t at) const noexcept
{
    for (int i = 0; i < pendingCount; ++i)
    {
        const Pending& e = pending[(size_t) i];
        if (e.when <= at && e.s.owner >= 0 && e.s.owner < kMaxOwners && dampedKey[e.s.owner] >= 0)
            return true;
    }
    if (releaseCount > 0)
        for (int i = 0; i < releaseHigh; ++i)
        {
            const Release& e = releases[i];
            if (e.on && ! e.streamed && e.next <= at && e.end <= at)
                return true;
        }
    return false;
}

void PianoBody::renderPool (int from, int to, int n) noexcept
{
    const int end = ((poolCount + kLanes - 1) / kLanes) * kLanes;
    for (int base = 0; base < end; base += kLanes)
    {
        alignas (32) float lr[kLanes], li[kLanes], rr[kLanes], ri[kLanes], ar[kLanes], ai[kLanes];
        alignas (32) int start[kLanes];
        bool starting = false;
        for (int j = 0; j < kLanes; ++j)
        {
            const size_t i = (size_t) (base + j);
            lr[j] = kLr[i]; li[j] = kLi[i]; rr[j] = kRr[i]; ri[j] = kRi[i];
            ar[j] = kZr[i]; ai[j] = kZi[i];
            start[j] = kStart[i];
            starting |= start[j] >= from && start[j] < to;
        }
        // A mode that begins inside these samples gets its first value on its own sample, just before it is output.
        alignas (32) unsigned char hits[kChunk] = {};
        if (starting)
            for (int j = 0; j < kLanes; ++j)
                if (start[j] >= from && start[j] < to)
                    hits[start[j]] = 1;
        for (int t = from; t < to; ++t)
        {
            if (hits[t] != 0)
                for (int j = 0; j < kLanes; ++j)
                    if (start[j] == t)
                    {
                        const size_t i = (size_t) (base + j);
                        lr[j] += kInjLr[i]; li[j] += kInjLi[i]; rr[j] += kInjRr[i]; ri[j] += kInjRi[i];
                    }
            float* aL = accL[t];
            float* aR = accR[t];
            PETRICHOR_LANE_LOOP
            for (int j = 0; j < kLanes; ++j)
            {
                aL[j] += lr[j];
                aR[j] += rr[j];
                const float nlr = lr[j] * ar[j] - li[j] * ai[j], nli = lr[j] * ai[j] + li[j] * ar[j];
                const float nrr = rr[j] * ar[j] - ri[j] * ai[j], nri = rr[j] * ai[j] + ri[j] * ar[j];
                lr[j] = nlr; li[j] = nli; rr[j] = nrr; ri[j] = nri;
            }
        }
        for (int j = 0; j < kLanes; ++j)
        {
            const size_t i = (size_t) (base + j);
            kLr[i] = lr[j]; kLi[i] = li[j]; kRr[i] = rr[j]; kRi[i] = ri[j];   // (pole correction: correctPoles())
            if (to == n)
                kStart[i] = start[j] >= n ? start[j] - n : -1;
        }
    }
}

void PianoBody::correctPoles() noexcept
{
    // s += s n log(z_exact / z_float) for the n samples since the last pull, the bank's poles and the strike modes'.
    if (uncorrected > 0)
    {
        const float fn = (float) uncorrected;
        for (int i = 0, end = activeGroups * kLanes; i < end; ++i)
        {
            const float er = fn * gCr[(size_t) i], ei = fn * gCi[(size_t) i];
            float r = gLr[(size_t) i], q = gLi[(size_t) i];
            gLr[(size_t) i] = r + (r * er - q * ei);
            gLi[(size_t) i] = q + (r * ei + q * er);
            r = gRr[(size_t) i]; q = gRi[(size_t) i];
            gRr[(size_t) i] = r + (r * er - q * ei);
            gRi[(size_t) i] = q + (r * ei + q * er);
        }
        for (int i = 0, end = ((poolCount + kLanes - 1) / kLanes) * kLanes; i < end; ++i)
        {
            const float er = fn * kCr[(size_t) i], ei = fn * kCi[(size_t) i];
            float r = kLr[(size_t) i], q = kLi[(size_t) i];
            kLr[(size_t) i] = r + (r * er - q * ei);
            kLi[(size_t) i] = q + (r * ei + q * er);
            r = kRr[(size_t) i]; q = kRi[(size_t) i];
            kRr[(size_t) i] = r + (r * er - q * ei);
            kRi[(size_t) i] = q + (r * ei + q * er);
        }
    }
    uncorrected = 0;
}

//==============================================================================
void PianoBody::controlTick() noexcept
{
    ++tickCount;
    tickEnd = now + kChunk;

    // Class G: the fastest poles sit at the end; drop silent lane groups from there.
    while (activeGroups > 0)
    {
        const size_t base = (size_t) (activeGroups - 1) * kLanes;
        float peak = 0.0f;
        for (size_t i = base; i < base + kLanes; ++i)
            peak = std::max (peak, gLr[i] * gLr[i] + gLi[i] * gLi[i] + gRr[i] * gRr[i] + gRi[i] * gRi[i]);
        if (peak > kSilence)
            break;
        for (size_t i = base; i < base + kLanes; ++i)
            gLr[i] = gLi[i] = gRr[i] = gRi[i] = 0.0f;
        --activeGroups;
    }

    // Class K: free the slots that have started and fallen silent (the last slot moves into the gap).
    for (int j = 0; j < poolCount;)
    {
        const size_t i = (size_t) j;
        const float e = kLr[i] * kLr[i] + kLi[i] * kLi[i] + kRr[i] * kRr[i] + kRi[i] * kRi[i];
        if (kStart[i] >= 0 || e > kSilence)
        {
            ++j;
            continue;
        }
        const size_t last = (size_t) (poolCount - 1);
        kZr[i] = kZr[last]; kZi[i] = kZi[last]; kCr[i] = kCr[last]; kCi[i] = kCi[last];
        kLr[i] = kLr[last]; kLi[i] = kLi[last]; kRr[i] = kRr[last]; kRi[i] = kRi[last];
        kInjLr[i] = kInjLr[last]; kInjLi[i] = kInjLi[last]; kInjRr[i] = kInjRr[last]; kInjRi[i] = kInjRi[last];
        kStart[i] = kStart[last];
        kTag[i] = kTag[last];
        kZr[last] = kZi[last] = kCr[last] = kCi[last] = kLr[last] = kLi[last] = kRr[last] = kRi[last] = 0.0f;
        kInjLr[last] = kInjLi[last] = kInjRr[last] = kInjRi[last] = 0.0f;
        kStart[last] = -1;
        kTag[last] = 0;
        --poolCount;
    }

    // H1c: the streamed releases that have ended, their pool modes that start in this tick, and the late dampers.
    endStreamed();
    if (streamingCount > 0)
        for (int i = 0; i < releaseHigh; ++i)
            if (releases[i].on && releases[i].streamed)
                streamTable (i, tickEnd);
    flushStaged();
    runLateDampers();
}

} // namespace petrichor
