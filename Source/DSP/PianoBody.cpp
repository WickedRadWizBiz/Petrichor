#include "PianoBody.h"

#include <algorithm>
#include <cstdint>
#include <cmath>
#include <complex>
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
    gBand.assign (padded, 0);
    for (int i = 0; i < numPoles; ++i)
    {
        const int p = order[(size_t) i];
        poleIndex[(size_t) i] = p;
        gSigma[(size_t) i] = (double) pm.bodyDecay (p);
        gOmega[(size_t) i] = kTwoPiD * (double) pm.bodyFreq (p);
        gAlpha[(size_t) i] = atmos::absorptionCoefficient (pm.bodyFreq (p));
        gBand[(size_t) i] = (std::uint8_t) pm.bodyCrossfadeBand (p);
        makePole (gSigma[(size_t) i], gOmega[(size_t) i], fs, gZr[(size_t) i], gZi[(size_t) i], gCr[(size_t) i], gCi[(size_t) i]);
    }
    bandGains.assign ((size_t) std::max (1, pm.bodyBands()), 0.0f);
    pending.assign ((size_t) kMaxPending, Pending{});

    // Class K pool and the strike staging (one anchor's modes x the crossfade's two parts x the hammer's taps).
    for (auto* v : { &kZr, &kZi, &kCr, &kCi, &kLr, &kLi, &kRr, &kRi, &kInjLr, &kInjLi, &kInjRr, &kInjRi })
        v->assign ((size_t) kPoolSlots, 0.0f);
    kStart.assign ((size_t) kPoolSlots, -1);
    kTag.assign ((size_t) kPoolSlots, 0);
    staged.assign ((size_t) std::max ({ 1, 2 * pm.maxStrikeModes() * BodyStrike::kMaxTaps,
                                        pm.maxReleaseLocals() + pm.maxReleaseAtoms(), pm.maxPedalModes(),
                                        pm.maxHarmLocals() + pm.maxHarmAtoms(), kMaxFade }),
                   Staged{});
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

    clear();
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
}

void PianoBody::setStereoWidth (float w) noexcept
{
    width = clampf (w, 0.0f, 1.0f) / kRecordedWidth;
}

//==============================================================================
void PianoBody::tapFactor (const BodyStrike& s, int k, double sigma, double omega, double& logRe, double& logIm) const noexcept
{
    // g_k: the tap's share of the contact force (1 for a single contact).
    logRe = std::log (std::max ((double) s.tapGain[k], 1.0e-30));
    logIm = 0.0;
    // H_k(z) = a / (1 - (1 - a) z^-1): the one-pole low-pass that darkens a re-contact, at the pole z = e^(lambda / fs).
    const double a = (double) s.tapCoef[k];
    if (a < 1.0)
    {
        const std::complex<double> zInv = std::polar (std::exp (sigma / fs), -omega / fs);
        const std::complex<double> h = std::max (a, 1.0e-12) / (1.0 - (1.0 - a) * zInv);
        logRe += std::log (std::abs (h));
        logIm += std::arg (h);
    }
    // F_cur / F_meas of the two gamma pulses at the mode's frequency: (imp_c / imp_m) ((1 + j w th_m) / (1 + j w th_c))^kappa.
    if (s.impulseRatio != 1.0f || s.thetaCur != s.thetaMeas)
    {
        const double xm = omega * (double) s.thetaMeas, xc = omega * (double) s.thetaCur, kappa = (double) s.order;
        logRe += std::log (std::max ((double) s.impulseRatio, 1.0e-30)) + 0.5 * kappa * (std::log1p (xm * xm) - std::log1p (xc * xc));
        logIm += kappa * (std::atan (xm) - std::atan (xc));
    }
}

void PianoBody::strike (const BodyStrike& in) noexcept
{
    const auto& pm = PianoModel::instance();
    if (! in.valid || ! (in.gain > 0.0f) || in.anchor < 0 || in.anchor >= pm.numAnchors())
        return;
    BodyStrike s = in;
    s.taps = std::clamp (s.taps, 0, BodyStrike::kMaxTaps);
    if (s.taps == 0)
    {
        s.taps = 1;                                  // no contact recorded: one contact, as measured
        s.tapDelay[0] = 0;
        s.tapGain[0] = 1.0f;
        s.tapCoef[0] = 1.0f;
    }
    const int taps = s.taps;

    // The owner's share of the bank: a new note starts it from zero; any strike lifts the damper off it.
    if (s.owner >= 0 && s.owner < kMaxOwners)
    {
        if (s.fresh)
        {
            const size_t base = (size_t) s.owner * (size_t) numGroups * kLanes;
            for (auto* v : { &sLr, &sLi, &sRr, &sRi })
                std::fill (v->begin() + (std::ptrdiff_t) base, v->begin() + (std::ptrdiff_t) (base + (size_t) numPoles), 0.0f);
            shareAt[s.owner] = now;
        }
        dampedKey[s.owner] = -1;
    }
    else
        s.owner = -1;

    // B20: the crossfade's parts (one layer, or two layers each at its own onset). A part's onset sample is its
    // offset from the strike's first (the sound's start, between the parts' onsets: a part that started before it
    // is advanced to it), which lands at delaySamples.
    s.parts = std::clamp (s.parts, 1, 2);
    double partSample[2] {};
    for (int q = 0; q < s.parts; ++q)
        partSample[q] = std::ceil (s.partOnset[q] * fs - 1.0e-9);

    // Class G: one injection per part and contact, each at its own sample.
    if (playGlobal && numPoles > 0)
        for (int q = 0; q < s.parts; ++q)
        {
            const int lead = std::max (0, (int) (partSample[q] - s.onsetSample));
            for (int k = 0; k < taps; ++k)
            {
                Pending e;
                e.when = now + (int64_t) std::max (0, s.delaySamples + lead + s.tapDelay[k]);
                e.tap = k;
                e.part = q;
                e.s = s;
                if (pendingCount < kMaxPending)
                    pending[(size_t) pendingCount++] = e;
                else
                    inject (e, now);    // more than kMaxPending contacts in flight: this one lands at once
            }
        }

    // Class K: every strike mode of every part (x contact) staged with its exact first sample and its value there.
    const int a = s.anchor;
    const int modes = pm.strikeModeCount (a);
    if (! playStrike || modes <= 0)
        return;
    const double pre = pm.strikePre(), step = pm.strikeStep();
    const double dist = (double) std::max (s.absorbingDistance, 0.0f);
    const double tr = s.transpose > 0.0 ? s.transpose : 1.0;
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
            if (! (f < 0.49 * fs))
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
            float zr, zi, cr, ci;
            makePole (sigma, omega, fs, zr, zi, cr, ci);
            const double baseLog = partLog - sigma * dt - (double) atmos::absorptionCoefficient ((float) f) * dist;
            for (int k = 0; k < taps && count < (int) staged.size(); ++k)
            {
                double lr, li;
                tapFactor (s, k, sigma, omega, lr, li);
                const std::complex<float> c = (std::complex<float>) std::polar (std::exp (baseLog + lr), std::fmod (omega * dt + li, kTwoPiD));
                const std::complex<float> l = ampL * c, rr = ampR * c;
                auto& st = staged[(size_t) count++];
                st.zr = zr; st.zi = zi; st.cr = cr; st.ci = ci;
                st.lr = l.real(); st.li = l.imag(); st.rr = rr.real(); st.ri = rr.imag();
                st.start = (int) offset + s.tapDelay[k];
                st.tag = 0;
                st.energy = std::norm (l) + std::norm (rr);
            }
        }
    }
    admitStaged (count);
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

void PianoBody::admitStaged (int count) noexcept
{
    if (count <= 0)
        return;

    // A full pool recycles its quietest slots: the current energy of a sounding slot, the start energy of a
    // waiting one, ranked together with the new modes.
    const int excess = poolCount + count - kPoolSlots;
    const int ranked = poolCount;            // staged mode j is ranked at ranked + j (the pool before compaction)
    if (excess > 0)
    {
        const int total = poolCount + count;
        for (int j = 0; j < poolCount; ++j)
            rankEnergy[(size_t) j] = kStart[(size_t) j] < 0
                ? kLr[(size_t) j] * kLr[(size_t) j] + kLi[(size_t) j] * kLi[(size_t) j] + kRr[(size_t) j] * kRr[(size_t) j] + kRi[(size_t) j] * kRi[(size_t) j]
                : kInjLr[(size_t) j] * kInjLr[(size_t) j] + kInjLi[(size_t) j] * kInjLi[(size_t) j]
                  + kInjRr[(size_t) j] * kInjRr[(size_t) j] + kInjRi[(size_t) j] * kInjRi[(size_t) j];
        for (int j = 0; j < count; ++j)
            rankEnergy[(size_t) (poolCount + j)] = staged[(size_t) j].energy;
        std::iota (rankIndex.begin(), rankIndex.begin() + total, 0);
        std::nth_element (rankIndex.begin(), rankIndex.begin() + (excess - 1), rankIndex.begin() + total,
                          [this] (int x, int y) { return rankEnergy[(size_t) x] < rankEnergy[(size_t) y]; });
        std::fill (dropped.begin(), dropped.begin() + total, (unsigned char) 0);
        for (int j = 0; j < excess; ++j)
            dropped[(size_t) rankIndex[(size_t) j]] = 1;

        int write = 0;
        for (int j = 0; j < poolCount; ++j)
        {
            if (dropped[(size_t) j])
                continue;
            if (write != j)
            {
                const size_t w = (size_t) write, r = (size_t) j;
                kZr[w] = kZr[r]; kZi[w] = kZi[r]; kCr[w] = kCr[r]; kCi[w] = kCi[r];
                kLr[w] = kLr[r]; kLi[w] = kLi[r]; kRr[w] = kRr[r]; kRi[w] = kRi[r];
                kInjLr[w] = kInjLr[r]; kInjLi[w] = kInjLi[r]; kInjRr[w] = kInjRr[r]; kInjRi[w] = kInjRi[r];
                kStart[w] = kStart[r];
                kTag[w] = kTag[r];
            }
            ++write;
        }
        for (int j = write; j < poolCount; ++j)
        {
            const size_t w = (size_t) j;
            kZr[w] = kZi[w] = kCr[w] = kCi[w] = kLr[w] = kLi[w] = kRr[w] = kRi[w] = 0.0f;
            kInjLr[w] = kInjLi[w] = kInjRr[w] = kInjRi[w] = 0.0f;
            kStart[w] = -1;
            kTag[w] = 0;
        }
        poolCount = write;
    }
    for (int j = 0; j < count; ++j)
    {
        if (excess > 0 && dropped[(size_t) (ranked + j)] != 0)
            continue;
        if (poolCount >= kPoolSlots)
            break;
        const auto& st = staged[(size_t) j];
        const size_t w = (size_t) poolCount++;
        kZr[w] = st.zr; kZi[w] = st.zi; kCr[w] = st.cr; kCi[w] = st.ci;
        kLr[w] = kLi[w] = kRr[w] = kRi[w] = 0.0f;
        kInjLr[w] = st.lr; kInjLi[w] = st.li; kInjRr[w] = st.rr; kInjRi[w] = st.ri;
        kStart[w] = std::max (0, st.start);
        kTag[w] = st.tag;
    }
}

//==============================================================================
void PianoBody::release (const BodyRelease& r) noexcept
{
    const auto& pm = PianoModel::instance();
    if (! r.valid)
        return;
    const double dist = (double) std::max (r.absorbingDistance, 0.0f);
    if (playRelease && r.gain > 0.0f && pm.hasRelease())
        playTable (r.key, -1, r.gain, dist);
    if (playHarm)
        for (int i = 0; i < std::min (r.harmCount, BodyRelease::kMaxHarm); ++i)
            if (r.harmGain[i] > 0.0f && r.harm[i] >= 0 && r.harm[i] < pm.harmTables())
                playTable (r.key, r.harm[i], r.harmGain[i], dist);
}

namespace
{
    /** Atom i of a release table: the key's RELS table (table < 0) or HARM table `table`. */
    PianoModel::ReleaseAtom tableAtom (const PianoModel& pm, int key, int table, int i) noexcept
    {
        return table < 0 ? pm.releaseAtom (key, i) : pm.harmAtom (table, i);
    }
}

void PianoBody::playTable (int key, int table, float gain, double dist) noexcept
{
    const auto& pm = PianoModel::instance();
    const int stepSamples = table < 0 ? releaseStepSamples : harmStepSamples;
    const int locals = table < 0 ? pm.releaseLocalCount (key) : pm.harmLocalCount (table);
    const int atoms = table < 0 ? pm.releaseAtomCount (key) : pm.harmAtomCount (table);
    if (locals + atoms <= 0)
        return;

    // A release slot: it walks the atoms that join the bank and ends the table where its recording ends, as the
    // sampler's region does (the oldest slot gives way, ending at once, when every slot is busy).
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
    const double seconds = table < 0 ? pm.releaseSeconds (key) : pm.harmSeconds (table);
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
        stage (count, (double) m.decay, kTwoPiD * (double) m.freq, m.amp[0] * att, m.amp[1] * att, m.startSteps * stepSamples,
               tag);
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
        stage (count, gSigma[(size_t) g] + (double) a.extra, gOmega[(size_t) g], a.amp[0] * att, a.amp[1] * att,
               a.startSteps * stepSamples, tag);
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
    seekRelease (e);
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
        e.next = e.end;
        return;
    }
    e.on = false;
    --releaseCount;
}

void PianoBody::endTable (int slot, int64_t at) noexcept
{
    Release& e = releases[slot];
    if (! e.on)
        return;
    const auto& pm = PianoModel::instance();

    // Its modes in the pool fade from here (their poles moved, as liftPedal() does; within this chunk, since the
    // pool renders whole chunks); one that has not started yet never will.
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
        if (kStart[i] >= 0)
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
    double total = 0.0;
    for (int k = 0; k < touched; ++k)
    {
        const size_t s = (size_t) endSlots[(size_t) k];
        const double en = std::norm (endL[s]) + std::norm (endR[s]);
        fadeRank[(size_t) k] = { (float) en, (float) kEndRate, (int) s };
        total += en;
    }
    const int keep = std::min (touched, kMaxFade);
    std::partial_sort (fadeRank.begin(), fadeRank.begin() + keep, fadeRank.begin() + touched,
                       [] (const FadeRank& x, const FadeRank& y) { return x.benefit > y.benefit; });
    const int start = (int) std::max<int64_t> (0, at - now);
    int count = 0;
    double taken = 0.0;
    for (int k = 0; k < keep && taken < (1.0 - kFadeResidual) * total; ++k)
    {
        const size_t s = (size_t) fadeRank[(size_t) k].slot;
        const std::complex<float> l (endL[s]), r (endR[s]);
        stage (count, gSigma[s] + kEndRate, gOmega[s], l, r, start);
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
    e.on = false;
    --releaseCount;
}

void PianoBody::pedal (int table, float gain) noexcept
{
    const auto& pm = PianoModel::instance();
    if (! playPedal || ! (gain > 0.0f) || table < 0 || table >= pm.pedalTables())
        return;
    const int stepSamples = std::max (1, (int) std::lround (pm.pedalStep() * fs));
    int count = 0;
    for (int i = 0, n = pm.pedalModeCount (table); i < n; ++i)
    {
        const auto m = pm.pedalMode (table, i);
        if (! ((double) m.freq < 0.49 * fs))
            continue;
        stage (count, (double) m.decay, kTwoPiD * (double) m.freq, m.amp[0] * gain, m.amp[1] * gain, m.startSteps * stepSamples,
               pm.pedalKind (table) == PianoModel::kPedalDown ? kTagPedalDown : 0);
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
        for (const auto& r : releases)
            if (r.on)
                next = std::min (next, r.next);
    return next;
}

void PianoBody::runReleases (int64_t at) noexcept
{
    if (releaseCount <= 0)
        return;
    for (int i = 0; i < kMaxReleases; ++i)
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
    const auto& pm = PianoModel::instance();
    const BodyStrike& s = e.s;
    const int a = s.anchor;
    const int part = std::clamp (e.part, 0, 1);
    const auto blend = pm.bodyBlend (s.partVelocity[part]);
    const float* gains = nullptr;
    if (pm.bodyForm() == PianoModel::kBodyRank1)
    {
        pm.bodyGainsDb (a, blend, bandGains.data());
        gains = bandGains.data();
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
    // Each pole's value at the part's first sample, t_on = its onset sample / fs in the anchor's frame, or the
    // strike's first sample when the part started before it (B20 round 3: advanced to the sound's start):
    // A e^(lambda t_on) x e^(-alpha(f) x) x tap factor x gain x the part's weight, added to the state that is
    // output next.
    const double tOn = std::max (std::ceil (s.partOnset[part] * fs - 1.0e-9), s.onsetSample) / fs;
    const double dist = (double) std::max (s.absorbingDistance, 0.0f);
    const double gainLog = std::log ((double) std::max (s.gain, 1.0e-30f));
    for (int i = 0; i < numPoles; ++i)
    {
        const int p = poleIndex[(size_t) i];
        const float weight = s.partWeight[part][gBand[(size_t) i]];   // the part's weight in the pole's band
        if (! (weight > 0.0f))
            continue;
        float lmL, phL, lmR, phR;
        const bool okL = pm.bodyLogAmplitude (a, p, 0, blend, gains, lmL, phL);
        const bool okR = pm.bodyLogAmplitude (a, p, 1, blend, gains, lmR, phR);
        if (! okL && ! okR)
            continue;
        const double sigma = gSigma[(size_t) i], omega = gOmega[(size_t) i];
        double lr, li;
        tapFactor (s, e.tap, sigma, omega, lr, li);
        const double common = gainLog + std::log ((double) weight) - sigma * tOn - (double) gAlpha[(size_t) i] * dist + lr;
        const double turn = std::fmod (omega * tOn + li, kTwoPiD);
        if (okL)
        {
            const double m = std::exp ((double) lmL + common), ph = (double) phL + turn;
            const float re = (float) (m * std::cos (ph)), im = (float) (m * std::sin (ph));
            gLr[(size_t) i] += re;
            gLi[(size_t) i] += im;
            if (o >= 0)
            {
                shL[i] += re;
                shLi[i] += im;
            }
        }
        if (okR)
        {
            const double m = std::exp ((double) lmR + common), ph = (double) phR + turn;
            const float re = (float) (m * std::cos (ph)), im = (float) (m * std::sin (ph));
            gRr[(size_t) i] += re;
            gRi[(size_t) i] += im;
            if (o >= 0)
            {
                shR[i] += re;
                shRi[i] += im;
            }
        }
    }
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
        stage (count2, gSigma[i] + (double) f.rate, gOmega[i], { lr[i], li[i] }, { rr[i], ri[i] }, start);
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

    // Class K.
    if (poolCount > 0)
        renderPool (n);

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

void PianoBody::renderPool (int n) noexcept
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
            starting |= start[j] >= 0 && start[j] < n;
        }
        // A mode that begins inside this chunk gets its first value on its own sample, just before it is output.
        alignas (32) unsigned char hits[kChunk] = {};
        if (starting)
            for (int j = 0; j < kLanes; ++j)
                if (start[j] >= 0 && start[j] < n)
                    hits[start[j]] = 1;
        for (int t = 0; t < n; ++t)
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
}

} // namespace petrichor
